"""Set every part's mass from what it looks like: mesh volume x density.

    uv run python -m wgp.massfix            # all machines that have a .glb
    uv run python -m wgp.massfix ph_laptop  # one

Same rule as the garage's automatic mass (garage/app.js autoMass): each mesh's enclosed
volume (signed tetrahedra about its bbox centre), floored at MIN_FILL of its own bounding
box for open / paper-thin meshes, times the part's density from <name>.garage.json
(default 300 kg/m^3). Hand-set masses (massOverride) are cleared so the garage keeps
computing them. Box masses are split by box volume, then garage.finish_body re-adds the
ballast for the new total and raises joints that became too weak.
"""
from __future__ import annotations

import argparse
import json
import struct

import numpy as np

from .body import MACHINES_DIR, validate
from .garage import BALLAST, finish_body

MIN_FILL = 0.02
DEFAULT_DENSITY = 300.0
_CTYPE = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
_NCOMP = {"SCALAR": 1, "VEC3": 3}


def _node_matrix(n: dict) -> np.ndarray:
    if "matrix" in n:
        return np.array(n["matrix"], float).reshape(4, 4).T
    T = np.eye(4)
    T[:3, 3] = n.get("translation", [0, 0, 0])
    x, y, z, w = n.get("rotation", [0, 0, 0, 1])
    R = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    T[:3, :3] = R @ np.diag(n.get("scale", [1, 1, 1]))
    return T


def _accessor(j: dict, binchunk: bytes, i: int) -> np.ndarray:
    a = j["accessors"][i]
    v = j["bufferViews"][a["bufferView"]]
    dt = np.dtype(_CTYPE[a["componentType"]])
    nc = _NCOMP[a["type"]]
    start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    stride = v.get("byteStride", 0) or dt.itemsize * nc
    raw = np.frombuffer(binchunk, np.uint8, count=stride * (a["count"] - 1) + dt.itemsize * nc, offset=start)
    rows = np.lib.stride_tricks.as_strided(raw, (a["count"], dt.itemsize * nc), (stride, 1))
    return np.ascontiguousarray(rows).view(dt).reshape(a["count"], nc)


def mesh_volume(tris: np.ndarray) -> float:
    """tris (T,3,3) in meters."""
    pts = tris.reshape(-1, 3)
    lo, hi = pts.min(0), pts.max(0)
    t = tris - (lo + hi) / 2
    v = abs(float(np.einsum("ij,ij->i", t[:, 0], np.cross(t[:, 1], t[:, 2])).sum() / 6))
    box = float(np.prod(hi - lo))  # an open mesh can give more than its box; cap it there
    return min(max(v, MIN_FILL * box), box)


def part_volumes(glb_path) -> dict[str, float]:
    """Top-level node name (= part) -> summed volume of the meshes under it."""
    b = glb_path.read_bytes()
    ln = struct.unpack("<I", b[12:16])[0]
    j = json.loads(b[20:20 + ln])
    binchunk = b[20 + ln + 8:]
    out: dict[str, float] = {}

    def walk(i, M, part):
        n = j["nodes"][i]
        M = M @ _node_matrix(n)
        if "mesh" in n:
            tris = []
            for pr in j["meshes"][n["mesh"]]["primitives"]:
                p = _accessor(j, binchunk, pr["attributes"]["POSITION"]).astype(float)
                p = p @ M[:3, :3].T + M[:3, 3]
                idx = _accessor(j, binchunk, pr["indices"]).ravel() if "indices" in pr else np.arange(len(p))
                tris.append(p[idx[: len(idx) // 3 * 3]].reshape(-1, 3, 3))
            out[part] = out.get(part, 0.0) + mesh_volume(np.concatenate(tris))
        for c in n.get("children", []):
            walk(c, M, part)

    for r in j["scenes"][j.get("scene", 0)]["nodes"]:
        walk(r, np.eye(4), j["nodes"][r].get("name", ""))
    return out


def fix(name: str) -> dict[str, tuple[float, float]]:
    body = json.loads((MACHINES_DIR / f"{name}.json").read_text(encoding="utf-8"))
    gpath = MACHINES_DIR / f"{name}.garage.json"
    garage = json.loads(gpath.read_text(encoding="utf-8")) if gpath.exists() else {"parts": []}
    gp = {p["name"]: p for p in garage.get("parts", [])}
    vols = part_volumes(MACHINES_DIR / f"{name}.glb")
    body["parts"] = [P for P in body["parts"] if P["name"] not in BALLAST]
    changed = {}
    for P in body["parts"]:
        if P["name"] not in vols:
            continue  # no mesh (should not happen for garage/autobuild machines)
        density = float(gp.get(P["name"], {}).get("density") or DEFAULT_DENSITY)
        m = max(1e-4, density * vols[P["name"]])
        old = sum(g["mass"] for g in P["geoms"])
        bv = [float(np.prod(g["size"])) if g["type"] == "box" else 1.0 for g in P["geoms"]]
        for g, v in zip(P["geoms"], bv):
            g["mass"] = round(max(1e-4, m * v / sum(bv)), 6)
        if P["name"] in gp:
            gp[P["name"]]["massOverride"] = None
        changed[P["name"]] = (old, m)
    body = finish_body(body)
    validate(body)
    (MACHINES_DIR / f"{name}.json").write_text(json.dumps(body, indent=2, ensure_ascii=False))
    if gpath.exists():
        gpath.write_text(json.dumps(garage, indent=2, ensure_ascii=False))
    return changed


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("names", nargs="*")
    names = ap.parse_args().names or sorted(p.stem for p in MACHINES_DIR.glob("*.glb"))
    for n in names:
        ch = fix(n)
        tot_old, tot_new = sum(o for o, _ in ch.values()), sum(m for _, m in ch.values())
        parts = "  ".join(f"{k} {o:.3g}->{m:.3g}" for k, (o, m) in ch.items())
        print(f"{n:15s} total {tot_old:8.3f} -> {tot_new:8.3f} kg | {parts}")


if __name__ == "__main__":
    main()
