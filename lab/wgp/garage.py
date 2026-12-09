"""Garage: a local editor that turns a mesh (glTF) into a machine.

    uv run python -m wgp.garage            # http://127.0.0.1:8765

The page (lab/garage/) splits meshes into pieces, groups pieces into parts, places
joints, fits collision boxes and writes two files per machine:

    machines/<name>.json   body.json (validated here with body.validate)
    machines/<name>.glb    visual mesh, one top-level node per part (see design.md 3.2)
    machines/<name>.garage.json   editor-only settings (source asset, mass overrides...)

The .glb is in the MuJoCo frame (z up, meters). Each part node's transform is the part's
frame at rest, so at runtime node.transform = (xpos, xquat) of the MuJoCo body.

The server also runs a short physics preview (/api/simulate) so the page can play the
machine with its real collision boxes and joints before any training.
"""
from __future__ import annotations

import argparse
import base64
import json
import math
import mimetypes
import re
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlparse

import itertools

import mujoco
import numpy as np

from . import assets as assets_mod
from . import autobuild
from .body import MACHINES_DIR, build_mjcf, validate

LAB = Path(__file__).resolve().parent.parent
STATIC = LAB / "garage"
ROOTS = {"/assets/": assets_mod.ASSETS_DIR, "/machines/": MACHINES_DIR, "/": STATIC}
NAME_RE = re.compile(r"^[a-z0-9_]{1,40}$")
mimetypes.add_type("text/javascript", ".js")
mimetypes.add_type("model/gltf+json", ".gltf")
mimetypes.add_type("model/gltf-binary", ".glb")


def _resolve(url_path: str) -> Path | None:
    for prefix, root in ROOTS.items():
        if url_path.startswith(prefix):
            rel = unquote(url_path[len(prefix):]) or "index.html"
            p = (root / rel).resolve()
            if root.resolve() in p.parents or p == root.resolve():
                return p if p.is_file() else None
            return None
    return None


def list_machines() -> list[dict]:
    out = []
    for p in sorted(MACHINES_DIR.glob("*.json")):
        if p.name.endswith(".garage.json"):
            continue
        out.append({"name": p.stem, "glb": (p.with_suffix(".glb")).exists()})
    return out


BALLAST = ("ballast_x", "ballast_y")
# Joints are made strong enough to swing their part from one end of the range to the other
# in about SWING_S seconds (bang-bang: accelerate half way, brake half way -> 4 x range /
# SWING_S^2), whatever the part weighs. Not realistic on purpose: the actuators' strength
# is what sets how fast a machine can move.
SWING_S = 0.1
SWING_MAX_RAD = math.pi / 2  # hinges: the speed of a 90 deg swing in SWING_S, not of the whole range


def finish_body(body: dict) -> dict:
    """What autobuild adds that the editor does not know about, redone on every save:
    joints at least as strong as autobuild makes them (HOLD x weight; stronger hand-set
    values are kept) and the hidden ballast (two slides carrying BALLAST_SHARE of the mass)."""
    body["parts"] = [P for P in body["parts"] if P["name"] not in BALLAST]
    model = mujoco.MjModel.from_xml_string(build_mjcf(body))
    data = mujoco.MjData(model)
    mujoco.mj_forward(model, data)
    M = np.zeros((model.nv, model.nv))
    mujoco.mj_fullM(model, data, M)
    for P in body["parts"]:
        for J in P.get("joints", []):
            jid = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_JOINT, J["name"])
            bid = model.jnt_bodyid[jid]
            est = autobuild._estimate(
                {"type": J["type"], "axis": data.xaxis[jid].copy(), "pivot_c": data.xanchor[jid].copy()},
                float(model.body_subtreemass[bid]), data.subtree_com[bid].copy())
            # inertia the joint drives (subtree about its axis, or mass for a slide) + armature
            dof = model.jnt_dofadr[jid]
            span = float(np.diff(model.jnt_range[jid])[0])
            if J["type"] == "hinge":  # a long range (a lid going 180, a platter going round)
                span = min(span, SWING_MAX_RAD)  # at full speed hits the floor like a hammer
            swing = float(M[dof, dof]) * 4.0 * span / SWING_S ** 2
            if swing > est["max_force"]:
                kp = swing / (0.1 if J["type"] == "hinge" else 0.03)
                sig = lambda x: float(f"{x:.3g}")
                est.update(max_force=sig(swing), kp=sig(kp), kv=sig(kp * 0.02), damping=sig(0.005 * swing))
            if est["max_force"] > J.get("max_force", 0):
                J.update(est)
    root = next(P["name"] for P in body["parts"] if not P.get("parent"))
    rid = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, root)
    R, p0 = data.xmat[rid].reshape(3, 3), data.xpos[rid]
    corners = [data.geom_xpos[g] + data.geom_xmat[g].reshape(3, 3) @ (model.geom_size[g] * np.array(s))
               for g in range(model.ngeom)
               if model.geom_bodyid[g] != 0 and model.geom_type[g] == mujoco.mjtGeom.mjGEOM_BOX
               for s in itertools.product((-1, 1), repeat=3)]
    local = (np.array(corners) - p0) @ R
    half = (local.max(0) - local.min(0)) / 2
    body["parts"] += autobuild._ballast(root, half, model.body_ipos[rid].copy(),
                                        float(model.body_subtreemass[rid]))
    return body


def save_machine(req: dict) -> dict:
    name = req["name"]
    if not NAME_RE.match(name):
        raise ValueError("名前は英小文字・数字・_ のみ（40文字まで）")
    body = req["body"]
    body["name"] = name
    body = finish_body(body)
    validate(body)
    mujoco.MjModel.from_xml_string(build_mjcf(body))  # must compile
    (MACHINES_DIR / f"{name}.json").write_text(json.dumps(body, indent=2, ensure_ascii=False))
    if req.get("glb"):
        (MACHINES_DIR / f"{name}.glb").write_bytes(base64.b64decode(req["glb"]))
    if req.get("garage") is not None:
        (MACHINES_DIR / f"{name}.garage.json").write_text(
            json.dumps(req["garage"], indent=2, ensure_ascii=False))
    return {"ok": True, "path": str(MACHINES_DIR / f"{name}.json")}


def simulate(req: dict) -> dict:
    """Drop the machine and wiggle every joint (sine, staggered phase). Returns per-part
    poses at `fps` and a few numbers that say whether the build is sane."""
    body = req["body"]
    validate(body)
    model = mujoco.MjModel.from_xml_string(build_mjcf(body))
    data = mujoco.MjData(model)
    seconds = float(req.get("seconds", 4.0))
    fps = int(req.get("fps", 30))
    amp = float(req.get("amplitude", 0.6))
    freq = float(req.get("freq", 0.8))
    parts = [p["name"] for p in body["parts"]]
    ids = [mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, n) for n in parts]
    lo, hi = model.actuator_ctrlrange[:, 0], model.actuator_ctrlrange[:, 1]
    mid, half = (lo + hi) / 2, (hi - lo) / 2
    phase = np.arange(model.nu) * (2 * math.pi / max(model.nu, 1))
    every = max(1, round(1.0 / (fps * model.opt.timestep)))
    steps = int(seconds / model.opt.timestep)
    frames, bad = [], False
    max_speed = 0.0
    for k in range(steps):
        t = k * model.opt.timestep
        ramp = min(1.0, t / 0.5) if t > 0.5 else 0.0  # settle first
        data.ctrl[:] = mid + amp * ramp * half * np.sin(2 * math.pi * freq * t + phase)
        mujoco.mj_step(model, data)
        if not np.isfinite(data.qpos).all() or np.abs(data.qvel).max() > 1e3:
            bad = True
            break
        max_speed = max(max_speed, float(np.linalg.norm(data.qvel[:3])))
        if k % every == 0:
            frames.append([[*data.xpos[i].tolist(), *data.xquat[i].tolist()] for i in ids])
    total_mass = float(model.body_subtreemass[1])
    return {
        "parts": parts,
        "frames": frames,
        "dt": every * model.opt.timestep,
        "unstable": bad,
        "total_mass": total_mass,
        "max_root_speed": max_speed,
        "settled_height": float(data.xpos[ids[0]][2]) if not bad else None,
    }


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):  # quiet
        pass

    def _send(self, code: int, payload: bytes, ctype: str) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(payload)

    def _json(self, obj, code: int = 200) -> None:
        self._send(code, json.dumps(obj, ensure_ascii=False).encode(), "application/json")

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/api/list":
            return self._json({"assets": assets_mod.list_assets(), "machines": list_machines()})
        p = _resolve(path)
        if p is None:
            return self._send(404, b"not found", "text/plain")
        ctype = mimetypes.guess_type(p.name)[0] or "application/octet-stream"
        self._send(200, p.read_bytes(), ctype)

    def do_POST(self):
        path = urlparse(self.path).path
        n = int(self.headers.get("Content-Length", 0))
        try:
            req = json.loads(self.rfile.read(n) or b"{}")
            if path == "/api/save":
                return self._json(save_machine(req))
            if path == "/api/simulate":
                return self._json(simulate(req))
            return self._json({"error": "unknown endpoint"}, 404)
        except Exception as e:  # report to the page as-is
            return self._json({"error": f"{type(e).__name__}: {e}"}, 400)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8765)
    args = ap.parse_args()
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print(f"garage: http://127.0.0.1:{args.port}", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
