"""Oval-course test:  uv run python -m wgp.course stapler --video

Runs the trained policy the way the game will: sequential mj_step, numpy policy, and a
simple NPC driver (pure pursuit) that only outputs a target velocity vector.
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


class Oval:
    """Stadium-shaped centre line, counter-clockwise, sized in body lengths."""

    def __init__(self, body_length: float):
        self.r = 8 * body_length  # corner radius
        self.s = 16 * body_length  # straight length
        self.half_width = 3 * body_length
        self.length = 2 * self.s + 2 * math.pi * self.r
        ds = self.length / 2000
        self.pts = np.array([self.point(i * ds) for i in range(2000)])

    def point(self, s: float) -> np.ndarray:
        s %= self.length
        r, st = self.r, self.s
        if s < st:  # bottom straight, heading +x
            return np.array([-st / 2 + s, -r])
        s -= st
        if s < math.pi * r:  # right turn
            a = -math.pi / 2 + s / r
            return np.array([st / 2 + r * math.cos(a), r * math.sin(a)])
        s -= math.pi * r
        if s < st:  # top straight, heading -x
            return np.array([st / 2 - s, r])
        s -= st
        a = math.pi / 2 + s / r
        return np.array([-st / 2 + r * math.cos(a), r * math.sin(a)])

    def nearest(self, p: np.ndarray) -> tuple[float, float]:
        """(arc length of the closest centre-line point, distance to it)."""
        d = np.linalg.norm(self.pts - p, axis=1)
        i = int(d.argmin())
        return i * self.length / len(self.pts), float(d[i])

    def markers(self) -> list[dict]:
        out = []
        n = 60
        for i in range(n):
            s = i * self.length / n
            c, ahead = self.point(s), self.point(s + 0.01)
            t = (ahead - c) / np.linalg.norm(ahead - c)
            normal = np.array([-t[1], t[0]])
            for side, rgba in ((1, "0.9 0.3 0.2 1"), (-1, "0.2 0.4 0.9 1")):
                q = c + side * self.half_width * normal
                out.append({"type": "cylinder", "size": f"{self.half_width * 0.04:.4f} 0.002",
                            "pos": f"{q[0]:.4f} {q[1]:.4f} 0.002", "rgba": rgba})
        return out


def run_lap(name: str, speed_frac: float = 0.7, lookahead_bl: float = 3.0, video: bool = False,
            policy_path: str | None = None) -> dict:
    body = load_body(name)
    bl = body["train"]["body_length"]
    oval = Oval(bl)
    spec = MachineSpec(body, oval.markers())
    model = spec.model
    data = mujoco.MjData(model)
    policy = NumpyPolicy(policy_path or str(RUNS / name / "policy.npz"))

    start, ahead = oval.point(0.0), oval.point(0.01)
    yaw = math.atan2(*(ahead - start)[::-1])
    data.qpos[0:2] = start
    data.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
    mujoco.mj_forward(model, data)

    speed = speed_frac * spec.speed_max
    time_limit = 4 * oval.length / speed
    prev_action = np.zeros((1, spec.nu), dtype=np.float32)
    progress, last_s = 0.0, 0.0
    max_dev, path = 0.0, []
    frames, renderer, cam = [], None, None
    if video:
        renderer = mujoco.Renderer(model, 480, 854)
        cam = mujoco.MjvCamera()
        cam.distance, cam.elevation, cam.azimuth = 9 * bl, -35, 120

    t = 0.0
    while t < time_limit and progress < oval.length:
        pos = data.qpos[0:2].copy()
        s, dev = oval.nearest(pos)
        delta = (s - last_s + oval.length / 2) % oval.length - oval.length / 2
        progress += delta
        last_s = s
        max_dev = max(max_dev, dev)
        path.append(pos)

        # NPC driver: aim at a point a few body lengths ahead on the centre line.
        target = oval.point(s + lookahead_bl * bl)
        direction = (target - pos) / max(np.linalg.norm(target - pos), 1e-9)
        cmd = (speed * direction)[None, :]

        obs = spec.observe(data.qpos[None, :], data.qvel[None, :], prev_action, cmd)
        action = policy(obs).astype(np.float32)
        data.ctrl[:] = spec.ctrl(action)[0]
        for _ in range(DECIMATION):
            mujoco.mj_step(model, data)
        prev_action = action
        t += DT
        if renderer is not None and len(path) % 2 == 0:  # 25 fps
            cam.lookat[:] = [data.qpos[0], data.qpos[1], bl * 0.5]
            renderer.update_scene(data, cam)
            frames.append(renderer.render())

    finished = progress >= oval.length
    result = {
        "machine": name,
        "finished": bool(finished),
        "on_course": bool(max_dev <= oval.half_width),
        "passed": bool(finished and max_dev <= oval.half_width),
        "lap_time_s": round(t, 2) if finished else None,
        "progress_frac": round(progress / oval.length, 3),
        "mean_speed_mps": round(progress / t, 3),
        "commanded_speed_mps": round(speed, 3),
        "speed_body_lengths_per_s": round(progress / t / bl, 2),
        "max_deviation_body_lengths": round(max_dev / bl, 2),
        "allowed_deviation_body_lengths": round(oval.half_width / bl, 2),
        "course_length_m": round(oval.length, 2),
    }
    out = RUNS / name
    out.mkdir(parents=True, exist_ok=True)
    (out / "lap.json").write_text(json.dumps(result, indent=2))
    _plot(oval, np.array(path), result, out / "lap.png")
    if frames:
        import imageio.v2 as imageio

        imageio.mimsave(out / "lap.mp4", frames, fps=25, macro_block_size=2)
        for i, frac in enumerate((0.2, 0.5, 0.8)):
            imageio.imwrite(out / f"frame{i}.png", frames[int(frac * (len(frames) - 1))])
    return result


def _plot(oval: Oval, path: np.ndarray, result: dict, file: Path) -> None:
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(8, 5))
    loop = np.vstack([oval.pts, oval.pts[:1]])
    ax.plot(loop[:, 0], loop[:, 1], color="0.6", lw=1, ls="--", label="centre line")
    tangent = np.roll(loop, -1, axis=0) - loop
    tangent[-1] = tangent[-2]
    normal = np.stack([-tangent[:, 1], tangent[:, 0]], axis=1)
    normal /= np.linalg.norm(normal, axis=1, keepdims=True)
    for side in (1, -1):
        edge = loop + side * oval.half_width * normal
        ax.plot(edge[:, 0], edge[:, 1], color="0.3", lw=1.5)
    ax.plot(path[:, 0], path[:, 1], color="tab:red", lw=1.5, label=result["machine"])
    ax.plot(*path[0], "o", color="tab:green")
    ax.set_aspect("equal")
    ax.set_title(f"{result['machine']}: passed={result['passed']}  lap={result['lap_time_s']}s  "
                 f"max dev={result['max_deviation_body_lengths']} BL")
    ax.legend(loc="center")
    fig.savefig(file, dpi=110, bbox_inches="tight")
    plt.close(fig)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machine")
    p.add_argument("--speed", type=float, default=0.7, help="fraction of the machine's speed_max")
    p.add_argument("--video", action="store_true")
    p.add_argument("--policy")
    a = p.parse_args()
    print(json.dumps(run_lap(a.machine, a.speed, video=a.video, policy_path=a.policy), indent=2))
