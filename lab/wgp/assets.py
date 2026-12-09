"""Fetch CC0 models from Poly Haven into lab/assets/<id>/ (git-ignored).

    uv run python -m wgp.assets classic_laptop vintage_stapler ...
    uv run python -m wgp.assets --list

Each asset gets the 1k glTF (gltf + bin + textures) and source.json with the
author / license / URL, which is what docs/models.md asks us to record per model.
"""
from __future__ import annotations

import argparse
import json
import urllib.request
from pathlib import Path

ASSETS_DIR = Path(__file__).resolve().parent.parent / "assets"
API = "https://api.polyhaven.com"
UA = {"User-Agent": "WeirdGP-lab/0.1"}


def _get(url: str) -> bytes:
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
        return r.read()


def _safe(rel: str) -> Path:
    p = Path(rel)
    if p.is_absolute() or ".." in p.parts:
        raise ValueError(f"unsafe path in asset listing: {rel}")
    return p


def fetch(asset_id: str, res: str = "1k") -> Path:
    info = json.loads(_get(f"{API}/info/{asset_id}"))
    files = json.loads(_get(f"{API}/files/{asset_id}"))
    gl = files["gltf"][res]["gltf"]
    out = ASSETS_DIR / asset_id
    out.mkdir(parents=True, exist_ok=True)
    todo = {Path(gl["url"]).name: gl["url"]}
    todo.update({rel: v["url"] for rel, v in gl.get("include", {}).items()})
    for rel, url in todo.items():
        dst = out / _safe(rel)
        if dst.exists():
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(_get(url))
    source = {
        "id": asset_id,
        "name": info.get("name", asset_id),
        "authors": list(info.get("authors", {}).keys()),
        "license": "CC0",
        "url": f"https://polyhaven.com/a/{asset_id}",
        "gltf": Path(gl["url"]).name,
        "resolution": res,
    }
    (out / "source.json").write_text(json.dumps(source, indent=2, ensure_ascii=False))
    return out


def list_assets() -> list[dict]:
    out = []
    for d in sorted(ASSETS_DIR.glob("*/source.json")):
        out.append(json.loads(d.read_text()))
    return out


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("ids", nargs="*")
    ap.add_argument("--res", default="1k")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    if args.list:
        for a in list_assets():
            print(f"{a['id']:28s} {a['gltf']}  by {', '.join(a['authors'])}")
        return
    for i in args.ids:
        p = fetch(i, args.res)
        size = sum(f.stat().st_size for f in p.rglob("*") if f.is_file())
        print(f"{i:28s} {size / 1e6:6.1f} MB  -> {p}")


if __name__ == "__main__":
    main()
