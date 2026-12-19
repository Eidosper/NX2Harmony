#!/usr/bin/env python3
"""Fill the shader variants the device met but Breath of the Wild's seed lacks.

A variant the seed does not hold skips its draws, and the runtime leaves its request in
files/android/shader-requests/ (android/gfx/vk_shader.c). Pulling them and translating them is how the seed grows to
what the game actually asks for: the reference's android/fill_shaders.py does the same on the Mac.

  python fill_shaders_botw.py [--version botw] [--send-all]

Pulls the requests with hdc, translates them in the python:3.14 container with the HarmonyOS translator
(artifacts/xlate-ohos/totk_xlate, TOTK_XLATE_SB_ALIGN from the seed's sb-align.txt) and the seed's SPIRV-Cross, writes
<variant>.spv / <variant>.vk / <key>.vv into the seed folder and sends them into the device's shaders/<version>, where
the next start draws with them. The app's sandbox does not let hdc move the requests to done/, so the ones already
filled are remembered in <seed>/filled-requests.txt and skipped next time.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent            # native-harmonyos
PORT = HERE.parent
sys.path.insert(0, str(HERE))
from ohos_env import HDC, DEV, UPSTREAM, docker_path   # noqa: E402

BUNDLE = os.environ.get("TOTK_OHOS_BUNDLE") or "nx2h.u000000.botw"
FILES = "/data/storage/el2/base/haps/entry/files/android"
ENV = dict(os.environ, MSYS_NO_PATHCONV="1")


def hdc(*args):
    r = subprocess.run([HDC, *DEV, *args], capture_output=True, text=True, errors="replace", env=ENV)
    return (r.stdout + r.stderr).strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", default="botw")
    ap.add_argument("--seed", type=Path, default=PORT / "prepared/botw-1.9.0/seed-build-sb256/shaders/botw",
                    help="the local seed folder (seed.vkpack, sb-align.txt, filled-requests.txt)")
    ap.add_argument("--spirv-cross", type=Path,
                    default=Path(os.environ.get("TOTK_SPIRV_CROSS") or PORT / "prepared/botw-1.9.0/spirv-cross/spirv-cross"),
                    help="the SPIRV-Cross binary used to build the seed")
    ap.add_argument("--work", type=Path, default=PORT / "prepared/botw-1.9.0/fill-shaders",
                    help="working folder for pulled requests and translated files")
    ap.add_argument("--send-all", action="store_true", help="send every file in the seed folder, not just the new ones")
    a = ap.parse_args()
    seed = a.seed.resolve()
    align = (seed / "sb-align.txt").read_text().strip()
    done_list = seed / "filled-requests.txt"
    done = set(done_list.read_text().split()) if done_list.is_file() else set()
    xlate = PORT / "artifacts/xlate-ohos/totk_xlate"
    spirv = a.spirv_cross.resolve()
    reqs = a.work / "reqs"
    out = a.work / "fill-out"

    shutil.rmtree(reqs, ignore_errors=True)
    reqs.mkdir(parents=True)
    print(hdc("file", "recv", "-b", BUNDLE, f"{FILES}/shader-requests", str(reqs)).splitlines()[-1])
    got = reqs / "shader-requests"
    if not got.is_dir():
        print("no shader requests on the device")
        return 0
    new = reqs / "new"
    new.mkdir()
    for p in got.glob("*.json"):
        if p.name not in done:
            shutil.copy2(p, new / p.name)
    count = len(list(new.glob("*.json")))
    print(f"{count} new requests ({len(done)} filled before)")
    if not count:
        return 0

    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    cmd = ["docker", "run", "--rm",
           "-v", docker_path(UPSTREAM) + ":/android:ro",
           "-v", docker_path(HERE) + ":/repo:ro",
           "-v", docker_path(new) + ":/work/reqs:ro",
           "-v", docker_path(seed) + ":/work/seed",
           "-v", docker_path(out) + ":/work/out",
           "-v", docker_path(xlate.parent) + ":/xlate:ro",
           "-v", docker_path(spirv.parent) + ":/bin:ro",
           "-e", f"TOTK_XLATE_SB_ALIGN={align}",
           "python:3.14", "python3", "/repo/tools/fill_xlate_in_container.py",
           "/work/reqs", "/work/seed", "/work/out", f"/xlate/{xlate.name}", f"/bin/{spirv.name}"]
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", env=ENV)
    print(r.stdout.strip()[-3000:], r.stderr.strip()[-2000:])
    if r.returncode:
        return 1
    filled = json.loads((out / "filled.json").read_text())
    sent = 0
    for f in filled["files"]:
        res = hdc("file", "send", "-b", BUNDLE, str(out / f), f"{FILES}/shaders/{a.version}/{f}")
        if "finish" in res:
            sent += 1
        else:
            print("send failed:", f, res[-200:])
    done.update(filled["done"])
    done_list.write_text("\n".join(sorted(done)) + "\n")
    print(f"sent {sent}/{len(filled['files'])} files for {len(filled['done'])} variants; {len(filled['failed'])} failed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
