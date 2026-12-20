"""Materialize the OHOS runtime source tree: upstream + overlay + mobile-guard rewrite.

Usage: python stage_ohos_runtime.py [--out DIR]
  default out: <repo>/work/botwrecomp-ohos/src

Sources:
  - backends/botwrecomp/upstream/           (pinned BOTWRecompAndroid)
  - backends/botwrecomp/overlay/            (files owned by the OHOS port, copied over upstream)
Rules:
  - `#ifdef __ANDROID__` in generic runtime files is widened to `#if defined(__ANDROID__) || defined(__OHOS__)`
    so the mobile feature paths (1.3 feature probing, depth16, fps modes, touch controls, ...) compile on OHOS.
  - Android-only / JNI / adrenotools / lsfg / UI(.mm) files are left untouched (compiled only for Android).
  - Files under overlay/runtime are maintained by hand and never rewritten here.
"""
import argparse
import pathlib
import re
import shutil

HERE = pathlib.Path(__file__).resolve().parent
BACKEND = HERE.parent
REPO = BACKEND.parents[1]

# files whose guards are NOT rewritten
SKIP = {
    "runtime/platform.h",
    "runtime/paths.c",
    "runtime/nvn/vulkan/device.c",
    "runtime/nvn/vulkan/vk.h",
    "runtime/platform/openharmony.c",
    "runtime/platform/android.c",
    "runtime/platform/android_voice_opus.c",
    "runtime/nvn/vulkan/android_driver.c",
    "runtime/hle/motion.c",
    "runtime/watch_map.c",
    "runtime/coop_net.c",
}
SKIP_PREFIX = ("runtime/nvn/vulkan/lsfg/",)
SKIP_SUFFIX = ("runtime/ui/coop_menu.h",)  # header shared with runtime (coop_net.c sees the enum only when widened)


def widen_guards(s: str) -> str:
    tail = r"([ \t]*(?://.*)?)$"
    s = re.sub(r"^([ \t]*)#ifdef __ANDROID__" + tail, r"\1#if defined(__ANDROID__) || defined(__OHOS__)\2", s, flags=re.M)
    s = re.sub(r"^([ \t]*)#if defined\(__ANDROID__\)" + tail, r"\1#if defined(__ANDROID__) || defined(__OHOS__)\2", s, flags=re.M)
    s = re.sub(r"^([ \t]*)#ifndef __ANDROID__" + tail, r"\1#if !defined(__ANDROID__) && !defined(__OHOS__)\2", s, flags=re.M)
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(REPO / "work" / "botwrecomp-ohos" / "src"))
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    up = BACKEND / "upstream"
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    # upstream tree pieces used by the runtime build
    for part in ("runtime", "third_party", "tools/android/common"):
        src = up / part
        if src.exists():
            shutil.copytree(src, out / part, dirs_exist_ok=True)
    (out / "android").mkdir(parents=True, exist_ok=True)
    shutil.copytree(up / "android" / "common", out / "android" / "common", dirs_exist_ok=True)
    changed = 0
    for p in sorted((out / "runtime").rglob("*")):
        if p.suffix not in (".c", ".h", ".cpp", ".mm"):
            continue
        rel = str(p.relative_to(out)).replace("\\", "/")
        if rel == "runtime/ui/menu.mm":
            # touch_controls.mm (menu button) calls menu_request_close(): keep its definition on OHOS too
            # (only this one guard; the rest of menu.mm's Android blocks use JNI and stay Android-only)
            raw = p.read_text(encoding="utf-8", errors="surrogateescape")
            b_old = '#ifdef __ANDROID__\nstatic void set_open(bool open);\nextern "C" void menu_request_close(void)'
            b_new = '#if defined(__ANDROID__) || defined(__OHOS__)\nstatic void set_open(bool open);\nextern "C" void menu_request_close(void)'
            if b_old in raw:
                p.write_text(raw.replace(b_old, b_new, 1), encoding="utf-8", errors="surrogateescape")
                changed += 1
            continue
        if rel in SKIP or rel.startswith("runtime/nvn/vulkan/lsfg/") or (rel.startswith("runtime/ui/") and rel not in ("runtime/ui/coop_menu.h", "runtime/ui/touch_controls.mm", "runtime/ui/perf_overlay.mm")):
            continue
        raw = p.read_text(encoding="utf-8", errors="surrogateescape")
        new = widen_guards(raw)
        if rel == "runtime/ui/touch_controls.mm":
            # OHOS clang 15: C++ <stdatomic.h> (clang resource header) clashes with libc++'s <atomic>; only the
            # atomic_bool type and the _Atomic qualifier are used here.
            old_inc = "#include <stdatomic.h>\n"
            if old_inc in new:
                new = new.replace(old_inc, "#if !defined(__OHOS__)\n#include <stdatomic.h>\n#else\ntypedef _Atomic bool atomic_bool;\n#endif\n", 1)
        if new != raw:
            p.write_text(new, encoding="utf-8", errors="surrogateescape")
            changed += 1
    # overlay files (owned by the port) copied over upstream last
    ov = BACKEND / "overlay"
    shutil.copytree(ov / "runtime", out / "runtime", dirs_exist_ok=True)
    shutil.copytree(ov / "compat", REPO / "work" / "botwrecomp-ohos" / "compat", dirs_exist_ok=True)
    print(f"staged {out} (guard-rewritten files: {changed})")


if __name__ == "__main__":
    main()