#!/usr/bin/env python3
"""Give this backend its own name in everything the player can see: the log lines' tag, the log file's name, and the
Vulkan application name. Run it after syncing any file from the upstream tree; it is idempotent (a second run changes
nothing).

What it deliberately does NOT rename, and why:

  TOTK_* environment variables   Several hundred uses across C and ArkTS, and TOTK_OHOS is a compile macro, not a name.
                                 They are the interface between the settings page and the runtime; renaming them means
                                 touching both sides in lockstep for no visible gain (the player never types one).
  libtotk_ohos.so, totk_ohos_start
                                 The NAPI module name is bound in module.json5 and in the ArkTS import, and the entry
                                 symbol is what that module calls. Renaming means rebuilding the whole packaging chain
                                 and, on a device that already has the app, a different library name to load.
  "totk-native" as argv[0]       runtime/game_slot.c matches a process by that prefix to tell "this game's process" from
                                 "another one queued on the same slot". Changing it would need an overlay copy of that
                                 file and a matching change there; it only shows up in `ps` and a usage string.
  DMSH_CHAIN "totk-native-v5-unverified"
                                 It keys the translated-shader cache. A new name invalidates every seed already built.
  runtime/game_patches_v143.c    Not compiled into this backend (build_ohos.py picks game_patches_botw.c), and it is
                                 the ToTK patch table; leaving its text alone keeps a direct diff against upstream.

So: log tag, log file name, Vulkan app name. Those are what a reader of the log or a screenshot sees.
"""
from __future__ import annotations

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]          # native-harmonyos/
BACKEND = HERE.parent                               # backends/BOTW
ETS = BACKEND / "entry" / "src" / "main" / "ets"

# Longest tag first: "[totk-ohos]" must be handled before "[totk]" so a tag is never half-rewritten.
TAGS = [("[totk-ohos]", "[botw-ohos]"),
        ("[totk-audio]", "[botw-audio]"),
        ("[totk-thread]", "[botw-thread]"),
        ("[totk]", "[botw]")]
# Names, with the surrounding characters that make each one unambiguous.
NAMES = [("totk-native.log", "botw-native.log"),
         ('.pApplicationName = "totk-native"', '.pApplicationName = "botw-native"'),
         ("cannot open totk-native.log", "cannot open botw-native.log")]

SKIP = {"game_patches_v143.c"}                      # not compiled here; the ToTK patch table, kept verbatim


def rewrite(path: Path) -> list:
    text = path.read_text(encoding="utf-8")
    out = text
    for old, new in TAGS + NAMES:
        out = out.replace(old, new)
    if out == text:
        return []
    path.write_text(out, encoding="utf-8")
    changes = [(o, out.count(n) - text.count(o)) for o, n in TAGS + NAMES if text.count(o) != out.count(n)]
    return changes


def main() -> int:
    targets = []
    for root in (HERE / "overlay", HERE / "ohos"):
        targets += [p for p in root.rglob("*")
                    if p.is_file() and p.suffix in (".c", ".h") and p.name not in SKIP]
    targets += [p for p in ETS.rglob("*.ets") if p.is_file()]

    touched = 0
    for p in sorted(targets):
        changes = rewrite(p)
        if changes:
            touched += 1
            rel = p.relative_to(BACKEND).as_posix()
            print(f"{rel}")
            for old, n in changes:
                print(f"    {old!r} -> {n} place(s)")
    print(f"\n{touched} file(s) changed, {len(targets)} scanned")
    return 0


if __name__ == "__main__":
    sys.exit(main())
