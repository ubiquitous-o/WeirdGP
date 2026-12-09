"""body.json -> MJCF.

body.json is the restricted machine description (design.md 3.2). We never accept raw
MJCF: everything a machine can do is expressible with the handful of fields below, so
the same file can be validated, trained on any backend, and loaded by the game.
"""
from __future__ import annotations

import json
import math
import xml.etree.ElementTree as ET
from pathlib import Path

MACHINES_DIR = Path(__file__).resolve().parent.parent / "machines"

# Contact friction is max(geom, floor) in MuJoCo, so the floor is the lower bound.
FLOOR_FRICTION = 0.3
MATERIALS = {"rubber": 1.0, "plastic": 0.6, "metal": 0.4, "felt": 0.3}
GEOM_SIZE_LEN = {"box": 3, "cylinder": 2, "capsule": 2, "sphere": 1}
JOINT_TYPES = ("hinge", "slide")
MAX_JOINTS = 12
# Regulation (design.md 3.4). Light, stiff joints make the physics blow up, and a policy
# will use the blow-ups as propulsion; a floor on joint armature removes that.
DEFAULT_ARMATURE = 0.002
MIN_ARMATURE = 0.002
MAX_HINGE_RANGE_DEG = 359.0  # no continuous rotation (wheels, propellers)

TIMESTEP = 0.002  # physics 500 Hz
DECIMATION = 10  # control 50 Hz


def load_body(name_or_path: str) -> dict:
    path = Path(name_or_path)
    if not path.exists():
        path = MACHINES_DIR / f"{name_or_path}.json"
    body = json.loads(path.read_text())
    validate(body)
    return body


def joints_of(body: dict) -> list[dict]:
    """All joints in actuator order (depth-first, the order MuJoCo assigns qpos)."""
    return [j for part in _ordered_parts(body) for j in part.get("joints", [])]


def validate(body: dict) -> None:
    parts = body["parts"]
    names = [p["name"] for p in parts]
    if len(set(names)) != len(names):
        raise ValueError("duplicate part names")
    roots = [p for p in parts if p.get("parent") is None]
    if len(roots) != 1:
        raise ValueError("exactly one root part (parent: null) is required")
    if roots[0].get("joints"):
        raise ValueError("the root part is free-floating and cannot have joints")
    for p in parts:
        if p.get("parent") is not None and p["parent"] not in names:
            raise ValueError(f"part {p['name']}: unknown parent {p['parent']}")
        if not p.get("geoms"):
            raise ValueError(f"part {p['name']}: needs at least one geom")
        for g in p["geoms"]:
            if g["type"] not in GEOM_SIZE_LEN:
                raise ValueError(f"part {p['name']}: geom type {g['type']} not allowed")
            n = 1 if "fromto" in g else GEOM_SIZE_LEN[g["type"]]
            if len(g["size"]) != n:
                raise ValueError(f"part {p['name']}: {g['type']} size needs {n} numbers")
            if g.get("material", "plastic") not in MATERIALS:
                raise ValueError(f"part {p['name']}: unknown material {g.get('material')}")
            if g["mass"] <= 0:
                raise ValueError(f"part {p['name']}: mass must be positive")
        for j in p.get("joints", []):
            if j["type"] not in JOINT_TYPES:
                raise ValueError(f"joint {j['name']}: type {j['type']} not allowed")
            lo, hi = j["range"]
            if not lo < hi:
                raise ValueError(f"joint {j['name']}: bad range")
            if j["kp"] <= 0 or j["max_force"] <= 0:
                raise ValueError(f"joint {j['name']}: kp and max_force must be positive")
            if j.get("armature", DEFAULT_ARMATURE) < MIN_ARMATURE:
                raise ValueError(f"joint {j['name']}: armature below {MIN_ARMATURE} (regulation)")
            if j["type"] == "hinge" and hi - lo > MAX_HINGE_RANGE_DEG:
                raise ValueError(f"joint {j['name']}: hinge range over {MAX_HINGE_RANGE_DEG} deg "
                                 "(no continuous rotation)")
    if len(joints_of(body)) > MAX_JOINTS:
        raise ValueError(f"more than {MAX_JOINTS} joints")
    if not joints_of(body):
        raise ValueError("a machine needs at least one joint")
    up = body["train"].get("upright")
    if up is not None and (len(up) != 3 or sum(x * x for x in up) < 1e-6):
        raise ValueError("train.upright must be a non-zero 3-vector (root-body axis)")
    if "arcade" in body and body["arcade"].get("speed_max", 0) <= 0:
        raise ValueError("arcade.speed_max must be positive")


def _ordered_parts(body: dict) -> list[dict]:
    children: dict[str | None, list[dict]] = {}
    for p in body["parts"]:
        children.setdefault(p.get("parent"), []).append(p)
    out: list[dict] = []

    def walk(parent: str | None) -> None:
        for p in children.get(parent, []):
            out.append(p)
            walk(p["name"])

    walk(None)
    return out


def _f(values) -> str:
    return " ".join(f"{float(v):.6g}" for v in values)


def _joint_range(j: dict) -> tuple[float, float]:
    lo, hi = j["range"]
    if j["type"] == "hinge":  # body.json uses degrees for hinges
        return math.radians(lo), math.radians(hi)
    return float(lo), float(hi)


def build_mjcf(body: dict, markers: list[dict] | None = None) -> str:
    """Return MJCF for one machine on a flat floor. `markers` are attribute dicts for
    extra visual-only world geoms (course markers for evaluation); they never collide."""
    validate(body)
    root = ET.Element("mujoco", model=body["name"])
    ET.SubElement(root, "compiler", angle="radian", autolimits="true")
    option = ET.SubElement(root, "option", timestep=str(TIMESTEP), integrator="implicitfast")
    # No warm start: the next state is a pure function of (state, ctrl). Training
    # (batched rollout) and the game (sequential mj_step) then agree exactly.
    ET.SubElement(option, "flag", warmstart="disable")

    visual = ET.SubElement(root, "visual")
    ET.SubElement(visual, "global", offwidth="1280", offheight="720")
    ET.SubElement(visual, "headlight", ambient="0.45 0.45 0.45", diffuse="0.6 0.6 0.6")

    default = ET.SubElement(root, "default")
    ET.SubElement(default, "geom", condim="3", solref="0.008 1")

    asset = ET.SubElement(root, "asset")
    ET.SubElement(asset, "texture", name="grid", type="2d", builtin="checker", width="256",
                  height="256", rgb1="0.86 0.84 0.80", rgb2="0.78 0.76 0.72")
    ET.SubElement(asset, "material", name="grid", texture="grid", texrepeat="4 4",
                  texuniform="true", reflectance="0.05")

    world = ET.SubElement(root, "worldbody")
    ET.SubElement(world, "light", pos="0 0 3", dir="0.2 0.2 -1", diffuse="0.5 0.5 0.5")
    ET.SubElement(world, "geom", name="floor", type="plane", size="0 0 0.05", material="grid",
                  friction=_f([FLOOR_FRICTION, 0.005, 0.0001]))
    for m in markers or []:
        ET.SubElement(world, "geom", contype="0", conaffinity="0", **m)

    spawn_z = body["train"]["spawn_height"]
    # "self_collision" false (default) -> the machine's parts pass through each other but still hit
    # the floor: machine geoms are contype 2 / conaffinity 1, the floor stays 1 / 1, and
    # MuJoCo makes a contact only if (type1 & affinity2) or (type2 & affinity1) is non-zero.
    self_col = body.get("self_collision", False)  # default: parts pass through each other
    elems: dict[str, ET.Element] = {}
    for part in _ordered_parts(body):
        parent = part.get("parent")
        if parent is None:
            pos = [0.0, 0.0, spawn_z]
            el = ET.SubElement(world, "body", name=part["name"], pos=_f(pos))
            ET.SubElement(el, "freejoint", name="root")
        else:
            el = ET.SubElement(elems[parent], "body", name=part["name"], pos=_f(part["pos"]))
        elems[part["name"]] = el
        for j in part.get("joints", []):
            ET.SubElement(el, "joint", name=j["name"], type=j["type"], axis=_f(j["axis"]),
                          pos=_f(j.get("pos", [0, 0, 0])), range=_f(_joint_range(j)),
                          armature=str(j.get("armature", DEFAULT_ARMATURE)),
                          damping=str(j.get("damping", 0.0)))
        for i, g in enumerate(part["geoms"]):
            attrs = {
                "name": f"{part['name']}_{i}",
                "type": g["type"],
                "size": _f(g["size"]),
                "mass": str(g["mass"]),
                "friction": _f([MATERIALS[g.get("material", "plastic")], 0.005, 0.0001]),
                "rgba": _f(g.get("rgba", [0.7, 0.7, 0.7, 1])),
            }
            if g.get("collide", True) is False:  # mass only (e.g. the ballast): no contacts
                attrs["contype"] = "0"
                attrs["conaffinity"] = "0"
            elif not self_col:
                attrs["contype"] = "2"
                attrs["conaffinity"] = "1"
            if "fromto" in g:
                attrs["fromto"] = _f(g["fromto"])
            else:
                attrs["pos"] = _f(g.get("pos", [0, 0, 0]))
                if "euler" in g:
                    attrs["euler"] = _f(math.radians(a) for a in g["euler"])
            ET.SubElement(el, "geom", **attrs)

    actuator = ET.SubElement(root, "actuator")
    for j in joints_of(body):
        lo, hi = _joint_range(j)
        ET.SubElement(actuator, "position", name=j["name"], joint=j["name"], kp=str(j["kp"]),
                      kv=str(j.get("kv", 0.0)), ctrlrange=_f([lo, hi]),
                      forcerange=_f([-j["max_force"], j["max_force"]]))
    return ET.tostring(root, encoding="unicode")
