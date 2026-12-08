"""Training path vs runtime path:  uv run python -m wgp.check stapler

The batched rollout used for training and the plain mj_step loop the game will use must
produce the same trajectory for the same actions. This is the Python-side version of the
"same input, same trajectory" test planned for the Unreal integration.
"""
from __future__ import annotations

import sys

import mujoco
import numpy as np

from .body import DECIMATION, load_body
from .env import VecEnv


def check(name: str, steps: int = 200) -> float:
    env = VecEnv(load_body(name), n_envs=4, seed=1, nthread=2)
    spec = env.spec
    data = mujoco.MjData(spec.model)
    data.qpos[:] = env.qpos[0]
    data.qvel[:] = env.qvel[0]
    rng = np.random.default_rng(0)
    worst = 0.0
    for _ in range(steps):
        action = rng.uniform(-1, 1, (env.n, env.nu)).astype(np.float32)
        env.step(action)
        data.ctrl[:] = spec.ctrl(action[0])
        for _ in range(DECIMATION):
            mujoco.mj_step(spec.model, data)
        worst = max(worst, float(np.abs(data.qpos - env.qpos[0]).max()))
    env.close()
    return worst


if __name__ == "__main__":
    for machine in sys.argv[1:] or ["stapler", "laptop", "desk_lamp"]:
        diff = check(machine)
        print(f"{machine}: max |qpos difference| over 200 control steps = {diff:.3e}",
              "OK" if diff < 1e-9 else "MISMATCH")
