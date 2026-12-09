"""WeirdGP sim sidecar: MuJoCo physics + policy inference for the Unreal game (interim).

    uv run --project ../lab python Sim/wgp_server.py            # from game/, port 8790

The Unreal side only draws and reads input. Everything that decides how a machine moves
runs here, through the same code the lab uses (wgp.arcade.Runner: numpy policy,
sequential mj_step, guard rollback, arcade assist force), so the game cannot drift from
training. Why this split and how to replace it: docs/unreal.md.

Protocol: one TCP client at a time, one JSON object per line each way.

    {"op": "hello"}                        -> {"ok", "lab", "dt", "obs_schema"}
    {"op": "list"}                         -> {"ok", "entries": [...]}   machines with a policy
    {"op": "start", "entries": [{"run", "x", "y", "yaw"}, ...]}
                                           -> {"ok", "machines": [...]}  parts, glb, speeds
    {"op": "step", "cmds": [[vx, vy], ...]} -> {"ok", "t", "m": [{"b", "v", "up", "rb"}]}
    {"op": "place", "i", "x", "y", "yaw"}  -> {"ok"}   respawn machine i (course units: m)
    {"op": "stop"}                         -> {"ok"}

Coordinates are MuJoCo's: metres, z up, right-handed; quaternions are w, x, y, z.
"step" advances every machine by one control period (dt = 0.02 s, 10 physics steps).
Machines run in separate MuJoCo worlds for now (no contact between them; handoff.md 6-4).
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import socket
import sys
import time
import traceback
from pathlib import Path

GAME = Path(__file__).resolve().parent.parent
LAB = Path(os.environ.get("WGP_LAB") or (GAME.parent / "lab")).resolve()
sys.path.insert(0, str(LAB))

import mujoco  # noqa: E402
import numpy as np  # noqa: E402

from wgp.arcade import Runner, policy_meta  # noqa: E402
from wgp.body import MACHINES_DIR, joints_of, load_body  # noqa: E402
from wgp.env import DT, OBS_SCHEMA, upright  # noqa: E402
from wgp.ppo import NumpyPolicy  # noqa: E402

RUNS = LAB / "runs"
# The first box-built machines are not offered in the game (the user does not want them).
HIDDEN = {"stapler", "laptop", "desk_lamp"}
# train.py names run folders YYYYMMDD_HHMM_<name> (lab/wgp/runs.py); older ones have no stamp.
STAMP = re.compile(r"^(\d{4})(\d{2})(\d{2})_(\d{2})(\d{2})_")


def run_name(folder: str) -> tuple[str, float | None]:
    """(name without the stamp, stamp as local unix time or None)."""
    m = STAMP.match(folder)
    if not m:
        return folder, None
    y, mo, d, h, mi = (int(g) for g in m.groups())
    return folder[m.end():], time.mktime((y, mo, d, h, mi, 0, 0, 0, -1))


def list_entries() -> list[dict]:
    """Every runs/<run>/policy.npz that the game can drive: current observation schema,
    a machine that loads, weights whose input size matches the machine. Files being
    written by a training run that fail to load are skipped and show up next time."""
    out = []
    for pol in sorted(RUNS.glob("*/policy.npz")):
        if pol.parent.name.startswith("_"):  # scratch / smoke-test runs
            continue
        try:
            meta = policy_meta(str(pol))
            name = meta.get("machine")
            if not name or name in HIDDEN or meta.get("obs_schema") != OBS_SCHEMA:
                continue
            if not (MACHINES_DIR / f"{name}.json").exists():
                continue
            body = load_body(name)
            mode = meta.get("mode", "stoic")
            section = body["arcade"] if mode == "arcade" else body["train"]
            with np.load(pol) as z:
                clock = 2 if meta.get("clock", 0) > 0 else 0  # MachineSpec.clock: sin, cos
                if z["w0"].shape[1] != 12 + 3 * len(joints_of(body)) + clock:
                    continue
            glb = MACHINES_DIR / f"{name}.glb"
            base, stamp = run_name(pol.parent.name)
            out.append({
                "run": pol.parent.name,
                "base": base,
                "stamp": stamp,
                "command": meta.get("command", "velocity"),
                "assist": meta.get("assist", ""),
                "machine": name,
                "mode": mode,
                "speed_max": float(section["speed_max"]),
                "body_length": float(body["train"]["body_length"]),
                "joints": len(joints_of(body)),
                "class": body.get("class", ""),
                "note": body.get("note", ""),
                "iters": int(meta.get("iters", 0)),
                "free_pose": bool(meta.get("free_pose", False)),
                "assist_ff": bool(meta.get("assist_ff", False)),
                "glb": str(glb) if glb.exists() else None,
                "mtime": pol.stat().st_mtime,
            })
        except Exception:  # half-written file, bad machine: not offered
            continue
    return out


def place(r: Runner, x: float, y: float, course_yaw: float) -> None:
    """Same as wgp.play.Session.respawn: reset, put the root at (x, y). course_yaw is the
    course direction there; Runner.spawn_yaw turns it into the root yaw that points the
    way the machine can actually go (a one-hinge machine only pushes one way)."""
    yaw = r.spawn_yaw(course_yaw) if hasattr(r, "spawn_yaw") else course_yaw
    d = r.data
    mujoco.mj_resetData(r.model, d)
    d.qpos[0:2] = [x, y]
    d.qpos[2] = r.spec.spawn_height
    d.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
    mujoco.mj_forward(r.model, d)
    r.reset_state()


def describe(r: Runner, run: str, body: dict) -> dict:
    m = r.model
    parts = {p["name"]: p for p in body["parts"]}
    bodies = []
    for b in range(1, m.nbody):
        name = mujoco.mj_id2name(m, mujoco.mjtObj.mjOBJ_BODY, b)
        bodies.append({"name": name, "geoms": parts.get(name, {}).get("geoms", [])})
    glb = MACHINES_DIR / f"{body['name']}.glb"
    return {
        "run": run,
        "machine": body["name"],
        "mode": r.mode,
        "speed_max": float(r.spec.speed_max),
        "body_length": float(body["train"]["body_length"]),
        "mass": r.mass,
        "bodies": bodies,
        "glb": str(glb) if glb.exists() else None,
    }


class Sim:
    def __init__(self):
        self.runners: list[Runner] = []
        self.t = 0.0

    def handle(self, msg: dict) -> dict:
        op = msg.get("op")
        if op == "hello":
            return {"ok": True, "lab": str(LAB), "dt": DT, "obs_schema": OBS_SCHEMA}
        if op == "list":
            return {"ok": True, "entries": list_entries()}
        if op == "start":
            self.runners, desc = [], []
            for e in msg["entries"]:
                path = RUNS / e["run"] / "policy.npz"
                meta = policy_meta(str(path))
                body = load_body(meta["machine"])
                r = Runner(body, NumpyPolicy(str(path)), str(path))
                place(r, e.get("x", 0.0), e.get("y", 0.0), e.get("yaw", 0.0))
                self.runners.append(r)
                desc.append(describe(r, e["run"], body))
            self.t = 0.0
            return {"ok": True, "machines": desc, "dt": DT}
        if op == "step":
            cmds = msg["cmds"]
            out = []
            for r, c in zip(self.runners, cmds):
                r.step(np.array(c, dtype=float))
                d = r.data
                b = np.concatenate([d.xpos[1:], d.xquat[1:]], axis=1)
                dot, _ = upright(d.qpos[None, 3:7], r.up_axis)
                out.append({"b": np.round(b, 6).tolist(), "v": np.round(r.v_ema, 5).tolist(),
                            "up": round(float(dot[0]), 4), "rb": r.guard.events})
            self.t += DT
            return {"ok": True, "t": round(self.t, 4), "m": out}
        if op == "place":
            place(self.runners[int(msg["i"])], msg["x"], msg["y"], msg["yaw"])
            return {"ok": True}
        if op == "stop":
            self.runners = []
            return {"ok": True}
        return {"ok": False, "error": f"unknown op {op!r}"}


def serve(port: int, once: bool) -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(1)
    print(f"wgp_server: lab={LAB} listening on 127.0.0.1:{port}", flush=True)
    while True:
        conn, _ = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        print("wgp_server: client connected", flush=True)
        sim = Sim()
        with conn, conn.makefile("rb") as rf:
            for line in rf:
                if not line.strip():
                    continue
                try:
                    reply = sim.handle(json.loads(line))
                except Exception as e:  # report to the game as-is
                    traceback.print_exc()
                    reply = {"ok": False, "error": f"{type(e).__name__}: {e}"}
                conn.sendall((json.dumps(reply, separators=(",", ":")) + "\n").encode())
        print("wgp_server: client disconnected", flush=True)
        if once:
            return


def selftest() -> None:
    """No socket: list, start the first entry, drive straight for 4 s."""
    sim = Sim()
    entries = sim.handle({"op": "list"})["entries"]
    for e in entries:
        print(f"{e['run']:20s} {e['machine']:14s} {e['mode']:7s} v={e['speed_max']} "
              f"glb={'yes' if e['glb'] else 'no'}")
    if not entries:
        print("no drivable policies")
        return
    e = entries[0]
    start = sim.handle({"op": "start", "entries": [{"run": e["run"], "x": 0, "y": 0, "yaw": 0}]})
    print("bodies:", [b["name"] for b in start["machines"][0]["bodies"]])
    for _ in range(int(4 / DT)):
        rep = sim.handle({"op": "step", "cmds": [[0.7 * e["speed_max"], 0.0]]})
    m = rep["m"][0]
    print(f"after 4 s: root={m['b'][0][:3]} v_ema={m['v']} up={m['up']} rollbacks={m['rb']}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8790)
    ap.add_argument("--once", action="store_true", help="exit when the game disconnects")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        selftest()
    else:
        serve(a.port, a.once)
