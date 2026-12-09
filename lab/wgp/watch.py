"""Watch training live:  uv run python -m wgp.watch desk_lamp

Opens the viewer with the NPC driver lapping the oval and reloads runs/<run>/policy.npz
whenever the trainer writes a new one (every 10 iterations), so you see the gait change
as it learns. design.md 8: watching the odd motion evolve is content in itself.
Start it before, during or after `wgp.train`; close the window to quit.

  --speed 1.0   drive flat out instead of cruising at 0.7 of speed_max
  --run NAME    watch runs/NAME instead of runs/<machine>
"""
from __future__ import annotations

import argparse
import ast
import math
import time
from pathlib import Path

import mujoco
import mujoco.viewer
import numpy as np

from .env import CRUISE_RANGE
from .play import Pad, Session, _draw_arrows
from .runs import resolve


def _latest_log(run_dir: Path) -> str:
    try:
        lines = (run_dir / "log.csv").read_text().strip().splitlines()
        head, last = lines[0].split(","), lines[-1].split(",")
        row = dict(zip(head, last))
        return (f"reward {float(row['reward']):.2f}   track {float(row['track']):.2f}   "
                f"flat-out {float(row.get('full_speed', 'nan')):.2f}x   "
                f"{float(row['seconds']):.0f} s")
    except (OSError, IndexError, KeyError, ValueError):
        return ""


def watch(name: str, run: str | None, speed_frac: float) -> None:
    run_dir = resolve(run or name)
    policy_file = run_dir / "policy.npz"
    while not policy_file.exists():
        print(f"waiting for {policy_file} ...", flush=True)
        time.sleep(2.0)
    sess = Session(name, str(policy_file))
    mtime, meta, n_loads = policy_file.stat().st_mtime, {}, 1

    def reload() -> None:
        nonlocal mtime, meta, n_loads
        try:
            t = policy_file.stat().st_mtime
            if t == mtime:
                return
            from .ppo import NumpyPolicy

            sess.runner.policy = NumpyPolicy(str(policy_file))
            z = np.load(policy_file)
            meta = ast.literal_eval(str(z["meta"]))
            mtime, n_loads = t, n_loads + 1
            sess.respawn()  # every new policy starts from the line, so laps compare
        except (OSError, ValueError, KeyError, SyntaxError, EOFError):
            pass  # the trainer is mid-write: try again next frame

    try:
        meta = ast.literal_eval(str(np.load(policy_file)["meta"]))
    except (OSError, ValueError, KeyError, SyntaxError):
        pass

    def npc() -> Pad:
        """Pure pursuit, expressed as a stick in camera space like a player would."""
        pos = sess.data.qpos[0:2]
        s, _ = sess.oval.nearest(pos)
        w = sess.oval.point(s + 3 * sess.bl) - pos
        a = math.radians(sess.cam_azimuth)
        fwd, right = np.array([math.cos(a), math.sin(a)]), np.array([math.sin(a), -math.cos(a)])
        stick = np.array([w @ right, w @ fwd])
        stick /= max(np.linalg.norm(stick), 1e-9)
        full = speed_frac >= 1.0
        trigger = speed_frac if sess.arcade else speed_frac / CRUISE_RANGE[1]
        return Pad((float(stick[0]), float(stick[1])), trigger, boost=full)

    print(f"watching {policy_file} (close the window to quit)", flush=True)
    with mujoco.viewer.launch_passive(sess.model, sess.data, show_left_ui=False,
                                      show_right_ui=False) as viewer:
        viewer.cam.distance = 9 * sess.bl
        viewer.cam.elevation = -30
        viewer.cam.azimuth = sess.cam_azimuth
        next_tick, last_check = time.perf_counter(), 0.0
        while viewer.is_running():
            now = time.perf_counter()
            with viewer.lock():
                sess.cam_azimuth = viewer.cam.azimuth
                if now - last_check > 1.0:
                    last_check = now
                    reload()
                sess.step(npc())
                viewer.cam.azimuth = sess.cam_azimuth
                viewer.cam.lookat[:] = [sess.data.qpos[0], sess.data.qpos[1], 0.4 * sess.bl]
                _draw_arrows(viewer.user_scn, sess)
                left, right = sess.hud()
                n = 6  # lap time .. speed; drop the controls help
                left = "\n".join(["iteration", "policy loads"] + left.split("\n")[:n])
                right = "\n".join([f"{meta.get('iters', '?')}  ({meta.get('steps', 0) / 1e6:.0f}M steps)",
                                   str(n_loads)] + right.split("\n")[:n])
                viewer.set_texts([
                    (mujoco.mjtFontScale.mjFONTSCALE_150, mujoco.mjtGridPos.mjGRID_TOPLEFT, left, right),
                    (mujoco.mjtFontScale.mjFONTSCALE_150, mujoco.mjtGridPos.mjGRID_BOTTOMLEFT,
                     f"{name}  {'flat out' if speed_frac >= 1 else f'cruise {speed_frac:.0%}'}",
                     _latest_log(run_dir)),
                ])
            viewer.sync()
            next_tick += 0.02
            delay = next_tick - time.perf_counter()
            if delay > 0:
                time.sleep(delay)
            else:
                next_tick = time.perf_counter()


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machine")
    p.add_argument("--run")
    p.add_argument("--speed", type=float, default=0.7, help="fraction of speed_max; 1.0 = flat out")
    a = p.parse_args()
    watch(a.machine, a.run, a.speed)
