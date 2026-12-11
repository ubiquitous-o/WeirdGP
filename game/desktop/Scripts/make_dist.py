"""Put what the sidecar needs into a packaged build, so it runs without uv or ../lab.

    uv run --project ../../lab python Scripts/make_dist.py <packaged project dir> [--all-modes] [--zip <file.zip>]

<packaged project dir> is the folder with Content/ and Binaries/ in a packaged build
(e.g. Dist/Windows/WeirdGP). Adds:

  Runtime/python/   the lab's own CPython (uv's standalone build, which runs from any folder)
                    without tests / Tk / headers, plus numpy and mujoco in Lib/site-packages
  Runtime/lab/      wgp/ (only what the sidecar imports: no torch), machines/*.json + *.glb,
                    runs/<run>/policy.npz
  Runtime/dist.txt  settings for players (WgpDist in WgpTypes.h): Xbox pad layout, and
                    watch-only menus unless --all-modes
  Sim/wgp_server.py
  CREDITS.md, licenses/, .itch.toml (itch.io app manifest: play WeirdGP.exe, VC++ runtime)

--zip writes the file to upload: the build without .pdb debug symbols.

Nothing is downloaded: everything is copied from this machine's lab environment.
"""
from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

GAME = Path(__file__).resolve().parent.parent
LAB = GAME.parent.parent / "lab"
SITE = LAB / ".venv" / "Lib" / "site-packages"

# Standard-library folders the sidecar never touches.
STDLIB_SKIP = {"test", "tkinter", "idlelib", "turtledemo", "ensurepip", "lib2to3", "venv",
               "site-packages", "__pycache__", "pydoc_data", "unittest"}
PY_SKIP = {"tcl", "include", "libs", "Scripts"}
# mujoco: the viewer app, docs and tests are not needed to step a model.
MUJOCO_SKIP = {"studio", "doc", "testdata", "__pycache__", "mjx", "include"}
WGP_FILES = ["__init__.py", "body.py", "env.py", "arcade.py", "policy_np.py", "runs.py"]


def copytree(src: Path, dst: Path, skip: set[str]) -> None:
    shutil.copytree(src, dst, ignore=lambda d, names: [n for n in names if n in skip or n.endswith(".pyc")],
                    dirs_exist_ok=True)


def size_mb(p: Path) -> float:
    return sum(f.stat().st_size for f in p.rglob("*") if f.is_file()) / 1e6


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("target", type=Path)
    ap.add_argument("--zip", type=Path, help="also write the upload zip here (no .pdb)")
    ap.add_argument("--all-modes", action="store_true", help="leave the arcade modes selectable")
    a = ap.parse_args()
    target = a.target.resolve()
    if not (target / "Content").is_dir():
        sys.exit(f"{target} does not look like a packaged project (no Content/)")

    rt = target / "Runtime"
    if rt.exists():
        shutil.rmtree(rt)

    # Python: the interpreter the lab's venv is built on (pyvenv.cfg "home").
    home = None
    for line in (LAB / ".venv" / "pyvenv.cfg").read_text(encoding="utf-8").splitlines():
        if line.startswith("home"):
            home = Path(line.split("=", 1)[1].strip())
    if not home or not (home / "python.exe").is_file():
        sys.exit("could not find the lab's Python (lab/.venv/pyvenv.cfg home)")
    py = rt / "python"
    py.mkdir(parents=True)
    for item in home.iterdir():
        if item.name in PY_SKIP:
            continue
        if item.name == "Lib":
            copytree(item, py / "Lib", STDLIB_SKIP)
        elif item.is_dir():
            copytree(item, py / item.name, {"__pycache__"})
        else:
            shutil.copy2(item, py / item.name)
    sp = py / "Lib" / "site-packages"
    sp.mkdir(parents=True, exist_ok=True)
    copytree(SITE / "numpy", sp / "numpy", {"__pycache__", "tests", "testing", "f2py"})
    if (SITE / "numpy.libs").is_dir():
        copytree(SITE / "numpy.libs", sp / "numpy.libs", set())
    copytree(SITE / "mujoco", sp / "mujoco", MUJOCO_SKIP)
    for extra in a_extra():
        src = SITE / extra
        if src.is_dir():
            copytree(src, sp / extra, {"__pycache__", "tests"})
        elif src.is_file():
            shutil.copy2(src, sp / extra)

    # Lab files.
    lab = rt / "lab"
    (lab / "wgp").mkdir(parents=True)
    for f in WGP_FILES:
        shutil.copy2(LAB / "wgp" / f, lab / "wgp" / f)
    (lab / "machines").mkdir()
    for f in sorted((LAB / "machines").iterdir()):
        if f.is_file() and (f.suffix == ".glb" or (f.suffix == ".json" and not f.name.endswith(".garage.json"))):
            shutil.copy2(f, lab / "machines" / f.name)
    n_runs = 0
    for run in sorted((LAB / "runs").iterdir()):
        if run.is_dir() and not run.name.startswith("_") and (run / "policy.npz").is_file():
            (lab / "runs" / run.name).mkdir(parents=True)
            shutil.copy2(run / "policy.npz", lab / "runs" / run.name / "policy.npz")
            n_runs += 1

    (rt / "dist.txt").write_text(
        "# Settings of a distributed build (WgpDist in Source/WeirdGP/WgpTypes.h).\n"
        "PadLayout=Xbox\n" + ("" if a.all_modes else "WatchOnly=True\n"), encoding="utf-8")

    (target / "Sim").mkdir(exist_ok=True)
    shutil.copy2(GAME / "Sim" / "wgp_server.py", target / "Sim" / "wgp_server.py")

    # Credits and licenses, next to the game.
    root = target.parent
    shutil.copy2(GAME.parent.parent / "CREDITS.md", root / "CREDITS.md")
    lic = root / "licenses"
    lic.mkdir(exist_ok=True)
    shutil.copy2(home / "LICENSE.txt", lic / "Python-LICENSE.txt")
    for pkg in ("numpy", "mujoco"):
        for info in SITE.glob(f"{pkg}-*.dist-info"):
            for f in info.rglob("LICENSE*"):
                if f.is_file():
                    shutil.copy2(f, lic / f"{pkg}-{f.name}")
    for f in (GAME / "Content" / "Fonts").glob("*-OFL.txt"):
        shutil.copy2(f, lic / f.name)

    # itch.io app manifest: what to launch, and the Visual C++ runtime the engine needs.
    (root / ".itch.toml").write_text(
        '[[actions]]\nname = "play"\npath = "WeirdGP.exe"\n\n[[prereqs]]\nname = "vcredist-v14-x64"\n', encoding="utf-8")

    if a.zip:
        # The upload: everything but debug symbols and the packaging manifests.
        import zipfile
        skip = lambda f: f.suffix == ".pdb" or f.name.startswith("Manifest_")  # noqa: E731
        files = [f for f in sorted(root.rglob("*")) if f.is_file() and not skip(f)]
        out = a.zip.resolve()
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for f in files:
                z.write(f, f.relative_to(root).as_posix())
        raw = sum(f.stat().st_size for f in files) / 1e6
        print(f"zip: {len(files)} files, {raw:.0f} MB -> {out.stat().st_size / 1e6:.0f} MB {out}")

    print(f"Runtime/python {size_mb(py):.0f} MB, Runtime/lab {size_mb(lab):.0f} MB ({n_runs} runs), "
          f"whole build {size_mb(root):.0f} MB -> {root}")


def a_extra() -> list[str]:
    """Pure-Python packages `import mujoco` pulls in."""
    return ["glfw"]


if __name__ == "__main__":
    main()
