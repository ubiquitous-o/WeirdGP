"""Batched GPU environment (MuJoCo Warp + torch): same task as env.VecEnv.

Physics runs in MuJoCo Warp; observation, reward, commands and resets are the same
formulas as env.py rewritten in torch, so everything stays on the GPU. State is float32
here (float64 on the CPU backend), so trajectories match the CPU backend only roughly.
design.md 4.1: the last fine-tuning and every evaluation still use the CPU backend.
"""
from __future__ import annotations

import math

import mujoco
import mujoco_warp as mjw
import numpy as np
import torch
import warp as wp

from .body import DECIMATION
from .env import (BAD_PENALTY, CRUISE_RANGE, DT, EMA_TAU, FULL_THRESHOLD, P_FULL, P_STOP, MachineSpec,
                  flat_out_reward)


def quat_rotate_inv(q: torch.Tensor, v: torch.Tensor) -> torch.Tensor:
    """World-frame vectors v (N,3) expressed in the body frames given by q (N,4 wxyz)."""
    w = q[:, :1]
    u = -q[:, 1:]
    t = 2.0 * torch.linalg.cross(u, v)
    return v + w * t + torch.linalg.cross(u, t)


def body_yaw(q: torch.Tensor) -> torch.Tensor:
    w, x, y, z = q[:, 0], q[:, 1], q[:, 2], q[:, 3]
    return torch.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z))


class GpuVecEnv:
    """Same interface as env.VecEnv, but actions in and observations out are torch
    tensors on the GPU, and info["final_obs"] is the full pre-reset observation."""

    def __init__(self, body: dict, n_envs: int, seed: int = 0, episode_s: float = 12.0,
                 yaw_rate_max: float = 0.8, nconmax: int = 64, njmax: int = 512,
                 device: str = "cuda:0"):
        wp.init()
        self.spec = MachineSpec(body)
        spec, m = self.spec, self.spec.model
        self.n = n_envs
        self.nq, self.nv, self.nu = m.nq, m.nv, m.nu
        self.dev = torch.device(device)
        self.gen = torch.Generator(device=self.dev).manual_seed(seed)
        self.max_steps = int(episode_s / DT)
        self.yaw_rate_max = yaw_rate_max
        self.level = 0.0

        with wp.ScopedDevice(device):
            self._m = mjw.put_model(m)
            self._d = mjw.make_data(m, nworld=n_envs, nconmax=nconmax, njmax=njmax)
        d = self._d
        # Zero-copy torch views of the Warp state.
        self.qpos = wp.to_torch(d.qpos)
        self.qvel = wp.to_torch(d.qvel)
        self._ctrl = wp.to_torch(d.ctrl)
        self._time = wp.to_torch(d.time)
        self._qacc_ws = wp.to_torch(d.qacc_warmstart)

        f = dict(device=self.dev, dtype=torch.float32)
        self.qpos0 = torch.as_tensor(m.qpos0, **f)
        self.ctrl_mid = torch.as_tensor(spec.ctrl_mid, **f)
        self.ctrl_half = torch.as_tensor(spec.ctrl_half, **f)
        self.steps = torch.zeros(n_envs, dtype=torch.long, device=self.dev)
        self.prev_action = torch.zeros(n_envs, self.nu, **f)
        self.v_ema = torch.zeros(n_envs, 2, **f)
        self.cmd_theta = torch.zeros(n_envs, **f)
        self.cmd_speed = torch.zeros(n_envs, **f)
        self.cmd_omega = torch.zeros(n_envs, **f)
        self.cmd_timer = torch.zeros(n_envs, dtype=torch.long, device=self.dev)

        self._graph = None
        self._capture()  # steps the default state; the reset below overwrites it
        self._reset(torch.ones(n_envs, dtype=torch.bool, device=self.dev))

    # -- random numbers ------------------------------------------------------------------
    def _u(self, lo: float, hi: float, *shape) -> torch.Tensor:
        return lo + (hi - lo) * torch.rand(*shape, generator=self.gen, device=self.dev)

    def cmd_xy(self) -> torch.Tensor:
        return self.cmd_speed[:, None] * torch.stack(
            [torch.cos(self.cmd_theta), torch.sin(self.cmd_theta)], dim=1)

    # -- resets and commands (masked, so shapes never change) ----------------------------
    def _reset(self, mask: torch.Tensor) -> None:
        n, spec = self.n, self.spec
        yaw = self._u(-math.pi, math.pi, n)
        zero = torch.zeros_like(yaw)
        quat = torch.stack([torch.cos(yaw / 2), zero, zero, torch.sin(yaw / 2)], dim=1)
        tumbled = torch.rand(n, generator=self.gen, device=self.dev) < 0.15 * self.level
        rand_q = torch.randn(n, 4, generator=self.gen, device=self.dev)
        rand_q = rand_q / rand_q.norm(dim=1, keepdim=True)
        quat = torch.where(tumbled[:, None], rand_q, quat)
        qpos = self.qpos0.expand(n, -1).clone()
        qpos[:, 3:7] = quat
        qpos[:, 2] = spec.spawn_height + tumbled.float() * 0.2
        qpos[:, 7:] = self.ctrl_mid + self._u(-0.3, 0.3, n, self.nu) * self.ctrl_half

        m = mask[:, None]
        self.qpos.copy_(torch.where(m, qpos, self.qpos))
        self.qvel.masked_fill_(m, 0.0)
        self._qacc_ws.masked_fill_(m, 0.0)
        self._time.masked_fill_(mask, 0.0)
        self.steps.masked_fill_(mask, 0)
        self.prev_action.masked_fill_(m, 0.0)
        self.v_ema.masked_fill_(m, 0.0)
        spread = 0.3 + self.level * (math.pi - 0.3)
        theta = body_yaw(quat) + self._u(-spread, spread, n)
        self.cmd_theta.copy_(torch.where(mask, theta, self.cmd_theta))
        self._resample(mask, jump=False)

    def _resample(self, mask: torch.Tensor, jump: bool = True) -> None:
        n, g, dev = self.n, self.gen, self.dev
        vmax = self.spec.speed_max
        speed = self._u(*CRUISE_RANGE, n) * vmax
        u = torch.rand(n, generator=g, device=dev)
        speed = torch.where(u < P_STOP, 0.0, speed)
        speed = torch.where((u >= P_STOP) & (u < P_STOP + P_FULL), vmax, speed)  # flat out
        self.cmd_speed.copy_(torch.where(mask, speed, self.cmd_speed))
        omega = self._u(-1.0, 1.0, n) * self.yaw_rate_max * self.level
        self.cmd_omega.copy_(torch.where(mask, omega, self.cmd_omega))
        if jump:
            jumps = (torch.rand(n, generator=g, device=dev) < 0.3 * self.level) & mask
            self.cmd_theta += jumps.float() * self._u(-math.pi / 2, math.pi / 2, n)
        timer = torch.randint(int(2 / DT), int(5 / DT), (n,), generator=g, device=dev)
        self.cmd_timer.copy_(torch.where(mask, timer, self.cmd_timer))

    def observe(self) -> torch.Tensor:
        qpos, qvel, vmax = self.qpos, self.qvel, self.spec.speed_max
        quat = qpos[:, 3:7]
        n = self.n
        down = torch.tensor([0.0, 0.0, -1.0], device=self.dev).expand(n, 3)
        cmd3 = torch.cat([self.cmd_xy(), torch.zeros(n, 1, device=self.dev)], dim=1)
        obs = torch.cat(
            [
                quat_rotate_inv(quat, down),
                quat_rotate_inv(quat, qvel[:, 0:3]) / vmax,
                qvel[:, 3:6] * 0.25,
                quat_rotate_inv(quat, cmd3) / vmax,
                (qpos[:, 7:] - self.ctrl_mid) / self.ctrl_half,
                qvel[:, 6:] * 0.1,
                self.prev_action,
            ],
            dim=1,
        )
        return obs.clamp(-10.0, 10.0)

    # -- physics -------------------------------------------------------------------------
    def _capture(self) -> None:
        """Record DECIMATION physics steps as one CUDA graph. The warm-up steps that
        compile the kernels advance the simulation, so call this before any reset."""
        with wp.ScopedDevice(str(self.dev)):
            for _ in range(DECIMATION):
                mjw.step(self._m, self._d)
            wp.synchronize()
            with wp.ScopedCapture() as cap:
                for _ in range(DECIMATION):
                    mjw.step(self._m, self._d)
            self._graph = cap.graph

    def _physics(self) -> None:
        torch.cuda.synchronize(self.dev)
        wp.capture_launch(self._graph)
        wp.synchronize()

    def step(self, action: torch.Tensor):
        spec = self.spec
        action = action.clamp(-1.0, 1.0)
        xy_before = self.qpos[:, 0:2].clone()
        cmd = self.cmd_xy()

        self._ctrl.copy_(self.ctrl_mid + action * self.ctrl_half)
        self._physics()

        bad = ~torch.isfinite(self.qpos).all(1) | ~torch.isfinite(self.qvel).all(1) \
            | (self.qvel.abs().amax(1) > 1e3)
        b = bad[:, None]
        self.qpos.copy_(torch.where(b, self.qpos0, self.qpos))  # finite until the reset below
        self.qvel.masked_fill_(b, 0.0)

        v_step = (self.qpos[:, 0:2] - xy_before) / DT
        self.v_ema += (DT / EMA_TAU) * (v_step - self.v_ema)
        vmax = spec.speed_max
        speed = self.cmd_speed
        direction = cmd / speed.clamp_min(1e-6)[:, None]
        along = (v_step * direction).sum(1)
        err2 = ((self.v_ema - cmd) ** 2).sum(1)
        progress = torch.minimum(along, speed) / vmax
        full = speed > FULL_THRESHOLD * vmax
        f_err2, f_progress = flat_out_reward(self.v_ema, v_step, direction, speed, vmax)
        err2 = torch.where(full, f_err2, err2)
        progress = torch.where(full, f_progress, progress)
        track = torch.exp(-err2 / (0.4 * vmax) ** 2)
        rate = ((action - self.prev_action) ** 2).sum(1)
        reward = torch.where(bad, -BAD_PENALTY, track + progress - 0.005 * rate)

        self.prev_action.copy_(action)
        self.steps += 1
        self.cmd_theta += self.cmd_omega * DT
        self.cmd_timer -= 1
        self._resample(self.cmd_timer <= 0)

        timeout = (self.steps >= self.max_steps) & ~bad
        done = timeout | bad
        moving = speed > 0
        info = {
            "timeout": timeout,
            "track": track,
            "along_ratio": (along * moving).sum() / (speed * moving).sum().clamp_min(1e-6),
            "full_speed": (along * full).sum() / full.sum().clamp_min(1) / vmax,
            "n_bad": bad.sum(),
            "final_obs": self.observe(),
        }
        self._reset(done)
        return self.observe(), reward, done, info

    def set_state(self, qpos: np.ndarray, qvel: np.ndarray) -> None:
        """For tests: overwrite the physics state of every world."""
        self.qpos.copy_(torch.as_tensor(qpos, dtype=torch.float32, device=self.dev))
        self.qvel.copy_(torch.as_tensor(qvel, dtype=torch.float32, device=self.dev))

    def close(self) -> None:
        self._graph = None
