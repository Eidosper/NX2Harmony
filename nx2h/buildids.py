"""Which (game, version) an unpacked folder is, from the build id in exefs/main.

An extracted dump has no filename to read a title id or a version from: the folder is just exefs/, romfs/, aoc1/.
The one identifier that cannot be renamed is the NSO build id at 0x40 of each module, so a folder is recognised by
its main module here. Only the games this repository adapts are listed: a build id that is not listed is reported
as unknown rather than guessed, because every patch in a backend is tied to one exact build.
"""
from __future__ import annotations

import struct
from pathlib import Path

# build id (NSO0 0x40, 32 hex) -> (title id, update version as scan.py spells it, game name)
MAIN_BUILD_IDS = {
    "cd57b23fa4bbad65803d9788c01821ee": ("01007EF00011E000", "v1114112", "塞尔达传说 旷野之息"),
    "277178b7dba1b6d4949a84778d4abc58": ("0100F2C0115B6000", "v720896", "塞尔达传说 王国之泪"),
}


def main_build_id(exefs: Path) -> str:
    """The 32 hex build id of <exefs>/main, '' when it cannot be read."""
    p = exefs / "main" if exefs.is_dir() else exefs
    try:
        with open(p, "rb") as f:
            head = f.read(0x60)
    except OSError:
        return ""
    if len(head) < 0x60 or head[:4] != b"NSO0":
        return ""
    return head[0x40:0x60].hex()[:32]


def identify(exefs: Path):
    """(title id, version, name) of the game in this exefs folder, or None."""
    return MAIN_BUILD_IDS.get(main_build_id(exefs))


def looks_extracted(folder: Path) -> bool:
    """An extracted game folder: exefs/main plus a romfs folder (the two the pipeline needs)."""
    return (folder / "exefs" / "main").is_file() and (folder / "romfs").is_dir()


def version_file(folder: Path):
    """romfs/System/Version.txt as written ('1.9.0'), or None: a cheap cross-check of the build id."""
    try:
        return (folder / "romfs" / "System" / "Version.txt").read_text(errors="replace").strip() or None
    except OSError:
        return None


def nso_header(p: Path) -> dict:
    """magic / flags / build id / text offset of one NSO, for diagnostics (tools/botw_probe.py)."""
    try:
        with open(p, "rb") as f:
            head = f.read(0x60)
    except OSError:
        return {}
    if len(head) < 0x60:
        return {}
    return {"magic": head[:4].decode("latin-1"), "flags": struct.unpack_from("<I", head, 0x0C)[0],
            "build_id": head[0x40:0x60].hex(), "text_file_off": struct.unpack_from("<I", head, 0x10)[0]}
