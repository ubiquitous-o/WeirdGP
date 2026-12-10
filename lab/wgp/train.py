"""Train one machine:  uv run python -m wgp.train stapler --iters 400"""
from __future__ import annotations

import argparse
import time
from pathlib import Path

import numpy as np
import torch

from .body import load_body
from .env import OBS_SCHEMA, VecEnv
from .ppo import ActorCritic, ppo_update

from .runs import RUNS, resolve
LAM, REWARD_SCALE = 0.95, 0.1  # discount: train(look_ahead=...)


def train(name: str, iters: int, n_envs: int, horizon: int, seed: int, curriculum_frac: float,
          run: str | None = None, backend: str = "cpu", init: str | None = None,
          mode: str = "stoic", free_pose: bool = False, assist: str = "root",
          drive: bool = False, clock: float = 0.0, episode_s: float = 12.0,
          look_ahead: float = 2.0, sprint: bool = False, steer: bool = False) -> Path:
    sprint = sprint or steer
    drive = drive or sprint
    # Discount from how far ahead (seconds) rewards still count: 1/(1-gamma) control steps.
    # The default 2 s is gamma 0.99. Rewards are scaled by (1-gamma)/0.01 so returns (and
    # the value targets) keep the same size whatever the horizon.
    gamma = 1.0 - 0.02 / look_ahead
    rscale = REWARD_SCALE * (1.0 - gamma) / 0.01
    torch.manual_seed(seed)
    torch.set_num_threads(8)
    body = load_body(name)
    gpu = backend == "gpu"
    if gpu:
        from .env_gpu import GpuVecEnv
        env = GpuVecEnv(body, n_envs, seed=seed, mode=mode, free_pose=free_pose, assist=assist,
                        clock=clock, episode_s=episode_s,
                        drive=drive, sprint=sprint, steer=steer)
        dev = env.dev
    else:
        if mode != "stoic":
            raise SystemExit("arcade training needs the GPU backend (assist force and foot slip)")
        env = VecEnv(body, n_envs, seed=seed)
        dev = torch.device("cpu")
    ac = ActorCritic(env.spec.obs_dim, env.nu).to(dev)
    if init:  # fine-tune from another run, e.g. GPU-trained weights on the CPU backend
        ac.load_state_dict(torch.load(resolve(init) / "ckpt.pt", map_location=dev))
    opt = torch.optim.Adam(ac.parameters(), lr=1e-3)
    # Folder names start with the start time (YYYYMMDD_HHMM_), so runs sort and read by
    # date; runs.resolve(name) finds the newest one.
    out = RUNS / f"{time.strftime('%Y%m%d_%H%M')}_{run or name}"
    out.mkdir(parents=True, exist_ok=True)
    log =(out / "log.csv").open("w")
    log.write("iter,steps,seconds,level,reward,track,along_ratio,full_speed,upright,slip,std,kl\n")

    obs = env.observe() if gpu else torch.from_numpy(env.observe())
    buf_obs = torch.zeros(horizon, n_envs, env.spec.obs_dim, device=dev)
    buf_act = torch.zeros(horizon, n_envs, env.nu, device=dev)
    buf_logp = torch.zeros(horizon, n_envs, device=dev)
    buf_val = torch.zeros(horizon, n_envs, device=dev)
    buf_rew = torch.zeros(horizon, n_envs, device=dev)
    buf_done = torch.zeros(horizon, n_envs, device=dev)
    t0 = time.time()
    n_bad = 0

    for it in range(iters):
        env.level = min(1.0, it / max(1.0, curriculum_frac * iters))
        tracks, ratios, fulls, ups, slips, raw_rewards = [], [], [], [], [], []
        for t in range(horizon):
            with torch.no_grad():
                dist = ac.dist(obs)
                act = dist.sample()
                buf_logp[t] = dist.log_prob(act).sum(-1)
                buf_val[t] = ac.value(obs)
            buf_obs[t], buf_act[t] = obs, act
            if gpu:
                obs, rew, done, info = env.step(act)
                raw_rewards.append(rew.mean())
                with torch.no_grad():  # time limit is not a failure: bootstrap through it
                    v_final = ac.value(info["final_obs"])
                buf_rew[t] = rew * rscale + gamma * v_final * info["timeout"]
                buf_done[t] = done.float()
                tracks.append(info["track"].mean())
                ratios.append(info["along_ratio"])
                fulls.append(info["full_speed"])
                ups.append(info["upright"])
                slips.append(info["slip"])
                n_bad += info["n_bad"]
                continue
            next_obs, rew, done, info = env.step(act.numpy())
            raw_rewards.append(float(rew.mean()))  # logged without the bootstrap term below
            rew_t = torch.from_numpy(rew) * rscale
            if "final_obs" in info:  # time limit is not a failure: bootstrap through it
                with torch.no_grad():
                    v_final = ac.value(torch.from_numpy(info["final_obs"]))
                rew_t[torch.from_numpy(info["timeout"])] += gamma * v_final
            buf_rew[t] = rew_t
            buf_done[t] = torch.from_numpy(done.astype(np.float32))
            obs = torch.from_numpy(next_obs)
            tracks.append(float(info["track"].mean()))
            ratios.append(float(info["along_ratio"]))
            fulls.append(float(info["full_speed"]))
            ups.append(info["upright"])
            slips.append(info["slip"])
            n_bad += info["n_bad"]

        if gpu:  # one host sync per iteration instead of one per step
            raw_rewards = torch.stack(raw_rewards).cpu().tolist()
            tracks = torch.stack(tracks).cpu().tolist()
            ratios = torch.stack(ratios).cpu().tolist()
            fulls = torch.stack(fulls).cpu().tolist()
            ups = torch.stack(ups).cpu().tolist()
            slips = torch.stack(slips).cpu().tolist()
        with torch.no_grad():
            last_val = ac.value(obs)
        adv = torch.zeros(horizon, n_envs, device=dev)
        gae = torch.zeros(n_envs, device=dev)
        for t in reversed(range(horizon)):
            next_val = last_val if t == horizon - 1 else buf_val[t + 1]
            not_done = 1.0 - buf_done[t]
            delta = buf_rew[t] + gamma * next_val * not_done - buf_val[t]
            gae = delta + gamma * LAM * not_done * gae
            adv[t] = gae
        batch = {
            "obs": buf_obs.flatten(0, 1),
            "act": buf_act.flatten(0, 1),
            "logp": buf_logp.flatten(),
            "adv": adv.flatten(),
            "ret": (adv + buf_val).flatten(),
        }
        stats = ppo_update(ac, opt, batch)
        ac.update_norm(batch["obs"])

        steps = (it + 1) * horizon * n_envs
        row = (it, steps, time.time() - t0, env.level, float(np.mean(raw_rewards)),
               float(np.mean(tracks)), float(np.mean(ratios)), float(np.mean(fulls)),
               float(np.mean(ups)), float(np.mean(slips)),
               stats["std"], stats["kl"])
        log.write(",".join(f"{v:.5g}" for v in row) + "\n")
        log.flush()
        if it % 20 == 0 or it == iters - 1:
            print(f"it {it:4d}  steps {steps/1e6:6.1f}M  {row[2]:6.0f}s  level {env.level:.2f}  "
                  f"rew {row[4]:.3f}  track {row[5]:.3f}  along {row[6]:.2f}  full {row[7]:.2f}  up {row[8]:.2f}  slip {row[9]:.2f}  std {row[10]:.2f}",
                  flush=True)
        if it % 10 == 0 or it == iters - 1:  # often, so wgp.watch can follow along
            meta = {"machine": name, "obs_schema": OBS_SCHEMA, "iters": it + 1, "steps": steps,
                    "mode": mode, "speed_scale": env.spec.speed_max,
                    "assist_ff": mode == "arcade", "free_pose": free_pose,  # arcade.assist_acc friction feed-forward
                    "assist": assist,  # root: push the root body; swing: only parts off the floor
                    "command": "drive" if drive else "world",  # drive: env.drive_cmd
                    "clock": clock, "look_ahead": look_ahead, "sprint": sprint, "steer": steer}  # Hz of the rhythm in the observation (MachineSpec.clock)
            ac.export(str(out / "policy.npz"), meta)
            torch.save(ac.state_dict(), out / "ckpt.pt")
    env.close()
    print(f"done: {out / 'policy.npz'}  unstable resets: {int(n_bad)}  "
          f"{time.time() - t0:.0f}s  backend {backend}")
    return out / "policy.npz"


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machine")
    p.add_argument("--iters", type=int, default=400)
    p.add_argument("--backend", choices=["cpu", "gpu"], default="cpu")
    p.add_argument("--envs", type=int, help="parallel envs (default: 2048 cpu, 8192 gpu)")
    p.add_argument("--init", help="start from runs/<init>/ckpt.pt (fine-tuning)")
    p.add_argument("--mode", choices=["stoic", "arcade"], default="stoic",
                   help="arcade: assist force in the loop, game speed range (GPU only)")
    p.add_argument("--free-pose", action="store_true",
                   help="no right-way-up reward, random start poses (GPU only)")
    p.add_argument("--assist", choices=["root", "swing"], default="root",
                   help="arcade assist: root = push the whole machine, swing = only parts off the floor")
    p.add_argument("--drive", action="store_true",
                   help="commands are forward speed + yaw rate along the machine's heading (GPU only)")
    p.add_argument("--sprint", action="store_true",
                   help="only run straight ahead flat out; reward = speed along the start heading, uncapped (GPU, implies --drive)")
    p.add_argument("--steer", action="store_true",
                   help="sprint along a line that bends and jumps (GPU, implies --sprint); "
                        "fine-tune a sprint run with --init")
    p.add_argument("--clock", type=float, default=0.0, metavar="HZ",
                   help="give the policy a rhythm of this frequency (helps periodic gaits)")
    p.add_argument("--episode-s", type=float, default=12.0, help="episode length in seconds")
    p.add_argument("--look-ahead", type=float, default=2.0, metavar="SECONDS",
                   help="how far ahead rewards count (discount gamma = 1 - 0.02/SECONDS)")
    p.add_argument("--horizon", type=int, default=32)
    p.add_argument("--seed", type=int, default=0)
    p.add_argument("--curriculum-frac", type=float, default=0.5)
    p.add_argument("--run", help="output folder under runs/, after a YYYYMMDD_HHMM_ prefix "
                                 "(default: the machine name)")
    a = p.parse_args()
    envs = a.envs or (8192 if a.backend == "gpu" else 2048)
    train(a.machine, a.iters, envs, a.horizon, a.seed, a.curriculum_frac, a.run, a.backend, a.init,
          a.mode, a.free_pose, a.assist, a.drive, a.clock, a.episode_s, a.look_ahead, a.sprint,
          a.steer)
