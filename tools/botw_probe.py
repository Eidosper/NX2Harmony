#!/usr/bin/env python3
"""Health check of an unpacked Switch game folder, before any porting work touches it.

    python tools/botw_probe.py --game "<...>/extracted" [--json report.json]

Reads (never writes into the game folder):
  * exefs/: each module's build id (NSO header 0x40), size and SHA-256
  * romfs/: file count, bytes, top-level spread, System/Version.txt
  * every SARC inside romfs/Pack/: entry count, .sbfsha entries, Yaz0 size, 'BNSH' program count
  * aoc1/ aoc2/: presence and their own System/Version.txt

Why the build ids first: a port reuses the sdk/subsdk0/rtld rule sets only when those modules are byte-identical to
the ones those rule sets were made for. One wrong id invalidates the plan, so it is the first thing printed.

The 'BNSH' count is a byte scan of the decompressed container, i.e. a lower bound on the shader programs (a program
whose payload happens to contain the letters would add one). The authoritative number comes from the seed builder,
which parses each program's variant table; this is the cheap check that the container, Yaz0 and SARC layers are
understood at all before anything else is built on them.
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import os
import struct
import sys
from pathlib import Path

# Build ids seen in the 1.9.0 dump this port targets (subsdk0/sdk/rtld are shared with TOTK 1.4.3: same files).
KNOWN = {
    "1.9.0": {
        "main": "cd57b23fa4bbad65803d9788c01821ee",
        "sdk": "574284b40c06cf1821a44857939083be",
        "subsdk0": "f39f4c431234c72eb520cfdd1001bbcf",
        "rtld": "263c3426d28af8d8cce29a9d2da8ff0f",
    },
}
MODULES = ("main", "sdk", "subsdk0", "rtld", "rtld.nso", "sdk.nso", "subsdk0.nso")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(8 << 20), b""):
            h.update(b)
    return h.hexdigest()


def nso_header(p: Path) -> dict:
    with open(p, "rb") as f:
        head = f.read(0x100)
    if len(head) < 0x60:
        return {"magic": head[:4].decode("latin-1"), "error": "short header"}
    text_off = struct.unpack_from("<I", head, 0x10)[0]
    return {
        "magic": head[:4].decode("latin-1"),
        "version": struct.unpack_from("<I", head, 4)[0],
        "flags": struct.unpack_from("<I", head, 0x0C)[0],
        "build_id": head[0x40:0x60].hex(),   # NSO0: 0x20 bytes; the first 0x10 is what the tools print
        "text_file_off": text_off,
    }


def yaz0(src: bytes) -> bytes:
    """Yaz0 (the only compression in these containers). Same bit-loop decoder the seed builder uses."""
    if src[:4] != b"Yaz0":
        return src
    size = struct.unpack_from(">I", src, 4)[0]
    out = bytearray()
    i, n = 16, len(src)
    while len(out) < size:
        if i >= n:
            break
        code = src[i]
        i += 1
        for bit in (0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01):
            if len(out) >= size or i >= n:
                break
            if code & bit:
                out.append(src[i])
                i += 1
            else:
                if i + 1 >= n:
                    break
                b = (src[i] << 8) | src[i + 1]
                i += 2
                dist = (b & 0x0FFF) + 1
                ln = b >> 12
                if ln == 0:
                    if i >= n:
                        break
                    ln = src[i] + 0x12
                    i += 1
                else:
                    ln += 2
                if dist > len(out):
                    return bytes(out)
                start = len(out) - dist
                for k in range(ln):
                    if start + k >= len(out):
                        break
                    out.append(out[start + k])
    return bytes(out)


def sarc_entries(d: bytes) -> list | None:
    """name, offset, size for every SARC entry, or None when d is not a SARC."""
    if len(d) < 0x20 or d[:4] != b"SARC":
        return None
    data_off = struct.unpack_from("<I", d, 0x0C)[0]
    if d[0x14:0x18] != b"SFAT":
        return None
    n = struct.unpack_from("<H", d, 0x1A)[0]
    node, fn = 0x20, 0x20 + n * 0x10
    if d[fn:fn + 4] != b"SFNT":
        return None
    st = fn + 8
    out = []
    for i in range(n):
        _h, attr, s, e = struct.unpack_from("<IIII", d, node + i * 0x10)
        noff = (attr & 0xFFFFFF) * 4
        end = d.find(b"\0", st + noff)
        if end < 0:
            continue
        out.append((d[st + noff:end].decode("utf-8", "replace"), data_off + s, e - s))
    return out


def census(root: Path) -> dict:
    top = collections.Counter()
    total = size = 0
    ext = collections.Counter()
    packs = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for f in sorted(filenames):
            p = Path(dirpath) / f
            try:
                st = p.stat()
            except OSError:
                continue
            total += 1
            size += st.st_size
            rel = p.relative_to(root).as_posix()
            top[rel.split("/")[0] if "/" in rel else "(root)"] += 1
            ext[p.suffix.lower()] += 1
            if p.suffix.lower() == ".pack":
                packs.append((rel, st.st_size))
    return {"files": total, "bytes": size, "top": dict(top.most_common(12)),
            "ext": dict(ext.most_common(10)), "packs": sorted(packs, key=lambda x: -x[1])}


def shaders(romfs: Path, packs: list) -> dict:
    rows, bnshes, fshes, unknown = [], 0, 0, []
    for rel, _size in packs:
        p = romfs / rel
        try:
            d = p.read_bytes()
        except OSError:
            continue
        entries = sarc_entries(d)
        if entries is None:
            unknown.append(rel)
            continue
        sb = [(n, o, s) for n, o, s in entries if n.lower().endswith(".sbfsha")]
        if not sb:
            continue
        for name, off, sz in sb:
            blob = yaz0(d[off:off + sz])
            c = blob.count(b"BNSH")
            f = blob.count(b"FSHA") + blob.count(b"BFSHA")
            bnshes += c
            fshes += f
            rows.append({"pack": rel, "entry": name, "stored": sz, "yaz0": blob[:4] == b"Yaz0" or True,
                         "bytes": len(blob), "bnhs_scan": c, "fsha_scan": f})
    return {"pack_count": len(packs), "sbfsha": len(rows), "bnhs_scan_total": bnshes, "fsha_scan_total": fshes,
            "rows": rows, "non_sarc": unknown}


def aoc(base: Path) -> dict:
    out = {}
    for name in ("aoc1", "aoc2"):
        d = base / name
        if not d.is_dir():
            continue
        v = d / "System" / "Version.txt"
        n = sum(len(f) for _, _, f in os.walk(d))
        out[name] = {"files": n, "version": v.read_text(errors="replace").strip() if v.is_file() else None}
    return out


def probe(base: Path) -> dict:
    report: dict = {"game": str(base), "exists": base.is_dir()}
    exefs = base / "exefs"
    mods = {}
    for d in (exefs, base):
        if not d.is_dir():
            continue
        for f in sorted(d.iterdir()):
            if f.is_file() and (f.name in MODULES or f.suffix == ".nso"):
                key = f.stem
                if key in mods:
                    continue
                mods[key] = dict(nso_header(f), bytes=f.stat().st_size, sha256=sha256(f))
    report["modules"] = mods
    report["build_ids"] = {k: v.get("build_id", "")[:32] for k, v in mods.items()}

    romfs = base / "romfs"
    if romfs.is_dir():
        report["romfs"] = census(romfs)
        v = romfs / "System" / "Version.txt"
        report["romfs"]["version"] = v.read_text(errors="replace").strip() if v.is_file() else None
        report["shaders"] = shaders(romfs, [(r, s) for r, s in report["romfs"]["packs"]])
    report["aoc"] = aoc(base)

    # the one decision the whole plan hangs on
    ids = report["build_ids"]
    verdict, notes = "unknown", []
    for ver, want in KNOWN.items():
        hit = [m for m, b in want.items() if ids.get(m) == b]
        if len(hit) == len(want):
            verdict = ver
            break
        if hit:
            notes.append({"version": ver, "matched": hit,
                          "mismatched": {m: ids.get(m) for m in want if m not in hit}})
    report["version"] = verdict
    report["version_notes"] = notes
    if not notes and verdict == "unknown":
        report["version_notes"] = [{"expected_any": KNOWN, "got": ids}]
    return report


def summarize(r: dict) -> str:
    L = [f"game folder   {r['game']}"]
    L.append(f"version       {r['version']}" + ("" if r["version"] != "unknown" else "  (build ids match no known set)"))
    L.append("")
    L.append(f"{'module':10s} {'build id':34s} {'size':>12s}  sha256")
    for m, v in r["modules"].items():
        L.append(f"{m:10s} {str(v.get('build_id'))[:32]:34s} {v['bytes']:>12,}  {v['sha256'][:16]}")
    for note in r["version_notes"]:
        if "mismatched" in note:
            L.append(f"  ! {note['version']}: {', '.join(note['matched'])} match, "
                     + ", ".join(f"{k}={v}" for k, v in note["mismatched"].items()) + " do not")
        elif "got" in note:
            L.append(f"  ! no known set: {note['got']}")
    if "romfs" in r:
        f = r["romfs"]
        L += ["", f"romfs         {f['files']:,} files, {f['bytes'] / 2**30:.2f} GiB, Version.txt={f['version']}"]
        L.append("  " + ", ".join(f"{k} {v:,}" for k, v in list(f["top"].items())[:8]))
        s = r["shaders"]
        L.append(f"  SARC packs {s['pack_count']}, .sbfsha {s['sbfsha']}, "
                 f"BNSH scan {s['bnhs_scan_total']:,}, FSHA scan {s['fsha_scan_total']:,}"
                 + (f", not SARC: {', '.join(s['non_sarc'])}" if s["non_sarc"] else ""))
        for row in sorted(s["rows"], key=lambda x: -x["bnhs_scan"])[:4]:
            L.append(f"    {row['entry'].split('/')[-1]:40s} {row['bytes']:>11,} B  BNSH×{row['bnhs_scan']}")
    if r["aoc"]:
        L.append("")
        for k, v in r["aoc"].items():
            L.append(f"{k:13s} {v['files']:,} files, Version.txt={v['version']}")
    return "\n".join(L)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", type=Path, required=True, help="the extracted folder holding exefs/ and romfs/")
    ap.add_argument("--json", type=Path, help="also write the report here")
    a = ap.parse_args()
    base = a.game.resolve()
    if not base.is_dir():
        ap.error(f"not a folder: {base}")
    r = probe(base)
    print(summarize(r))
    if a.json:
        a.json.parent.mkdir(parents=True, exist_ok=True)
        a.json.write_text(json.dumps(r, ensure_ascii=False, indent=1), encoding="utf-8")
        print(f"\nreport written to {a.json}")
    return 0 if r["version"] != "unknown" else 2


if __name__ == "__main__":
    raise SystemExit(main())
