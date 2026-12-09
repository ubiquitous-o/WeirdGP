"""Batched CPU environment: follow a target velocity vector (design.md 3.3).

The observation is a pure function of (qpos, qvel, previous action, command), so the
game runtime can rebuild it from the simulation state with the same few lines.
"""
from __future__ import annotations

import math
import os

import mujoco
import numpy as np
from mujoco import rollout

from .body import DECIMATION, TIMESTEP, build_mjcf, joints_of

OBS_SCHEMA = 2  # 2: a command of speed_max means "flat out" (see CRUISE_RANGE below)
DT = TIMESTEP * DECIMATION  # control period, 0.02 s
EMA_TAU = 0.4  # s; velocity is judged on this time scale, so lurching gaits are fine

# Commands. Normal commands ask for a speed in CRUISE_RANGE x speed_max and are tracked
# (faster is not better). A command of exactly speed_max is "flat out": go as fast as the
# body allows in that direction, with no upper limit. The game maps a fully pressed
# trigger to flat out; bench.py measures how fast that actually is.
CRUISE_RANGE = (0.3, 0.9)
P_STOP = 0.1
P_FULL = 0.3
FULL_THRESHOLD = 0.95  # |command| above this x speed_max counts as flat out (float32-safe)
BAD_PENALTY = 10.0  # reward when the physics diverges; flat-out progress is uncapped, so
#                    without this a policy can learn to "run" on numerical blow-ups

# "Rashisa" (design.md 3.1): body.json train.upright names the root-body axis that should
# point up. Task reward is scaled by how upright the machine is (0 beyond 60 degrees of
# tilt), plus a small tilt penalty. Machines without it (user machines) are unconstrained.
UP_COS = 0.5
W_TILT = 0.5
# Arcade mode (design.md 2.2): commands span the game's speed range, no flat out.
ARCADE_RANGE = (0.2, 1.0)


def quat_rotate(q: np.ndarray, v: np.ndarray) -> np.ndarray:
    """Body-frame vectors v (N,3) rotated into the world by q (N,4 wxyz)."""
    w, u = q[:, :1], q[:, 1:]
    t = 2.0 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


def upright(quat: np.ndarray, axis: np.ndarray | None):
    """(dot, factor): cos of the tilt of the body's up axis from world up, and the 0..1
    factor that gates task reward (and the arcade assist). axis None -> no constraint."""
    if axis is None:
        one = np.ones(len(quat))
        return one, one
    dot = quat_rotate(quat, np.broadcast_to(axis, (len(quat), 3)))[:, 2]
    return dot, np.clip((dot - UP_COS) / (1.0 - UP_COS), 0.0, 1.0)


def flat_out_reward(v_ema, v_step, direction, speed, vmax):
    """Shared by the CPU and GPU backends (numpy or torch arrays). Returns the tracking
    and progress terms for flat-out commands: only lateral drift and being slower than
    speed_max are penalised, and progress along the command is not capped."""
    along_ema = (v_ema * direction).sum(-1)
    lateral = v_ema - along_ema[..., None] * direction
    under = (along_ema - speed).clip(max=0.0)
    err2 = (lateral**2).sum(-1) + under**2
    progress = (v_step * direction).sum(-1) / vmax
    return err2, progress


def quat_rotate_inv(q: np.ndarray, v: np.ndarray) -> np.ndarray:
    """World-frame vectors v (N,3) expressed in the body frames given by q (N,4 wxyz)."""
    w = q[:, :1]
    u = -q[:, 1:]
    t = 2.0 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


# Drive commands (train --drive): for machines that cannot move sideways (one hinge pushes
# only in the plane it swings in), the command is "forward speed + yaw rate" along the
# machine's own heading, like a car, instead of a velocity vector in the world. The game
# still gives a world velocity; drive_cmd turns it into this with a heading controller.
DRIVE_W_MAX = 0.8  # rad/s, top yaw-rate command
DRIVE_K = 2.0  # rad/s of yaw-rate command per rad of heading error


def drive_axis(model) -> np.ndarray:
    """Axis (root frame) of the first joint: the machine's swing axis. Its heading is the
    floor direction perpendicular to it, which stays put when it tumbles end over end."""
    if model.njnt < 2:
        return np.array([0.0, 1.0, 0.0])
    a = np.array(model.jnt_axis[1], dtype=float)
    a /= np.linalg.norm(a)
    if model.jnt_type[1] == mujoco.mjtJoint.mjJNT_SLIDE:  # pushes along the axis itself:
        c = np.cross(a, [0.0, 0.0, 1.0])  # heading = up x c = a (for a level slide)
        if np.linalg.norm(c) > 1e-6:
            return c / np.linalg.norm(c)
    return a


def heading(quat: np.ndarray, axis: np.ndarray) -> np.ndarray:
    """Heading angle (N,) on the floor: up x (swing axis in the world). Falls back to the
    body x axis when the swing axis points nearly straight up."""
    w = quat_rotate(quat, np.broadcast_to(axis, (len(quat), 3)))
    hx, hy = -w[:, 1], w[:, 0]
    ok = np.hypot(hx, hy) > 0.3
    return np.where(ok, np.arctan2(hy, hx), body_yaw(quat))


def wrap(a):
    return (a + np.pi) % (2 * np.pi) - np.pi


def drive_cmd(cmd_xy: np.ndarray, head: np.ndarray) -> np.ndarray:
    """World target velocity (N,2) -> (N,2) [forward speed, yaw rate]: turn toward the
    target direction, and go forward only as far as the machine already faces it."""
    speed = np.hypot(cmd_xy[:, 0], cmd_xy[:, 1])
    err = wrap(np.arctan2(cmd_xy[:, 1], cmd_xy[:, 0]) - head)
    err = np.where(speed > 0, err, 0.0)
    v = speed * np.maximum(np.cos(err), 0.0)
    w = np.clip(DRIVE_K * err, -DRIVE_W_MAX, DRIVE_W_MAX)
    return np.stack([v, w], axis=1)


def body_yaw(q: np.ndarray) -> np.ndarray:
    """Heading of the body x axis projected on the floor."""
    w, x, y, z = q[:, 0], q[:, 1], q[:, 2], q[:, 3]
    return np.arctan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z))


class MachineSpec:
    """Everything derived from body.json that both training and runtime need."""

    def __init__(self, body: dict, markers: list[dict] | None = None, mode: str = "stoic",
                 drive: bool = False, clock: float = 0.0):
        """mode "stoic": learned speed (train.speed_max scales commands and observations).
        mode "arcade": game-set speed with the assist force (arcade.speed_max)."""
        self.body = body
        self.mode = mode
        self.drive = drive  # command is [forward speed, yaw rate] (drive_cmd), not world xy
        axis = body["train"].get("upright")
        self.up_axis = None if axis is None else np.array(axis, dtype=float)
        self.model = mujoco.MjModel.from_xml_string(build_mjcf(body, markers))
        m = self.model
        joints = joints_of(body)
        assert m.nq == 7 + len(joints) and m.nu == len(joints), "root free joint + 1 dof joints"
        self.nu = m.nu
        lo, hi = m.actuator_ctrlrange[:, 0], m.actuator_ctrlrange[:, 1]
        self.ctrl_mid = (lo + hi) / 2
        self.ctrl_half = (hi - lo) / 2
        section = body["arcade"] if mode == "arcade" else body["train"]
        self.speed_max = float(section["speed_max"])
        self.spawn_height = float(body["train"]["spawn_height"])
        self.obs_dim = 12 + 3 * self.nu
        self.drive_axis = drive_axis(m)
        # clock > 0: a rhythm of this many Hz (sin, cos of its phase) is part of the
        # observation, so a periodic gait (open, close, open...) is easy to find.
        self.clock = float(clock)
        if self.clock > 0:
            self.obs_dim += 2
        self.nstate = mujoco.mj_stateSize(m, mujoco.mjtState.mjSTATE_FULLPHYSICS)
        assert self.nstate == 1 + m.nq + m.nv  # [time, qpos, qvel]

    def ctrl(self, action: np.ndarray) -> np.ndarray:
        return self.ctrl_mid + np.clip(action, -1.0, 1.0) * self.ctrl_half

    def observe(self, qpos, qvel, prev_action, cmd_xy, t=None) -> np.ndarray:
        """t: seconds since the machine was (re)spawned, (N,); used when clock > 0."""
        """All arguments batched (N, ...). cmd_xy is the target velocity in the world."""
        quat = qpos[:, 3:7]
        n = len(qpos)
        down = np.tile(np.array([0.0, 0.0, -1.0]), (n, 1))
        cmd3 = np.concatenate([cmd_xy, np.zeros((n, 1))], axis=1)
        if self.drive:  # cmd_xy is drive_cmd's [forward speed, yaw rate]
            cmd_obs = np.stack([cmd_xy[:, 0] / self.speed_max, cmd_xy[:, 1] / DRIVE_W_MAX,
                                np.zeros(n)], axis=1)
        else:
            cmd_obs = quat_rotate_inv(quat, cmd3) / self.speed_max
        obs = np.concatenate(
            [
                quat_rotate_inv(quat, down),
                quat_rotate_inv(quat, qvel[:, 0:3]) / self.speed_max,
                qvel[:, 3:6] * 0.25,
                cmd_obs,
                (qpos[:, 7:] - self.ctrl_mid) / self.ctrl_half,
                qvel[:, 6:] * 0.1,
                prev_action,
            ],
            axis=1,
        )
        if self.clock > 0:
            ph = 2 * np.pi * self.clock * np.asarray(t, dtype=float).reshape(n)
            obs = np.concatenate([obs, np.stack([np.sin(ph), np.cos(ph)], axis=1)], axis=1)
        return np.clip(obs, -10.0, 10.0).astype(np.float32)


class VecEnv:
    def __init__(self, body: dict, n_envs: int, seed: int = 0, nthread: int | None = None,
                 episode_s: float = 12.0, yaw_rate_max: float = 0.8):
        self.spec = MachineSpec(body)
        self.n = n_envs
        self.rng = np.random.default_rng(seed)
        m = self.spec.model
        self.nq, self.nv, self.nu = m.nq, m.nv, m.nu
        nthread = nthread or max(1, (os.cpu_count() or 4) - 4)
        self._datas = [mujoco.MjData(m) for _ in range(nthread)]
        self._roll = rollout.Rollout(nthread=nthread)
        self._out = np.zeros((n_envs, DECIMATION, self.spec.nstate))
        self.state = np.zeros((n_envs, self.spec.nstate))
        self.max_steps = int(episode_s / DT)
        self.yaw_rate_max = yaw_rate_max
        self.level = 0.0  # curriculum 0..1, set by the trainer

        self.steps = np.zeros(n_envs, dtype=np.int64)
        self.prev_action = np.zeros((n_envs, self.nu), dtype=np.float32)
        self.v_ema = np.zeros((n_envs, 2))
        self.cmd_theta = np.zeros(n_envs)
        self.cmd_speed = np.zeros(n_envs)
        self.cmd_omega = np.zeros(n_envs)
        self.cmd_timer = np.zeros(n_envs, dtype=np.int64)
        self._reset(np.arange(n_envs))

    # -- views into the flat physics state ---------------------------------------------
    @property
    def qpos(self) -> np.ndarray:
        return self.state[:, 1 : 1 + self.nq]

    @property
    def qvel(self) -> np.ndarray:
        return self.state[:, 1 + self.nq :]

    def cmd_xy(self) -> np.ndarray:
        return self.cmd_speed[:, None] * np.stack(
            [np.cos(self.cmd_theta), np.sin(self.cmd_theta)], axis=1
        )

    # -- resets and commands -----------------------------------------------------------
    def _reset(self, idx: np.ndarray) -> None:
        k = len(idx)
        if k == 0:
            return
        rng, m = self.rng, self.spec.model
        st = np.zeros((k, self.spec.nstate))
        qpos = np.tile(m.qpos0, (k, 1))
        yaw = rng.uniform(-math.pi, math.pi, k)
        quat = np.stack([np.cos(yaw / 2), np.zeros(k), np.zeros(k), np.sin(yaw / 2)], axis=1)
        # Later in training some machines start tumbled, so they learn to recover.
        tumbled = rng.random(k) < 0.15 * self.level
        rand_q = rng.normal(size=(k, 4))
        rand_q /= np.linalg.norm(rand_q, axis=1, keepdims=True)
        quat[tumbled] = rand_q[tumbled]
        qpos[:, 3:7] = quat
        qpos[:, 2] = self.spec.spawn_height + np.where(tumbled, 0.2, 0.0)
        qpos[:, 7:] = self.spec.ctrl_mid + rng.uniform(-0.3, 0.3, (k, self.nu)) * self.spec.ctrl_half
        st[:, 1 : 1 + self.nq] = qpos
        self.state[idx] = st
        self.steps[idx] = 0
        self.prev_action[idx] = 0.0
        self.v_ema[idx] = 0.0
        spread = 0.3 + self.level * (math.pi - 0.3)
        self.cmd_theta[idx] = body_yaw(quat) + rng.uniform(-spread, spread, k)
        self._resample(idx, jump=False)

    def _resample(self, idx: np.ndarray, jump: bool = True) -> None:
        k = len(idx)
        if k == 0:
            return
        rng = self.rng
        vmax = self.spec.speed_max
        speed = rng.uniform(*CRUISE_RANGE, k) * vmax
        u = rng.random(k)
        speed[u < P_STOP] = 0.0
        speed[(u >= P_STOP) & (u < P_STOP + P_FULL)] = vmax  # flat out
        self.cmd_speed[idx] = speed
        self.cmd_omega[idx] = rng.uniform(-1, 1, k) * self.yaw_rate_max * self.level
        if jump:  # sometimes the driver asks for a sharp change of direction
            jumps = rng.random(k) < 0.3 * self.level
            self.cmd_theta[idx] += jumps * rng.uniform(-math.pi / 2, math.pi / 2, k)
        self.cmd_timer[idx] = rng.integers(int(2 / DT), int(5 / DT), k)

    def observe(self) -> np.ndarray:
        return self.spec.observe(self.qpos, self.qvel, self.prev_action, self.cmd_xy())

    # -- step --------------------------------------------------------------------------
    def step(self, action: np.ndarray):
        spec = self.spec
        action = np.clip(action, -1.0, 1.0).astype(np.float32)
        xy_before = self.qpos[:, 0:2].copy()
        cmd = self.cmd_xy()

        ctrl = spec.ctrl(action)[:, None, :]
        self._roll.rollout(spec.model, self._datas, self.state, ctrl, nstep=DECIMATION,
                           state=self._out)
        self.state[:] = self._out[:, -1]

        bad = ~np.isfinite(self.state).all(axis=1) | (np.abs(self.qvel).max(axis=1) > 1e3)
        if bad.any():
            self.state[bad] = 0.0
            self.state[bad, 4] = 1.0  # valid quaternion until the reset below

        v_step = (self.qpos[:, 0:2] - xy_before) / DT
        self.v_ema += (DT / EMA_TAU) * (v_step - self.v_ema)
        vmax = spec.speed_max
        speed = self.cmd_speed
        direction = cmd / np.maximum(speed, 1e-6)[:, None]
        along = (v_step * direction).sum(axis=1)
        err2 = ((self.v_ema - cmd) ** 2).sum(axis=1)
        progress = np.minimum(along, speed) / vmax
        full = speed > FULL_THRESHOLD * vmax
        f_err2, f_progress = flat_out_reward(self.v_ema, v_step, direction, speed, vmax)
        err2 = np.where(full, f_err2, err2)
        progress = np.where(full, f_progress, progress)
        track = np.exp(-err2 / (0.4 * vmax) ** 2)
        rate = ((action - self.prev_action) ** 2).sum(axis=1)
        up_dot, up = upright(self.qpos[:, 3:7], spec.up_axis)
        reward = up * (track + progress) - W_TILT * (1.0 - up_dot) - 0.005 * rate
        reward[bad] = -BAD_PENALTY  # blowing up the physics must never pay

        self.prev_action[:] = action
        self.steps += 1
        self.cmd_theta += self.cmd_omega * DT
        self.cmd_timer -= 1
        self._resample(np.nonzero(self.cmd_timer <= 0)[0])

        timeout = (self.steps >= self.max_steps) & ~bad
        done = timeout | bad
        info = {
            "timeout": timeout,
            "track": track,
            "along_ratio": along[speed > 0].mean() / max(speed[speed > 0].mean(), 1e-6),
            "full_speed": along[full].mean() / vmax if full.any() else 0.0,
            "n_bad": int(bad.sum()),
            "upright": float(up.mean()),
            "slip": 0.0,
        }
        if timeout.any():  # the trainer bootstraps from the last real observation
            info["final_obs"] = self.observe()[timeout]
        self._reset(np.nonzero(done)[0])
        return self.observe(), reward.astype(np.float32), done, info

    def close(self) -> None:
        self._roll.close()
