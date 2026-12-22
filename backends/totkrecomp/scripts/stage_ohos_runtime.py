"""Materialize the OHOS runtime source tree: upstream TOTKDroid + overlay + guard rewrite.

Usage: python stage_ohos_runtime.py [--out DIR]
  default out: <repo>/work/totkrecomp-ohos/src

Sources:
  - backends/totkrecomp/upstream/   (pinned TOTKDroid)
  - backends/totkrecomp/overlay/    (files owned by the OHOS port, copied over upstream)
Rules:
  - Only files in WIDEN_FILES have `#ifdef __ANDROID__` widened to
    `#if defined(__ANDROID__) || defined(__OHOS__)` for the first build. The rest of the
    Android branches (JNI, AHB, adrenotools, Android driver loader) stay off on OHOS;
    runtime/platform.h is maintained by hand in overlay/.
  - Android-only UI (.mm) / ImGui glue are not compiled for OHOS (see build_ohos_runtime.ps1);
    overlay/runtime/ui/ohos_ui_shims.cpp supplies the few menu_* hooks the runtime still calls.
"""
import argparse
import pathlib
import re
import shutil

HERE = pathlib.Path(__file__).resolve().parent
BACKEND = HERE.parent
REPO = BACKEND.parents[1]

# Files whose Android guards are widened for the first OHOS build.
# runtime/rt.h: mobile dynamic guest window (g_guest_lo, gen.py --dyn-base).
# runtime/dispatch.c, runtime/kernel.c: their Android branches match that dynamic window (hle_next/tls_next vs GUEST_LO).
# runtime/settings.h: the mobile settings block (fps_mode, stick_deadzone, touch_*) is referenced outside guards.
WIDEN_FILES = {
    "runtime/main.c",
    "runtime/rt.h",
    "runtime/dispatch.c",
    "runtime/kernel.c",
    "runtime/kernel.h",
    "runtime/settings.h",
    # Mobile settings (fps_mode, resolution, overlay, touch_*) and dynamic-resolution frame-time targets:
    # widened so the ArkTS Settings page's totkrecompandroid.ini values reach the runtime on OHOS.
    "runtime/settings.c",
    "runtime/nvn/output_scale.c",
    # Performance: async translation thread + sync-lag/fence paths and mobile present block in objects.c.
    "runtime/nvn/nvn.h",
    "runtime/nvn/objects.c",
    # UBO_DIRECT marking of inline-updated constant buffers (vk_ubo_inline_mark) lives behind an Android guard here.
    "runtime/nvn/cmdbuf.c",
    "runtime/nvn/vulkan/async.c",
    "runtime/nvn/vulkan/vk.h",
    "runtime/nvn/vulkan/watchdog.h",
    "runtime/nvn/vulkan/timing_trace.h",
    "runtime/nvn/vulkan/timing_trace.c",
    "runtime/nvn/vulkan/timing_trace_pair.h",
    "runtime/nvn/vulkan/replay.h",
    "runtime/nvn/vulkan/replay.c",
    "runtime/nvn/vulkan/vma.cpp",
    "runtime/nvn/vulkan/exec.c",
    # Maleoon 955 lacks BC texture sampling (BC1-7): widen textures.c so its Android BC CPU decode / transcode
    # path (bcdec / bc1_astc / bc3_astc / bc_eac, plus the BC shadow path) is active on OHOS too. Without this,
    # BC3/BC7 textures fell back to RGBA8 images left unwritten (black hair/clothes/characters, missing title art).
    # Same widening scope as botwrecomp's staged textures.c on this device.
    "runtime/nvn/vulkan/textures.c",
    "runtime/native.c",
    "runtime/native_gate.S",
}


def widen_guards(s: str) -> str:
    tail = r"([ \t]*(?://.*)?)$"
    s = re.sub(r"^([ \t]*)#ifdef __ANDROID__" + tail, r"\1#if defined(__ANDROID__) || defined(__OHOS__)\2", s, flags=re.M)
    s = re.sub(r"^([ \t]*)#if defined\(__ANDROID__\)" + tail, r"\1#if defined(__ANDROID__) || defined(__OHOS__)\2", s, flags=re.M)
    s = re.sub(r"^([ \t]*)#ifndef __ANDROID__" + tail, r"\1#if !defined(__ANDROID__) && !defined(__OHOS__)\2", s, flags=re.M)
    return s


def patch_device_ohos(path: pathlib.Path) -> None:
    """Minimal OHOS startup fixes for device.c (same intent as botwrecomp's curated overlay/patch).

    vk.h already routes Vulkan calls through volk on OHOS, so create_instance() must initialise the loader and
    load the instance dispatch table; upstream keeps both calls under __ANDROID__ only.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_load = "#ifdef __ANDROID__\n    vk_android_load();\n#endif\n    Uint32 n_sdl = 0;"
    new_load = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n    vk_android_load();\n#endif\n"
        "#ifdef __OHOS__\n    if (volkInitialize() != VK_SUCCESS) FATAL(\"volkInitialize: no Vulkan loader\\n\");\n#endif\n"
        "    Uint32 n_sdl = 0;"
    )
    old_inst = "#ifdef __ANDROID__\n    volkLoadInstance(g_vk.inst);\n#endif\n    if (validate) {"
    new_inst = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n    volkLoadInstance(g_vk.inst);\n#endif\n"
        "    if (validate) {"
    )
    for label, old, new in (("vk_android_load", old_load, new_load), ("volkLoadInstance", old_inst, new_inst)):
        if old not in raw:
            raise SystemExit(f"device.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)

    # OHOS uses volk (VK_NO_PROTOTYPES) too, so the desktop Vulkan-1.3 path must also populate the device dispatch
    # table after vkCreateDevice and give VMA the loader entry points (otherwise vkGetDeviceQueue / VMA abort at start).
    old_pick = ('    LOG("[vk] using %s\\n", g_vk.props.deviceName);\n'
                '}\n'
                '#endif')
    new_pick = ('    LOG("[vk] using %s\\n", g_vk.props.deviceName);\n'
                '#ifdef __OHOS__\n'
                '    // The desktop branch above requires Vulkan 1.3; record it for the core-1.3 features and VMA.\n'
                '    g_vk.api = VK_API_VERSION_1_3;\n'
                '    g_vk.dyn_render = true;\n'
                '    g_vk.sync2 = true;\n'
                '    g_vk.eds = true;\n'
                '    g_vk.eds2 = true;\n'
                '    { extern void plat_ohos_gpu_defaults(unsigned vendor, const char *name);\n'
                '      plat_ohos_gpu_defaults(g_vk.props.vendorID, g_vk.props.deviceName); }\n'
                '#endif\n'
                '}\n'
                '#endif')
    old_dev = ('    VK_CHECK(vkCreateDevice(g_vk.phys, &di, NULL, &g_vk.dev));\n'
               '    vk_fp_put(fpcr);\n'
               '#ifdef __ANDROID__')
    new_dev = ('    VK_CHECK(vkCreateDevice(g_vk.phys, &di, NULL, &g_vk.dev));\n'
               '    vk_fp_put(fpcr);\n'
               '#ifdef __OHOS__\n'
               '    volkLoadDevice(g_vk.dev);\n'
               '#endif\n'
               '#ifdef __ANDROID__')
    old_vma = ('#ifdef __ANDROID__\n'
               '    ai.vulkanApiVersion = g_vk.api;\n'
               '    VmaVulkanFunctions vf = {.vkGetInstanceProcAddr = vkGetInstanceProcAddr, .vkGetDeviceProcAddr = vkGetDeviceProcAddr};\n'
               '    ai.pVulkanFunctions = &vf;  // (VMA_DYNAMIC_VULKAN_FUNCTIONS: from the driver volk loaded)\n'
               '    {   // Low RAM')
    new_vma = ('#if defined(__ANDROID__) || defined(__OHOS__)\n'
               '    ai.vulkanApiVersion = g_vk.api;\n'
               '    VmaVulkanFunctions vf = {.vkGetInstanceProcAddr = vkGetInstanceProcAddr, .vkGetDeviceProcAddr = vkGetDeviceProcAddr};\n'
               '    ai.pVulkanFunctions = &vf;  // (VMA_DYNAMIC_VULKAN_FUNCTIONS: from the driver volk loaded)\n'
               '    {   // Low RAM')
    for label, old, new in (("OHOS desktop g_vk.api", old_pick, new_pick),
                            ("OHOS volkLoadDevice", old_dev, new_dev),
                            ("OHOS VMA functions", old_vma, new_vma)):
        if old not in raw:
            raise SystemExit(f"device.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)

    # OHOS WSI reports the panel's rotated surface transform (90/270) while SDL's window is already landscape.
    # Passing caps.currentTransform as preTransform tells the compositor the landscape image is already turned,
    # so it rotates it a second time and stretches it into the landscape window (hap16 screenshots).
    # BOTWRecomp's OHOS branch creates window-sized images with IDENTITY preTransform and lets the compositor turn
    # them; mirror that here and keep caps/window values in the log for future orientation debugging.
    old_sc = (
        "    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)w, (uint32_t)h};\n"
        "    VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;\n")
    new_sc = (
        "#ifdef __OHOS__\n"
        "    int osw = w, osh = h;\n"
        "    if (osw < osh) { int t = osw; osw = osh; osh = t; }\n"
        "    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    if (ext.width < ext.height) ext = (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n"
        "    LOG(\"[vk] swapchain(OHOS): caps %ux%u transform %#x supported %#x, window %dx%d -> extent %ux%u preTransform IDENTITY\\n\",\n"
        "        caps.currentExtent.width, caps.currentExtent.height, (unsigned)caps.currentTransform, (unsigned)caps.supportedTransforms,\n"
        "        w, h, ext.width, ext.height);\n"
        "#else\n"
        "    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)w, (uint32_t)h};\n"
        "    VkSurfaceTransformFlagBitsKHR transform = caps.currentTransform;\n"
        "#endif\n")
    if raw.count(old_sc) != 1:
        raise SystemExit(f"device.c OHOS swapchain patch anchor count {raw.count(old_sc)} != 1 (upstream changed?)")
    raw = raw.replace(old_sc, new_sc, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_native_ohos(path: pathlib.Path) -> None:
    """Enable TOTKDroid's native ARM64 execution path on OHOS (same CPU ISA, musl instead of bionic).

    native.c and native_gate.S guard the whole implementation with a combined aarch64+Android condition that
    widen_guards() does not touch; widen that condition here. The remaining __ANDROID__ guards in native.c are already
    widened by WIDEN_FILES, which also makes native mode the default on OHOS (LARECOMP_NATIVE=0 still falls back to
    the recompiled totkgame.so path).
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old = "#if defined(__aarch64__) && defined(__ANDROID__)"
    new = "#if defined(__aarch64__) && (defined(__ANDROID__) || defined(__OHOS__))"
    if old not in raw:
        raise SystemExit(f"{path.name}: combined aarch64/Android guard not found (upstream changed?)")
    path.write_text(raw.replace(old, new, 1), encoding="utf-8", errors="surrogateescape")


def patch_main_ohos(path: pathlib.Path) -> None:
    """Let LARECOMP_ROMFS point directly at an existing RomFS image (the old backend's game-v143/romfs.bin).

    TOTKDroid's boot() only knows <root>/extracted/romfs.link; the OHOS port takes the absolute path from the
    environment instead of writing a text link next to the runtime, while keeping the upstream link/romfs fallbacks.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old = "    if (!g_romfs_dir) g_romfs_dir = strdup(romfs);"
    new = (
        "    {   const char *env_romfs = getenv(\"LARECOMP_ROMFS\");\n"
        "        if (env_romfs && *env_romfs) {\n"
        "            struct stat st;\n"
        "            if (stat(env_romfs, &st) == 0 && S_ISREG(st.st_mode)) g_romfs_link = strdup(env_romfs);\n"
        "        }\n"
        "    }\n"
        "    if (!g_romfs_dir) g_romfs_dir = strdup(romfs);"
    )
    if old not in raw:
        raise SystemExit("main.c OHOS romfs patch pattern not found (upstream changed?)")
    path.write_text(raw.replace(old, new, 1), encoding="utf-8", errors="surrogateescape")


def patch_gamelib_ohos(path: pathlib.Path) -> None:
    """Match botwrecomp's OHOS gamelib handling: prefer the totkgame.so packaged in the HAP and handle dyn-base.

    OHOS's linker namespace accepts absolute paths in dlopen() and only exposes libraries packaged in the HAP's
    libs/arm64-v8a; try open_lib("totkgame.so") first, make relative candidate paths absolute, and call the
    generated library's totkgame_set_guest_base(GUEST_LO) the same way Android does.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_dlopen = "    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);"
    new_dlopen = (
        "#if defined(__OHOS__)\n"
        "    // OHOS's linker namespace only accepts absolute paths in dlopen(); gamelib.c can be asked for relative ones\n"
        "    // (game_dir \"extracted\" before the paths rework, or LARECOMP_GAME_LIB in dev runs).\n"
        "    char abs_path[4096];\n"
        "    if (path[0] != '/' && realpath(path, abs_path)) path = abs_path;\n"
        "#endif\n"
        "    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);"
    )
    old_base = (
        "#ifdef __ANDROID__\n"
        "    // its addresses follow the guest window wherever it is (gen.py --dyn-base: totkgame_gb)\n"
        "    void (*set_base)(uint64_t) = (void (*)(uint64_t))dlsym(h, \"totkgame_set_guest_base\");\n"
        "    if (!set_base) {\n"
        "        snprintf(g_error, sizeof g_error, \"%s: not built for Android (gen.py --dyn-base)\", path);\n"
        "        return NULL;\n"
        "    }\n"
        "    set_base(GUEST_LO);\n"
        "#endif"
    )
    new_base = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n"
        "    // its addresses follow the guest window wherever it is (gen.py --dyn-base: totkgame_gb)\n"
        "    void (*set_base)(uint64_t) = (void (*)(uint64_t))dlsym(h, \"totkgame_set_guest_base\");\n"
        "    if (!set_base) {\n"
        "        snprintf(g_error, sizeof g_error, \"%s: not built with --dyn-base (gen.py --dyn-base)\", path);\n"
        "        return NULL;\n"
        "    }\n"
        "    set_base(GUEST_LO);\n"
        "#endif"
    )
    old_env = "        const char *env = getenv(\"LARECOMP_GAME_LIB\");\n"
    new_env = (
        "        const char *env = getenv(\"LARECOMP_GAME_LIB\");\n"
        "#if defined(__OHOS__)\n"
        "        // OHOS's linker namespace only lets the app dlopen libraries packaged in the HAP's libs/arm64-v8a.\n"
        "        // Try the packaged copy first (unless the developer explicitly pointed LARECOMP_GAME_LIB somewhere).\n"
        "        if (!(env && *env)) {\n"
        "            g_tables = open_lib(\"totkgame.so\");\n"
        "            if (g_tables) LOG(\"[gamelib] packaged totkgame.so (%llu + %llu functions)\\n\",\n"
        "                              (unsigned long long)*g_tables->main_count, (unsigned long long)*g_tables->sdk_count);\n"
        "        }\n"
        "#endif\n"
    )
    for label, old, new in (("dlopen absolute path", old_dlopen, new_dlopen),
                            ("dyn-base guard", old_base, new_base),
                            ("packaged totkgame.so first", old_env, new_env)):
        if old not in raw:
            raise SystemExit(f"gamelib.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_pl_ohos(path: pathlib.Path) -> None:
    """Let the font loader use the real console fonts and fall back on OHOS.

    Upstream bfttf_decode() reads XOR words little-endian, but console BFTTF files are big-endian words XORed with
    key = word0 ^ 0x7f9a0218 (see nx2h/vendor/switchfs/extract_shared_fonts.py). On the phone the old backend stored
    the authentic big-endian 0-standard.bfttf etc. under game-v143/fonts/, so every font was rejected and boot ended
    with "FATAL: no usable system font substitute". Decode big-endian words properly, keep the legacy game-v143/fonts
    fallback, and also try HarmonyOS system TrueType fonts as a last resort (same as BOTW's pl.c).
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_decode = '''static size_t bfttf_decode(uint8_t *d, size_t len) {
    if (len < 16) return 0;
    static const uint32_t VER[] = {0x00000100u, 0x4F54544Fu};  // (sfnt 1.0 / OTTO, read little-endian)
    for (int v = 0; v < 2; v++) {
        uint32_t w1, w2, w3;
        memcpy(&w1, d + 4, 4); memcpy(&w2, d + 8, 4); memcpy(&w3, d + 12, 4);
        uint32_t k = w2 ^ VER[v], size = w1 ^ k, tables = ((w3 ^ k) & 0xFF) << 8 | ((w3 ^ k) >> 8 & 0xFF);
        if (size < 12 || size > len - 8 || tables == 0 || tables > 64) continue;  // (numTables, big-endian, after it)
        for (size_t i = 0; i + 4 <= size; i += 4) {
            uint32_t w;
            memcpy(&w, d + 8 + i, 4);
            w ^= k;
            memcpy(d + i, &w, 4);
        }
        return size;
    }
    return 0;
}'''
    new_decode = '''static size_t bfttf_decode(uint8_t *d, size_t len) {
    if (len < 16) return 0;
    // Console BFTTF: big-endian words XORed with key = word0 ^ 0x7f9a0218; word1 = decoded font size.
    uint32_t magic = be32(d), size_field = be32(d + 4), k = magic ^ 0x7f9a0218u;
    uint32_t size = size_field ^ k;
    if (size < 12 || (size_t)size + 8 != len) return 0;
    uint32_t ver = be32(d + 8) ^ k;
    if (ver != 0x00010000u && ver != 0x4F54544Fu) return 0;
    for (size_t i = 0; i + 4 <= size; i += 4) {
        uint32_t w = be32(d + 8 + i) ^ k;
        put32(d + i, w);
    }
    return size;
}'''
    old_std = '                         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",'
    new_std = ('                         // HarmonyOS system TrueType fonts (same fallback as BOTW pl.c)\n'
               '                         "/system/fonts/HarmonyOS_Sans.ttf", "/system/fonts/HarmonyOS_Sans_SC.ttf",\n'
               '                         "game-v143/fonts/0-standard.bfttf",\n'
               '                         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",')
    old_own = ('        snprintf(p, sizeof p, "fonts/%s.ttf", own[t]);\n'
               '        load_one(p, &fonts[t]);\n'
               '    }')
    new_own = ('        snprintf(p, sizeof p, "fonts/%s.ttf", own[t]);\n'
               '        if (load_one(p, &fonts[t])) continue;\n'
               '        static const char *const legacy[6] = {NULL, "game-v143/fonts/1-chinese-simplified.bfttf",\n'
               '            "game-v143/fonts/2-chinese-simplified-extension.bfttf",\n'
               '            "game-v143/fonts/3-chinese-traditional.bfttf", "game-v143/fonts/4-korean.bfttf",\n'
               '            "game-v143/fonts/5-nintendo-extension.bfttf"};\n'
               '        if (legacy[t]) load_one(legacy[t], &fonts[t]);\n'
               '    }')
    for label, old, new in (("bfttf decode", old_decode, new_decode),
                            ("standard font", old_std, new_std),
                            ("shared font loop", old_own, new_own)):
        if old not in raw:
            raise SystemExit(f"pl.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_settings_ohos(path: pathlib.Path) -> None:
    """OHOS tweaks for settings.c after widen_guards():
    - host_language(): the widened Android branch reads SDL's preferred locales; skip the non-Linux early return.
    - output: accept 2K/4K final-image line counts (1440 / 2160) in addition to the mobile options.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_lang = '#ifndef __linux__\n    return "en-US";\n#endif'
    new_lang = '#if !defined(__linux__) && !defined(__OHOS__)\n    return "en-US";\n#endif'
    old_out = ('            g_settings.out_lines = !strcmp(val, "auto") ? OUT_AUTO : '
               'n == 1080 || n == 900 || n == 720 || n == 540 ? n : 0;')
    new_out = ('            g_settings.out_lines = !strcmp(val, "auto") ? OUT_AUTO : '
               'n == 2160 || n == 1440 || n == 1080 || n == 900 || n == 720 || n == 540 ? n : 0;')
    # OHOS default: let the display compositor scale the final image to screen instead of a GPU pass at the
    # physical screen resolution (cuts the present/HDR compose fill cost on 10:7 3184x2232 panels).
    old_display = "    .out_display = false,"
    new_display = "    .out_display = true,   // OHOS default: compositor scales the final image (output_scaling=gpu reverts)"
    for label, old, new in (("host_language", old_lang, new_lang), ("output lines", old_out, new_out),
                            ("out_display default", old_display, new_display)):
        if old not in raw:
            raise SystemExit(f"settings.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_xeg_ohos(out: pathlib.Path) -> None:
    """Port BOTWRecomp's XEngine spatial upscale + capability probe into the TOTK runtime.

    Files added via overlay/runtime: ohos_xeg.c/h (probe XEngine extensions, XEngine frame generation and ray tracing
    into xeg-caps.txt) and ohos_xeg_upscale.c/h (HMS_XEG_CreateSpatialUpscale / CmdRenderSpatialUpscale via dlopen).
    This patches:
    - device.c: run ohos_xeg_probe(g_vk.phys) after the device extension list is read;
    - settings.h: add UPSCALE_HARMONY = 4 and Settings.sharpness;
    - settings.c: default sharpness 0.2, parse/save upscaler=harmony and sharpness 0..1;
    - exec.c: include the upscaler, run XEngine in scene_upscale with SGSR1 fallback, use Settings.sharpness in FSR1 RCAS.
    Everything is opt-in: default upscaler stays SGSR1 and the XEngine path falls back to SGSR1 on any failure.
    """
    dev = out / "runtime" / "nvn" / "vulkan" / "device.c"
    raw = dev.read_text(encoding="utf-8", errors="surrogateescape")
    old_ext = "    vkEnumerateDeviceExtensionProperties(g_vk.phys, NULL, &ne, ep);\n"
    new_ext = (old_ext +
               "#ifdef __OHOS__\n"
               "    { extern void ohos_xeg_probe(void *); ohos_xeg_probe(g_vk.phys); }  // XEG/RT/FG capabilities -> xeg-caps.txt\n"
               "#endif\n")
    if raw.count(old_ext) != 1:
        raise SystemExit(f"device.c XEG probe anchor count {raw.count(old_ext)} != 1 (upstream changed?)")
    raw = raw.replace(old_ext, new_ext, 1)
    dev.write_text(raw, encoding="utf-8", errors="surrogateescape")

    sh = out / "runtime" / "settings.h"
    raw = sh.read_text(encoding="utf-8", errors="surrogateescape")
    old_enum = ("enum { UPSCALE_BILINEAR = 0, UPSCALE_METALFX = 1 /* macOS */, UPSCALE_FSR1 = 2 /* AMD FSR 1 */,\n"
                "       UPSCALE_SGSR1 = 3 /* Vulkan: Snapdragon Game Super Resolution 1 */ };\n")
    new_enum = ("enum { UPSCALE_BILINEAR = 0, UPSCALE_METALFX = 1 /* macOS */, UPSCALE_FSR1 = 2 /* AMD FSR 1 */,\n"
                "       UPSCALE_SGSR1 = 3 /* Vulkan: Snapdragon Game Super Resolution 1 */,\n"
                "       UPSCALE_HARMONY = 4 /* OHOS: XEngine Kit spatial upscale, falls back to SGSR1 */,\n"
                "       UPSCALE_HARMONY_NEURAL = 5 /* OHOS: XEngine Kit AI spatial upscale (API 26), default off */ };\n")
    old_up = "    int upscaler;        // UPSCALE_*: how a lower internal resolution reaches the window (MetalFX: macOS, FSR 1: Windows)\n"
    new_up = (old_up +
              "    float sharpness;     // 0..1: post-upscale sharpening strength (FSR1 RCAS / XEngine spatial; default 0.2)\n")
    for label, old, new in (("upscale enum", old_enum, new_enum), ("sharpness field", old_up, new_up)):
        if old not in raw:
            raise SystemExit(f"settings.h XEG patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    sh.write_text(raw, encoding="utf-8", errors="surrogateescape")

    sc = out / "runtime" / "settings.c"
    raw = sc.read_text(encoding="utf-8", errors="surrogateescape")
    old_mob = "    .upscaler = UPSCALE_SGSR1,  // (one pass: ~1 ms on the Adreno 830 to 2560x1440, FSR 1's two ~2.7 ms; 40 fps against 38)\n"
    new_mob = old_mob + "    .sharpness = 0.2f,           // (post-upscale sharpening: FSR1 RCAS / XEngine spatial, 0..1)\n"
    old_desk = "    .upscaler = UPSCALE_SHARP,  // (MetalFX on macOS, AMD FSR 1 on Windows)\n"
    new_desk = old_desk + "    .sharpness = 0.2f,\n"
    old_reset = "    g_settings.upscaler = d->upscaler;\n"
    new_reset = old_reset + "    g_settings.sharpness = d->sharpness;\n"
    old_parse = ('            g_settings.upscaler = !strcmp(val, "bilinear") ? UPSCALE_BILINEAR\n'
                 '#ifndef __APPLE__\n'
                 '                                : !strcmp(val, "sgsr1") ? UPSCALE_SGSR1\n'
                 '#endif\n'
                 '                                : UPSCALE_SHARP;\n')
    new_parse = ('            g_settings.upscaler = !strcmp(val, "bilinear") ? UPSCALE_BILINEAR\n'
                 '#ifndef __APPLE__\n'
                 '                                : !strcmp(val, "sgsr1") ? UPSCALE_SGSR1\n'
                 '#endif\n'
                 '                                : !strcmp(val, "harmony") ? UPSCALE_HARMONY\n'
                 '                                : !strcmp(val, "harmony_neural") ? UPSCALE_HARMONY_NEURAL\n'
                 '                                : UPSCALE_SHARP;\n'
                 '        else if (!strcmp(key, "sharpness")) {\n'
                 '            float s = (float)atof(val);\n'
                 '            g_settings.sharpness = s < 0.0f ? 0.0f : s > 1.0f ? 1.0f : s;\n'
                 '        }\n')
    old_save = ('    fprintf(f, "upscaler = %s\\n", g_settings.upscaler == UPSCALE_METALFX ? "metalfx" : g_settings.upscaler == UPSCALE_FSR1 ? "fsr1" :\n'
                '                                   g_settings.upscaler == UPSCALE_SGSR1 ? "sgsr1" : "bilinear");\n')
    new_save = ('    fprintf(f, "upscaler = %s\\n", g_settings.upscaler == UPSCALE_METALFX ? "metalfx" : g_settings.upscaler == UPSCALE_FSR1 ? "fsr1" :\n'
                '                                   g_settings.upscaler == UPSCALE_SGSR1 ? "sgsr1" : g_settings.upscaler == UPSCALE_HARMONY ? "harmony" :\n'
                '                                   g_settings.upscaler == UPSCALE_HARMONY_NEURAL ? "harmony_neural" : "bilinear");\n'
                '    fprintf(f, "sharpness = %.3f\\n", g_settings.sharpness);\n')
    for label, old, new in (("mobile defaults", old_mob, new_mob), ("desktop defaults", old_desk, new_desk),
                            ("reset sharpness", old_reset, new_reset), ("parse upscaler/sharpness", old_parse, new_parse),
                            ("save upscaler/sharpness", old_save, new_save)):
        if old not in raw:
            raise SystemExit(f"settings.c XEG patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    sc.write_text(raw, encoding="utf-8", errors="surrogateescape")

    ex = out / "runtime" / "nvn" / "vulkan" / "exec.c"
    raw = ex.read_text(encoding="utf-8", errors="surrogateescape")
    old_inc = '#include "vk_fpenv.h"\n'
    new_inc = old_inc + '#include "ohos_xeg_upscale.h"\n'
    old_guard = "    if (!on || (mode != UPSCALE_FSR1 && mode != UPSCALE_SGSR1)) return;\n"
    new_guard = "    if (!on || (mode != UPSCALE_FSR1 && mode != UPSCALE_SGSR1 && mode != UPSCALE_HARMONY && mode != UPSCALE_HARMONY_NEURAL)) return;\n"
    old_mark = '        gp_mark(cb, "scene upscale %ux%u -> %ux%u: %s", b->width, b->height, ow, oh, mode == UPSCALE_SGSR1 ? "sgsr1" : "easu");\n'
    new_mark = ('        gp_mark(cb, "scene upscale %ux%u -> %ux%u: %s", b->width, b->height, ow, oh,\n'
                '                mode == UPSCALE_SGSR1 ? "sgsr1" : mode == UPSCALE_HARMONY ? "harmony(xeg)" :\n'
                '                mode == UPSCALE_HARMONY_NEURAL ? "harmony_ai(xeg)" : "easu");\n')
    old_branch = ('        if (mode == UPSCALE_SGSR1) {\n'
                  '            float ps[8] = {1.0f / iw, 1.0f / ih, iw, ih, (float)ow, (float)oh};\n'
                  '            post_pass(cb, AB("sgsrfetch") == 1 ? "sgsr1f.frag" : "sgsr1.frag", in, 1, o, ps, false);\n'
                  '        } else {\n')
    new_branch = ('        if (mode == UPSCALE_HARMONY || mode == UPSCALE_HARMONY_NEURAL) {\n'
                  '            // OHOS: XEngine Kit spatial (GPU) or AI spatial upscale; on failure fall back to SGSR1.\n'
                  '            bool xeg_ok = (mode == UPSCALE_HARMONY_NEURAL)\n'
                  '                ? ohos_xeg_neural_upscale(g_vk.dev, cb, in[0], post_view(o), b->width, b->height, ow, oh,\n'
                  '                                          (int)b->format, g_settings.sharpness)\n'
                  '                : ohos_xeg_spatial_upscale(g_vk.dev, cb, in[0], post_view(o), b->width, b->height, ow, oh,\n'
                  '                                           (int)b->format, g_settings.sharpness);\n'
                  '            if (!xeg_ok) {\n'
                  '                LOG("[post] scene %ux%u -> %ux%u %s unavailable, falling back to sgsr1\\n",\n'
                  '                    b->width, b->height, ow, oh, mode == UPSCALE_HARMONY_NEURAL ? "harmony_ai(xeg)" : "harmony(xeg)");\n'
                  '                mode = UPSCALE_SGSR1;\n'
                  '                float ps[8] = {1.0f / iw, 1.0f / ih, iw, ih, (float)ow, (float)oh};\n'
                  '                post_pass(cb, "sgsr1.frag", in, 1, o, ps, false);\n'
                  '            }\n'
                  '        } else if (mode == UPSCALE_SGSR1) {\n'
                  '            float ps[8] = {1.0f / iw, 1.0f / ih, iw, ih, (float)ow, (float)oh};\n'
                  '            post_pass(cb, AB("sgsrfetch") == 1 ? "sgsr1f.frag" : "sgsr1.frag", in, 1, o, ps, false);\n'
                  '        } else {\n')
    old_log = ('            LOG("[post] scene %ux%u -> %s %ux%u (format %d)\\n", b->width, b->height, mode == UPSCALE_SGSR1 ? "sgsr1" : "fsr1",\n'
               '                ow, oh, b->format);\n')
    new_log = ('            LOG("[post] scene %ux%u -> %s %ux%u (format %d)\\n", b->width, b->height,\n'
               '                mode == UPSCALE_SGSR1 ? "sgsr1" : mode == UPSCALE_HARMONY_NEURAL ? "xeg_ai" :\n'
               '                mode == UPSCALE_HARMONY ? "xeg" : "fsr1",\n'
               '                ow, oh, b->format);\n')
    for label, old, new in (("xeg include", old_inc, new_inc), ("scene guard", old_guard, new_guard),
                            ("gp mark", old_mark, new_mark), ("xeg branch", old_branch, new_branch),
                            ("scene log", old_log, new_log)):
        if old not in raw:
            raise SystemExit(f"exec.c XEG patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    n_sharp = raw.count("exp2f(-0.2f)")
    if n_sharp != 2:
        raise SystemExit(f"exec.c XEG patch: expected 2 FSR1 sharpness literals, found {n_sharp}")
    raw = raw.replace("exp2f(-0.2f)", "exp2f(-fmaxf(0.0f, g_settings.sharpness))")
    ex.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_device_perf_ohos(path: pathlib.Path) -> None:
    """Enable the Android-tested performance paths in device.c on OHOS (targeted guards only).

    - async render thread (present split: backend_present on the game thread, vk_present_now on vk-render);
    - GPU timestamp dynamic resolution (vk_frame_gpu_ms from exec.c);
    - FIFO present default (stable 120 Hz pacing; LARECOMP_VK_PRESENT=mailbox/immediate overrides);
    - backend_reset/clear_window draining the render queue before vkDeviceWaitIdle.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    comb = "#if defined(__ANDROID__) || defined(__OHOS__)"
    repl = [
        ("#ifdef __ANDROID__\n// LARECOMP_VK_ASYNC (vulkan/async.c): the game's threads count",
         comb + "\n// LARECOMP_VK_ASYNC (vulkan/async.c): the game's threads count", 1),
        ("#ifdef __ANDROID__\n// For the freeze watchdog (watchdog.c): the render thread's and the game's counts",
         comb + "\n// For the freeze watchdog (watchdog.c): the render thread's and the game's counts", 1),
        ("#ifdef __ANDROID__\n// The game's half of a present: pacing, input, tests",
         comb + "\n// The game's half of a present: pacing, input, tests", 1),
        ("#ifdef __ANDROID__\nvoid vk_present_now(NvnTexture *t) {  // (the window's half of backend_present)",
         comb + "\nvoid vk_present_now(NvnTexture *t) {  // (the window's half of backend_present)", 1),
        ("#ifdef __ANDROID__\n    vk_timing_trace_frame(total_frames);\n    if (!vk_async_on()) present_game_half();",
         comb + "\n    vk_timing_trace_frame(total_frames);\n    if (!vk_async_on()) present_game_half();", 1),
        ("#ifdef __ANDROID__\n        // (Mali only for now - on other GPUs the scale works as before, blind; LARECOMP_DYN_GPU_TIME=1: any GPU)",
         comb + "\n        // (Mali only for now - on other GPUs the scale works as before, blind; LARECOMP_DYN_GPU_TIME=1: any GPU)", 1),
        ('#ifdef __ANDROID__\n    if (!e) e = "fifo";\n#endif',
         comb + '\n    if (!e) e = "fifo";\n#endif', 1),
    ]
    for old, new, _cnt in repl:
        if old not in raw:
            raise SystemExit(f"device.c perf OHOS patch pattern not found: {old[:80]} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    old_drain = "#ifdef __ANDROID__\n    vk_async_drain();\n#endif"
    new_drain = comb + "\n    vk_async_drain();\n#endif"
    n_drain = raw.count(old_drain)
    if n_drain != 2:
        raise SystemExit(f"device.c perf OHOS patch: expected 2 vk_async_drain guards, found {n_drain}")
    raw = raw.replace(old_drain, new_drain)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_device_heap_ohos(path: pathlib.Path) -> None:
    """Enable the VK_KHR_external_memory_fd guest-heap path (exec.c vk_heap_place) on OHOS.

    Maleoon 955 advertises VK_KHR_external_memory_fd + VK_KHR_buffer_device_address, so the heap can be exported as
    a GPU buffer, mapped at HEAP_BASE (mmap MAP_FIXED) and reached by shaders through a device address - the same
    zero-copy route Android uses on Mali. Opt-in (Settings heap_file / LARECOMP_VK_MEMFD=1); if export or mmap fails
    exec.c logs the reason and keeps CPU copies. Also enables bufferDeviceAddress in the device feature chain on OHOS.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_ext = "    free(ep);\n\n    // features the backend relies on"
    new_ext = """#ifdef __OHOS__
    // OHOS: guest heap as GPU memory through VK_KHR_external_memory_fd (exec.c vk_heap_place; opt-in heap_file).
    g_vk.mem_fd = has_ext(ep, ne, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
                  (g_vk.api >= VK_API_VERSION_1_1 || has_ext(ep, ne, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME));
    if (g_vk.mem_fd) ext[n_ext++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
    g_vk.mem_dmabuf = g_vk.mem_fd && has_ext(ep, ne, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
    if (g_vk.mem_dmabuf) ext[n_ext++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
    LOG("[vk-cap] OHOS memory export: fd %s, dma-buf %s, placed maps %s, host import %s\\n",
        g_vk.mem_fd ? "yes" : "no", g_vk.mem_dmabuf ? "yes" : "no",
        has_ext(ep, ne, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME) ? "yes" : "no",
        has_ext(ep, ne, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) ? "yes" : "no");
#endif
    free(ep);

    // features the backend relies on"""
    old_feat = "    vkGetPhysicalDeviceFeatures2(g_vk.phys, &have);\n#ifdef __ANDROID__\n    if (g_vk.api < VK_API_VERSION_1_3) {"
    new_feat = """    vkGetPhysicalDeviceFeatures2(g_vk.phys, &have);
#ifdef __OHOS__
    {
        VkPhysicalDeviceVulkan12Features oh12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 oq = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &oh12};
        vkGetPhysicalDeviceFeatures2(g_vk.phys, &oq);
        extern bool vk_heap_file_asked(void);
        g_vk.bda = g_vk.api >= VK_API_VERSION_1_2 && oh12.bufferDeviceAddress && vk_heap_file_asked();
        LOG("[vk-cap] OHOS bufferDeviceAddress %s (heap_file %s)\\n", g_vk.bda ? "yes" : "no",
            vk_heap_file_asked() ? "on" : "off");
    }
#endif
#ifdef __ANDROID__
    if (g_vk.api < VK_API_VERSION_1_3) {"""
    old_bda = "    VkPhysicalDeviceFeatures *b = &f.features, *h = &have.features;\n#ifdef __ANDROID__"
    new_bda = """    VkPhysicalDeviceFeatures *b = &f.features, *h = &have.features;
#ifdef __OHOS__
    f12.bufferDeviceAddress = g_vk.bda;
#endif
#ifdef __ANDROID__"""
    for label, old, new in (("OHOS memory export ext", old_ext, new_ext),
                            ("OHOS b12 feature query", old_feat, new_feat),
                            ("OHOS bda enable", old_bda, new_bda)):
        if old not in raw:
            raise SystemExit(f"device.c heap OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_perf_ohos(out: pathlib.Path) -> None:
    """OHOS performance patches (2026-12-22):

    1. Display-compositor scaling (settings.out_display, default on OHOS): shrink the swapchain to the final
       image's size while preserving the window aspect, then let the compositor scale it to the panel. On the
       10:7 3184x2232 screen a 1080-line output becomes 1920x1346 (16:9 box 1920x1080 + bars) instead of running
       the present + HDR compose passes over 7.1 MP; 720p becomes 1280x898.
    2. Maleoon auto in-place feedback reads: include Huawei vendor 0x19E5 in vk_inplace_auto() and the automatic
       resolve_feedback condition. Upstream enables it for ARM Mali (0x13B5) after shrine feedback copies were
       killing tile GPUs; Maleoon is also tile-based. Still selectable on the Settings page (auto/on/off).
    """
    dp = out / "runtime" / "nvn" / "vulkan" / "device.c"
    raw = dp.read_text(encoding="utf-8", errors="surrogateescape")

    old_anchor = "#ifdef __OHOS__\nstatic bool g_hdr_compose;\n"
    helper = '''#ifdef __OHOS__
// OHOS display scaling (g_settings.out_display / output_scaling=display): shrink the swapchain to the final
// image's size and let the compositor upscale it to the panel. Keeps the window aspect ratio so the compositor
// never stretches the picture; on a 10:7 3184x2232 panel a 1080-line 16:9 output becomes 1920x1346 (content box
// 1920x1080 + bars), while reshape/fill output caps the full-window canvas height at out_lines.
static void ohos_swap_size(int *w, int *h) {
    const int full_w = *w, full_h = *h;
    if (full_w <= 0 || full_h <= 0 || full_w < full_h || !g_settings.out_display) return;
    extern bool vk_low_ram(void);
    int out_lines = g_settings.out_lines == OUT_AUTO ? (vk_low_ram() ? 720 : 1080) : g_settings.out_lines;
    if (out_lines <= 0) return;
    double shape = ((double)full_w / (double)full_h) / (16.0 / 9.0);
    extern bool widescreen_allowed(void);
    extern bool widescreen_tall_shape(double shape);
    bool reshape = (widescreen_allowed() && (shape > 1.005 || widescreen_tall_shape(shape))) ||
                   g_settings.aspect == ASPECT_STRETCH;
    int th;
    if (reshape) {
        if (out_lines >= full_h) return;
        th = out_lines;  // output_scale caps the full-window canvas height at out_lines
    } else {
        double fit = fmin((double)full_w / 1920.0, (double)full_h / 1080.0);
        double box_h = 1080.0 * fit;  // 16:9 picture box height in window pixels
        if (out_lines >= box_h) return;
        th = (int)lround((double)full_h * ((double)out_lines / box_h));
    }
    if (th <= 0 || th >= full_h) return;
    int tw = (int)(((int64_t)full_w * th / full_h) & ~(int64_t)1);
    th &= ~1;
    if (tw < 2 || th < 2) return;
    static int logged_w, logged_h;
    if (tw != logged_w || th != logged_h) {
        logged_w = tw, logged_h = th;
        LOG("[vk] display scaling: swapchain %dx%d (window %dx%d, out_lines %d, %s)\\n",
            tw, th, full_w, full_h, out_lines, reshape ? "reshape/fill" : "16:9 box");
    }
    *w = tw;
    *h = th;
}
#endif

'''
    if raw.count(old_anchor) != 1:
        raise SystemExit(f"device.c perf OHOS patch: g_hdr_compose anchor count {raw.count(old_anchor)} != 1")
    raw = raw.replace(old_anchor, helper + old_anchor, 1)

    # BOTW's OHOS path goes through vk_backend_swapchain_usage()/vk_backend_composite_alpha() (the same branch as
    # Android). TOTK upstream only does that for __ANDROID__; on OHOS it asks for TRANSFER_DST unconditionally and
    # forces OPAQUE alpha even if the surface doesn't advertise them. Request only supported usage/alpha on OHOS too.
    old_usage = (
        "#ifdef __ANDROID__  // (only the usages and composition the surface supports: drivers differ)\n"
    )
    new_usage = (
        "#if defined(__ANDROID__) || defined(__OHOS__)  // (only the usages and composition the surface supports: drivers differ)\n"
    )
    if raw.count(old_usage) != 1:
        raise SystemExit(f"device.c perf OHOS patch: swapchain usage anchor count {raw.count(old_usage)} != 1")
    raw = raw.replace(old_usage, new_usage, 1)

    old_sc = (
        "#ifdef __OHOS__\n"
        "    int osw = w, osh = h;\n"
        "    if (osw < osh) { int t = osw; osw = osh; osh = t; }\n"
        "    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    if (ext.width < ext.height) ext = (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n")
    new_sc = (
        "#ifdef __OHOS__\n"
        "    int osw = w, osh = h;\n"
        "    if (osw < osh) { int t = osw; osw = osh; osh = t; }\n"
        "    int cw = osw, ch = osh;\n"
        "    ohos_swap_size(&cw, &ch);\n"
        "    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    if (ext.width < ext.height) ext = (VkExtent2D){(uint32_t)osw, (uint32_t)osh};\n"
        "    if (cw != osw || ch != osh) ext = (VkExtent2D){(uint32_t)cw, (uint32_t)ch};\n"
        "    VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;\n")
    if raw.count(old_sc) != 1:
        raise SystemExit(f"device.c perf OHOS patch: OHOS swapchain branch count {raw.count(old_sc)} != 1")
    raw = raw.replace(old_sc, new_sc, 1)

    old_begin = (
        "#else\n"
        "    int sw = w, sh = h;\n"
        "    bool b_flip = false;\n"
        "#endif\n"
        "    if (!g_vk.swapchain || b_flip || (uint32_t)sw != g_vk.sc_extent.width || (uint32_t)sh != g_vk.sc_extent.height)\n")
    new_begin = (
        "#else\n"
        "    int sw = w, sh = h;\n"
        "#ifdef __OHOS__\n"
        "    ohos_swap_size(&sw, &sh);\n"
        "#endif\n"
        "    bool b_flip = false;\n"
        "#endif\n"
        "    if (!g_vk.swapchain || b_flip || (uint32_t)sw != g_vk.sc_extent.width || (uint32_t)sh != g_vk.sc_extent.height)\n")
    if raw.count(old_begin) != 1:
        raise SystemExit(f"device.c perf OHOS patch: vk_frame_begin swap_size anchor count {raw.count(old_begin)} != 1")
    raw = raw.replace(old_begin, new_begin, 1)

    old_swap_k = (
        "#ifdef __ANDROID__\n"
        "        // (LARECOMP_SWAP_H: the game's sizes from the window's own, as without it - only where the image goes is scaled\n")
    new_swap_k = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n"
        "        // (LARECOMP_SWAP_H / OHOS out_display: the game's sizes from the window's own, scaled to the smaller swapchain)\n")
    if raw.count(old_swap_k) != 1:
        raise SystemExit(f"device.c perf OHOS patch: present swap_k anchor count {raw.count(old_swap_k)} != 1")
    raw = raw.replace(old_swap_k, new_swap_k, 1)

    old_auto = "bool vk_inplace_auto(void) { return vk_adreno_7xx_8xx(g_vk.props.deviceName) || g_vk.props.vendorID == 0x13B5; }"
    new_auto = (
        "bool vk_inplace_auto(void) {\n"
        "    // OHOS Maleoon (0x19E5): tile-based GPU like ARM Mali (#73); opt out from Settings feedback_inplace=off.\n"
        "    return vk_adreno_7xx_8xx(g_vk.props.deviceName) || g_vk.props.vendorID == 0x13B5 ||\n"
        "           g_vk.props.vendorID == 0x19E5;\n"
        "}"
    )
    if raw.count(old_auto) != 1:
        raise SystemExit(f"device.c perf OHOS patch: vk_inplace_auto anchor count {raw.count(old_auto)} != 1")
    raw = raw.replace(old_auto, new_auto, 1)

    # BOTW creates the OHOS window with SDL_WINDOW_FULLSCREEN already set; TOTK's upstream only sets it on Android.
    # With the flag SDL sizes the window from the display bounds and runs SDL_SetWindowFullscreen during creation
    # (while the window is still hidden), which is the path whose surface geometry BOTW's display scaling relies on.
    old_flags = (
        "#ifdef __ANDROID__\n"
        "    wflags |= SDL_WINDOW_FULLSCREEN;  // (immersive: no system bars)\n"
        "#endif\n"
    )
    new_flags = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n"
        "    wflags |= SDL_WINDOW_FULLSCREEN;  // (immersive: no system bars)\n"
        "#endif\n"
    )
    if raw.count(old_flags) != 1:
        raise SystemExit(f"device.c perf OHOS patch: fullscreen wflags anchor count {raw.count(old_flags)} != 1")
    raw = raw.replace(old_flags, new_flags, 1)

    old_fs = (
        "#ifdef __ANDROID__\n"
        "    SDL_SetWindowFullscreen(window, true);  // (always: the whole screen, system bars hidden)\n"
    )
    new_fs = (
        "#if defined(__ANDROID__) || defined(__OHOS__)\n"
        "    // OHOS must use SDL's own full-screen window path (like BOTW): without it SDL's native window keeps a\n"
        "    // smaller buffer geometry, and after the swapchain is shrunk for display scaling the surface is shown\n"
        "    // only in a top-left box instead of stretching to the panel.\n"
        "    SDL_SetWindowFullscreen(window, true);  // (always: the whole screen, system bars hidden)\n"
    )
    if raw.count(old_fs) != 1:
        raise SystemExit(f"device.c perf OHOS patch: fullscreen anchor count {raw.count(old_fs)} != 1")
    raw = raw.replace(old_fs, new_fs, 1)

    # Periodic single-frame GPU profile for automated captures: instead of needing to know the absolute frame number
    # (title/loading time varies), LARECOMP_GPUPROF_EVERY=<frames> profiles one steady frame every N frames after
    # LARECOMP_GPUPROF_FROM (default 300), at most LARECOMP_GPUPROF_MAX (default 8). Logs use the existing [gpuprof].
    old_gp = '        const char *e = getenv("LARECOMP_GPUPROF_AT");\n'
    new_gp = (
        '        {   // OHOS perf suite: periodic [gpuprof] capture (LARECOMP_GPUPROF_EVERY/FROM/MAX)\n'
        '            static long gp_every, gp_from, gp_max, gp_n;\n'
        '            static bool gp_init;\n'
        '            if (!gp_init) {\n'
        '                gp_init = true;\n'
        '                gp_every = getenv("LARECOMP_GPUPROF_EVERY") ? atol(getenv("LARECOMP_GPUPROF_EVERY")) : 0;\n'
        '                gp_from = getenv("LARECOMP_GPUPROF_FROM") ? atol(getenv("LARECOMP_GPUPROF_FROM")) : 300;\n'
        '                gp_max = getenv("LARECOMP_GPUPROF_MAX") ? atol(getenv("LARECOMP_GPUPROF_MAX")) : 8;\n'
        '            }\n'
        '            if (gp_every > 0 && gp_from >= 0 && gp_n < gp_max && total_frames >= (uint64_t)gp_from &&\n'
        '                ((total_frames - (uint64_t)gp_from) % (uint64_t)gp_every) == 0) {\n'
        '                g_gpuprof_frame = true;\n'
        '                gp_n++;\n'
        '            }\n'
        '        }\n'
        '        const char *e = getenv("LARECOMP_GPUPROF_AT");\n'
    )
    if raw.count(old_gp) != 1:
        raise SystemExit(f"device.c perf OHOS patch: gpuprof anchor count {raw.count(old_gp)} != 1")
    raw = raw.replace(old_gp, new_gp, 1)
    dp.write_text(raw, encoding="utf-8", errors="surrogateescape")

    ep = out / "runtime" / "nvn" / "vulkan" / "exec.c"
    raw = ep.read_text(encoding="utf-8", errors="surrogateescape")
    old_inplace = "                                    (vk_driver_is_turnip() || g_vk.props.vendorID == 0x13B5));"
    new_inplace = "                                    (vk_driver_is_turnip() || g_vk.props.vendorID == 0x13B5 || g_vk.props.vendorID == 0x19E5));"
    if raw.count(old_inplace) != 1:
        raise SystemExit(f"exec.c perf OHOS patch: inplace auto anchor count {raw.count(old_inplace)} != 1")
    raw = raw.replace(old_inplace, new_inplace, 1)
    ep.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_kernel_pin_ohos(path: pathlib.Path) -> None:
    """After widening kernel.c, pin guest threads (main + job workers) to the big cluster via openharmony.c."""
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old = ("#if defined(__ANDROID__) || defined(__OHOS__)\n"
           "    plat_thread_unpin();  // (not the presenting thread's fast cores: platform.h)\n"
           "    t->tid = (int32_t)gettid();")
    new = ("#if defined(__ANDROID__) || defined(__OHOS__)\n"
           "    plat_thread_unpin();  // (not the presenting thread's fast cores: platform.h)\n"
           "#ifdef __OHOS__\n"
           "    { extern void plat_guest_thread_pin(void); plat_guest_thread_pin(); }\n"
           "#endif\n"
           "    t->tid = (int32_t)gettid();")
    if old not in raw:
        raise SystemExit("kernel.c pin OHOS patch pattern not found (upstream changed?)")
    raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_objects_ohos(path: pathlib.Path) -> None:
    """objects.c is now in WIDEN_FILES (whole-file guards): its present/fence/sync-lag/async blocks are active.

    Keep the forward declarations that the earlier targeted patch added; after widen the declarations inside the
    widened blocks are already visible, so nothing else to rewrite here.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    if "#if defined(__ANDROID__) || defined(__OHOS__)\nint g_present_interval" not in raw:
        raise SystemExit("objects.c OHOS patch: expected widened present-interval block (upstream changed?)")
    # Make sure kernel_blocking_* are declared before the first use in the widened helpers (same as the old patch).
    if "void kernel_blocking_begin(void);" not in raw:
        raise SystemExit("objects.c OHOS patch: kernel_blocking_begin declaration missing")
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_textures_ohos(path: pathlib.Path) -> None:
    """Make textures.c safe with the OHOS async vk-render thread (without enabling Android-only BC/AHB/Turnip paths).

    Upstream guards the dead-image list lock and every vk_async_drain() in textures.c with __ANDROID__, because the
    async render thread was an Android-only optimization. OHOS enables it too (LARECOMP_VK_ASYNC=1 by default), so
    leaving these off is a real race: the game and render threads mutate the dead list concurrently, and textures can
    be destroyed/uploaded while the render thread is still translating commands that use them. Widen only these blocks;
    BC decode, AHB/Turnip format lists and tex_discard stay off on OHOS.
    """
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    reps = [
        ("dead list lock",
         "#ifdef __ANDROID__\n"
         "// (the render thread (vulkan/async.c) collects and defers too, the game thread meanwhile: the list grew under a\n"
         "// collection - a crash in free() after a level change)\n",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "// (the render thread (vulkan/async.c) collects and defers too, the game thread meanwhile: the list grew under a\n"
         "// collection - a crash in free() after a level change)\n"),
        ("destroy/upload async drain",
         "#ifdef __ANDROID__\n"
         "    extern void vk_async_drain(void);\n"
         "    vk_async_drain();  // (the render thread idle: vulkan/async.c)\n"
         "#endif",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "    extern void vk_async_drain(void);\n"
         "    vk_async_drain();  // (the render thread idle: vulkan/async.c)\n"
         "#endif"),
        ("readback async declarations",
         "#ifdef __ANDROID__\n"
         "    extern bool vk_async_on(void);\n"
         "    extern void vk_async_drain(void);\n"
         "    extern void kernel_blocking_begin(void), kernel_blocking_end(void);\n"
         "#endif",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "    extern bool vk_async_on(void);\n"
         "    extern void vk_async_drain(void);\n"
         "    extern void kernel_blocking_begin(void), kernel_blocking_end(void);\n"
         "#endif"),
        ("readback async drain",
         "#ifdef __ANDROID__\n"
         "        // (the render thread idle, as every other use of the renderer from a game thread - vulkan/async.c: its draws\n"
         "        // translated and submitted, nothing recording while this runs)\n"
         "        if (vk_async_on()) vk_async_drain();\n"
         "#endif",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "        // (the render thread idle, as every other use of the renderer from a game thread - vulkan/async.c: its draws\n"
         "        // translated and submitted, nothing recording while this runs)\n"
         "        if (vk_async_on()) vk_async_drain();\n"
         "#endif"),
        ("readback blocking begin",
         "#ifdef __ANDROID__\n"
         "    kernel_blocking_begin();  // (a wait for the GPU: core 0 to the game's other threads, kernel.c)\n"
         "#endif",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "    kernel_blocking_begin();  // (a wait for the GPU: core 0 to the game's other threads, kernel.c)\n"
         "#endif"),
        ("readback blocking end",
         "#ifdef __ANDROID__\n"
         "    kernel_blocking_end();\n"
         "#endif",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n"
         "    kernel_blocking_end();\n"
         "#endif"),
    ]
    for label, old, new in reps:
        n = raw.count(old)
        need = 2 if label == "destroy/upload async drain" else 1
        if n != need:
            raise SystemExit(f"textures.c OHOS patch: {label} expected {need} occurrence(s), found {n} (upstream changed?)")
        raw = raw.replace(old, new)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_input_ohos(path: pathlib.Path) -> None:
    """Merge the OHOS pad/touch bridge into hle/input.c: expose g_touch_* and tick the bridge once per presented frame."""
    raw = path.read_text(encoding="utf-8", errors="surrogateescape")
    old_guard = ("#ifdef __ANDROID__\n"
                 "extern _Atomic uint64_t g_touch_buttons;  // runtime/ui/touch_controls.mm: the on-screen controls")
    new_guard = ("#if defined(__ANDROID__) || defined(__OHOS__)\n"
                 "extern _Atomic uint64_t g_touch_buttons;  // runtime/ui/touch_controls.mm / OHOS overlay/hle/ohos_pad.c")
    old_frame = "void input_frame(uint64_t frame) {\n    if (g_pad_obj && getenv(\"LARECOMP_DUMP_PAD\")"
    new_frame = ("#ifdef __OHOS__\n"
                 "extern void totk_ohos_tick(void);\n"
                 "#endif\n"
                 "void input_frame(uint64_t frame) {\n"
                 "#ifdef __OHOS__\n"
                 "    totk_ohos_tick();\n"
                 "#endif\n"
                 "    if (g_pad_obj && getenv(\"LARECOMP_DUMP_PAD\")")
    for label, old, new in (("touch macro guard", old_guard, new_guard), ("input_frame tick", old_frame, new_frame)):
        if old not in raw:
            raise SystemExit(f"input.c OHOS patch pattern not found: {label} (upstream changed?)")
        raw = raw.replace(old, new, 1)
    path.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_hdr_ohos(out: pathlib.Path) -> None:
    """OHOS HDR10/HDR Vivid port (from BOTWRecomp 2026-12-21 07:39 round, default off).
    - shaders.c present.frag: BT.2020/PQ encode + BT.2446-style brightness curve (push constants 48 bytes)
    - exec.c: 48-byte present push constants (vertex 32 + fragment tune 16), HDR encode in vk_present_rotate
    - device.c: OHOS 10-bit swapchain selection when hdr=hdr10/vivid, intermediate compose pass, metadata, live poll
    - settings.c/h: HDR + display capability keys (default hdr=off; settings_save preserves them)
    """
    # ---- shaders.c: present.frag HDR encode (same shader as BOTWRecomp) ----
    sp = out / "runtime" / "nvn" / "vulkan" / "shaders.c"
    raw = sp.read_text(encoding="utf-8", errors="surrogateescape")
    old_sh = r'''    if (!strcmp(name, "present.frag")) {
        *stage = STAGE_FRAGMENT;
        return "#version 450\n"
               "layout(set = 0, binding = 0) uniform sampler2D t;\n"
               "layout(location = 0) in vec2 uv;\n"
               "layout(location = 0) out vec4 o;\n"
               "void main() { o = vec4(texture(t, uv).rgb, 1.0); }\n";
    }'''
    new_sh = r'''    if (!strcmp(name, "present.frag")) {
        *stage = STAGE_FRAGMENT;
        return "#version 450\n"
               "layout(set = 0, binding = 0) uniform sampler2D t;\n"
               "layout(push_constant) uniform P { vec4 a; vec4 crop; vec4 tune; } pc;\n"
               "layout(location = 0) in vec2 uv;\n"
               "layout(location = 0) out vec4 o;\n"
               "vec3 oh_srgb_to_lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }\n"
               "vec3 oh_pq(vec3 v) {\n"
               "    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;\n"
               "    vec3 p = pow(max(v, vec3(0.0)), vec3(m1));\n"
               "    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));\n"
               "}\n"
               "void main() {\n"
               "    vec3 c = texture(t, uv).rgb;\n"
               "    if (pc.a.z > 0.5) {\n"
               "        vec3 lin = oh_srgb_to_lin(clamp(c, 0.0, 1.0));\n"
               "        float white = pc.a.w > 1.0 ? pc.a.w : 203.0;\n"
               "        float curve_on = pc.tune.x;\n"
               "        float gamma = pc.tune.y > 0.01 ? pc.tune.y : 1.0;\n"
               "        float gain = pc.tune.z > 0.01 ? pc.tune.z : 1.0;\n"
               "        float knee = clamp(pc.tune.w > 0.01 ? pc.tune.w : 0.60, 0.10, 0.95);\n"
               "        float Y = dot(lin, vec3(0.2126, 0.7152, 0.0722));\n"
               "        float Yout = Y;\n"
               "        if (curve_on > 0.5) {\n"
               "            float Yg = pow(clamp(Y, 0.0, 1.0), gamma);\n"
               "            Yout = Yg;\n"
               "            if (Yg > knee && abs(gain - 1.0) > 0.0001) {\n"
               "                float t = clamp((Yg - knee) / (1.0 - knee), 0.0, 1.0);\n"
               "                float t2 = t * t, t3 = t2 * t;\n"
               "                float h00 = 2.0 * t3 - 3.0 * t2 + 1.0;\n"
               "                float h10 = t3 - 2.0 * t2 + t;\n"
               "                float h01 = -2.0 * t3 + 3.0 * t2;\n"
               "                Yout = h00 * knee + h10 * (1.0 - knee) + h01 * gain;\n"
               "            }\n"
               "        }\n"
               "        float sc = Y > 0.00001 ? Yout / Y : 1.0;\n"
               "        vec3 bt = mat3(0.6274039, 0.0690973, 0.0163914, 0.3292816, 0.9195404, 0.0880132, 0.0433138, 0.0113612, 0.8955953) * (lin * sc);\n"
               "        float lim = curve_on > 0.5 ? gain : 1.0;\n"
               "        float mx = max(bt.r, max(bt.g, bt.b));\n"
               "        if (mx > lim) bt *= lim / mx;\n"
               "        c = oh_pq(max(bt, vec3(0.0)) * (white / 10000.0));\n"
               "    }\n"
               "    o = vec4(c, 1.0);\n"
               "}\n";
    }'''
    if raw.count(old_sh) != 1:
        raise SystemExit("shaders.c HDR patch: present.frag pattern not found")
    raw = raw.replace(old_sh, new_sh, 1)
    sp.write_text(raw, encoding="utf-8", errors="surrogateescape")

    # ---- exec.c: HDR include + 48-byte push constants + final-pass encode ----
    ep = out / "runtime" / "nvn" / "vulkan" / "exec.c"
    raw = ep.read_text(encoding="utf-8", errors="surrogateescape")
    reps = [
        ("exec.c HDR include",
         '#include "ohos_xeg_upscale.h"\n',
         '#include "ohos_xeg_upscale.h"\n#include "../../ohos_hdr.h"\n'),
        ("exec.c present_layout 48 bytes",
         "        VkPushConstantRange r = {VK_SHADER_STAGE_VERTEX_BIT, 0, 32};",
         "        VkPushConstantRange r = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48};"),
        ("exec.c vk_present_draw push constants",
         "    VkViewport vp = {vx, vy, vw, vh, 0, 1};\n"
         "    vkCmdSetViewport(cb, 0, 1, &vp);\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, pv);\n"
         "    ss_forget();  // (static-VI pipeline and another layout: draws bind their state again; from BOTWRecomp 8146cfa)",
         "    VkViewport vp = {vx, vy, vw, vh, 0, 1};\n"
         "    vkCmdSetViewport(cb, 0, 1, &vp);\n"
         "    float pv48[12] = {pv[0], pv[1], pv[2], pv[3], pv[4], pv[5], pv[6], pv[7], 0.0f, 1.0f, 1.0f, 0.60f};\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, pv48);\n"
         "    ss_forget();  // (static-VI pipeline and another layout: draws bind their state again; from BOTWRecomp 8146cfa)"),
        ("exec.c vk_present_rotate HDR",
         "    float pv[8] = {0, (float)mode, 0, 0, 0, 0, 1, 1};\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, pv);\n"
         "    ss_forget();\n"
         "    vkCmdDraw(cb, 3, 1, 0, 0);",
         "    float pv[12] = {0, (float)mode, 0, 0, 0, 0, 1, 1, 0, 1, 1, 0.60f};\n"
         "    if (ohos_hdr_should_encode()) {\n"
         "        pv[2] = 1.0f;\n"
         "        pv[3] = (float)ohos_hdr_white_nits();\n"
         "        float tune[4] = {0, 1, 1, 0.60f};\n"
         "        ohos_hdr_get_tune(tune);\n"
         "        pv[8] = tune[0]; pv[9] = tune[1]; pv[10] = tune[2]; pv[11] = tune[3];\n"
         "    }\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, pv);\n"
         "    ss_forget();\n"
         "    vkCmdDraw(cb, 3, 1, 0, 0);"),
        ("exec.c save_texture push constants",
         "    float pv[8] = {renderer_origin_lower_left() && !strstr(path, \"window\") ? 1.0f : 0.0f, 0, 0, 0, crop[0], crop[1], crop[2], crop[3]};\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, pv);",
         "    float pv[12] = {renderer_origin_lower_left() && !strstr(path, \"window\") ? 1.0f : 0.0f, 0, 0, 0, crop[0], crop[1], crop[2], crop[3],\n"
         "                    0.0f, 1.0f, 1.0f, 0.60f};\n"
         "    vkCmdPushConstants(cb, present_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48, pv);"),
    ]
    for label, old, new in reps:
        if raw.count(old) != 1:
            raise SystemExit(f"exec.c HDR patch: {label} expected 1 occurrence, found {raw.count(old)}")
        raw = raw.replace(old, new, 1)
    ep.write_text(raw, encoding="utf-8", errors="surrogateescape")

    # ---- device.c: HDR device caps/ext + OHOS 10-bit swapchain + compose pass + metadata/poll ----
    dp = out / "runtime" / "nvn" / "vulkan" / "device.c"
    raw = dp.read_text(encoding="utf-8", errors="surrogateescape")
    reps = [
        ("device.c HDR include",
         '#include "../../settings.h"\n',
         '#include "../../ohos_hdr.h"\n#include "../../settings.h"\n'),
        ("device.c instance ext size",
         "    const char *ext[16];\n"
         "    uint32_t n_ext = 0;\n"
         "    for (Uint32 i = 0; i < n_sdl && n_ext < 14; i++) ext[n_ext++] = sdl_ext[i];\n",
         "    const char *ext[20];\n"
         "    uint32_t n_ext = 0;\n"
         "    for (Uint32 i = 0; i < n_sdl && n_ext < 14; i++) ext[n_ext++] = sdl_ext[i];\n"
         "#ifdef __OHOS__\n"
         "    {\n"
         "        uint32_t ni = 0;\n"
         "        vkEnumerateInstanceExtensionProperties(NULL, &ni, NULL);\n"
         "        VkExtensionProperties *ie = ni ? (VkExtensionProperties *)malloc(sizeof(VkExtensionProperties) * ni) : NULL;\n"
         "        if (ie) {\n"
         "            if (vkEnumerateInstanceExtensionProperties(NULL, &ni, ie) == VK_SUCCESS)\n"
         "                for (uint32_t i = 0; i < ni && n_ext < 17; i++)\n"
         "                    if (!strcmp(ie[i].extensionName, \"VK_EXT_swapchain_colorspace\")) { ext[n_ext++] = \"VK_EXT_swapchain_colorspace\"; break; }\n"
         "            free(ie);\n"
         "        }\n"
         "    }\n"
         "#endif\n"),
        ("device.c HDR caps in create_device",
         "#ifdef __OHOS__\n"
         "    { extern void ohos_xeg_probe(void *); ohos_xeg_probe(g_vk.phys); }  // XEG/RT/FG capabilities -> xeg-caps.txt\n"
         "#endif\n",
         "#ifdef __OHOS__\n"
         "    { extern void ohos_xeg_probe(void *); ohos_xeg_probe(g_vk.phys); }  // XEG/RT/FG capabilities -> xeg-caps.txt\n"
         "    ohos_hdr_load();\n"
         "    bool hdr_meta_avail = has_ext(ep, ne, \"VK_EXT_hdr_metadata\");\n"
         "    bool hdr_vivid_avail = has_ext(ep, ne, \"VK_HUAWEI_hdr_vivid\");\n"
         "    bool hdr_vivid_feat = false;\n"
         "    if (hdr_vivid_avail) {\n"
         "        VkPhysicalDeviceHdrVividFeaturesHUAWEI hv_have = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HDR_VIVID_FEATURES_HUAWEI };\n"
         "        VkPhysicalDeviceFeatures2 hv_q = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &hv_have };\n"
         "        vkGetPhysicalDeviceFeatures2(g_vk.phys, &hv_q);\n"
         "        hdr_vivid_feat = hv_have.hdrVivid != VK_FALSE;\n"
         "    }\n"
         "    ohos_hdr_set_device_caps(hdr_meta_avail, hdr_vivid_avail, hdr_vivid_feat);\n"
         "    bool hdr_use_meta = ohos_hdr_requested_mode() != 0 && hdr_meta_avail;\n"
         "    bool hdr_use_vivid = ohos_hdr_requested_mode() == 2 && hdr_vivid_avail && hdr_vivid_feat;\n"
         "    LOG(\"[hdr] device caps: requested=%d hdr_meta_ext=%d vivid_ext=%d vivid_feature=%d use_meta=%d use_vivid=%d\\n\",\n"
         "        ohos_hdr_requested_mode(), hdr_meta_avail ? 1 : 0, hdr_vivid_avail ? 1 : 0, hdr_vivid_feat ? 1 : 0,\n"
         "        hdr_use_meta ? 1 : 0, hdr_use_vivid ? 1 : 0);\n"
         "#endif\n"),
        ("device.c HDR ext enable",
         "    ext[n_ext++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;\n",
         "    ext[n_ext++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;\n"
         "#ifdef __OHOS__\n"
         "    if (hdr_use_meta) ext[n_ext++] = \"VK_EXT_hdr_metadata\";\n"
         "    if (hdr_use_vivid) ext[n_ext++] = \"VK_HUAWEI_hdr_vivid\";\n"
         "#endif\n"),
        ("device.c HDR Vivid feature chain",
         "    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f, .queueCreateInfoCount = 1,\n",
         "#ifdef __OHOS__\n"
         "    VkPhysicalDeviceHdrVividFeaturesHUAWEI hdr_vivid_enable = {\n"
         "        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HDR_VIVID_FEATURES_HUAWEI, .hdrVivid = VK_TRUE};\n"
         "    if (hdr_use_vivid) { hdr_vivid_enable.pNext = f.pNext; f.pNext = &hdr_vivid_enable; }\n"
         "#endif\n"
         "    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f, .queueCreateInfoCount = 1,\n"),
        ("device.c OHOS compose state before create_swapchain",
         "static void create_swapchain(void) {\n",
         "#ifdef __OHOS__\n"
         "static bool g_hdr_compose;\n"
         "static VkImage g_hdr_swap_img[VK_MAX_SWAP_IMAGES];\n"
         "static VkImageView g_hdr_swap_view[VK_MAX_SWAP_IMAGES];\n"
         "static VmaAllocation g_hdr_mem[VK_MAX_SWAP_IMAGES];\n"
         "static VkExtent2D g_hdr_ext;\n"
         "static uint32_t g_hdr_n;\n"
         "static void hdr_compose_release(void) {\n"
         "    for (uint32_t i = 0; i < g_hdr_n; i++) {\n"
         "        if (g_hdr_swap_view[i]) { vk_rp_forget_view(g_hdr_swap_view[i]); vkDestroyImageView(g_vk.dev, g_hdr_swap_view[i], NULL); g_hdr_swap_view[i] = VK_NULL_HANDLE; }\n"
         "        if (g_vk.sc_images[i]) { vmaDestroyImage(g_vk.vma, g_vk.sc_images[i], g_hdr_mem[i]); g_vk.sc_images[i] = VK_NULL_HANDLE; g_hdr_mem[i] = VK_NULL_HANDLE; }\n"
         "    }\n"
         "    g_hdr_n = 0;\n"
         "}\n"
         "#endif\n\n"
         "static void create_swapchain(void) {\n"
         "#ifdef __OHOS__\n"
         "    ohos_hdr_load();\n"
         "    g_hdr_compose = false;\n"
         "#endif\n"),
        ("device.c OHOS HDR format selection",
         "    for (uint32_t i = 0; i < nf; i++)\n"
         "        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; break; }\n"
         "    uint32_t count = caps.minImageCount + 1;\n",
         "    for (uint32_t i = 0; i < nf; i++)\n"
         "        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; break; }\n"
         "#ifdef __OHOS__\n"
         "    for (uint32_t i = 0; i < nf; i++)\n"
         "        LOG(\"[hdr] surface format[%u]: fmt=%#x (%s) cs=%#x (%s)\\n\", i, (unsigned)fmts[i].format,\n"
         "            ohos_hdr_format_name(fmts[i].format), (unsigned)fmts[i].colorSpace, ohos_hdr_colorspace_name(fmts[i].colorSpace));\n"
         "    bool hdr_want_sc = ohos_hdr_requested_mode() != OHOS_HDR_MODE_OFF;\n"
         "    if (hdr_want_sc) {\n"
         "        int best = -1, best_score = -1;\n"
         "        for (uint32_t i = 0; i < nf; i++) {\n"
         "            if (fmts[i].format == VK_FORMAT_UNDEFINED || !ohos_hdr_is_10bit_format(fmts[i].format)) continue;\n"
         "            int score = 10;\n"
         "            if (fmts[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) score += 100;\n"
         "            else if (fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) score += 20;\n"
         "            if (fmts[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) score += 10;\n"
         "            if (score > best_score) best_score = score, best = (int)i;\n"
         "        }\n"
         "        if (best >= 0) {\n"
         "            sf = fmts[best];\n"
         "            LOG(\"[hdr] selected 10-bit surface: fmt=%s (%#x) cs=%s (%#x) score=%d\\n\", ohos_hdr_format_name(sf.format),\n"
         "                (unsigned)sf.format, ohos_hdr_colorspace_name(sf.colorSpace), (unsigned)sf.colorSpace, best_score);\n"
         "        } else {\n"
         "            LOG(\"[hdr] no 10-bit surface format advertised; staying SDR\\n\");\n"
         "        }\n"
         "    }\n"
         "    g_hdr_compose = hdr_want_sc && ohos_hdr_is_10bit_format(sf.format);\n"
         "    if (g_hdr_compose) {\n"
         "        LOG(\"[hdr] compose pass enabled (identity): %ux%u intermediate -> 10-bit window\\n\", ext.width, ext.height);\n"
         "    }\n"
         "#endif\n"
         "    uint32_t count = caps.minImageCount + 1;\n"),
        ("device.c OHOS hdr compose release",
         "    for (uint32_t i = 0; i < g_vk.sc_count; i++) vk_rp_forget_view(g_vk.sc_views[i]), vkDestroyImageView(g_vk.dev, g_vk.sc_views[i], NULL);\n"
         "#ifdef __ANDROID__\n"
         "    prerot_release();\n"
         "#endif\n"
         "    if (old) vkDestroySwapchainKHR(g_vk.dev, old, NULL);\n",
         "    for (uint32_t i = 0; i < g_vk.sc_count; i++) vk_rp_forget_view(g_vk.sc_views[i]), vkDestroyImageView(g_vk.dev, g_vk.sc_views[i], NULL);\n"
         "#ifdef __ANDROID__\n"
         "    prerot_release();\n"
         "#endif\n"
         "#ifdef __OHOS__\n"
         "    hdr_compose_release();\n"
         "#endif\n"
         "    if (old) vkDestroySwapchainKHR(g_vk.dev, old, NULL);\n"),
        ("device.c OHOS hdr compose intermediates",
         "    g_vk.sc_count = VK_MAX_SWAP_IMAGES;\n"
         "    vkGetSwapchainImagesKHR(g_vk.dev, g_vk.swapchain, &g_vk.sc_count, g_vk.sc_images);\n"
         "#endif\n"
         "    for (uint32_t i = 0; i < g_vk.sc_count; i++) {\n",
         "    g_vk.sc_count = VK_MAX_SWAP_IMAGES;\n"
         "    vkGetSwapchainImagesKHR(g_vk.dev, g_vk.swapchain, &g_vk.sc_count, g_vk.sc_images);\n"
         "#endif\n"
         "#ifdef __OHOS__\n"
         "    if (g_hdr_compose) {\n"
         "        if (g_vk.sc_count > VK_MAX_SWAP_IMAGES) g_vk.sc_count = VK_MAX_SWAP_IMAGES;\n"
         "        for (uint32_t i = 0; i < g_vk.sc_count; i++) {\n"
         "            g_hdr_swap_img[i] = g_vk.sc_images[i];\n"
         "            VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_hdr_swap_img[i],\n"
         "                                        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = sf.format,\n"
         "                                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};\n"
         "            VK_CHECK(vkCreateImageView(g_vk.dev, &vi, NULL, &g_hdr_swap_view[i]));\n"
         "            VkImageCreateInfo ci2 = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = sf.format,\n"
         "                                     .extent = {ext.width, ext.height, 1}, .mipLevels = 1, .arrayLayers = 1,\n"
         "                                     .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,\n"
         "                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |\n"
         "                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT};\n"
         "            VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};\n"
         "            VK_CHECK(vmaCreateImage(g_vk.vma, &ci2, &ai, &g_vk.sc_images[i], &g_hdr_mem[i], NULL));\n"
         "        }\n"
         "        g_hdr_n = g_vk.sc_count;\n"
         "        g_hdr_ext = ext;\n"
         "    }\n"
         "#endif\n"
         "    for (uint32_t i = 0; i < g_vk.sc_count; i++) {\n"),
        ("device.c OHOS HDR metadata apply after views",
         "        VK_CHECK(vkCreateImageView(g_vk.dev, &vi, NULL, &g_vk.sc_views[i]));\n"
         "    }\n"
         "}\n\n"
         "static void recreate_swapchain(void) {\n",
         "        VK_CHECK(vkCreateImageView(g_vk.dev, &vi, NULL, &g_vk.sc_views[i]));\n"
         "    }\n"
         "#ifdef __OHOS__\n"
         "    {\n"
         "        void *nwin = SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_OPENHARMONY_WINDOW_POINTER, NULL);\n"
         "        ohos_hdr_apply_swapchain(g_vk.dev, g_vk.swapchain, nwin, (int)sf.format, (int)sf.colorSpace);\n"
         "    }\n"
         "#endif\n"
         "}\n\n"
         "static void recreate_swapchain(void) {\n"),
        ("device.c OHOS frame_end poll + compose",
         "    VkCommandBuffer cb = vk_cmd();\n"
         "    vk_end_rendering(cb);\n",
         "    VkCommandBuffer cb = vk_cmd();\n"
         "    vk_end_rendering(cb);\n"
         "#ifdef __OHOS__\n"
         "    ohos_hdr_poll_live_metadata();\n"
         "#endif\n"),
        ("device.c OHOS frame_end compose branch",
         "#endif\n"
         "    image_barrier(cb, g_vk.sc_images[img], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);\n",
         "#endif\n"
         "#ifdef __OHOS__\n"
         "    if (g_hdr_compose && img < g_hdr_n) {\n"
         "        image_barrier(cb, g_vk.sc_images[img], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);\n"
         "        image_barrier(cb, g_hdr_swap_img[img], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);\n"
         "        VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = g_hdr_swap_view[img],\n"
         "                                        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,\n"
         "                                        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};\n"
         "        VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, g_hdr_ext}, .layerCount = 1,\n"
         "                              .colorAttachmentCount = 1, .pColorAttachments = &ca};\n"
         "        vk_begin_rendering(cb, &ri, &g_vk.sc_format, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT);\n"
         "        VkViewport vp = {0, 0, (float)g_hdr_ext.width, (float)g_hdr_ext.height, 0, 1};\n"
         "        VkRect2D sc = {{0, 0}, g_hdr_ext};\n"
         "        vkCmdSetViewport(cb, 0, 1, &vp);\n"
         "        vkCmdSetScissor(cb, 0, 1, &sc);\n"
         "        extern void vk_present_rotate(VkCommandBuffer cb, VkImageView src, int mode);\n"
         "        vk_present_rotate(cb, g_vk.sc_views[img], 0);\n"
         "        vk_end_rendering(cb);\n"
         "        image_barrier(cb, g_hdr_swap_img[img], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);\n"
         "    } else\n"
         "#endif\n"
         "    image_barrier(cb, g_vk.sc_images[img], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);\n"),
    ]
    for label, old, new in reps:
        n = raw.count(old)
        if n != 1:
            raise SystemExit(f"device.c HDR patch: {label} expected 1 occurrence, found {n}")
        raw = raw.replace(old, new, 1)
    dp.write_text(raw, encoding="utf-8", errors="surrogateescape")

    # ---- settings.h/.c: HDR + display capability fields (settings_save preserves the keys ohos_hdr reads) ----
    hp = out / "runtime" / "settings.h"
    raw = hp.read_text(encoding="utf-8", errors="surrogateescape")
    old = "    int language;        // LANG_AUTO or an index into g_language_codes: the game's text language\n"
    new = ("    // OHOS HDR10/HDR Vivid (ohos_hdr.c; hdr=off by default). hdr_mode: 0 off, 1 hdr10, 2 vivid.\n"
           "    int hdr_mode, hdr_white, hdr_peak, hdr_curve;\n"
           "    float hdr_gamma, hdr_highlight;\n"
           "    int display_hdr_mask, display_hdr_nits;\n"
           "    int language;        // LANG_AUTO or an index into g_language_codes: the game's text language\n")
    if raw.count(old) != 1:
        raise SystemExit("settings.h HDR patch: language field not found")
    hp.write_text(raw.replace(old, new, 1), encoding="utf-8", errors="surrogateescape")

    cp = out / "runtime" / "settings.c"
    raw = cp.read_text(encoding="utf-8", errors="surrogateescape")
    old_def = "    .fps_mode = 1,  // (30: the game's own choice dropped the overworld to 20, where the GPU's clocks settled low)\n"
    new_def = old_def + ("    .hdr_mode = 0, .hdr_white = 203, .hdr_peak = 1000, .hdr_curve = 1, .hdr_gamma = 1.10f,\n"
                         "    .hdr_highlight = 2.30f, .display_hdr_mask = 0, .display_hdr_nits = 0,\n")
    if raw.count(old_def) != 1:
        raise SystemExit("settings.c HDR defaults pattern not found")
    raw = raw.replace(old_def, new_def, 1)
    old_parse = "        else bind_settings_load(key, val);  // bind_pad_* / bind_key_*: runtime/hle/bindings.c\n"
    new_parse = ("        else if (!strcmp(key, \"hdr\")) g_settings.hdr_mode = !strcmp(val, \"hdr10\") ? 1 : !strcmp(val, \"vivid\") ? 2 : 0;\n"
                 "        else if (!strcmp(key, \"hdr_white\")) { int n = atoi(val); if (n >= 100 && n <= 600) g_settings.hdr_white = n; }\n"
                 "        else if (!strcmp(key, \"hdr_peak\")) { int n = atoi(val); if (n >= 100 && n <= 10000) g_settings.hdr_peak = n; }\n"
                 "        else if (!strcmp(key, \"hdr_curve\")) g_settings.hdr_curve = !strcmp(val, \"reference\") ? 0 : !strcmp(val, \"vivid\") ? 2 : !strcmp(val, \"custom\") ? 3 : 1;\n"
                 "        else if (!strcmp(key, \"hdr_gamma\")) { float v = (float)atof(val); if (v >= 0.85f && v <= 1.30f) g_settings.hdr_gamma = v; }\n"
                 "        else if (!strcmp(key, \"hdr_highlight\")) { float v = (float)atof(val); if (v >= 1.0f && v <= 40.0f) g_settings.hdr_highlight = v; }\n"
                 "        else if (!strcmp(key, \"display_hdr_mask\")) g_settings.display_hdr_mask = atoi(val);\n"
                 "        else if (!strcmp(key, \"display_hdr_nits\")) g_settings.display_hdr_nits = atoi(val);\n"
                 + old_parse)
    if raw.count(old_parse) != 1:
        raise SystemExit("settings.c HDR parse anchor not found")
    raw = raw.replace(old_parse, new_parse, 1)
    old_save = '    fprintf(f, "upscaler = %s\\n", g_settings.upscaler == UPSCALE_METALFX ? "metalfx" : g_settings.upscaler == UPSCALE_FSR1 ? "fsr1" :\n'
    new_save = ('    fprintf(f, "hdr = %s\\nhdr_white = %d\\nhdr_peak = %d\\nhdr_curve = %s\\nhdr_gamma = %.2f\\nhdr_highlight = %.2f\\n",\n'
                '            g_settings.hdr_mode == 1 ? "hdr10" : g_settings.hdr_mode == 2 ? "vivid" : "off", g_settings.hdr_white,\n'
                '            g_settings.hdr_peak, g_settings.hdr_curve == 0 ? "reference" : g_settings.hdr_curve == 2 ? "vivid" :\n'
                '            g_settings.hdr_curve == 3 ? "custom" : "natural", g_settings.hdr_gamma, g_settings.hdr_highlight);\n'
                '    fprintf(f, "display_hdr_mask = %d\\ndisplay_hdr_nits = %d\\n", g_settings.display_hdr_mask, g_settings.display_hdr_nits);\n'
                + old_save)
    if raw.count(old_save) != 1:
        raise SystemExit("settings.c HDR save anchor not found")
    raw = raw.replace(old_save, new_save, 1)
    cp.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_lut_ohos(out: pathlib.Path) -> None:
    """OHOS 3D LUT (default off) ported from BOTWRecomp: ohos_lut.c parses .cube; exec.c uploads a 3D texture and
    runs lut.frag as the final post pass. Also adds placeholder settings (frame_generation / raytracing, both off) and
    exposes the upstream pipe_prewarm switch in the saved ini (default remains off)."""
    vk = out / "runtime" / "nvn" / "vulkan"
    ep = vk / "exec.c"
    raw = ep.read_text(encoding="utf-8", errors="surrogateescape")
    inc = '#include "../../ohos_hdr.h"\n'
    if raw.count(inc) != 1:
        raise SystemExit("exec.c LUT patch: hdr include anchor not found")
    if '#include "../../ohos_lut.h"' not in raw:
        raw = raw.replace(inc, inc + '#include "../../ohos_lut.h"\n', 1)
    lut_block = r'''// OHOS Video > 3D LUT (default off): <LARECOMP_DATA_ROOT>/lut.cube or ./lut.cube uploaded as an RGBA8 3D texture.
// Linear filtering is mandatory for RGBA8; 8-bit per channel matches how most .cube files are authored.
static TexBackend g_lut_tex;
static bool g_lut_valid;
static uint32_t g_lut_n;
static float g_lut_dmin, g_lut_dmax;
static long g_lut_src_size;
static long long g_lut_src_mtime;
static bool g_lut_missing_logged;

static void lut_drop(void) {
    if (g_lut_tex.image) {
        vk_views_forget(&g_lut_tex);
        vk_defer_image(g_lut_tex.image, g_lut_tex.mem);
    }
    memset(&g_lut_tex, 0, sizeof g_lut_tex);
    g_lut_valid = false;
    g_lut_n = 0;
}

static bool lut_find_file(char *path, size_t cap, struct stat *st) {
    const char *root = getenv("LARECOMP_DATA_ROOT");
    if (root && *root) {
        snprintf(path, cap, "%s/lut.cube", root);
        if (stat(path, st) == 0) return true;
    }
    snprintf(path, cap, "lut.cube");
    return stat(path, st) == 0;
}

static bool lut_ensure(VkCommandBuffer cb) {
    if (!g_settings.lut_enabled) return false;
    struct stat st;
    char path[512];
    if (!lut_find_file(path, sizeof path, &st)) {
        if (!g_lut_missing_logged) {
            LOG("[lut] enabled but lut.cube not found (import a .cube file in Settings > 画面 > 3D LUT)\n");
            g_lut_missing_logged = true;
        }
        return false;
    }
    if (g_lut_valid && st.st_size == g_lut_src_size && (long long)st.st_mtime == g_lut_src_mtime) return true;
    OhosLutData d;
    if (!ohos_lut_load_cube(path, &d)) return false;
    lut_drop();
    uint32_t n = d.size;
    size_t texels = (size_t)n * n * n;
    uint8_t *bytes = (uint8_t *)malloc(texels * 4);
    if (!bytes) { ohos_lut_free(&d); return false; }
    for (size_t i = 0; i < texels; i++) {
        for (int k = 0; k < 3; k++) {
            float v = d.rgba[i * 4 + k];
            if (v < 0.0f) v = 0.0f;
            if (v > 1.0f) v = 1.0f;
            bytes[i * 4 + k] = (uint8_t)(v * 255.0f + 0.5f);
        }
        bytes[i * 4 + 3] = 255;
    }
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D,
                            .format = fmt, .extent = {n, n, n}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImage img = VK_NULL_HANDLE;
    VmaAllocation mem = VK_NULL_HANDLE;
    VkResult r = vmaCreateImage(g_vk.vma, &ci, &ai, &img, &mem, NULL);
    if (r != VK_SUCCESS) {
        LOG("[lut] vmaCreateImage 3D failed r=%d\n", (int)r);
        free(bytes); ohos_lut_free(&d); return false;
    }
    memset(&g_lut_tex, 0, sizeof g_lut_tex);
    g_lut_tex.image = img; g_lut_tex.mem = mem; g_lut_tex.format = fmt;
    g_lut_tex.width = g_lut_tex.height = g_lut_tex.depth = n;
    g_lut_tex.layers = 1; g_lut_tex.levels = 1; g_lut_tex.samples = 1;
    g_lut_tex.aspect = VK_IMAGE_ASPECT_COLOR_BIT; g_lut_tex.base_type = VK_IMAGE_VIEW_TYPE_3D;
    vk_image_init_layout(cb, img, g_lut_tex.aspect);
    VkSpan sp = vk_transient_copy(bytes, (uint64_t)texels * 4, 16);
    VkBufferImageCopy bc = {.bufferOffset = sp.off,
                            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {n, n, n}};
    vkCmdCopyBufferToImage(cb, sp.buf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &bc);
    g_lut_n = n;
    g_lut_dmin = d.domain_min[0];
    g_lut_dmax = d.domain_max[0];
    g_lut_src_size = st.st_size;
    g_lut_src_mtime = (long long)st.st_mtime;
    g_lut_valid = true;
    g_lut_missing_logged = false;
    LOG("[lut] uploaded 3D texture %ux%ux%u from %s (RGBA8, %.0f..%.0f)\n", n, n, n, path, g_lut_dmin, g_lut_dmax);
    free(bytes);
    ohos_lut_free(&d);
    return true;
}

static VkImageView lut_view(void) {
    static const VkComponentMapping id = {0};
    return vk_image_view(&g_lut_tex, VK_IMAGE_VIEW_TYPE_3D, g_lut_tex.format, 0, 1, 0, 1, id,
                         VK_IMAGE_ASPECT_COLOR_BIT);
}

static void post_pass_lut(VkCommandBuffer cb, const char *fs, VkImageView src, VkImageView lut_view,
                          TexBackend *dst, const float pc[8]) {
    VkPipeline pipe = post_pipeline(fs, dst->format);
    if (!pipe) return;
    vk_full_barrier(cb);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = post_view(dst),
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {dst->width, dst->height}},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vk_begin_rendering(cb, &ri, &dst->format, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT);
    VkDescriptorSet ds = vk_alloc_set(post_set_layout);
    VkDescriptorImageInfo ii[2] = {
        {vk_default_sampler(true), src, VK_IMAGE_LAYOUT_GENERAL},
        {vk_default_sampler(true), lut_view, VK_IMAGE_LAYOUT_GENERAL},
    };
    VkWriteDescriptorSet w[2];
    for (int i = 0; i < 2; i++) {
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds,
                                      .dstBinding = (uint32_t)i, .descriptorCount = 1,
                                      .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &ii[i]};
    }
    vkUpdateDescriptorSets(g_vk.dev, 2, w, 0, NULL);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, post_layout, 0, 1, &ds, 0, NULL);
    VkViewport vp = {0, 0, (float)dst->width, (float)dst->height, 0, 1};
    VkRect2D sc = {{0, 0}, {dst->width, dst->height}};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdPushConstants(cb, post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32, pc);
    ss_forget();
    vkCmdDraw(cb, 3, 1, 0, 0);
    vk_end_rendering(cb);
}

'''
    anchor = "// The Scaling filter this frame: the setting's (Settings > Video), or bilinear in turns with LARECOMP_AB=<frames>:sfilter\n"
    if raw.count(anchor) != 1:
        raise SystemExit("exec.c LUT patch: scale_filter anchor not found")
    if "static bool lut_ensure(VkCommandBuffer cb)" not in raw:
        raw = raw.replace(anchor, lut_block + anchor, 1)
    reps = [
        ("exec.c LUT early-return",
         "    if (!smaa && !fxaa && !fsr) return v;\n",
         "    if (!smaa && !fxaa && !fsr && !g_settings.lut_enabled) return v;\n"),
        ("exec.c LUT ensure",
         "    extern void vk_frame_suspend(void);\n    extern void vk_frame_resume(void);\n    vk_frame_suspend();\n    if (smaa) {",
         "    extern void vk_frame_suspend(void);\n    extern void vk_frame_resume(void);\n    vk_frame_suspend();\n    bool lut_on = g_settings.lut_enabled && lut_ensure(cb);\n    if (smaa) {"),
        ("exec.c LUT apply pass",
         '        post_pass(cb, "rcas.frag", ri_, 1, r, pr, false);\n        v = post_view(r);\n    }\n    vk_full_barrier(cb);\n',
         '        post_pass(cb, "rcas.frag", ri_, 1, r, pr, false);\n        v = post_view(r);\n    }\n'
         '    if (lut_on) {  // last pass: 3D LUT at the size of the image it gets (b\'s, or the upscaled ow x oh)\n'
         '        uint32_t cw = fsr ? ow : b->width, ch = fsr ? oh : b->height;\n'
         '        TexBackend *lo = post_image(6, cw, ch, VK_FORMAT_R8G8B8A8_UNORM);\n'
         '        float lpc[8] = {g_settings.lut_strength, 0, 0, 0, (float)g_lut_n, g_lut_dmin, g_lut_dmax, 0};\n'
         '        gp_mark(cb, "present: 3d lut");\n'
         '        post_pass_lut(cb, "lut.frag", v, lut_view(), lo, lpc);\n'
         '        v = post_view(lo);\n'
         '    }\n'
         '    vk_full_barrier(cb);\n'),
    ]
    for label, old, new in reps:
        n = raw.count(old)
        if n != 1:
            raise SystemExit(f"exec.c LUT patch: {label} expected 1 occurrence, found {n}")
        raw = raw.replace(old, new, 1)
    ep.write_text(raw, encoding="utf-8", errors="surrogateescape")

    sp = vk / "shaders.c"
    raw = sp.read_text(encoding="utf-8", errors="surrogateescape")
    sa = '    if (!strcmp(name, "sgsr1.frag") || !strcmp(name, "sgsr1f.frag")) {\n'
    lut_shader = r'''    // OHOS 3D LUT (exec.c post_process): lut.frag. a.x = LUT strength; b = (size, domain min, domain max, unused).
    // Binding 1 is a sampler3D view of lut.cube (linear filtering, normalized coordinates, texel-center corrected).
    if (!strcmp(name, "lut.frag")) {
        *stage = STAGE_FRAGMENT;
        return "#version 450\n"
               "layout(set = 0, binding = 0) uniform sampler2D ps0;\n"
               "layout(set = 0, binding = 1) uniform sampler3D lutTex;\n"
               "layout(push_constant) uniform P { vec4 a; vec4 b; } pc;\n"
               "layout(location = 0) out vec4 o;\n"
               "void main() {\n"
               "  vec4 c = texelFetch(ps0, ivec2(gl_FragCoord.xy), 0);\n"
               "  vec3 x = clamp(c.rgb, 0.0, 1.0);\n"
               "  float sz = max(pc.b.x, 2.0);\n"
               "  float dmin = pc.b.y; float dmax = max(pc.b.z, dmin + 1e-5);\n"
               "  vec3 uvw = ((x - dmin) / (dmax - dmin) * (sz - 1.0) + 0.5) / sz;\n"
               "  vec3 lut = texture(lutTex, clamp(uvw, 0.0, 1.0)).rgb;\n"
               "  x = mix(x, lut, clamp(pc.a.x, 0.0, 1.0));\n"
               "  o = vec4(x, c.a);\n"
               "}\n";
    }
'''
    if 'if (!strcmp(name, "lut.frag"))' not in raw:
        if raw.count(sa) != 1:
            raise SystemExit("shaders.c LUT patch: sgsr1 anchor not found")
        raw = raw.replace(sa, lut_shader + sa, 1)
    sp.write_text(raw, encoding="utf-8", errors="surrogateescape")

    hp = out / "runtime" / "settings.h"
    raw = hp.read_text(encoding="utf-8", errors="surrogateescape")
    old = "    int display_hdr_mask, display_hdr_nits;\n"
    new = (old +
           "    // OHOS 3D LUT / opt-in placeholders (all default off).\n"
           "    int lut_enabled; float lut_strength;\n"
           "    int frame_generation; int raytracing;\n"
           "    int pipe_prewarm_max; // OHOS: learned/seed pipeline list capacity (64..18432, default 18432)\n")
    if raw.count(old) != 1:
        raise SystemExit("settings.h LUT patch: hdr field anchor not found")
    hp.write_text(raw.replace(old, new, 1), encoding="utf-8", errors="surrogateescape")

    cp = out / "runtime" / "settings.c"
    raw = cp.read_text(encoding="utf-8", errors="surrogateescape")
    old = "    .hdr_highlight = 2.30f, .display_hdr_mask = 0, .display_hdr_nits = 0,\n"
    new = old + ("    .lut_enabled = 0, .lut_strength = 1.0f, .frame_generation = 0, .raytracing = 0,\n"
                 "    .pipe_prewarm_max = 18432,\n")
    if raw.count(old) != 1:
        raise SystemExit("settings.c LUT defaults anchor not found")
    raw = raw.replace(old, new, 1)
    old = "        else bind_settings_load(key, val);  // bind_pad_* / bind_key_*: runtime/hle/bindings.c\n"
    new = ("        else if (!strcmp(key, \"lut\")) g_settings.lut_enabled = atoi(val) != 0 || !strcasecmp(val, \"on\") || !strcasecmp(val, \"true\");\n"
           "        else if (!strcmp(key, \"lut_strength\")) { float v = (float)atof(val); g_settings.lut_strength = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }\n"
           "        else if (!strcmp(key, \"frame_generation\")) g_settings.frame_generation = atoi(val) != 0 || !strcasecmp(val, \"on\") || !strcasecmp(val, \"true\");\n"
           "        else if (!strcmp(key, \"raytracing\")) g_settings.raytracing = atoi(val) != 0 || !strcasecmp(val, \"on\") || !strcasecmp(val, \"true\");\n"
           "        else if (!strcmp(key, \"pipe_prewarm_max\")) { int n = atoi(val); if (n >= 64 && n <= 18432) g_settings.pipe_prewarm_max = n; }\n"
           + old)
    if raw.count(old) != 1:
        raise SystemExit("settings.c LUT parse anchor not found")
    raw = raw.replace(old, new, 1)
    old = '    fprintf(f, "display_hdr_mask = %d\\ndisplay_hdr_nits = %d\\n", g_settings.display_hdr_mask, g_settings.display_hdr_nits);\n'
    new = old + ('    fprintf(f, "lut = %d\\nlut_strength = %.2f\\nframe_generation = %d\\nraytracing = %d\\npipe_prewarm_max = %d\\n", g_settings.lut_enabled ? 1 : 0,\n'
                 '            g_settings.lut_strength, g_settings.frame_generation ? 1 : 0, g_settings.raytracing ? 1 : 0, g_settings.pipe_prewarm_max);\n')
    if raw.count(old) != 1:
        raise SystemExit("settings.c LUT save anchor not found")
    raw = raw.replace(old, new, 1)
    cp.write_text(raw, encoding="utf-8", errors="surrogateescape")


def patch_fg_ohos(out: pathlib.Path) -> None:
    """OHOS FrameGeneration (Huawei GraphicsAccelerateKit, opt-in default off): reuse TOTK's existing Android frame
    generation hook in device.c under __OHOS__ and feed camera view-projection from the scene UBO. The symbols
    vk_fg_* come from overlay/runtime/ohos_fg.c (framegen.c stays Android-only)."""
    dp = out / "runtime" / "nvn" / "vulkan" / "device.c"
    raw = dp.read_text(encoding="utf-8", errors="surrogateescape")
    reps = [
        ("device.c FG layout decl guard",
         "#ifdef __ANDROID__\nstatic float g_fg_layout[4], g_fg_pv[8];",
         "#if defined(__ANDROID__) || defined(__OHOS__)\nstatic float g_fg_layout[4], g_fg_pv[8];"),
        ("device.c FG present guard",
         "#ifdef __ANDROID__\n    // Frame generation (framegen.c, LSFG): the frames between the last game frame and this one, recorded into this\n",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n    // Frame generation (framegen.c, LSFG): the frames between the last game frame and this one, recorded into this\n"),
        ("device.c FG layout guard",
         "#ifdef __ANDROID__\n        g_fg_layout[0] = (float)vx, g_fg_layout[1] = (float)vy, g_fg_layout[2] = (float)vw, g_fg_layout[3] = (float)vh;\n",
         "#if defined(__ANDROID__) || defined(__OHOS__)\n        g_fg_layout[0] = (float)vx, g_fg_layout[1] = (float)vy, g_fg_layout[2] = (float)vw, g_fg_layout[3] = (float)vh;\n"),
    ]
    for label, old, new in reps:
        n = raw.count(old)
        if n != 1:
            raise SystemExit(f"device.c FG patch: {label} expected 1 occurrence, found {n}")
        raw = raw.replace(old, new, 1)
    dp.write_text(raw, encoding="utf-8", errors="surrogateescape")

    ep = out / "runtime" / "nvn" / "vulkan" / "exec.c"
    raw = ep.read_text(encoding="utf-8", errors="surrogateescape")
    old = "        if (st.ubuf[0][5].addr) widescreen_scene_ubo((const float *)(uintptr_t)st.ubuf[0][5].addr, st.ubuf[0][5].size);\n"
    new = (old +
           "#ifdef __OHOS__\n"
           "        if (st.ubuf[0][5].addr) {\n"
           "            extern void ohos_fg_capture_vp(const float *, unsigned long long);\n"
           "            ohos_fg_capture_vp((const float *)(uintptr_t)st.ubuf[0][5].addr, (unsigned long long)st.ubuf[0][5].size);\n"
           "        }\n"
           "#endif\n")
    if raw.count(old) != 1:
        raise SystemExit("exec.c FG patch: scene UBO anchor not found")
    if "ohos_fg_capture_vp(" not in raw:
        raw = raw.replace(old, new, 1)
    ep.write_text(raw, encoding="utf-8", errors="surrogateescape")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(REPO / "work" / "totkrecomp-ohos" / "src"))
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    up = BACKEND / "upstream"
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    # Upstream pieces used by the runtime build.
    for part in ("runtime", "third_party/smaa", "third_party/zstd", "android/common"):
        src = up / part
        if not src.exists():
            raise SystemExit(f"missing upstream path: {src} (run python upstream.py --fetch)")
        shutil.copytree(src, out / part, dirs_exist_ok=True)

    changed = 0
    for rel in sorted(WIDEN_FILES):
        p = out / rel
        if not p.exists():
            raise SystemExit(f"missing widen target: {rel}")
        raw = p.read_text(encoding="utf-8", errors="surrogateescape")
        new = widen_guards(raw)
        if new != raw:
            p.write_text(new, encoding="utf-8", errors="surrogateescape")
            changed += 1

    patch_device_ohos(out / "runtime" / "nvn" / "vulkan" / "device.c")
    patch_device_perf_ohos(out / "runtime" / "nvn" / "vulkan" / "device.c")
    patch_device_heap_ohos(out / "runtime" / "nvn" / "vulkan" / "device.c")
    patch_kernel_pin_ohos(out / "runtime" / "kernel.c")
    patch_native_ohos(out / "runtime" / "native.c")
    patch_native_ohos(out / "runtime" / "native_gate.S")
    patch_main_ohos(out / "runtime" / "main.c")
    patch_gamelib_ohos(out / "runtime" / "gamelib.c")
    patch_pl_ohos(out / "runtime" / "hle" / "pl.c")
    patch_settings_ohos(out / "runtime" / "settings.c")
    patch_xeg_ohos(out)
    patch_hdr_ohos(out)
    patch_lut_ohos(out)
    patch_fg_ohos(out)
    patch_perf_ohos(out)
    patch_objects_ohos(out / "runtime" / "nvn" / "objects.c")
    # textures.c is now fully widened via WIDEN_FILES (BC decode enabled on OHOS), so patch_textures_ohos is obsolete.
    patch_input_ohos(out / "runtime" / "hle" / "input.c")

    # Overlay files (owned by the OHOS port) copied over upstream last.
    ov = BACKEND / "overlay"
    shutil.copytree(ov / "runtime", out / "runtime", dirs_exist_ok=True)
    if (ov / "compat").exists():
        shutil.copytree(ov / "compat", out / "compat", dirs_exist_ok=True)
    print(f"staged {out} (guard-rewritten files: {changed})")


if __name__ == "__main__":
    main()