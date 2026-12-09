"""Arcade mode: gait from the policy, speed from the game (design.md 2.2).

An assist force on the root body pulls its velocity toward the game's target velocity.
The policy is trained with that force in the loop and is penalised when its contact
points slide on the floor, so it learns to step at the tempo that matches the assisted
speed: the machine "animates" at whatever speed the game gives it.

Also here: the upright factor used for "rashisa" (design.md 3.1), the guard that keeps
the physics from blowing up at runtime, and Runner, the sequential game-side loop
shared by play, course and bench.
"""
from __future__ import annotations

import ast
import math

import mujoco
import numpy as np

from .body import DECIMATION
from .env import DT, EMA_TAU, MachineSpec, drive_cmd, heading, quat_rotate, upright

ASSIST_TAU = 0.2  # s; how fast the assist closes the gap to the target velocity
ASSIST_ACC_MAX = 4.0  # m/s^2; the assist can never push harder than this x total mass
CONTACT_EPS = 0.004  # m; a point this close to the floor counts as touching it
W_SLIP = 1.5  # reward weight of foot slip (in units of the speed scale)
QVEL_LIMIT = 200.0  # rad/s or m/s; above this the runtime guard treats the state as broken


FF_SPEED = 0.1  # m/s; the friction feed-forward ramps in over this much target speed
# Share of sliding friction the feed-forward cancels. Below 1 a machine resting flat on
# the floor cannot just be skated along: it has to unload its feet (rock, hop, lift)
# with its own motion, which is the animation we want; the slip penalty does the rest.
FF_FRAC = 1.0


def friction_acc(model: mujoco.MjModel) -> float:
    """mu * g of the grippiest geom that can touch the floor. Contact friction is
    max(geom, floor), so this is what a sliding machine has to be pushed through."""
    mu = [model.geom_friction[g, 0] for g in range(model.ngeom)
          if model.geom_bodyid[g] != 0 and model.geom_contype[g] != 0]
    return float(max(mu, default=0.0)) * 9.81


def floor_torque(force_xy, height):
    """Torque that moves the assist force's line of action from the root's centre of mass
    down to the floor: r x F with r = (0, 0, -height). Friction acts at the floor, so a
    push at the CoM tips tall machines over; pushed at floor level it is a conveyor.
    Works elementwise on numpy or torch ([..., 2] force, [...] height)."""
    fx, fy = force_xy[..., 0], force_xy[..., 1]
    if hasattr(fx, "new_tensor"):
        import torch
        return torch.stack([height * fy, -height * fx], -1)
    return np.stack([height * fy, -height * fx], -1)


def body_onehot(model: mujoco.MjModel, cbody, xp=np):
    """(P, nbody) float matrix: contact point p belongs to body b. Body 0 (world) is
    never pushed, so its column is all zero."""
    nb = model.nbody
    oh = np.zeros((len(cbody), nb), dtype=np.float32)
    oh[np.arange(len(cbody)), np.asarray(cbody)] = 1.0
    return oh if xp is np else xp.as_tensor(oh)


def swing_force(acc, touching, onehot, body_mass):
    """Swing assist: the assist acceleration (N,2) is applied only to bodies none of whose
    contact points touch the floor, each with its own mass -> force (N, nbody, 2).

    Planted parts are never pushed, so a machine lying flat cannot be skated along: it
    has to lift a part (flap, rock, hop) and the assist carries that part forward. The
    push on airborne parts reaches planted ones only through the joints, and stays below
    what friction holds unless most of the mass is off the floor. Numpy or torch."""
    planted = (touching.astype(np.float32) if isinstance(touching, np.ndarray)
               else touching.float()) @ onehot > 0  # (N, nbody)
    w = body_mass * (1.0 - planted.astype(np.float32) if isinstance(planted, np.ndarray)
                     else 1.0 - planted.float())
    return acc[:, None, :] * w[..., None]


def assist_acc(target_xy, v_ema, gate, mu_g: float = 0.0, xp=np):
    """Horizontal acceleration (N,2) the assist asks for; multiply by total mass.

    A P term on the velocity error plus a feed-forward that cancels sliding friction in
    the target direction (mu_g, from friction_acc). Without the feed-forward a heavy or
    rubber-footed machine never gets moving: friction (up to ~10 m/s^2) beats the P term.
    Works on numpy arrays or torch tensors (xp=torch)."""
    acc = (target_xy - v_ema) / ASSIST_TAU
    if mu_g > 0.0:
        speed = (target_xy * target_xy).sum(-1, keepdims=True) ** 0.5
        ramp = xp.clip(speed / FF_SPEED, 0.0, 1.0) if xp is np else (speed / FF_SPEED).clamp(0.0, 1.0)
        acc = acc + target_xy / (speed + 1e-9) * (FF_FRAC * mu_g * ramp)
    norm = (acc * acc).sum(-1, keepdims=True) ** 0.5
    cap = ASSIST_ACC_MAX + FF_FRAC * mu_g
    scale = cap / (norm + 1e-9)
    scale = xp.minimum(1.0, scale) if xp is np else scale.clamp(max=1.0)
    return acc * scale * gate[:, None]


def contact_points(model: mujoco.MjModel) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Points that can touch the floor, in body frames: (body index (P,), position (P,3),
    radius (P,)). Box corners, capsule end caps, cylinder rims, sphere centres."""
    bodies, pts, radii = [], [], []
    for g in range(model.ngeom):
        b = int(model.geom_bodyid[g])
        if b == 0 or model.geom_contype[g] == 0:
            continue
        t, s = model.geom_type[g], model.geom_size[g]
        if t == mujoco.mjtGeom.mjGEOM_BOX:
            local = [(sx * s[0], sy * s[1], sz * s[2]) for sx in (-1, 1) for sy in (-1, 1)
                     for sz in (-1, 1)]
            r = 0.0
        elif t == mujoco.mjtGeom.mjGEOM_CAPSULE:
            local, r = [(0, 0, -s[1]), (0, 0, s[1])], s[0]
        elif t == mujoco.mjtGeom.mjGEOM_CYLINDER:
            local = [(s[0] * math.cos(a), s[0] * math.sin(a), z)
                     for a in np.linspace(0, 2 * math.pi, 8, endpoint=False) for z in (-s[1], s[1])]
            r = 0.0
        elif t == mujoco.mjtGeom.mjGEOM_SPHERE:
            local, r = [(0, 0, 0)], s[0]
        else:
            continue
        local = np.array(local, dtype=float)
        q = np.broadcast_to(model.geom_quat[g], (len(local), 4))
        pts.append(model.geom_pos[g] + quat_rotate(q, local))
        bodies += [b] * len(local)
        radii += [r] * len(local)
    return np.array(bodies), np.concatenate(pts), np.array(radii)


def policy_meta(path: str) -> dict:
    try:
        return ast.literal_eval(str(np.load(path)["meta"]))
    except (KeyError, ValueError, SyntaxError):
        return {}


# -- sequential runtime (what the game does) ----------------------------------------------
class Guard:
    """Keeps a known-good state each control step and rolls back to it if the physics
    diverges, so a blow-up becomes a stumble instead of a crash or a teleport."""

    def __init__(self, model: mujoco.MjModel):
        self.model = model
        self.size = mujoco.mj_stateSize(model, mujoco.mjtState.mjSTATE_FULLPHYSICS)
        self.saved = np.zeros(self.size)
        self.events = 0

    def save(self, data: mujoco.MjData) -> None:
        mujoco.mj_getState(self.model, data, self.saved, mujoco.mjtState.mjSTATE_FULLPHYSICS)

    def check(self, data: mujoco.MjData) -> bool:
        """True if the state is fine; otherwise restore the saved one (joints at rest)."""
        broken = (not np.isfinite(data.qpos).all() or not np.isfinite(data.qvel).all()
                  or np.abs(data.qvel).max() > QVEL_LIMIT
                  or data.warning[mujoco.mjtWarning.mjWARN_BADQACC].number > 0)
        if not broken:
            return True
        self.events += 1
        mujoco.mj_setState(self.model, data, self.saved, mujoco.mjtState.mjSTATE_FULLPHYSICS)
        data.qvel[:] = 0.0
        data.warning[mujoco.mjtWarning.mjWARN_BADQACC].number = 0
        mujoco.mj_forward(self.model, data)
        return False


class Runner:
    """One machine, stepped like the game: numpy policy, sequential mj_step, guard, and
    in arcade mode the assist force. The policy file says which mode it was trained for."""

    def __init__(self, body: dict, policy, policy_path: str, markers=None):
        self.meta = policy_meta(policy_path)
        self.mode = self.meta.get("mode", "stoic")
        self.drive = self.meta.get("command") == "drive"
        self.spec = MachineSpec(body, markers, mode=self.mode, drive=self.drive,
                                clock=self.meta.get("clock", 0.0))
        self.model = self.spec.model
        self.data = mujoco.MjData(self.model)
        self.policy = policy
        self.guard = Guard(self.model)
        self.mass = float(self.model.body_subtreemass[1])
        self.mu_g = friction_acc(self.model) if self.meta.get("assist_ff", False) else 0.0
        self._cb, self._cp, self._cr = contact_points(self.model)
        self.swing = self.meta.get("assist") == "swing"
        if self.swing:
            self._onehot = body_onehot(self.model, self._cb)
            self._bmass = self.model.body_mass.astype(np.float32).copy()
            self._bmass[0] = 0.0
        self.up_axis = self.spec.up_axis
        self.reset_state()

    def spawn_yaw(self, course_yaw: float) -> float:
        """Root yaw to spawn with so the machine faces course_yaw along the direction it
        can actually go (env.heading: perpendicular to its swing axis). A one-hinge
        machine can push only that way, and may not be able to turn at all."""
        rest = float(heading(np.array([[1.0, 0.0, 0.0, 0.0]]), self.spec.drive_axis)[0])
        return course_yaw - rest

    def grounded(self) -> bool:
        d = self.data
        pts = d.xpos[self._cb] + quat_rotate(d.xquat[self._cb], self._cp)
        return bool(((pts[:, 2] - self._cr) < CONTACT_EPS).any())

    def reset_state(self) -> None:
        self.prev_action = np.zeros((1, self.spec.nu), dtype=np.float32)
        self.v_ema = np.zeros(2)
        self.t = 0.0  # since (re)spawn, for the policy's clock (MachineSpec.clock)

    def step(self, cmd_xy: np.ndarray) -> None:
        d, spec = self.data, self.spec
        self.guard.save(d)
        xy_before = d.qpos[0:2].copy()
        cmd = np.asarray(cmd_xy, dtype=float)[None, :]
        pcmd = drive_cmd(cmd, heading(d.qpos[None, 3:7], spec.drive_axis)) if self.drive else cmd
        obs = spec.observe(d.qpos[None, :], d.qvel[None, :], self.prev_action, pcmd,
                           np.array([self.t]))
        self.t += DT
        action = self.policy(obs).astype(np.float32)
        d.ctrl[:] = spec.ctrl(action)[0]
        d.xfrc_applied[:] = 0.0
        if self.mode == "arcade":
            _, gate = upright(d.qpos[None, 3:7], self.up_axis)
            if self.meta.get("free_pose", False):  # trained to push on in any pose
                gate = np.ones_like(gate)
            acc = assist_acc(cmd, self.v_ema[None, :], gate, self.mu_g)
            if self.swing:  # only parts off the floor are pushed (swing_force)
                pts = d.xpos[self._cb] + quat_rotate(d.xquat[self._cb], self._cp)
                touching = ((pts[:, 2] - self._cr) < CONTACT_EPS)[None, :]
                d.xfrc_applied[:, 0:2] = swing_force(acc, touching, self._onehot, self._bmass)[0]
            else:
                f = self.mass * acc[0]
                d.xfrc_applied[1, 0:2] = f
                if self.mu_g > 0.0 and self.grounded():  # push at floor height (floor_torque);
                    d.xfrc_applied[1, 3:5] = floor_torque(f, d.xipos[1, 2])  # in the air: at CoM
        for _ in range(DECIMATION):
            mujoco.mj_step(self.model, d)
        if self.guard.check(d):
            self.prev_action = action
            self.v_ema += (DT / EMA_TAU) * ((d.qpos[0:2] - xy_before) / DT - self.v_ema)
        else:
            self.prev_action[:] = 0.0
