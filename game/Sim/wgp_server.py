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
                                           -> {"ok", "machines": [...]}  parts, glb, speeds,
                                              "aabb" (world box of the collision geoms)
        optional "settle": s   hold the joints this long first, so the machines have landed
                               and come to rest (machine select)
    {"op": "step", "cmds": [[vx, vy], ...]} -> {"ok", "t", "m": [{"b", "v", "up", "rb"}]}
        optional "hold": [bool, ...]   true: no policy, joints held at rest (countdown,
                                       showroom); the policy starts fresh when released
        optional "emote": [s, ...]     >= 0: no policy, a scripted flex of the joints, s
                                       seconds into it (machine select); < 0: as usual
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
from wgp.body import DECIMATION, MACHINES_DIR, joints_of, load_body  # noqa: E402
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
            mtime = pol.stat().st_mtime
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
                "mtime": mtime,
                # how long it trained: folder stamp (start) to the last policy write
                "trained_s": max(0.0, mtime - stamp) if stamp else 0.0,
                "look_ahead": float(meta.get("look_ahead", 0.0)),
                "sprint": bool(meta.get("sprint", False)),
                "steer": bool(meta.get("steer", False)),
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


def aabb(r: Runner) -> list[float]:
    """World-space box [minx, miny, minz, maxx, maxy, maxz] (m) around every geom of the
    machine as it stands now (MuJoCo's per-geom local boxes, turned by the geom's pose)."""
    m, d = r.model, r.data
    signs = np.array([[sx, sy, sz] for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)], float)
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    for g in range(m.ngeom):
        if m.geom_bodyid[g] == 0:  # the floor
            continue
        c, h = m.geom_aabb[g, :3], m.geom_aabb[g, 3:]
        pts = d.geom_xpos[g] + (c + signs * h) @ d.geom_xmat[g].reshape(3, 3).T
        lo, hi = np.minimum(lo, pts.min(0)), np.maximum(hi, pts.max(0))
    if not np.isfinite(lo).all():
        lo, hi = np.zeros(3), np.zeros(3)
    return [round(float(v), 5) for v in (*lo, *hi)]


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
        "aabb": aabb(r),
        "bodies": bodies,
        "glb": str(glb) if glb.exists() else None,
    }


EMOTE_HZ = 1.3  # flexes per second
EMOTE_AMP = 0.5  # x each joint's half range: a small hop at most (joints are strong)


def _heading(v) -> float:
    return math.atan2(v[1], v[0])


DANCE_TILT = math.radians(12.0)  # a dance may rock the root this far from how it stood, no more


def _limit_tilt(d, rest, limit: float) -> None:
    """Keep the free root within `limit` of its rest orientation, so a tall machine (a 3D
    printer) rocks in its dance but never topples; its spin is stopped when held back."""
    q = d.qpos[3:7]
    c = abs(float(np.dot(q, rest)))
    ang = 2.0 * math.acos(min(1.0, c))
    if ang <= limit:
        return
    sgn = 1.0 if np.dot(q, rest) >= 0.0 else -1.0
    t = limit / ang  # slerp from rest towards q, as far as the limit
    th = math.acos(min(1.0, c))
    a, b = math.sin((1.0 - t) * th) / math.sin(th), math.sin(t * th) / math.sin(th)
    out = a * rest + b * sgn * q
    d.qpos[3:7] = out / np.linalg.norm(out)
    d.qvel[3:6] = 0.0


def _hold_heading(d, axis: int, head: float) -> None:
    """Turn the free root about the world vertical so its body axis `axis` heads `head`
    again, and stop its spin about the vertical (tilting is left alone)."""
    m = np.zeros(9)
    mujoco.mju_quat2Mat(m, d.qpos[3:7])
    rot = m.reshape(3, 3)
    v = rot[:, axis]
    if math.hypot(v[0], v[1]) > 0.2:  # not stood on end: its heading means something
        a = head - _heading(v)
        turn = np.array([math.cos(a / 2), 0.0, 0.0, math.sin(a / 2)])
        q = np.zeros(4)
        mujoco.mju_mulQuat(q, turn, d.qpos[3:7])
        d.qpos[3:7] = q / np.linalg.norm(q)
        mujoco.mju_quat2Mat(m, d.qpos[3:7])
        rot = m.reshape(3, 3)
    up = rot.T @ np.array([0.0, 0.0, 1.0])  # world vertical in the body frame (free-joint
    w = d.qvel[3:6]                          # angular velocity is in body coordinates)
    d.qvel[3:6] = w - np.dot(w, up) * up


def scripted_step(r: Runner, emote_s: float | None) -> None:
    """One control period without the policy: joints held at the middle of their range
    (emote_s None) or flexing through it (a little dance for the machine select). The
    ballast stays put. The policy's history is cleared, so it starts fresh afterwards."""
    d, spec = r.data, r.spec
    if not hasattr(r, "_show_mask"):
        names = [mujoco.mj_id2name(r.model, mujoco.mjtObj.mjOBJ_ACTUATOR, a) or ""
                 for a in range(r.model.nu)]
        r._show_mask = np.array([not n.startswith("ballast") for n in names], dtype=float)
    ctrl = spec.ctrl_mid.copy()
    if emote_s is not None:
        k = np.arange(len(ctrl))
        env = min(1.0, emote_s / 0.25)  # ease in
        wave = np.sin(2 * math.pi * EMOTE_HZ * emote_s - 0.9 * k)
        ctrl = ctrl + r._show_mask * env * EMOTE_AMP * wave * spec.ctrl_half
    # A dance stays on its spot: the flexing would walk some machines (a ladder) far off or
    # turn them round, so the root is held where the dance began across the ground and in
    # heading (it may still hop and tilt), and its drift in those stopped.
    if emote_s is None:
        r._dance_xy = None
    elif getattr(r, "_dance_xy", None) is None:
        r._dance_xy = d.qpos[0:2].copy()
        m = np.zeros(9)
        mujoco.mju_quat2Mat(m, d.qpos[3:7])
        cols = m.reshape(3, 3)
        r._dance_axis = int(np.argmin(np.abs(cols[2])))  # the body axis lying most level
        r._dance_head = _heading(cols[:, r._dance_axis])
        r._dance_quat = d.qpos[3:7].copy()
    r.guard.save(d)
    d.ctrl[:] = ctrl
    d.xfrc_applied[:] = 0.0
    for _ in range(DECIMATION):
        mujoco.mj_step(r.model, d)
        if emote_s is not None:
            d.qpos[0:2] = r._dance_xy
            d.qvel[0:2] = 0.0
            _limit_tilt(d, r._dance_quat, DANCE_TILT)
            _hold_heading(d, r._dance_axis, r._dance_head)
    r.guard.check(d)
    r.reset_state()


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
            t0 = time.perf_counter()
            self.runners, bodies = [], []
            for e in msg["entries"]:
                path = RUNS / e["run"] / "policy.npz"
                meta = policy_meta(str(path))
                body = load_body(meta["machine"])
                r = Runner(body, NumpyPolicy(str(path)), str(path))
                place(r, e.get("x", 0.0), e.get("y", 0.0), e.get("yaw", 0.0))
                self.runners.append(r)
                bodies.append((e["run"], body))
            t1 = time.perf_counter()
            for _ in range(int(round(float(msg.get("settle", 0.0)) / DT))):
                for r in self.runners:
                    scripted_step(r, None)
            desc = [describe(r, run, body) for r, (run, body) in zip(self.runners, bodies)]
            t2 = time.perf_counter()
            print(f"wgp_server: start {len(self.runners)} machines: build {1000 * (t1 - t0):.0f} ms, "
                  f"settle {1000 * (t2 - t1):.0f} ms", flush=True)
            self.t = 0.0
            return {"ok": True, "machines": desc, "dt": DT}
        if op == "step":
            cmds = msg["cmds"]
            hold = msg.get("hold") or []
            emote = msg.get("emote") or []
            out = []
            for i, (r, c) in enumerate(zip(self.runners, cmds)):
                e = emote[i] if i < len(emote) else -1.0
                if e is not None and e >= 0.0:
                    scripted_step(r, float(e))
                elif i < len(hold) and hold[i]:
                    scripted_step(r, None)
                else:
                    r._dance_xy = None
                    r.step(np.array(c, dtype=float))
                d = r.data
                b = np.concatenate([d.xpos[1:], d.xquat[1:]], axis=1)
                dot, _ = upright(d.qpos[None, 3:7], r.up_axis)
                out.append({"b": np.round(b, 6).tolist(), "v": np.round(r.v_ema, 5).tolist(),
                            "up": round(float(dot[0]), 4), "rb": r.guard.events})
            self.t += DT
            return {"ok": True, "t": round(self.t, 4), "m": out}
        if op == "place":
            r = self.runners[int(msg["i"])]
            place(r, msg["x"], msg["y"], msg["yaw"])
            r._dance_xy = None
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
