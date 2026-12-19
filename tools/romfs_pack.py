#!/usr/bin/env python3
"""The RomFS image the runtime reads, built from an unpacked RomFS folder.

    python tools/romfs_pack.py --romfs <folder> --out <folder> [--align 512]

Why this exists: a BotW (or any) dump may arrive as an unpacked folder tree (exefs/, romfs/ with ~41k files),
not as a packaged image. The HarmonyOS runtime only reads one `romfs.bin` plus a `runtime-index.bin`
(runtime/romfs.c: 'TOTKRFS1'), so an unpacked tree is packed here instead of being rejected at import.

The formats are the ones the runtime and totk-android's scripts/prepare_romfs_backend.py already use, unchanged:

    runtime-index.bin
        0x00  'TOTKRFS1'
        0x08  u64 file_count
        0x10  u64 strings_offset (= 24 + file_count * 24)
        0x18  file_count * { u64 offset, u64 size, u32 name_offset, u32 name_bytes }   (path sorted, strcmp order)
        ...   paths, each NUL terminated; name_offset is relative to strings_offset

    romfs.bin
        every file's bytes, in path order, each starting at a --align boundary.
        Nothing in the runtime needs the alignment (reads are pread/memcpy), but 0x200 is the Switch
        RomFS alignment and keeps any later DMA/host-import path honest.

Nothing of the game leaves this tool: it only reads the folder given and writes into --out.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
import time
from pathlib import Path

MAGIC = b"TOTKRFS1"
# junk that a Windows/macOS copy adds, never part of a RomFS
JUNK = {".DS_Store", "Thumbs.db", "desktop.ini"}


def entries(root: Path):
    """(relative posix path, absolute path, size) for every regular file, in strcmp order.

    strcmp order is byte order of the NUL-terminated name: sorting the encoded bytes is exactly what the
    runtime's binary search and its sorted-paths assertion expect. Closes over symlinks (refused, not followed:
    a RomFS has none, and following one would silently duplicate or escape the tree)."""
    out, skipped = [], []
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames.sort()
        for name in sorted(filenames):
            p = Path(dirpath) / name
            rel = p.relative_to(root).as_posix()
            try:
                st = p.lstat()
            except OSError as e:
                raise SystemExit(f"cannot stat {p}: {e}")
            if os.path.islink(p):
                raise SystemExit(f"symbolic link in the RomFS folder: {rel} (a RomFS has plain files only)")
            if name in JUNK or name.startswith("._"):
                skipped.append(rel)
                continue
            if not os.path.isfile(p):
                continue
            out.append((rel, p, st.st_size))
    out.sort(key=lambda e: e[0].encode("utf-8"))
    return out, skipped


def pack(root: Path, out: Path, align: int) -> dict:
    files, skipped = entries(root)
    if not files:
        raise SystemExit(f"no files under {root}")
    out.mkdir(parents=True, exist_ok=True)
    image, index = out / "romfs.bin", out / "runtime-index.bin"
    for stale in (image, index, out / "romfs.bin.part", out / "runtime-index.bin.part"):
        if stale.exists():
            stale.unlink()

    sha = hashlib.sha256()
    rows = bytearray()
    strings = bytearray()
    total = 0
    part = image.with_name(image.name + ".part")
    t0 = time.time()
    last = 0.0
    with open(part, "wb", buffering=1 << 20) as g:
        for i, (rel, p, size) in enumerate(files):
            pad = (-total) % align
            if pad:
                g.write(b"\0" * pad)
                sha.update(b"\0" * pad)
                total += pad
            offset = total
            with open(p, "rb", buffering=1 << 20) as f:
                while True:
                    b = f.read(8 << 20)
                    if not b:
                        break
                    g.write(b)
                    sha.update(b)
                    total += len(b)
                if total - offset != size:
                    raise SystemExit(f"{rel} changed size while packing ({size} -> {total - offset})")
            nb = rel.encode("utf-8") + b"\0"
            rows += struct.pack("<QQII", offset, size, len(strings), len(nb))
            strings += nb
            if time.time() - last > 1.0:
                last = time.time()
                print(f"\r  packed {i + 1:,}/{len(files):,} files  {total / 2**30:.2f} GiB", end="", file=sys.stderr)
        g.flush()
        os.fsync(g.fileno())
    print(file=sys.stderr)
    os.replace(part, image)

    blob = MAGIC + struct.pack("<QQ", len(files), 24 + len(rows)) + bytes(rows) + bytes(strings)
    ip = index.with_name(index.name + ".part")
    ip.write_bytes(blob)
    os.replace(ip, index)

    # the runtime's own startup assertions, run here so a bad pack fails on the PC, not on the phone
    assert blob[:8] == MAGIC and len(files) < 1_000_000
    assert struct.unpack_from("<Q", blob, 16)[0] == 24 + len(files) * 24
    prev = None
    for i in range(len(files)):
        off, size, noff, nlen = struct.unpack_from("<QQII", blob, 24 + i * 24)
        assert off + size <= total, (i, "file bounds")
        name = blob[24 + len(rows) + noff: 24 + len(rows) + noff + nlen]
        assert name.endswith(b"\0") and b"\0" not in name[:-1], (i, "name")
        assert prev is None or prev < name, (i, "sorted paths")
        prev = name

    img_sha = sha.hexdigest()
    report = {
        "romfs": str(root), "out": str(out), "files": len(files), "bytes": total,
        "align": align, "image_sha256": img_sha, "index_sha256": hashlib.sha256(blob).hexdigest(),
        "index_bytes": len(blob), "skipped_junk": skipped[:20], "skipped_junk_count": len(skipped),
        "seconds": round(time.time() - t0, 1),
    }
    (out / "romfs-config.txt").write_text(
        f"ROMFS_IMAGE_SIZE {total}\nROMFS_IMAGE_SHA256 {img_sha}\n"
        f"ROMFS_INDEX_SHA256 {report['index_sha256']}\n", encoding="ascii")
    (out / "pack-report.json").write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--romfs", type=Path, required=True, help="the unpacked romfs folder (the one holding System/, Pack/, ...)")
    ap.add_argument("--out", type=Path, required=True, help="where romfs.bin, runtime-index.bin and romfs-config.txt go")
    ap.add_argument("--align", type=int, default=0x200, help="per-file alignment in romfs.bin (default 512)")
    a = ap.parse_args()
    if a.align < 1 or a.align & (a.align - 1):
        ap.error("--align must be a power of two")
    if not (a.romfs / "System").is_dir() and not any(a.romfs.iterdir()):
        ap.error(f"{a.romfs} does not look like a romfs folder")
    r = pack(a.romfs.resolve(), a.out.resolve(), a.align)
    print(json.dumps(r, ensure_ascii=False, indent=1))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
