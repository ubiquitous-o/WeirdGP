"""Build machines from Poly Haven glTFs whose movable parts are already separate meshes.

    uv run python -m wgp.autobuild            # all recipes
    uv run python -m wgp.autobuild ph_laptop  # one

Writes the same three files the garage writes (machines/<name>.json, .glb, .garage.json),
so every machine made here can be opened and adjusted in the garage afterwards.

Recipe coordinates (pivots) are in the asset's own frame turned z-up, i.e. glTF (x, y, z)
-> (x, -z, y), meters, *before* the model is centered and put on the floor. That is the
frame `python scratchpad dump` style listings print, so pivots can be read off the bboxes.
"""
from __future__ import annotations

import argparse
import json
import math
import struct
from pathlib import Path

import numpy as np

from .assets import ASSETS_DIR
from .body import FLOOR_FRICTION, MACHINES_DIR, MATERIALS, validate

G = 9.81
CT = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NC = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
ZUP = np.array([[1, 0, 0, 0], [0, 0, -1, 0], [0, 1, 0, 0], [0, 0, 0, 1]], float)
PALETTE = ["#e6194b", "#3cb44b", "#4363d8", "#f58231", "#911eb4", "#42d4f4", "#f032e6",
           "#bfef45", "#fabed4", "#469990", "#dcbeff", "#9a6324"]


def hinge(pivot, axis, rng, name=None):
    return {"type": "hinge", "pivot": pivot, "axis": axis, "range": rng, "name": name}


def slide(pivot, axis, rng, name=None):
    return {"type": "slide", "pivot": pivot, "axis": axis, "range": rng, "name": name}


# part: (meshes, parent, mass kg or None, material, joint or None). Mesh names are matched exactly.
#
# Masses are designed for locomotion, not measured (mass None = by these rules):
# - Total mass by class (TOTAL_MASS). Every force in the sim (assist, joint strength)
#   scales with mass, so the total mostly sets how it reads, not how it moves.
# - The moving parts together get MOVING_SHARE of it, split by collision-box volume; the
#   root keeps the rest. A machine moves itself by throwing internal mass around (the
#   reaction must beat floor friction), so this ratio is what lets it go anywhere.
# - Joint strength is at least what swings its part hard enough for that reaction to
#   beat friction (KICK, see _estimate), besides holding the part up (3x its weight).
TOTAL_MASS = {"light": 0.3, "middle": 3.0, "heavy": 30.0}  # kg
MOVING_SHARE = 0.4
HOLD = 10.0  # joint strength: this many times what holds its part up against gravity
# Ballast: a weight inside the root that the machine slides around itself (x and y), so it
# can shift its centre of mass: load one side to turn, the front to tip forward, ...
BALLAST_SHARE = 0.25  # of the machine's mass, added on top
BALLAST_TRAVEL = 0.8  # of the root's half size in x and y
# Ballast drive force in units of its weight. At 1 its reaction (<= 0.25 of the machine's
# weight) stays below floor friction, so shaking it cannot move the machine on its own:
# it shifts the centre of mass, the joints do the walking.
BALLAST_HOLD = 1.0
# Top speed command (stoic): this many body lengths per second, so a stapler is not asked
# for what a ladder can do.
SPEED_PER_LENGTH = 0.5
KICK = 0.0  # margin of the swing reaction over sliding friction of the whole machine
# (0 = off: every recipe sets its masses by hand again and the joints only hold their part up)

RECIPES: dict[str, dict] = {
    "ph_laptop": {
        "asset": "classic_laptop", "class": "middle",
        "note": "Poly Haven classic_laptop. Screen hinge at the back edge.",
        "parts": {
            "base": (["classic_laptop", "classic_laptop_stand"], None, 2.0, "rubber", None),
            "screen": (["classic_laptop_screen"], "base", 0.8, "plastic",
                       hinge([0, 0.200, 0.090], [1, 0, 0], [-180, 85])),
        },
    },
    "ph_stapler": {
        "asset": "vintage_stapler", "class": "light",
        "note": "Poly Haven vintage_stapler. Arm hinge at the rear.",
        "exclude": ["vintage_stapler_staple_single"],
        "parts": {
            "base": (["vintage_stapler_base", "vintage_stapler_staples"], None, 0.25, "plastic", None),
            "arm": (["vintage_stapler_top"], "base", 0.08, "metal",
                    hinge([0.068, 0, 0.019], [0, 1, 0], [-5, 180])),
        },
    },
    "ph_toolbox": {
        "asset": "metal_toolbox", "class": "middle",
        "note": "Poly Haven metal_toolbox. Lid hinge at the back, folding handle on the lid.",
        "parts": {
            "box": (["metal_toolbox", "metal_toolbox_tray"], None, 2.5, "metal", None),
            "lid": (["metal_toolbox_lid", "metal_toolbox_handle_latch_l", "metal_toolbox_handle_latch_r"],
                    "box", 0.8, "metal", hinge([0, 0.106, 0.122], [1, 0, 0], [-45, 60])),  # rest pose is open; +60 closes
            "handle": (["metal_toolbox_handle"], "lid", 0.15, "metal",
                       hinge([0, 0.136, 0.210], [1, 0, 0], [-80, 80])),
        },
    },
    "ph_cabinet": {
        "asset": "vintage_wooden_drawer_01", "class": "heavy",
        "note": "Poly Haven vintage_wooden_drawer_01. Six drawers slide out the front.",
        "parts": {
            "body": (["vintage_wooden_drawer_01_body"], None, 40.0, "plastic", None),
            **{f"drawer{i}": ([f"vintage_wooden_drawer_01_drawer0{i}"], "body", 4.0, "plastic",
                              slide([0, -0.44, 0], [0, -1, 0], [-0.02, 0.35])) for i in range(1, 7)},
        },
    },
    "ph_desk": {
        "asset": "metal_office_desk", "class": "heavy",
        "note": "Poly Haven metal_office_desk. Six drawers and two pull-out trays.",
        "parts": {
            "desk": (["metal_office_desk"], None, 50.0, "metal", None),
            **{f"drawer{i}": ([f"metal_office_desk_drawer_0{i}"], "desk", 3.0, "metal",
                              slide([0, -0.45, 0], [0, -1, 0], [-0.02, 0.35])) for i in range(1, 7)},
            **{f"tray{i}": ([f"metal_office_desk_tray_0{i}"], "desk", 1.0, "metal",
                            slide([0, -0.44, 0], [0, -1, 0], [0, 0.30])) for i in range(1, 3)},
        },
    },
    "ph_stove": {
        "asset": "electric_stove", "class": "heavy",
        "note": "Poly Haven electric_stove. Two oven doors folding down at their bottom hinges. Dials fixed (no rotating parts).",
        "parts": {
            "stove": (["stovetop", "sheet", "grid", "hinge_bottom_attachment_left", "hinge_bottom_attachment_right",
                       "hinge_top_attachment_left", "hinge_top_attachment_right"]
                      + [f"dial_{i}" for i in range(1, 7)], None, 35.0, "metal", None),
            "door_low": (["handle_bottom_attachment", "hinge_bottom_rotator_left", "hinge_bottom_rotator_right"],
                         "stove", 3.0, "metal", hinge([0, -0.29, 0.105], [1, 0, 0], [-5, 95])),
            "door_high": (["door_top", "hinge_top_rotator_left", "hinge_top_rotator_right"],
                          "stove", 4.0, "metal", hinge([0, -0.29, 0.360], [1, 0, 0], [-5, 95])),
        },
    },
    "ph_ladder": {
        "asset": "wooden_ladder", "class": "middle",
        "note": "Poly Haven wooden_ladder. Step ladder opening/closing at the top hinge.",
        "tilt": ["steps", "legs"],  # each side is a slanted board: fit a box tilted about y
        "parts": {
            "steps": (["wooden_ladder_steps"], None, 4.0, "plastic", None),
            "legs": (["wooden_ladder_supports"], "steps", 2.5, "plastic",
                     hinge([0.0, 0, 1.20], [0, 1, 0], [-120, 40])),
        },
    },
    "ph_lighter": {
        "asset": "vintage_lighter", "class": "light",
        "note": "Poly Haven vintage_lighter. Flip-top lid.",
        "parts": {
            "body": (["vintage_lighter_body", "vintage_lighter_flintstone", "vintage_lighter_hammer"],
                     None, 0.05, "metal", None),
            "lid": (["vintage_lighter_hinge"], "body", 0.015, "metal",
                    hinge([-0.019, 0, 0.005], [0, 1, 0], [-40, 125])),  # rest pose is open; ~+125 closes
        },
    },
    "ph_register": {
        "asset": "CashRegister_01", "class": "middle",
        "note": "Poly Haven CashRegister_01. Cash drawer slides out the front.",
        "parts": {
            "body": (["CashRegister_01_body"], None, 10.0, "metal", None),
            "drawer": (["CashRegister_011_drawer"], "body", 2.0, "metal",
                       slide([0, -0.26, 0.07], [0, 1, 0], [-0.02, 0.19])),
        },
    },
    # ---- 2026-12-09: the rest of the downloaded models (pivots read off the mesh bounds)
    "ph_vice": {
        "asset": "bench_vice_01", "class": "middle",
        "note": "Poly Haven bench_vice_01. Moving jaw slides on the screw; the tommy bar turns about it.",
        "parts": {
            "frame": (["bench_vice_frame"], None, 3.0, "metal", None),
            "jaw": (["bench_vice_clamp", "bench_vice_dial"], "frame", 1.5, "metal",
                    slide([0, 0.0, 0.2], [0, 1, 0], [-0.10, 0.03])),
            "bar": (["bench_vice_bar"], "jaw", 0.2, "metal",
                    hinge([-0.002, -0.181, 0.162], [0, 1, 0], [-120, 120])),
        },
    },
    "ph_microscope": {
        "asset": "vintage_microscope", "class": "middle",
        "note": "Poly Haven vintage_microscope. The arm tilts on the base; the mirror swings under the stage.",
        "parts": {
            "base": (["vintage_microscope_base"], None, 1.5, "metal", None),
            "arm": (["vintage_microscope_rack_mount_support", "vintage_microscope_adjustment",
                     "vintage_microscope_eye_piece", "vintage_microscope_revolver",
                     "vintage_microscope_condenser"], "base", 1.0, "metal",
                    hinge([0, 0.03, 0.12], [1, 0, 0], [-60, 60])),
            "mirror": (["vintage_microscope_mirror_arm", "vintage_microscope_mirror_base"], "base", 0.2, "metal",
                       hinge([0, -0.01, 0.125], [1, 0, 0], [-90, 90])),
        },
    },
    "ph_toolchest": {
        "asset": "metal_tool_chest", "class": "middle",
        "note": "Poly Haven metal_tool_chest. Lid on the back hinge (rest pose is open; +90 closes).",
        "parts": {
            "chest": (["metal_tool_chest_chest", "metal_tool_chest_hinge_chest", "metal_tool_chest_handle_left",
                       "metal_tool_chest_handle_right", "metal_tool_chest_lock"], None, 8.0, "metal", None),
            "lid": (["metal_tool_chest_lid", "metal_tool_chest_hinge_lid"], "chest", 2.0, "metal",
                    hinge([0, 0.065, 0.39], [1, 0, 0], [-80, 95])),
        },
    },
    "ph_binoculars": {
        "asset": "binoculars", "class": "light",
        "note": "Poly Haven binoculars. Both barrels fold about the centre column. Strap left out.",
        "exclude": ["binoculars_strap"],
        "parts": {
            "column": (["binoculars_column"], None, 0.1, "metal", None),
            "left": (["binoculars_left"], "column", 0.35, "metal",
                     hinge([-0.007, 0, 0.05], [0, 1, 0], [-90, 90])),
            "right": (["binoculars_right"], "column", 0.35, "metal",
                      hinge([-0.007, 0, 0.05], [0, 1, 0], [-90, 90])),
        },
    },
    "ph_wrench": {
        "asset": "adjustable_wrench", "class": "light",
        "note": "Poly Haven adjustable_wrench. The jaw slides across the head.",
        "parts": {
            "body": (["adjustable_wrench", "adjustable_wrench_nut"], None, 0.3, "metal", None),
            "jaw": (["adjustable_wrench_jaw"], "body", 0.08, "metal",
                    slide([0.004, 0, 0.195], [1, 0, 0], [-0.02, 0.02])),
        },
    },
    "ph_pliers": {
        "asset": "pliers", "class": "light",
        "note": "Poly Haven pliers. One half turns on the pin.",
        "parts": {
            "a": (["pliers_a", "pliers_pin"], None, 0.1, "metal", None),
            "b": (["pliers_b"], "a", 0.1, "metal", hinge([0, 0, 0.13], [0, 1, 0], [-20, 45])),
        },
    },
    "ph_tgpliers": {
        "asset": "tongue_groove_pliers", "class": "light",
        "note": "Poly Haven tongue_groove_pliers, lying flat. The halves scissor about a vertical pin (pivot guessed).",
        "parts": {
            "r": (["tongue_groove_pliers_r"], None, 0.15, "metal", None),
            "l": (["tongue_groove_pliers_l"], "r", 0.12, "metal", hinge([0, 0.06, 0.007], [0, 0, 1], [-30, 30])),
        },
    },
    "ph_patio": {
        "asset": "outdoor_table_chair_set_01", "class": "heavy",
        "note": "Poly Haven outdoor_table_chair_set_01. Two chairs slide in and out on either side of the table.",
        "parts": {
            "table": (["outdoor_table_chair_set_01_table"], None, 15.0, "metal", None),
            "chair1": (["outdoor_table_chair_set_01_chair_01"], "table", 5.0, "metal",
                       slide([0.08, -0.53, 0.43], [0, 1, 0], [-0.30, 0.10])),
            "chair2": (["outdoor_table_chair_set_01_chair_02"], "table", 5.0, "metal",
                       slide([-0.01, 0.55, 0.43], [0, 1, 0], [-0.10, 0.30])),
        },
    },
}


# ---------------------------------------------------------------- glTF reading
def _local(n: dict) -> np.ndarray:
    if "matrix" in n:
        return np.array(n["matrix"], float).reshape(4, 4).T
    x, y, z, w = n.get("rotation", [0, 0, 0, 1])
    R = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    M = np.eye(4)
    M[:3, :3] = R * np.array(n.get("scale", [1, 1, 1]))
    M[:3, 3] = n.get("translation", [0, 0, 0])
    return M


class Gltf:
    def __init__(self, path: Path):
        self.dir = path.parent
        self.j = json.loads(path.read_text())
        if len(self.j["buffers"]) != 1:
            raise ValueError("only single-buffer glTF supported")
        self.bin = (self.dir / self.j["buffers"][0]["uri"]).read_bytes()
        self.world: dict[str, tuple[int, np.ndarray]] = {}  # mesh node name -> (node idx, world)

        def walk(i, P):
            n = self.j["nodes"][i]
            M = P @ _local(n)
            if "mesh" in n:
                self.world[n.get("name", f"node{i}")] = (i, M)
            for c in n.get("children", []):
                walk(c, M)

        for r in self.j["scenes"][self.j.get("scene", 0)]["nodes"]:
            walk(r, np.eye(4))

    def positions(self, node: int) -> np.ndarray:
        out = []
        for p in self.j["meshes"][self.j["nodes"][node]["mesh"]]["primitives"]:
            a = self.j["accessors"][p["attributes"]["POSITION"]]
            bv = self.j["bufferViews"][a["bufferView"]]
            if bv.get("byteStride", 12) != 12 or a["componentType"] != 5126:
                raise ValueError("interleaved/quantized positions not supported")
            off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
            out.append(np.frombuffer(self.bin, np.float32, a["count"] * 3, off).reshape(-1, 3))
        return np.vstack(out).astype(float)


def _apply(M: np.ndarray, pts: np.ndarray) -> np.ndarray:
    return pts @ M[:3, :3].T + M[:3, 3]


# ---------------------------------------------------------------- build
def _ballast(root: str, half, com, m_total: float) -> list[dict]:
    """Two parts: ballast_x slides along x from the root's centre of mass, ballast_y rides
    on it along y and holds the weight (BALLAST_SHARE); travel is BALLAST_TRAVEL of the
    whole machine's half size. No collision; not drawn in the glb."""
    m = BALLAST_SHARE * m_total
    r = float(max(0.005, 0.15 * min(half[0], half[1])))
    tx, ty = (round(float(BALLAST_TRAVEL * half[i]), 4) for i in (0, 1))
    rgba = [1.0, 0.35, 0.1, 0.8]
    sx = {"type": "slide", "axis": [1, 0, 0]}
    sy = {"type": "slide", "axis": [0, 1, 0]}
    return [
        {"name": "ballast_x", "parent": root, "pos": [round(float(x), 6) for x in com],
         "geoms": [{"type": "sphere", "size": [0.005], "pos": [0, 0, 0], "mass": 1e-4 * m_total,
                    "material": "plastic", "rgba": rgba, "collide": False}],
         "joints": [{"name": "ballast_x", "type": "slide", "axis": [1, 0, 0], "range": [-tx, tx],
                     **_estimate(sx, m, com, hold=BALLAST_HOLD)}]},
        {"name": "ballast_y", "parent": "ballast_x", "pos": [0, 0, 0],
         "geoms": [{"type": "sphere", "size": [round(r, 4)], "pos": [0, 0, 0], "mass": round(m, 6),
                    "material": "plastic", "rgba": rgba, "collide": False}],
         "joints": [{"name": "ballast_y", "type": "slide", "axis": [0, 1, 0], "range": [-ty, ty],
                     **_estimate(sy, m, com, hold=BALLAST_HOLD)}]},
    ]


def _tilted_box(p: np.ndarray) -> tuple[np.ndarray, np.ndarray, float]:
    """Smallest box around points p (N,3) that is rotated only about y: for a slanted
    board (a step ladder side) the axis-aligned box is a thick solid wedge.
    Returns (centre, half size, angle in degrees as MuJoCo euler about y)."""
    best = None
    for ang in np.arange(-60.0, 60.01, 0.5):
        t = math.radians(ang)
        c, s = math.cos(t), math.sin(t)
        u = c * p[:, 0] - s * p[:, 2]  # box-local x
        w = s * p[:, 0] + c * p[:, 2]  # box-local z
        lo = np.array([u.min(), p[:, 1].min(), w.min()])
        hi = np.array([u.max(), p[:, 1].max(), w.max()])
        area = (hi[0] - lo[0]) * (hi[2] - lo[2])
        if best is None or area < best[0]:
            best = (area, ang, lo, hi)
    _, ang, lo, hi = best
    t = math.radians(ang)
    c, s = math.cos(t), math.sin(t)
    m = (lo + hi) / 2
    centre = np.array([c * m[0] + s * m[2], m[1], -s * m[0] + c * m[2]])
    return centre, (hi - lo) / 2, float(ang)


def _estimate(j: dict, m_sub: float, com: np.ndarray, a_kick: float = 0.0,
              hold: float = HOLD) -> dict:
    """Actuator gains: strong enough to hold the part up (3x its weight) and to swing it
    at a_kick (see RECIPES: the reaction that lets the machine shove itself along)."""
    if j["type"] == "hinge":
        a = np.array(j["axis"], float) / np.linalg.norm(j["axis"])
        r = com - j["pivot_c"]
        lever = float(np.linalg.norm(r - a * (r @ a)))
        force = max(0.2, hold * m_sub * G * lever, m_sub * a_kick * lever)
        kp = force / 0.1
        arm = max(0.002, 0.2 * m_sub * lever * lever)
    else:
        force = max(0.5, hold * m_sub * G, m_sub * a_kick)
        kp = force / 0.03
        arm = max(0.002, 0.2 * m_sub)
    sig = lambda x: float(f"{x:.3g}")
    return {"kp": sig(kp), "kv": sig(kp * 0.02), "max_force": sig(force),
            "damping": sig(0.005 * force), "armature": round(arm, 4)}


def build(name: str, recipe: dict) -> dict:
    src = json.loads((ASSETS_DIR / recipe["asset"] / "source.json").read_text())
    g = Gltf(ASSETS_DIR / recipe["asset"] / src["gltf"])
    exclude = set(recipe.get("exclude", []))
    used = {m for part in recipe["parts"].values() for m in part[0]}
    missing = used - set(g.world)
    if missing:
        raise ValueError(f"{name}: meshes not in glTF: {sorted(missing)}")
    left = set(g.world) - used - exclude
    if left:
        raise ValueError(f"{name}: meshes not assigned to any part: {sorted(left)}")

    # z-up, then center in xy and put the lowest point on z = 0.
    pts = {m: _apply(ZUP @ g.world[m][1], g.positions(g.world[m][0])) for m in used}
    allp = np.vstack(list(pts.values()))
    lo, hi = allp.min(0), allp.max(0)
    shift = np.array([-(lo[0] + hi[0]) / 2, -(lo[1] + hi[1]) / 2, -lo[2]])
    C = np.eye(4)
    C[:3, 3] = shift
    pts = {m: p + shift for m, p in pts.items()}

    names = list(recipe["parts"])
    boxes = {}  # part -> [(center, half)]
    tilt = {}   # part -> [y rotation of each box, degrees] (recipe "tilt")
    for pn, (meshes, *_rest) in recipe["parts"].items():
        bl, tl = [], []
        for m in meshes:
            if pn in recipe.get("tilt", []):
                c, h, ang = _tilted_box(pts[m])
            else:
                b0, b1 = pts[m].min(0), pts[m].max(0)
                c, h, ang = (b0 + b1) / 2, (b1 - b0) / 2, 0.0
            bl.append((c, np.maximum(h, 0.002)))
            tl.append(ang)
        boxes[pn], tilt[pn] = bl, tl
    vol = lambda h: float(np.prod(h) * 8)
    total = TOTAL_MASS[recipe["class"]]
    pvol = {pn: sum(vol(h) for _, h in boxes[pn]) for pn in names}
    movers = [pn for pn in names if recipe["parts"][pn][1] is not None]
    mvol = sum(pvol[pn] for pn in movers)
    mass_of = {pn: (recipe["parts"][pn][2] if recipe["parts"][pn][2] is not None
                    else total * MOVING_SHARE * pvol[pn] / mvol if pn in movers
                    else total * (1.0 - MOVING_SHARE if movers else 1.0))
               for pn in names}
    m_total = sum(mass_of.values())
    m_moving = sum(mass_of[pn] for pn in movers) or 1.0
    mu = max([FLOOR_FRICTION] + [MATERIALS[p[3]] for p in recipe["parts"].values()])
    # Acceleration a moving part needs so that its reaction beats friction on everything.
    a_kick = KICK * mu * G * m_total / m_moving

    def part_com(pn):
        bl = boxes[pn]
        v = np.array([vol(h) for _, h in bl])
        return (np.array([c for c, _ in bl]) * v[:, None]).sum(0) / v.sum()

    def subtree(pn):
        out = [pn]
        for q in names:
            if recipe["parts"][q][1] == pn:
                out += subtree(q)
        return out

    origin, out_parts = {}, []
    order = []

    def walk(parent):
        for q in names:
            if recipe["parts"][q][1] == parent:
                order.append(q)
                walk(q)

    walk(None)
    for pn in order:
        meshes, parent, _, material, joint = recipe["parts"][pn]
        mass = mass_of[pn]
        if joint is not None:
            joint = dict(joint)
            joint["pivot_c"] = np.array(joint["pivot"], float) + shift
        o = np.zeros(3) if parent is None else (joint["pivot_c"] if joint else part_com(pn))
        origin[pn] = o
        bl = boxes[pn]
        vt = sum(vol(h) for _, h in bl)
        color = PALETTE[names.index(pn) % len(PALETTE)]
        rgba = [round(int(color[i:i + 2], 16) / 255, 4) for i in (1, 3, 5)] + [1]
        P = {"name": pn, "parent": parent,
             "geoms": [{"type": "box", "size": [round(x, 6) for x in h],
                        "pos": [round(x, 6) for x in c - o], "mass": round(max(1e-4, mass * vol(h) / vt), 6),
                        "material": material, "rgba": rgba,
                        **({"euler": [0, round(ang, 3), 0]} if ang else {})}
                       for (c, h), ang in zip(bl, tilt[pn])]}
        if parent is not None:
            P["pos"] = [round(x, 6) for x in o - origin[parent]]
        if joint:
            sub = subtree(pn)
            m_sub = sum(mass_of[q] for q in sub)
            com = sum(mass_of[q] * part_com(q) for q in sub) / m_sub
            a = np.array(joint["axis"], float)
            P["joints"] = [{"name": joint.get("name") or pn, "type": joint["type"],
                            "axis": [round(x, 6) for x in a / np.linalg.norm(a)],
                            "range": joint["range"], **_estimate(joint, m_sub, com, a_kick)}]
        out_parts.append(P)
    out_parts += _ballast(order[0], (hi - lo) / 2, part_com(order[0]), sum(mass_of.values()))

    ext = hi - lo
    body = {
        "schema": 1, "name": name, "class": recipe["class"], "note": recipe["note"],
        "arcade": {"speed_max": 0.8},
        "train": {"speed_max": round(max(0.05, SPEED_PER_LENGTH * float(max(ext[0], ext[1]))), 3),
                  "spawn_height": 0.02,
                  "body_length": round(float(max(ext[0], ext[1])), 4), "upright": [0, 0, 1]},
        "parts": out_parts,
    }
    validate(body)
    _write_glb(MACHINES_DIR / f"{name}.glb", g, recipe, order, origin, C)
    (MACHINES_DIR / f"{name}.json").write_text(json.dumps(body, indent=2, ensure_ascii=False))
    garage = {"source": {"asset": recipe["asset"], "gltf": src["gltf"], "scale": 1},
              "parts": [{"name": pn, "collision": "piece", "shrink": 1, "density": 300,
                         "massOverride": round(mass_of[pn], 4), "color": names.index(pn) % len(PALETTE)}
                        for pn in order]}
    (MACHINES_DIR / f"{name}.garage.json").write_text(json.dumps(garage, indent=2))
    return body


def _write_glb(path: Path, g: Gltf, recipe: dict, order: list[str], origin: dict, C: np.ndarray) -> None:
    """Reuse the source accessors/meshes/materials; replace the node tree with one node per
    part (translation = part frame at rest) holding the original mesh nodes re-based."""
    j = json.loads(json.dumps(g.j))
    blob = bytearray(g.bin)
    while len(blob) % 4:
        blob += b"\0"
    # embed images
    for img in j.get("images", []):
        if "uri" in img:
            data = (g.dir / img.pop("uri")).read_bytes()
            mime = "image/png" if data[:4] == b"\x89PNG" else "image/jpeg"
            j["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
            img["bufferView"] = len(j["bufferViews"]) - 1
            img["mimeType"] = mime
            blob += data
            while len(blob) % 4:
                blob += b"\0"
    j["buffers"] = [{"byteLength": len(blob)}]
    nodes, roots = [], []
    for pn in order:
        o = origin[pn]
        kids = []
        for m in recipe["parts"][pn][0]:
            idx, W = g.world[m]
            T = np.eye(4)
            T[:3, 3] = -o
            M = T @ C @ ZUP @ W
            nodes.append({"name": m, "mesh": g.j["nodes"][idx]["mesh"],
                          "matrix": [float(x) for x in M.T.reshape(-1)]})
            kids.append(len(nodes) - 1)
        nodes.append({"name": pn, "translation": [float(x) for x in o], "children": kids})
        roots.append(len(nodes) - 1)
    j["nodes"] = nodes
    j["scenes"] = [{"nodes": roots}]
    j["scene"] = 0
    js = json.dumps(j, separators=(",", ":")).encode()
    js += b" " * ((4 - len(js) % 4) % 4)
    total = 12 + 8 + len(js) + 8 + len(blob)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, total))
        f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
        f.write(struct.pack("<II", len(blob), 0x004E4942) + bytes(blob))


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("names", nargs="*")
    args = ap.parse_args()
    for n in args.names or list(RECIPES):
        b = build(n, RECIPES[n])
        mass = sum(gm["mass"] for p in b["parts"] for gm in p["geoms"])
        nj = sum(len(p.get("joints", [])) for p in b["parts"])
        print(f"{n:12s} parts {len(b['parts'])}  joints {nj}  mass {mass:7.2f} kg  length {b['train']['body_length']:.2f} m")


if __name__ == "__main__":
    main()
