#!/usr/bin/env python3
"""Breath of the Wild 1.9.0 (v1114112) on HarmonyOS: the game-side pipeline, driven step by step.

    python native-harmonyos/prepare_botw.py --dir <unpacked dump> [--only <step> ...] [--dry-run]

This file is the backend's entry point and the marker NX2Harmony looks for
(nx2h/backends/__init__.py MARKERS['botw_v1114112']). BotW's input is an already unpacked dump (exefs/ + romfs/,
update merged, System/Version.txt 1.9.0); there is no container to decrypt and no update to merge.

  pack     romfs/ (41,062 files, 14 GiB) -> romfs.bin + runtime-index.bin + romfs-config.txt
           Runs tools/romfs_pack.py; the format is TOTKRFS1, the one runtime/romfs.c already reads.
  rewrite  the three code modules (main, subsdk0, sdk) through the same zero-patch HarmonyOS rewriter TOTK uses
           (rewrite_botw.py in nativegames-tools:1), with build-id checks and structck.
  guest    runtime tables (tools/prepare_runtime_botw.py) and the embedded module sources (gen_embed_ohos.py).
  seed     the Vulkan shader seed from the packed RomFS (tools/botw_seed.py in python:3.14; needs the HarmonyOS
           translator and a SPIRV-Cross binary, both built automatically when missing).

Everything the steps make lands under prepared/botw-1.9.0/ (git-ignored, never shipped)."""
from __future__ import annotations

import argparse
import os
import shlex
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from ohos_env import PORT, UPSTREAM, docker_path  # noqa: E402
import upstream  # noqa: E402

WORK = PORT / "prepared" / "botw-1.9.0"
REPO = PORT.parents[1]                                   # the NX2Harmony checkout (tools/ lives there)
STEPS = ("pack", "rewrite", "guest", "seed")
D2R_IMAGE = "nativegames-tools:1"
PY_IMAGE = "python:3.14"
XLATE_IMAGE = "mcr.microsoft.com/dotnet/sdk:10.0-noble-aot"
SPIRV_CROSS_COMMIT = "aa217aeb6c9f0ace7a0ab233b28807edf45eb165"
SPIRV_CROSS_SOURCES = ("main.cpp spirv_cfg.cpp spirv_cpp.cpp spirv_cross.cpp spirv_cross_parsed_ir.cpp "
                       "spirv_cross_util.cpp spirv_glsl.cpp spirv_hlsl.cpp spirv_msl.cpp spirv_parser.cpp spirv_reflect.cpp")
ENV = {"MSYS_NO_PATHCONV": "1"}


def say(*a) -> None:
    print(*a, flush=True)


def done(step: str) -> bool:
    if step == "pack":
        return (WORK / "romfs-packed" / "romfs.bin").is_file() and (WORK / "romfs-packed" / "runtime-index.bin").is_file()
    if step == "rewrite":
        return (WORK / "rewritten" / "phase12-validation.json").is_file() and \
               (WORK / "rewritten" / "main.patched.bin").is_file()
    if step == "guest":
        return (WORK / "game-data" / "runtime-tables.bin").is_file() and (WORK / "guest" / "guest_images.S").is_file()
    if step == "seed":
        return (WORK / "seed-build-sb256" / "shaders" / "botw" / "seed.vkpack").is_file()
    return False


def run(cmd: list, dry: bool, cwd: Path = PORT) -> int:
    say("$", " ".join(shlex.quote(str(c)) for c in cmd))
    if dry:
        return 0
    try:
        return subprocess.run([str(c) for c in cmd], cwd=str(cwd), env={**os.environ, **ENV}).returncode
    except OSError as e:
        say(f"启动不了 {cmd[0]}：{e}")
        return 1


def docker(image: str, mounts: list, cmd: list, dry: bool, env: dict = None) -> int:
    args = ["docker", "run", "--rm"]
    for host, guest, ro in mounts:
        host = Path(host)
        if ro and not host.exists():
            say(f"缺少要挂载的目录：{host}")
            return 1
        args += ["-v", f"{docker_path(host)}:{guest}" + (":ro" if ro else "")]
    for k, v in (env or {}).items():
        args += ["-e", f"{k}={v}"]
    args += [image] + cmd
    return run(args, dry)


def need_upstream(dry: bool) -> bool:
    s = upstream.status(verbose=False) if not dry else 0
    if s == 0:
        return True
    say("缺少参考仓库 totk-android（或不在固定提交）：先运行 python native-harmonyos/upstream.py。")
    return False


def pack(dump: Path, dry: bool) -> int:
    out = WORK / "romfs-packed"
    cmd = [sys.executable, "-I", str(REPO / "tools" / "romfs_pack.py"), "--romfs", str(dump / "romfs"),
           "--out", str(out)]
    return run(cmd, dry)


def rewrite(dump: Path, dry: bool) -> int:
    return docker(D2R_IMAGE, [
        (UPSTREAM, "/android", True), (HERE, "/repo", True), (dump / "exefs", "/exefs", True), (WORK, "/work", False),
    ], ["python3", "/repo/rewrite_botw.py", "--android", "/android", "--exefs", "/exefs", "--out", "/work"], dry)


def guest(dump: Path, dry: bool) -> int:
    rewritten, report = WORK / "rewritten", WORK / "rewritten" / "phase12-validation.json"
    r = run([sys.executable, "-I", str(HERE / "tools" / "prepare_runtime_botw.py"), "--version", "botw",
             "--rewritten", str(rewritten), "--report", str(report), "--out", str(WORK / "game-data"),
             "--exefs", str(dump / "exefs")], dry)
    if r:
        return r
    return run([sys.executable, "-I", str(HERE / "gen_embed_ohos.py"), str(rewritten), str(WORK / "x0"),
                str(WORK / "guest")], dry)


def build_xlate(dry: bool) -> int:
    return docker(XLATE_IMAGE, [
        (UPSTREAM, "/android", True), (HERE / "xlate", "/src", True), (PORT / "artifacts" / "xlate-ohos", "/out", False),
    ], ["sh", "/src/build_xlate.sh"], dry, env={"TOTK_XLATE_SB_ALIGN": "256"})


def build_spirv_cross(dry: bool) -> int:
    src, out = WORK / "spirv-cross-src", WORK / "spirv-cross"
    if not dry:
        src.mkdir(parents=True, exist_ok=True)
        out.mkdir(parents=True, exist_ok=True)
    script = (f"set -e; if [ ! -d /src/.git ]; then git clone https://github.com/KhronosGroup/SPIRV-Cross.git /src; fi; "
              f"cd /src && git checkout -q {SPIRV_CROSS_COMMIT}; "
              f"g++ -O3 -DNDEBUG -std=c++11 -Wno-deprecated-declarations {SPIRV_CROSS_SOURCES} "
              f"-o /out/spirv-cross")
    return docker(D2R_IMAGE, [(src, "/src", False), (out, "/out", False)], ["sh", "-c", script], dry)


def seed(dry: bool) -> int:
    xlate = PORT / "artifacts" / "xlate-ohos" / "totk_xlate"
    if not xlate.is_file():
        if dry:
            build_xlate(True)
        elif build_xlate(False):
            return 1
    spirv = WORK / "spirv-cross" / "spirv-cross"
    if not spirv.is_file():
        if dry:
            build_spirv_cross(True)
        elif build_spirv_cross(False):
            return 1
    out = WORK / "seed-build-sb256"
    if not dry:
        out.mkdir(parents=True, exist_ok=True)
    cmd = ["python3", "/tools/botw_seed.py", "--romfs", "/in/romfs", "--modules", "/in/modules", "--out", "/out",
           "--xlate", "/in/xlate/totk_xlate", "--spirv-cross", "/in/bin/spirv-cross", "--version", "botw",
           "--folders", "Pack/", "--sb-align", "256", "--work", "/work"]
    return docker(PY_IMAGE, [
        (UPSTREAM, "/android", True), (HERE / "tools", "/tools", True),
        (WORK / "romfs-packed", "/in/romfs", True), (WORK / "rewritten", "/in/modules", True),
        (xlate.parent, "/in/xlate", True), (spirv.parent, "/in/bin", True), (out, "/out", False),
    ], cmd, dry, env={"TOTK_XLATE_SB_ALIGN": "256"})


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", type=Path, help="the unpacked dump: exefs/, romfs/, aoc1/, aoc2/")
    ap.add_argument("--only", choices=STEPS, action="append", help="one step (repeatable); default all")
    ap.add_argument("--dry-run", action="store_true", help="print what each step would run")
    a = ap.parse_args(argv)
    steps = a.only or list(STEPS)
    dump = a.dir.resolve() if a.dir else None
    for s in steps:
        if done(s):
            say(f"{s}: done before")
            continue
        if s in ("pack", "rewrite", "guest") and not dump:
            ap.error(f"--dir is needed for {s} (the unpacked dump)")
        if s == "pack":
            rc = pack(dump, a.dry_run)
        else:
            if not need_upstream(a.dry_run):
                return 2
            if s == "rewrite":
                if not (dump / "exefs" / "main").is_file():
                    say(f"缺少 {dump / 'exefs' / 'main'}")
                    return 2
                rc = rewrite(dump, a.dry_run)
            elif s == "guest":
                if not done("rewrite"):
                    say("guest: 需要先完成 rewrite")
                    return 2
                rc = guest(dump, a.dry_run)
            else:
                if not (done("rewrite") and done("pack")):
                    say("seed: 需要先完成 pack 和 rewrite")
                    return 2
                rc = seed(a.dry_run)
        if rc:
            return rc
        if not a.dry_run and not done(s):
            say(f"{s}: 运行结束但没有产出预期的文件")
            return 2
        say(f"{s}: done")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())