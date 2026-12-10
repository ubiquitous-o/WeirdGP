"""Bring a built machine to a new source scale (e.g. real-world size) without the garage.

    uv run python -m wgp.rescale sf_ender3 --scale 0.455 --mass 7.0
    uv run python -m wgp.rescale ph_laptop --scale 0.45 --mass 3.0 --speed-rule

Same result as re-importing the asset in the garage at the new `source.scale` and
keeping every other setting: the whole machine is scaled uniformly by
k = new scale / old scale (collision boxes, part frames, slide ranges, body_length and
the vertices of machines/<name>.glb), so hand-made edits (collision shrink, hinge
ranges, parts) survive.

Then the usual pipeline runs: massfix (mesh volume x density, ballast, joint strength
via garage.finish_body). Mass: densities are scaled so the machine (ballast not
counted) weighs --mass kg; without --mass it keeps its current mass, i.e. it does NOT
grow with k^3 (masses were picked as the real object's weight). Joints are recomputed
from scratch for the new size and mass, then multiplied by the factor each one had been
strengthened by hand over the automatic value (so hand boosts survive, but a shrunk
machine does not keep joints sized for its old self).
"""
from __future__ import annotations

import argparse
import copy
import json
import struct

import numpy as np

from . import massfix
from .autobuild import SPEED_PER_LENGTH
from .body import MACHINES_DIR, validate
from .garage import BALLAST, finish_body

GAIN_KEYS = ("max_force", "kp", "kv", "damping")


def _auto_joints(body: dict) -> dict[str, dict]:
    """What finish_body makes of each joint when nothing was set by hand."""
    z = copy.deepcopy(body)
    for P in z["parts"]:
        for J in P.get("joints", []):
            J.update(max_force=1e-6, kp=1e-6, kv=0.0, damping=0.0, armature=0.002)
    z = finish_body(z)
    return {J["name"]: J for P in z["parts"] for J in P.get("joints", [])}


def _scale_body(body: dict, k: float) -> None:
    for P in body["parts"]:
        if "pos" in P:
            P["pos"] = [round(x * k, 6) for x in P["pos"]]
        for g in P["geoms"]:
            g["size"] = [round(x * k, 6) for x in g["size"]]
            for key in ("pos", "fromto"):
                if key in g:
                    g[key] = [round(x * k, 6) for x in g[key]]
        for J in P.get("joints", []):
            if "pos" in J:
                J["pos"] = [round(x * k, 6) for x in J["pos"]]
            if J["type"] == "slide":
                J["range"] = [round(x * k, 4) for x in J["range"]]
    body["train"]["body_length"] = round(body["train"]["body_length"] * k, 6)


def _scale_glb(path, k: float) -> None:
    """Scale every POSITION accessor (vertices are baked in part frames) and every node
    translation by k. Only float32 positions are supported (what the garage writes)."""
    b = bytearray(path.read_bytes())
    jlen = struct.unpack("<I", b[12:16])[0]
    j = json.loads(b[20:20 + jlen])
    bin_off = 20 + jlen + 8
    pos_acc = {pr["attributes"]["POSITION"] for m in j["meshes"] for pr in m["primitives"]}
    if any("targets" in pr for m in j["meshes"] for pr in m["primitives"]) or j.get("skins"):
        raise ValueError("morph targets / skins not supported")
    for i in sorted(pos_acc):
        a = j["accessors"][i]
        if a["componentType"] != 5126 or a["type"] != "VEC3" or "sparse" in a:
            raise ValueError(f"accessor {i}: only float32 VEC3 positions supported")
        v = j["bufferViews"][a["bufferView"]]
        start = bin_off + v.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = v.get("byteStride", 0) or 12
        for r in range(a["count"]):
            o = start + r * stride
            x = np.frombuffer(bytes(b[o:o + 12]), np.float32) * np.float32(k)
            b[o:o + 12] = x.astype(np.float32).tobytes()
        for key in ("min", "max"):
            if key in a:
                a[key] = [float(np.float32(x * k)) for x in a[key]]
    for n in j["nodes"]:
        if "matrix" in n:
            n["matrix"] = [x * k if i in (12, 13, 14) else x for i, x in enumerate(n["matrix"])]
        elif "translation" in n:
            n["translation"] = [x * k for x in n["translation"]]
    js = json.dumps(j, separators=(",", ":")).encode()
    js += b" " * ((4 - len(js) % 4) % 4)
    rest = bytes(b[20 + jlen:])  # BIN chunk header + data, unchanged length
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + len(rest))
    out += struct.pack("<II", len(js), 0x4E4F534A) + js + rest
    path.write_bytes(out)


def rescale(name: str, scale: float, mass: float | None = None, speed_rule: bool = False) -> dict:
    jpath, gpath, glb = (MACHINES_DIR / f"{name}{s}" for s in (".json", ".garage.json", ".glb"))
    body = json.loads(jpath.read_text(encoding="utf-8"))
    garage = json.loads(gpath.read_text(encoding="utf-8"))
    old_scale = float(garage["source"].get("scale", 1))
    k = scale / old_scale
    old_mass = sum(g["mass"] for P in body["parts"] if P["name"] not in BALLAST for g in P["geoms"])
    f_mass = (mass / old_mass) if mass else 1.0

    auto = _auto_joints(body)
    boost = {}
    for P in body["parts"]:
        for J in P.get("joints", []):
            if P["name"] not in BALLAST:
                boost[J["name"]] = max(1.0, J["max_force"] / auto[J["name"]]["max_force"])

    _scale_body(body, k)
    for P in body["parts"]:
        for J in P.get("joints", []):
            J.update(max_force=1e-6, kp=1e-6, kv=0.0, damping=0.0, armature=0.002)
    if speed_rule:
        body["train"]["speed_max"] = round(max(0.05, SPEED_PER_LENGTH * body["train"]["body_length"]), 3)
    validate(body)
    jpath.write_text(json.dumps(body, indent=2, ensure_ascii=False))
    _scale_glb(glb, k)
    for gp in garage["parts"]:
        if gp.get("density"):
            gp["density"] = round(float(gp["density"]) * f_mass / k ** 3, 3)
        if gp.get("massOverride"):
            gp["massOverride"] = round(gp["massOverride"] * f_mass, 4)
    garage["source"]["scale"] = scale
    gpath.write_text(json.dumps(garage, indent=2, ensure_ascii=False))

    massfix.fix(name)  # masses from the scaled glb, ballast, joints from scratch (finish_body)
    body = json.loads(jpath.read_text(encoding="utf-8"))
    sig = lambda x: float(f"{x:.3g}")
    for P in body["parts"]:
        for J in P.get("joints", []):
            f = boost.get(J["name"], 1.0)
            if f > 1.0:
                for key in GAIN_KEYS:
                    J[key] = sig(J[key] * f)
    validate(body)
    jpath.write_text(json.dumps(body, indent=2, ensure_ascii=False))
    return {"k": k, "old_mass": old_mass, "boost": boost}


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("name")
    ap.add_argument("--scale", type=float, required=True, help="new source.scale (asset units -> m)")
    ap.add_argument("--mass", type=float, help="total mass in kg without ballast (default: keep)")
    ap.add_argument("--speed-rule", action="store_true",
                    help=f"train.speed_max = {SPEED_PER_LENGTH} x body_length (the autobuild rule)")
    a = ap.parse_args()
    r = rescale(a.name, a.scale, a.mass, a.speed_rule)
    b = json.loads((MACHINES_DIR / f"{a.name}.json").read_text(encoding="utf-8"))
    m = sum(g["mass"] for P in b["parts"] for g in P["geoms"])
    print(f"{a.name}: x{r['k']:.4f}  body_length {b['train']['body_length']:.3f} m  "
          f"speed_max {b['train']['speed_max']}  mass {r['old_mass']:.2f} -> {m:.2f} kg (with ballast)  "
          f"hand boosts {{{', '.join(f'{k}: {v:.2f}' for k, v in r['boost'].items() if v > 1)}}}")


if __name__ == "__main__":
    main()
