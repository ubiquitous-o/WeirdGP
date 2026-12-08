"""Straight-line benchmark:  uv run python -m wgp.bench stapler

design.md 4.3: measured after training, shown on the machine select screen and used by
the NPC driver. Runs like the game (CPU, sequential mj_step, numpy policy) on a flat
floor with a fixed world-frame command, from several starting headings, since a machine
may have a preferred direction relative to its body.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import mujoco
import numpy as np

from .body import DECIMATION, load_body
from .env import DT, MachineSpec
from .ppo import NumpyPolicy

RUNS = Path(__file__).resolve().parent.parent / "runs"


def straight(name: str, cmd_frac: float = 1.0, seconds: float = 10.0, headings: int = 8,
             policy_path: str | None = None) -> dict:
    body = load_body(name)
    spec = MachineSpec(body)
    m = spec.model
    policy = NumpyPolicy(policy_path or str(RUNS / name / "policy.npz"))
    bl = body["train"]["body_length"]
    cmd = np.array([[cmd_frac * spec.speed_max, 0.0]])  # always toward +x in the world
    speeds, t90s = [], []
    for k in range(headings):
        d = mujoco.MjData(m)
        yaw = 2 * math.pi * k / headings  # body heading relative to the command
        d.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
        mujoco.mj_forward(m, d)
        prev = np.zeros((1, spec.nu), dtype=np.float32)
        xs = []
        for _ in range(int(seconds / DT)):
            obs = spec.observe(d.qpos[None, :], d.qvel[None, :], prev, cmd)
            prev = policy(obs).astype(np.float32)
            d.ctrl[:] = spec.ctrl(prev)[0]
            for _ in range(DECIMATION):
                mujoco.mj_step(m, d)
            xs.append(d.qpos[0])
        xs = np.array(xs)
        settle = int(2.0 / DT)  # judge the cruising speed after 2 s
        v = (xs[-1] - xs[settle]) / ((len(xs) - 1 - settle) * DT)
        speeds.append(v)
        # Acceleration: time until the 1 s moving average reaches 90% of cruising speed.
        w = int(1.0 / DT)
        avg = (xs[w:] - xs[:-w]) / (w * DT)
        hit = np.nonzero(avg >= 0.9 * v)[0]
        t90s.append(float((hit[0] + w) * DT) if len(hit) and v > 0 else float("nan"))
    speeds = np.array(speeds)
    return {
        "machine": name,
        "command_mps": round(float(cmd[0, 0]), 3),
        "speed_mps": round(float(speeds.mean()), 3),
        "speed_min_mps": round(float(speeds.min()), 3),
        "speed_body_lengths_per_s": round(float(speeds.mean() / bl), 2),
        "t90_s": round(float(np.nanmean(t90s)), 2),
    }


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machines", nargs="*", default=["stapler", "laptop", "desk_lamp"])
    p.add_argument("--cmd", type=float, default=1.0, help="command as a fraction of speed_max")
    p.add_argument("--policy")
    a = p.parse_args()
    for name in a.machines:
        r = straight(name, a.cmd, policy_path=a.policy)
        print(json.dumps(r))
        if a.policy is None:
            (RUNS / name / "bench.json").write_text(json.dumps(r, indent=2))
