"""Arcade check:  uv run python -m wgp.arcade_eval stapler laptop desk_lamp

For each game speed: drive straight (several start headings, with random shoves that
stand in for collisions) and report
  speed     actual mean speed vs the game's target
  slip      how fast the contact points slide, relative to the body speed. Near 0 means
            the gait keeps up with the assisted speed (no "moonwalking"); near 1 means
            the machine is being dragged along the floor
  upright   share of time the machine stands the right way up ("rashisa")
  rollbacks how often the runtime guard had to undo a physics blow-up (must be 0)
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import mujoco
import numpy as np

from .arcade import CONTACT_EPS, Runner, contact_points
from .body import load_body
from .env import DT, quat_rotate, upright
from .ppo import NumpyPolicy

from .runs import RUNS, resolve


def _points(runner: Runner, cb, cp) -> np.ndarray:
    d = runner.data
    return d.xpos[cb] + quat_rotate(d.xquat[cb], cp)


def straight(name: str, game_speed: float, seconds: float = 8.0, headings: int = 6,
             shove: float = 2.0, seed: int = 0, policy_path: str | None = None) -> dict:
    body = load_body(name)
    ppath = policy_path or str(resolve(name) / "policy.npz")
    policy = NumpyPolicy(ppath)
    rng = np.random.default_rng(seed)
    speeds, slips, ups, rollbacks = [], [], [], 0
    for k in range(headings):
        runner = Runner(body, policy, ppath)
        m, d = runner.model, runner.data
        cb, cp, cr = contact_points(m)
        yaw = 2 * math.pi * k / headings
        d.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
        mujoco.mj_forward(m, d)
        prev_pts = _points(runner, cb, cp)
        x0, slip_sum, n_slip = None, 0.0, 0
        for i in range(int(seconds / DT)):
            # A shove now and then (another machine bumping into this one).
            if shove and i % int(1.5 / DT) == int(0.75 / DT):
                ang = rng.uniform(0, 2 * math.pi)
                d.qvel[0:2] += shove * game_speed * np.array([math.cos(ang), math.sin(ang)])
            runner.step(np.array([game_speed, 0.0]))
            pts = _points(runner, cb, cp)
            if i == int(2 / DT):
                x0 = d.qpos[0]
            if i > int(2 / DT):
                touching = pts[:, 2] - cr < CONTACT_EPS
                if touching.any():
                    v = np.linalg.norm(pts[touching, 0:2] - prev_pts[touching, 0:2], axis=1) / DT
                    slip_sum += float(v.mean())
                    n_slip += 1
                ups.append(float(upright(d.qpos[None, 3:7], runner.up_axis)[0][0] > 0.87))  # <30 deg
            prev_pts = pts
        speeds.append((d.qpos[0] - x0) / (seconds - 2 - DT))
        slips.append(slip_sum / max(n_slip, 1))
        rollbacks += runner.guard.events
    v = float(np.mean(speeds))
    return {"machine": name, "mode": runner.mode, "game_speed": game_speed,
            "speed": round(v, 3), "slip": round(float(np.mean(slips)) / max(v, 1e-6), 2),
            "upright": round(float(np.mean(ups)), 2), "rollbacks": rollbacks}


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machines", nargs="*", default=["stapler", "laptop", "desk_lamp"])
    p.add_argument("--speeds", default="0.3,0.55,0.8")
    p.add_argument("--policy")
    a = p.parse_args()
    for name in a.machines:
        for s in (float(x) for x in a.speeds.split(",")):
            print(json.dumps(straight(name, s, policy_path=a.policy)), flush=True)
