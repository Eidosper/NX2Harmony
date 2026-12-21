"""Borrow the player's cached game icon for one HAP build, then put the neutral placeholders back.

This mirrors what nx2h/backends/common.py does for the nx2h-driven HAP build: the backend keeps only neutral
placeholder pictures in version control; during a build the game icon (cached by NX2Harmony at
work/icons/<title id>.jpg, or extracted from the player's own game files) is written as app_icon.png (512x512 RGB,
the desktop/start-window icon) and game_icon.png (512x512 RGBA, the launcher/loading picture). The originals are
moved to prepared/totkrecomp/icon-stage and restored by the caller's finally block, or by the next run if a build
was interrupted.

Usage:
  py -3 hap_icon.py restore <root> <stage>
  py -3 hap_icon.py prepare <source image> <root> <stage>
"""
from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

from PIL import Image, ImageOps

IMAGES = (".png", ".jpg", ".jpeg", ".webp", ".bmp", ".svg")
TARGETS = (
    ("AppScope/resources/base/media", "app_icon", "app"),
    ("entry/src/main/resources/base/media", "game_icon", "game"),
)


def restore(root: Path, stage: Path) -> None:
    manifest = stage / "manifest.json"
    if not manifest.is_file():
        return
    data = json.loads(manifest.read_text(encoding="utf-8"))
    for rel in data.get("written", []):
        (root / rel).unlink(missing_ok=True)
    for rel in data.get("moved", []):
        kept = stage / "moved" / rel
        if kept.is_file():
            dst = root / rel
            dst.unlink(missing_ok=True)
            shutil.move(str(kept), str(dst))
    manifest.unlink()
    shutil.rmtree(stage / "moved", ignore_errors=True)
    print(f"HAP icon: neutral placeholders restored ({len(data.get('moved', []))} files)")


def prepare(src: Path, root: Path, stage: Path) -> None:
    restore(root, stage)
    if not src.is_file():
        raise SystemExit(f"icon source not found: {src}")
    with Image.open(src) as im:
        im.load()
        w, h = im.size
        # Keep the whole picture (no crop): scale to the system's 512 px app-icon slot with Lanczos.
        base = ImageOps.fit(im.convert("RGBA"), (512, 512), method=Image.Resampling.LANCZOS)
    app_img = base.convert("RGB")
    game_img = base.convert("RGBA")

    moved: list[str] = []
    written: list[str] = []
    moved_root = stage / "moved"
    moved_root.mkdir(parents=True, exist_ok=True)
    try:
        for folder, stem, role in TARGETS:
            d = root / folder
            d.mkdir(parents=True, exist_ok=True)
            for f in sorted(d.glob(stem + ".*")):
                if f.suffix.lower() not in IMAGES:
                    continue
                rel = f.relative_to(root).as_posix()
                dst = moved_root / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.move(str(f), str(dst))
                moved.append(rel)
            out = d / f"{stem}.png"
            written.append(out.relative_to(root).as_posix())
            (app_img if role == "app" else game_img).save(str(out), "PNG", optimize=True)
            if not out.is_file() or out.stat().st_size == 0:
                raise OSError(f"could not write {out}")
    except Exception:
        # Roll back immediately if anything went wrong halfway through.
        if moved or written:
            manifest = stage / "manifest.json"
            manifest.write_text(json.dumps({"moved": moved, "written": written}), encoding="utf-8")
            restore(root, stage)
        raise
    (stage / "manifest.json").write_text(json.dumps({"moved": moved, "written": written}), encoding="utf-8")
    print(f"HAP icon: {src.name} ({w}x{h}) -> app_icon.png 512x512 RGB, game_icon.png 512x512 RGBA")


def main(argv: list[str]) -> int:
    if len(argv) < 4:
        raise SystemExit(__doc__)
    cmd = argv[1]
    if cmd == "restore" and len(argv) == 4:
        restore(Path(argv[2]), Path(argv[3]))
    elif cmd == "prepare" and len(argv) == 5:
        prepare(Path(argv[2]), Path(argv[3]), Path(argv[4]))
    else:
        raise SystemExit(__doc__)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))