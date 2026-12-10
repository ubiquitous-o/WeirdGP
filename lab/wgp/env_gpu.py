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

from .arcade import (CONTACT_EPS, W_SLIP, assist_acc, body_onehot, contact_points,
                     floor_torque, friction_acc, swing_force)
from .body import DECIMATION
from .env import (ARCADE_RANGE, BAD_PENALTY, CRUISE_RANGE, DRIVE_K, DRIVE_W_MAX, DT, EMA_TAU,
                  FULL_THRESHOLD, P_FULL, P_STOP, UP_COS, W_TILT, MachineSpec, flat_out_reward)


def _bound_radius(m) -> float:
    """Radius around the root that holds every geom at the rest pose (with joints anywhere
    in range the machine still fits in about this much): dropping from this height clears
    the floor in any orientation."""
    import mujoco
    d = mujoco.MjData(m)
    mujoco.mj_forward(m, d)
    r = 0.0
    for g in range(m.ngeom):
        if m.geom_bodyid[g] == 0:
            continue
        r = max(r, float(np.linalg.norm(d.geom_xpos[g] - d.xpos[1])) + float(m.geom_rbound[g]))
    return r


def quat_rotate_inv(q: torch.Tensor, v: torch.Tensor) -> torch.Tensor:
    """World-frame vectors v (N,3) expressed in the body frames given by q (N,4 wxyz)."""
    w = q[:, :1]
    u = -q[:, 1:]
    t = 2.0 * torch.linalg.cross(u, v)
    return v + w * t + torch.linalg.cross(u, t)


def quat_rotate(q: torch.Tensor, v: torch.Tensor) -> torch.Tensor:
    """Body-frame vectors v (...,3) rotated into the world by q (...,4 wxyz)."""
    w, u = q[..., :1], q[..., 1:]
    t = 2.0 * torch.linalg.cross(u, v, dim=-1)
    return v + w * t + torch.linalg.cross(u, t, dim=-1)


def body_yaw(q: torch.Tensor) -> torch.Tensor:
    w, x, y, z = q[:, 0], q[:, 1], q[:, 2], q[:, 3]
    return torch.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z))


def _wrap(a: torch.Tensor) -> torch.Tensor:
    return torch.remainder(a + math.pi, 2 * math.pi) - math.pi


def heading(quat: torch.Tensor, axis: torch.Tensor) -> torch.Tensor:
    """env.heading in torch."""
    w = quat_rotate(quat, axis.expand(len(quat), 3))
    hx, hy = -w[:, 1], w[:, 0]
    ok = torch.hypot(hx, hy) > 0.3
    return torch.where(ok, torch.atan2(hy, hx), body_yaw(quat))


def drive_cmd(cmd_xy: torch.Tensor, head: torch.Tensor) -> torch.Tensor:
    """env.drive_cmd in torch."""
    speed = torch.hypot(cmd_xy[:, 0], cmd_xy[:, 1])
    err = _wrap(torch.atan2(cmd_xy[:, 1], cmd_xy[:, 0]) - head)
    err = torch.where(speed > 0, err, 0.0)
    v = speed * torch.cos(err).clamp_min(0.0)
    w = (DRIVE_K * err).clamp(-DRIVE_W_MAX, DRIVE_W_MAX)
    return torch.stack([v, w], 1)


SPRINT_LATCH = 50  # control steps (1 s) before the sprint direction is fixed
SPRINT_CAP = 8.0  # reward cap, x speed_max (= 4 body lengths/s): keeps blow-ups unrewarded
# steer: the sprint line bends. After the latch the target direction turns at a random rate
# (up to yaw_rate_max x level, new rate every 2-5 s) and sometimes jumps up to 90 deg (a
# corner, a flick of the stick). Same reward: flat-out speed along the current direction.

class GpuVecEnv:
    """Same interface as env.VecEnv, but actions in and observations out are torch
    tensors on the GPU, and info["final_obs"] is the full pre-reset observation."""

    def __init__(self, body: dict, n_envs: int, seed: int = 0, episode_s: float = 12.0,
                 yaw_rate_max: float = 0.8, nconmax: int = 64, njmax: int = 512,
                 device: str = "cuda:0", mode: str = "stoic", free_pose: bool = False,
                 assist: str = "root", drive: bool = False, clock: float = 0.0,
                 sprint: bool = False, steer: bool = False):
        wp.init()
        # sprint: one task only, straight ahead flat out. The target direction is the
        # heading once the machine has landed (SPRINT_LATCH), the command never changes and
        # the reward is the speed made good along that fixed line, with no upper limit.
        self.steer = steer
        self.sprint = sprint = sprint or steer
        drive = drive or sprint
        self.spec = MachineSpec(body, mode=mode, drive=drive, clock=clock)
        self.drive = drive  # [forward speed, yaw rate] commands (env.drive_cmd)
        self.arcade = mode == "arcade"
        # free_pose: no "right way up" (no tilt reward, assist pushes in any pose) and half
        # the episodes start in a random pose. The machine keeps going however it lands.
        self.free_pose = free_pose
        spec, m = self.spec, self.spec.model
        self.drop_height = _bound_radius(m)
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
        self._xfrc = wp.to_torch(d.xfrc_applied)  # (n, nbody, 6): force then torque
        self._xpos = wp.to_torch(d.xpos)
        self._xipos = wp.to_torch(d.xipos)
        self._xquat = wp.to_torch(d.xquat)

        f = dict(device=self.dev, dtype=torch.float32)
        self.up_axis = None if spec.up_axis is None else torch.as_tensor(spec.up_axis, **f)
        self.mass = float(m.body_subtreemass[1])
        self.mu_g = friction_acc(m)  # assist feed-forward (arcade.assist_acc)
        cb, cp, cr = contact_points(m)
        self._cbody = torch.as_tensor(cb, dtype=torch.long, device=self.dev)
        self._cpt = torch.as_tensor(cp, **f)
        self._crad = torch.as_tensor(cr, **f)
        self.swing = self.arcade and assist == "swing"
        self._onehot = body_onehot(m, cb, xp=torch).to(self.dev)
        bm = torch.as_tensor(m.body_mass, **f).clone()
        bm[0] = 0.0
        self._bmass = bm
        self._pts_prev = None  # contact points after the previous step, for slip
        self.qpos0 = torch.as_tensor(m.qpos0, **f)
        self.ctrl_mid = torch.as_tensor(spec.ctrl_mid, **f)
        self.ctrl_half = torch.as_tensor(spec.ctrl_half, **f)
        self.steps = torch.zeros(n_envs, dtype=torch.long, device=self.dev)
        self.prev_action = torch.zeros(n_envs, self.nu, **f)
        self.v_ema = torch.zeros(n_envs, 2, **f)
        self._daxis = torch.as_tensor(spec.drive_axis, **f)
        self.fwd_ema = torch.zeros(n_envs, **f)  # drive: speed along the heading
        self.yaw_ema = torch.zeros(n_envs, **f)  # drive: heading rate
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
        p_tumble = 0.5 if self.free_pose else 0.15 * self.level
        tumbled = torch.rand(n, generator=self.gen, device=self.dev) < p_tumble
        rand_q = torch.randn(n, 4, generator=self.gen, device=self.dev)
        rand_q = rand_q / rand_q.norm(dim=1, keepdim=True)
        quat = torch.where(tumbled[:, None], rand_q, quat)
        qpos = self.qpos0.expand(n, -1).clone()
        qpos[:, 3:7] = quat
        lift = self.drop_height if self.free_pose else 0.2  # clear the floor in any pose
        qpos[:, 2] = spec.spawn_height + tumbled.float() * lift
        jspread = torch.where(tumbled[:, None], 1.0, 0.3) if self.free_pose else 0.3
        qpos[:, 7:] = self.ctrl_mid + self._u(-1.0, 1.0, n, self.nu) * jspread * self.ctrl_half

        m = mask[:, None]
        self.qpos.copy_(torch.where(m, qpos, self.qpos))
        self.qvel.masked_fill_(m, 0.0)
        self._qacc_ws.masked_fill_(m, 0.0)
        self._time.masked_fill_(mask, 0.0)
        self.steps.masked_fill_(mask, 0)
        self.prev_action.masked_fill_(m, 0.0)
        self.v_ema.masked_fill_(m, 0.0)
        self.fwd_ema.masked_fill_(mask, 0.0)
        self.yaw_ema.masked_fill_(mask, 0.0)
        spread = 0.3 + self.level * (math.pi - 0.3)
        theta = body_yaw(quat) + self._u(-spread, spread, n)
        self.cmd_theta.copy_(torch.where(mask, theta, self.cmd_theta))
        self._resample(mask, jump=False)

    def _resample(self, mask: torch.Tensor, jump: bool = True) -> None:
        n, g, dev = self.n, self.gen, self.dev
        vmax = self.spec.speed_max
        u = torch.rand(n, generator=g, device=dev)
        if self.arcade:  # the game's whole speed range, no flat out
            speed = self._u(*ARCADE_RANGE, n) * vmax
        else:
            speed = self._u(*CRUISE_RANGE, n) * vmax
            speed = torch.where((u >= P_STOP) & (u < P_STOP + P_FULL), vmax, speed)  # flat out
        speed = torch.where(u < P_STOP, 0.0, speed)
        self.cmd_speed.copy_(torch.where(mask, speed, self.cmd_speed))
        omega = self._u(-1.0, 1.0, n) * self.yaw_rate_max * self.level
        self.cmd_omega.copy_(torch.where(mask, omega, self.cmd_omega))
        if jump:
            jumps = (torch.rand(n, generator=g, device=dev) < 0.3 * self.level) & mask
            self.cmd_theta += jumps.float() * self._u(-math.pi / 2, math.pi / 2, n)
        timer = torch.randint(int(2 / DT), int(5 / DT), (n,), generator=g, device=dev)
        self.cmd_timer.copy_(torch.where(mask, timer, self.cmd_timer))
        if self.sprint:
            self.cmd_speed.copy_(torch.where(mask, vmax, self.cmd_speed))
        if self.sprint and not self.steer:
            self.cmd_omega.masked_fill_(mask, 0.0)
            self.cmd_timer.masked_fill_(mask, 1 << 30)

    def observe(self) -> torch.Tensor:
        qpos, qvel, vmax = self.qpos, self.qvel, self.spec.speed_max
        quat = qpos[:, 3:7]
        n = self.n
        down = torch.tensor([0.0, 0.0, -1.0], device=self.dev).expand(n, 3)
        cmd3 = torch.cat([self.cmd_xy(), torch.zeros(n, 1, device=self.dev)], dim=1)
        if self.drive:
            dc = drive_cmd(self.cmd_xy(), heading(quat, self._daxis))
            cmd_obs = torch.stack([dc[:, 0] / vmax, dc[:, 1] / DRIVE_W_MAX,
                                   torch.zeros(n, device=self.dev)], 1)
        else:
            cmd_obs = quat_rotate_inv(quat, cmd3) / vmax
        obs = torch.cat(
            [
                quat_rotate_inv(quat, down),
                quat_rotate_inv(quat, qvel[:, 0:3]) / vmax,
                qvel[:, 3:6] * 0.25,
                cmd_obs,
                (qpos[:, 7:] - self.ctrl_mid) / self.ctrl_half,
                qvel[:, 6:] * 0.1,
                self.prev_action,
            ],
            dim=1,
        )
        if self.spec.clock > 0:  # MachineSpec.clock: phase since the reset
            ph = (2 * math.pi * self.spec.clock * DT) * self.steps.float()
            obs = torch.cat([obs, torch.stack([torch.sin(ph), torch.cos(ph)], 1)], 1)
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
        if self.sprint:  # aim along the heading as it is once the drop has settled
            latch = (self.steps == SPRINT_LATCH) | (self.steps == 0)
            h = heading(self.qpos[:, 3:7], self._daxis)
            self.cmd_theta.copy_(torch.where(latch, h, self.cmd_theta))
        cmd = self.cmd_xy()
        if self.drive:
            head0 = heading(self.qpos[:, 3:7], self._daxis)
            dcmd = drive_cmd(cmd, head0)

        self._ctrl.copy_(self.ctrl_mid + action * self.ctrl_half)
        if self._pts_prev is None:
            self._pts_prev = self._contact_points()
        if self.arcade:  # design.md 2.2: pull the root toward the game's target velocity
            _, gate = self._upright()
            if self.free_pose:
                gate = torch.ones_like(gate)
            acc = assist_acc(cmd, self.v_ema, gate, self.mu_g, xp=torch)
            touching = (self._pts_prev[..., 2] - self._crad) < CONTACT_EPS
            if self.swing:  # only parts off the floor are pushed (arcade.swing_force)
                self._xfrc[:, :, 0:2] = swing_force(acc, touching, self._onehot, self._bmass)
            else:
                f = self.mass * acc
                self._xfrc[:, 1, 0:2] = f
                # Push at floor height while touching it (floor_torque); in the air at the
                # CoM, or the torque would spin a hopping machine.
                grounded = touching.any(1)
                self._xfrc[:, 1, 3:5] = floor_torque(f, self._xipos[:, 1, 2]) * grounded[:, None]
        self._physics()

        qvel_limit = 200.0 if self.arcade else 1e3  # arcade: same limit as arcade.Guard
        bad = ~torch.isfinite(self.qpos).all(1) | ~torch.isfinite(self.qvel).all(1) \
            | (self.qvel.abs().amax(1) > qvel_limit)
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
        full = (speed > FULL_THRESHOLD * vmax) & (not self.arcade) & (not self.drive)
        f_err2, f_progress = flat_out_reward(self.v_ema, v_step, direction, speed, vmax)
        err2 = torch.where(full, f_err2, err2)
        progress = torch.where(full, f_progress, progress)
        track = torch.exp(-err2 / (0.4 * vmax) ** 2)
        rate = ((action - self.prev_action) ** 2).sum(1)
        if self.drive:  # judge speed along the heading and the turn rate, like a car
            head1 = heading(self.qpos[:, 3:7], self._daxis)
            hvec = torch.stack([torch.cos(head0), torch.sin(head0)], 1)
            fwd = (v_step * hvec).sum(1)
            yaw = _wrap(head1 - head0) / DT
            self.fwd_ema += (DT / EMA_TAU) * (fwd - self.fwd_ema)
            self.yaw_ema += (DT / EMA_TAU) * (yaw - self.yaw_ema)
            v_c, w_c = dcmd[:, 0], dcmd[:, 1]
            track = torch.exp(-(self.fwd_ema - v_c) ** 2 / (0.4 * vmax) ** 2)
            turn = torch.exp(-(self.yaw_ema - w_c) ** 2 / (0.4 * DRIVE_W_MAX) ** 2)
            progress = torch.minimum(fwd, v_c) / vmax
            track = track + 0.5 * turn
        if self.sprint:  # speed made good along the fixed line, in units of speed_max
            made = (v_step * direction).sum(1) / vmax
            settled = (self.steps >= SPRINT_LATCH).float()
            track = torch.zeros_like(made)
            progress = settled * made.clamp(-SPRINT_CAP, SPRINT_CAP)
        up_dot, up = self._upright()
        if self.free_pose:  # any pose is fine; `up` is still logged
            reward = track + progress - 0.005 * rate
        else:
            reward = up * (track + progress) - W_TILT * (1.0 - up_dot) - 0.005 * rate

        # Foot slip: horizontal speed of points touching the floor. With the assist doing
        # the pushing, the only way to avoid sliding is to step at the matching tempo.
        pts = self._contact_points()
        touching = (pts[..., 2] - self._crad) < CONTACT_EPS
        slip_v = (pts[..., 0:2] - self._pts_prev[..., 0:2]).norm(dim=-1) / DT
        slip = (slip_v * touching).sum(1) / touching.sum(1).clamp_min(1)
        slip = torch.where(self.steps > 0, slip, 0.0)  # first step after a reset: no history
        self._pts_prev = pts
        if self.arcade:
            reward = reward - W_SLIP * slip / vmax
        reward = torch.where(bad, -BAD_PENALTY, reward)

        self.prev_action.copy_(action)
        self.steps += 1
        if self.steer:  # the line only starts bending once the drop has settled
            self.cmd_theta += self.cmd_omega * DT * (self.steps > SPRINT_LATCH).float()
        else:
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
            "upright": up.mean(),
            "slip": (slip * moving).sum() / (speed * moving).sum().clamp_min(1e-6),
            "final_obs": self.observe(),
        }
        self._reset(done)
        return self.observe(), reward, done, info

    def _upright(self):
        if self.up_axis is None:
            one = torch.ones(self.n, device=self.dev)
            return one, one
        dot = quat_rotate(self.qpos[:, 3:7], self.up_axis.expand(self.n, 3))[:, 2]
        return dot, ((dot - UP_COS) / (1.0 - UP_COS)).clamp(0.0, 1.0)

    def _contact_points(self) -> torch.Tensor:
        """World positions (n, P, 3) of the points that can touch the floor."""
        xpos = self._xpos[:, self._cbody]
        xquat = self._xquat[:, self._cbody]
        return xpos + quat_rotate(xquat, self._cpt.expand_as(xpos))

    def set_state(self, qpos: np.ndarray, qvel: np.ndarray) -> None:
        """For tests: overwrite the physics state of every world."""
        self.qpos.copy_(torch.as_tensor(qpos, dtype=torch.float32, device=self.dev))
        self.qvel.copy_(torch.as_tensor(qvel, dtype=torch.float32, device=self.dev))

    def close(self) -> None:
        self._graph = None
