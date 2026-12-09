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


def check_gpu(name: str, steps: int = 50) -> dict:
    """GPU backend vs CPU backend. Observations built from the same state must agree to
    float32 precision. Trajectories are only expected to stay close for a short while:
    float32 vs float64 and a different contact solver make contact-rich motion diverge."""
    import torch

    from .env_gpu import GpuVecEnv

    body = load_body(name)
    cpu = VecEnv(body, n_envs=4, seed=1, nthread=2)
    gpu = GpuVecEnv(body, n_envs=4, seed=1)
    gpu.set_state(cpu.qpos, cpu.qvel)
    for k in ("cmd_theta", "cmd_speed", "cmd_omega"):
        getattr(gpu, k).copy_(torch.as_tensor(getattr(cpu, k), dtype=torch.float32))
    obs_diff = float(np.abs(gpu.observe().cpu().numpy() - cpu.observe()).max())

    # Physics only: no resets or command changes, so step the raw simulations.
    spec = cpu.spec
    data = mujoco.MjData(spec.model)
    data.qpos[:] = cpu.qpos[0]
    data.qvel[:] = cpu.qvel[0]
    rng = np.random.default_rng(0)
    diffs = []
    for _ in range(steps):
        action = rng.uniform(-1, 1, (gpu.n, gpu.nu)).astype(np.float32)
        data.ctrl[:] = spec.ctrl(action[0])
        for _ in range(DECIMATION):
            mujoco.mj_step(spec.model, data)
        gpu._ctrl.copy_(torch.as_tensor(spec.ctrl(action), dtype=torch.float32))
        gpu._physics()
        diffs.append(float(np.abs(gpu.qpos[0].cpu().numpy() - data.qpos).max()))
    cpu.close()
    return {"obs": obs_diff, "qpos_1": diffs[0], "qpos_10": max(diffs[:10]),
            f"qpos_{steps}": max(diffs)}


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    for machine in args or ["stapler", "laptop", "desk_lamp"]:
        diff = check(machine)
        print(f"{machine}: max |qpos difference| over 200 control steps = {diff:.3e}",
              "OK" if diff < 1e-9 else "MISMATCH")
        if "--gpu" in sys.argv:
            r = check_gpu(machine)
            print(f"{machine} gpu vs cpu: obs {r['obs']:.1e}",
                  "OK" if r["obs"] < 1e-4 else "MISMATCH",
                  " | qpos after 1 / 10 / 50 control steps: "
                  f"{r['qpos_1']:.1e} / {r['qpos_10']:.1e} / {r['qpos_50']:.1e}")
