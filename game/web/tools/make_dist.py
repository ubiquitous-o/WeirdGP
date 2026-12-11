"""Collect what the browser version needs into dist/ and zip it for itch.io (HTML5 upload).

    uv run --project ../../lab python tools/make_dist.py

No bundler: starting from src/main.js it follows the imports (through index.html's import map)
and copies just those files, with index.html and public/. itch.io wants index.html at the
top of the zip, at most 1000 files, 500 MB unpacked and 200 MB a file; the sizes are printed.
"""
from __future__ import annotations

import json
import re
import shutil
import zipfile
from pathlib import Path

WEB = Path(__file__).resolve().parent.parent
DIST = WEB / "dist"
IMPORT = re.compile(r"""(?:\bfrom\s*|\bimport\s*\(?\s*)['"]([^'"]+)['"]""")


def main() -> None:
    html = (WEB / "index.html").read_text(encoding="utf-8")
    imap = json.loads(re.search(r'<script type="importmap">(.*?)</script>', html, re.S).group(1))["imports"]

    def resolve(spec: str, base: Path) -> Path | None:
        if spec.startswith("."):
            return (base.parent / spec).resolve()
        for key in sorted(imap, key=len, reverse=True):
            if spec == key or (key.endswith("/") and spec.startswith(key)):
                return (WEB / (imap[key] + spec[len(key):])).resolve()
        return None  # node built-ins inside "if node" branches

    seen: set[Path] = set()
    todo = [WEB / "src" / "main.js"]
    while todo:
        f = todo.pop()
        if f in seen or not f.is_file():
            continue
        seen.add(f)
        for spec in IMPORT.findall(f.read_text(encoding="utf-8", errors="replace")):
            dep = resolve(spec, f)
            if dep is not None and WEB in dep.parents:
                todo.append(dep)
    files = sorted(seen)
    files.append(WEB / "index.html")
    files += [f for f in (WEB / "node_modules" / "@mujoco" / "mujoco").glob("*.wasm")]  # loaded by mujoco.js at run time
    files += [f for f in (WEB / "public").rglob("*") if f.is_file()]

    if DIST.exists():
        shutil.rmtree(DIST)
    out = DIST / "weirdgp-web"
    total = 0
    biggest = (0, "")
    for f in files:
        rel = f.relative_to(WEB)
        (out / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(f, out / rel)
        size = f.stat().st_size
        total += size
        biggest = max(biggest, (size, rel.as_posix()))
    z = DIST / "weirdgp-web.zip"
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for f in files:
            zf.write(f, f.relative_to(WEB).as_posix())
    print(f"{len(files)} files (limit 1000), {total / 1e6:.1f} MB unpacked (limit 500), "
          f"largest {biggest[1]} {biggest[0] / 1e6:.1f} MB (limit 200), zip {z.stat().st_size / 1e6:.1f} MB")
    print(z)


if __name__ == "__main__":
    main()
