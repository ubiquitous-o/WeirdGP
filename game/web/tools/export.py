"""Write what the browser needs to run a machine: lab/runs/<run>/policy.npz + the machine's
body.json -> web/public/data/<machine>.json (MJCF, policy weights, a few constants) and a
reference trajectory from the Python runtime, which tools/compare.mjs checks the browser
runtime (src/sim.js) against.

    uv run --project ../../lab python tools/export.py [run ...]

With no arguments: the newest steer run of every machine that has one.
"""
from __future__ import annotations

import io
import json
import math
import struct
import sys
from pathlib import Path

import mujoco
import numpy as np

WEB = Path(__file__).resolve().parent.parent
LAB = WEB.parent.parent / "lab"
sys.path.insert(0, str(LAB))

from wgp.arcade import Runner, policy_meta  # noqa: E402
from wgp.body import DECIMATION, TIMESTEP, build_mjcf  # noqa: E402
from wgp.policy_np import NumpyPolicy  # noqa: E402

# Screen names, as game/Source/WeirdGP/WgpTypes.h WgpDisplayName: English, Japanese, epithet.
NAMES = {
    "ph_laptop": ("LAPTOP", "ラップトップ", "折りたたみの頭脳派"),
    "ph_ladder": ("LADDER", "脚立", "ラダーマッチの申し子"),
    "ph_cabinet": ("CABINET", "キャビネット", "歩く鉄壁"),
    "ph_stapler": ("STAPLER", "ホッチキス", "綴じ込みの狂犬"),
    "ph_desk": ("DESK", "事務机", "デスクワークの帝王"),
    "ph_toolchest": ("TOOL CHEST", "工具チェスト", "凶器持ち込みの巨漢"),
    "ph_stove": ("STOVE", "電気コンロ", "灼熱の鉄板魔人"),
    "ph_patio": ("PATIO SET", "ガーデンチェア", "庭先のタッグチーム"),
    "ph_toolbox": ("TOOLBOX", "工具箱", "ガテン系の暴れ箱"),
    "ph_vice": ("VICE", "万力", "締め技の鬼"),
    "ph_register": ("REGISTER", "レジスター", "チャリンと鳴る守銭奴"),
    "ph_lighter": ("LIGHTER", "ライター", "火付け役の小悪魔"),
    "ph_microscope": ("MICROSCOPE", "顕微鏡", "千倍の眼力"),
    "ph_binoculars": ("BINOCULARS", "双眼鏡", "双眼の狙撃手"),
    "ph_wrench": ("WRENCH", "モンキーレンチ", "関節締めの名工"),
    "ph_pliers": ("PLIERS", "ペンチ", "噛みつき魔"),
    "ph_tgpliers": ("GROOVE PLIERS", "プライヤー", "万能アゴの喧嘩屋"),
    "sf_ender3": ("3D PRINTER", "3Dプリンター", "一層ずつ這い上がる男"),
    "sf_form3": ("FORM 3", "光造形プリンター", "紫外線の申し子"),
    "sf_scissors": ("SCISSORS", "ハサミ", "ハサミ固めの切り裂き魔"),
    "sf_turntable": ("TURNTABLE", "ターンテーブル", "回転地獄のDJ"),
}
REF_STEPS = 500  # 10 s


TEX_MAX = 1024  # px; textures are most of a model's size (sf_scissors: 88 MB of PNG)


def copy_assets() -> None:
    """The desktop game's fonts, textures and sound, as the web version uses them (music as
    m4a and effects as mp3 where there is one: the wav masters are ten times the size)."""
    import shutil

    desk = WEB.parent / "desktop"
    for sub, files in (
        ("fonts", sorted((desk / "Content" / "Fonts").glob("*.ttf")) + sorted((desk / "Content" / "Fonts").glob("*-OFL.txt"))),
        ("textures", [desk / "Content" / "Textures" / n for n in ("billboards.png", "gate_weirdgp.png")]),
        ("audio", [desk / "Audio" / n for n in ("bgm_menu.m4a", "bgm_race.m4a", "se_cursor.mp3", "se_confirm.mp3", "se_count.wav",
                                                 "se_go.wav", "se_intro_a.mp3", "se_intro_b.mp3", "se_cheer_a.mp3", "se_cheer_b.mp3")]),
    ):
        out = WEB / "public" / sub
        out.mkdir(parents=True, exist_ok=True)
        for f in files:
            shutil.copyfile(f, out / f.name)


def shrink_glb(src: Path, dst: Path) -> None:
    """Copy a machine's glb with its textures scaled to TEX_MAX and re-encoded (JPEG, or
    PNG when the image has transparency). Geometry and everything else is untouched."""
    from PIL import Image

    raw = src.read_bytes()
    jlen = struct.unpack("<I", raw[12:16])[0]
    gltf = json.loads(raw[20:20 + jlen])
    bin0 = raw[20 + jlen + 8:]
    views = gltf.get("bufferViews", [])
    # A skin left over from the source model that names nodes the glb no longer has (the
    # parts are rigid, one node each): three.js stops on it, so it goes.
    nodes = gltf.get("nodes", [])
    if any(j >= len(nodes) for sk in gltf.get("skins", []) for j in sk.get("joints", [])):
        gltf.pop("skins")
        for nd in nodes:
            nd.pop("skin", None)
    new = {}
    for img in gltf.get("images", []):
        if "bufferView" not in img:
            continue
        v = views[img["bufferView"]]
        data = bin0[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]]
        im = Image.open(io.BytesIO(data))
        im.load()
        alpha = im.mode in ("RGBA", "LA", "PA") and im.convert("RGBA").getextrema()[3][0] < 255
        if max(im.size) > TEX_MAX:
            k = TEX_MAX / max(im.size)
            im = im.resize((max(1, round(im.width * k)), max(1, round(im.height * k))), Image.LANCZOS)
        out = io.BytesIO()
        if alpha:
            im.convert("RGBA").save(out, "PNG", optimize=True)
            mime = "image/png"
        else:
            im.convert("RGB").save(out, "JPEG", quality=85)
            mime = "image/jpeg"
        if out.tell() < len(data):
            new[img["bufferView"]] = out.getvalue()
            img["mimeType"] = mime
    buf = bytearray()
    for i, v in enumerate(views):
        data = new.get(i) or bin0[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]]
        buf += b"\0" * (-len(buf) % 4)
        v["byteOffset"], v["byteLength"] = len(buf), len(data)
        buf += data
    buf += b"\0" * (-len(buf) % 4)
    gltf["buffers"][0]["byteLength"] = len(buf)
    js = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    js += b" " * (-len(js) % 4)
    total = 12 + 8 + len(js) + 8 + len(buf)
    dst.write_bytes(b"glTF" + struct.pack("<II", 2, total) + struct.pack("<I", len(js)) + b"JSON" + js
                    + struct.pack("<I", len(buf)) + b"BIN\0" + bytes(buf))


def newest_steer(machine: str) -> str:
    runs = sorted(p.name for p in (LAB / "runs").iterdir()
                  if p.name.endswith(f"_steer_{machine}") and (p / "policy.npz").is_file())
    if not runs:
        sys.exit(f"no steer run for {machine}")
    return runs[-1]


def export(run: str) -> dict:
    path = LAB / "runs" / run / "policy.npz"
    meta = policy_meta(str(path))
    machine = meta.get("machine") or run.split("_steer_")[-1].split("_sprint_")[-1]
    body = json.loads((LAB / "machines" / f"{machine}.json").read_text(encoding="utf-8"))
    policy = NumpyPolicy(str(path))
    r = Runner(body, policy, str(path))
    if r.mode != "stoic":
        sys.exit(f"{run}: mode {r.mode} is not supported by the web prototype yet")

    # Reference: spawn at the origin facing +x (as wgp_server.place), flat out along +x.
    d = r.data
    yaw = r.spawn_yaw(0.0)
    mujoco.mj_resetData(r.model, d)
    d.qpos[0:2] = [0, 0]
    d.qpos[2] = r.spec.spawn_height
    d.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
    mujoco.mj_forward(r.model, d)
    r.reset_state()
    cmd = np.array([r.spec.speed_max, 0.0])
    ref = []
    for _ in range(REF_STEPS):
        r.step(cmd)
        ref.append([round(float(v), 6) for v in d.qpos[:7]])

    glb = LAB / "machines" / f"{machine}.glb"
    if glb.is_file():
        (WEB / "public" / "models").mkdir(parents=True, exist_ok=True)
        shrink_glb(glb, WEB / "public" / "models" / glb.name)
    out = {
        "run": run,
        # body names in MuJoCo order (index 0 is the world): the glb has one node per part
        "bodies": [mujoco.mj_id2name(r.model, mujoco.mjtObj.mjOBJ_BODY, b) for b in range(r.model.nbody)],
        "glb": f"public/models/{glb.name}" if glb.is_file() else None,
        # actuators that move a visible joint (not the ballast): the ones the intro dance flexes
        "show_mask": [0.0 if (mujoco.mj_id2name(r.model, mujoco.mjtObj.mjOBJ_ACTUATOR, i) or "").startswith("ballast") else 1.0
                      for i in range(r.model.nu)],
        "machine": machine,
        "name": NAMES.get(machine, (machine.upper(), machine, ""))[0],
        "name_ja": NAMES.get(machine, (machine.upper(), machine, ""))[1],
        "nick": NAMES.get(machine, (machine.upper(), machine, ""))[2],
        "body_length": float(body["train"]["body_length"]),
        "mass": float(r.mass),
        "joints": int(r.spec.nu),
        "mjcf": build_mjcf(body),
        "dt": TIMESTEP * DECIMATION,
        "decimation": DECIMATION,
        "speed_max": r.spec.speed_max,
        "spawn_height": r.spec.spawn_height,
        "drive": bool(r.drive),
        "drive_axis": [float(v) for v in r.spec.drive_axis],
        "up_axis": None if r.up_axis is None else [float(v) for v in r.up_axis],
        "clock": r.spec.clock,
        "spawn_yaw0": float(yaw),
        "policy": {
            "mean": [float(v) for v in np.ravel(policy.mean)],
            "std": [float(v) for v in np.ravel(policy.std)],
            "layers": [{"rows": int(w.shape[0]), "cols": int(w.shape[1]),
                        "w": [float(v) for v in w.ravel()], "b": [float(v) for v in b.ravel()]}
                       for w, b in policy.layers],
        },
        "ref": {"cmd": [float(cmd[0]), float(cmd[1])], "qpos": ref, "rollbacks": r.guard.events},
    }
    (WEB / "public" / "data" / f"{machine}.json").write_text(json.dumps(out, separators=(",", ":")), encoding="utf-8")
    end = ref[-1]
    print(f"{run}: obs {r.spec.obs_dim}, nu {r.spec.nu}, drive {r.drive}, clock {r.spec.clock}, "
          f"10 s -> x={end[0]:.3f} y={end[1]:.3f}, rollbacks {r.guard.events}"
          + (f", glb {glb.stat().st_size / 1e6:.1f} -> {(WEB / 'public' / 'models' / glb.name).stat().st_size / 1e6:.1f} MB" if glb.is_file() else ", no glb"))
    top = max(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(ref[::50], ref[50::50]))  # best 1 s
    return {k: out[k] for k in ("machine", "run", "name", "name_ja", "nick", "body_length", "mass", "joints")} | {
        "speed": round(top, 3), "ref_distance": round(math.hypot(end[0], end[1]), 3)}


def main() -> None:
    machines = sorted({p.name.split("_steer_")[1] for p in (LAB / "runs").iterdir()
                       if "_steer_" in p.name and (p / "policy.npz").is_file()})
    runs = sys.argv[1:] or [newest_steer(m) for m in machines]
    index = [export(r) for r in runs]
    copy_assets()
    (WEB / "public" / "data" / "index.json").write_text(json.dumps(index, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
