// totkrecomp NAPI bridge: libmain.so (the TOTKDroid OHOS runtime) is loaded by SDL3 after SDL provides its ArkTS
// objects and the game page's XComponent surface is created. This module sets the runtime environment before that
// and exposes the ArkTS shell's controller/boot hooks. Hooks not yet exported by libmain.so return safe defaults.
#include <napi/native_api.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "save_editor_core.h"
#include "save_inventory.h"

namespace {

char g_files[768] = {0};

bool ReadIniValue(const char *path, const char *key, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = std::fopen(path, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (std::fgets(line, sizeof line, f)) {
        char k[64] = {0}, v[320] = {0};
        if (std::sscanf(line, " %63[^= \r\n] = %319[^\r\n]", k, v) < 1) continue;
        size_t kn = std::strlen(k);
        while (kn > 0 && (k[kn - 1] == ' ' || k[kn - 1] == '\t')) k[--kn] = 0;
        if (std::strcmp(k, key) != 0) continue;
        size_t n = std::strlen(v);
        while (n > 0 && (v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '\r')) v[--n] = 0;
        std::snprintf(out, cap, "%s", v);
        found = true;
        break;
    }
    std::fclose(f);
    return found;
}

void LoadEnvFile(const char *path) {
    FILE *f = std::fopen(path, "r");
    if (!f) return;
    char line[1024];
    int loaded = 0;
    while (std::fgets(line, sizeof line, f)) {
        line[std::strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char *eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (!line[0]) continue;
        if (!eq[1]) unsetenv(line);
        else setenv(line, eq + 1, 1);
        loaded++;
    }
    std::fclose(f);
    if (loaded) std::fprintf(stderr, "[totk-ohos] env: loaded %d entries from %s\n", loaded, path);
}

// env.txt + diagnostic env-dev.txt / env-dev-*.txt (same contract as the old backend's load_env_file()).
void LoadEnvFiles(const char *files) {
    char dir[960], path[1200];
    std::snprintf(dir, sizeof dir, "%s/android", files);
    std::snprintf(path, sizeof path, "%s/env.txt", dir);
    LoadEnvFile(path);
    std::snprintf(path, sizeof path, "%s/env-dev.txt", dir);
    LoadEnvFile(path);
    std::vector<std::string> names;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            const char *n = e->d_name;
            size_t len = std::strlen(n);
            if (len > 12 && std::strncmp(n, "env-dev-", 8) == 0 && std::strcmp(n + len - 4, ".txt") == 0)
                names.emplace_back(n);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    for (const std::string &n : names) {
        std::snprintf(path, sizeof path, "%s/%s", dir, n.c_str());
        LoadEnvFile(path);
    }
}

int CurrentMaxHz(void) {
    const char *e = getenv("LARECOMP_DISPLAY_MAX_HZ");
    int hz = e && *e ? std::atoi(e) : 0;
    return hz >= 30 && hz <= 1000 ? hz : 60;
}

// SDL's OHOS XComponent surface asks ArkUI for this frame-rate range. The shared libSDL3.so carries
// botwrecomp's expected-fps patch (hint/env BOTWRECOMP_EXPECTED_FPS), so TOTK reuses the same variable:
// fixed 30/60 request that rate; Auto / 40-45 / Unlocked request the panel's maximum so the game can pace above 60.
void UpdateExpectedFpsFromIni(void) {
    if (!g_files[0]) return;
    char ini[1200], rate[32] = {0};
    std::snprintf(ini, sizeof ini, "%s/android/totkrecompandroid.ini", g_files);
    if (!ReadIniValue(ini, "frame_rate", rate, sizeof rate) || !rate[0]) return;
    int expected;
    if (std::strcmp(rate, "30") == 0) expected = 30;
    else if (std::strcmp(rate, "60") == 0) expected = 60;
    else if (std::strcmp(rate, "20") == 0) expected = 30;
    else expected = CurrentMaxHz();
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d", expected);
    setenv("BOTWRECOMP_EXPECTED_FPS", buf, 1);
    setenv("LARECOMP_OPENGTX_FPS", buf, 1);  // OpenGTX targetFPS follows the configured frame-rate cap (default off)
}

void ApplyRuntimeEnv(void) {
    if (!g_files[0]) return;
    char ini[1200], mode[32] = "handheld", native_code[16] = "1";
    std::snprintf(ini, sizeof ini, "%s/android/totkrecompandroid.ini", g_files);
    setenv("LARECOMP_SETTINGS", ini, 1);
    ReadIniValue(ini, "console_mode", mode, sizeof mode);
    setenv("LARECOMP_HANDHELD", std::strcmp(mode, "docked") == 0 ? "0" : "1", 1);
    // Native ARM64 game execution is now the default: it is much faster than static recompilation for CPU-bound
    // 120 fps and passed real-device checks. An explicit native_code=0 in the ini/env still selects static mode.
    ReadIniValue(ini, "native_code", native_code, sizeof native_code);
    setenv("LARECOMP_NATIVE", std::strcmp(native_code, "1") == 0 ? "1" : "0", 1);
    // Performance switches exposed on the Settings page so tomorrow's device debugging can A/B them without pushing
    // env files. All default on; env-dev*.txt still overrides them (LoadEnvFiles runs last).
    char val[16] = "1";
    ReadIniValue(ini, "async_render", val, sizeof val);
    setenv("LARECOMP_VK_ASYNC", std::strcmp(val, "0") == 0 ? "0" : "1", 1);
    std::snprintf(val, sizeof val, "1");
    ReadIniValue(ini, "tiler_opts", val, sizeof val);
    setenv("LARECOMP_OHOS_TILER_OPTS", std::strcmp(val, "0") == 0 ? "0" : "1", 1);
    std::snprintf(val, sizeof val, "1");
    ReadIniValue(ini, "render_pin", val, sizeof val);
    setenv("LARECOMP_OHOS_NO_PIN", std::strcmp(val, "0") == 0 ? "1" : "0", 1);
    std::snprintf(val, sizeof val, "auto");
    ReadIniValue(ini, "feedback_inplace", val, sizeof val);
    if (std::strcmp(val, "1") == 0) {
        setenv("LARECOMP_FEEDBACK_INPLACE", "1", 1);
        unsetenv("LARECOMP_FEEDBACK_COPY");
    } else if (std::strcmp(val, "off") == 0) {
        // "off" (new UI): force whole-target copies even on GPUs where automatic would enable in-place.
        unsetenv("LARECOMP_FEEDBACK_INPLACE");
        setenv("LARECOMP_FEEDBACK_COPY", "1", 1);
    } else {
        // "auto", missing, or legacy "0" (old default): let vk_inplace_auto() decide
        // (Maleoon 0x19E5 / Mali 0x13B5 / Adreno 7xx-8xx / Turnip; other GPUs stay on copies).
        unsetenv("LARECOMP_FEEDBACK_INPLACE");
        unsetenv("LARECOMP_FEEDBACK_COPY");
    }
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "kspin_us", val, sizeof val);
    if (std::strcmp(val, "200") == 0 || std::strcmp(val, "400") == 0)
        setenv("LARECOMP_KSPIN_US", val, 1);
    else
        unsetenv("LARECOMP_KSPIN_US");
    std::snprintf(val, sizeof val, "auto");
    ReadIniValue(ini, "pass_split", val, sizeof val);
    if (std::strcmp(val, "off") == 0) setenv("LARECOMP_VK_SPLIT_US", "0", 1);
    else unsetenv("LARECOMP_VK_SPLIT_US");
    std::snprintf(val, sizeof val, "auto");
    ReadIniValue(ini, "chunk_submit", val, sizeof val);
    if (std::strcmp(val, "off") == 0) setenv("LARECOMP_VK_CHUNK_US", "0", 1);
    else unsetenv("LARECOMP_VK_CHUNK_US");
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "heap_file", val, sizeof val);
    if (std::strcmp(val, "1") == 0) setenv("LARECOMP_VK_MEMFD", "1", 1); else unsetenv("LARECOMP_VK_MEMFD");
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "ubo_direct", val, sizeof val);
    if (std::strcmp(val, "1") == 0) setenv("LARECOMP_UBO_DIRECT", "1", 1); else unsetenv("LARECOMP_UBO_DIRECT");
    std::snprintf(val, sizeof val, "1");
    ReadIniValue(ini, "game_pin", val, sizeof val);
    setenv("LARECOMP_OHOS_GAME_PIN", std::strcmp(val, "0") == 0 ? "0" : "1", 1);
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "opengtx", val, sizeof val);
    if (std::strcmp(val, "1") == 0) setenv("LARECOMP_OPENGTX", "1", 1); else unsetenv("LARECOMP_OPENGTX");
    // BOTW 07:39 round diagnostic toggles (default off; upstream runtime honours LARECOMP_VK_PROF / LARECOMP_LOG_PACE).
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "perf_profile", val, sizeof val);
    if (std::strcmp(val, "1") == 0) setenv("LARECOMP_VK_PROF", "1", 1); else unsetenv("LARECOMP_VK_PROF");
    std::snprintf(val, sizeof val, "0");
    ReadIniValue(ini, "perf_pace", val, sizeof val);
    if (std::strcmp(val, "1") == 0) setenv("LARECOMP_LOG_PACE", "1", 1); else unsetenv("LARECOMP_LOG_PACE");
    UpdateExpectedFpsFromIni();
}

void *RuntimeHandle() {
    static void *h = nullptr;
    if (!h) h = dlopen("libmain.so", RTLD_LAZY | RTLD_NOLOAD);
    return h;
}

template <typename T>
T RuntimeSym(const char *name) {
    void *h = RuntimeHandle();
    return h ? reinterpret_cast<T>(dlsym(h, name)) : nullptr;
}

napi_value MakeString(napi_env env, const char *s) {
    napi_value out = nullptr;
    napi_create_string_utf8(env, s, NAPI_AUTO_LENGTH, &out);
    return out;
}

bool ArgString(napi_env env, napi_value v, char *out, size_t cap) {
    size_t len = 0;
    return napi_get_value_string_utf8(env, v, out, cap, &len) == napi_ok;
}

napi_value BoolVal(napi_env env, bool b) {
    napi_value out = nullptr;
    napi_get_boolean(env, b, &out);
    return out;
}

napi_value Num(napi_env env, double d) {
    napi_value out = nullptr;
    napi_create_double(env, d, &out);
    return out;
}

napi_value SetEnv(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    char key[128] = {0}, val[1024] = {0};
    if (argc < 2 || !ArgString(env, args[0], key, sizeof key) || !ArgString(env, args[1], val, sizeof val))
        return MakeString(env, "bad args");
    int r = setenv(key, val, 1);
    return MakeString(env, r == 0 ? "ok" : "setenv failed");
}

// Reuse what the old TOTK backend already put on the phone, without pushing or copying game data:
//  - RomFS: LARECOMP_ROMFS (honoured by the OHOS overlay in runtime/main.c) points at <files>/game-v143/romfs.bin.
//  - Saves: the old backend kept TOTK saves in <files>/android/user-data/save/<uid>/slot_XX/...; TOTKDroid opens
//    <data root>/save/save_0. Link that folder to the old save root when present (same app sandbox, same owner), so
//    the old saves stay in place and the launcher's SaveStore shows them too.
static bool ExistingDir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool ExistingEntry(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

static void LinkLegacySaveRoot(const char *files) {
    char save_dir[960], save_0[960], profile[960], uid_file[1024];
    std::snprintf(save_dir, sizeof save_dir, "%s/save", files);
    std::snprintf(save_0, sizeof save_0, "%s/save_0", save_dir);
    mkdir(save_dir, 0755);
    // sdcard folder too (screenshots etc.); never touch an existing one
    char sdcard[960];
    std::snprintf(sdcard, sizeof sdcard, "%s/sdcard", save_dir);
    if (!ExistingEntry(sdcard)) mkdir(sdcard, 0755);
    if (ExistingEntry(save_0)) return;

    std::snprintf(profile, sizeof profile, "%s/android/user-data", files);
    std::snprintf(uid_file, sizeof uid_file, "%s/account.uid", profile);
    char target[1200] = "";
    FILE *f = std::fopen(uid_file, "rb");
    unsigned char id[16];
    if (f) {
        size_t n = std::fread(id, 1, sizeof id, f);
        std::fclose(f);
        if (n == sizeof id) {
            bool nonzero = false;
            for (int i = 0; i < 16; i++) nonzero = nonzero || id[i] != 0;
            if (nonzero) {
                char name[33];
                // old SaveStore: hex of hi (bytes 15..8) then lo (bytes 7..0), two digits per byte
                std::snprintf(name, sizeof name,
                    "%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x",
                    id[15], id[14], id[13], id[12], id[11], id[10], id[9], id[8],
                    id[7], id[6], id[5], id[4], id[3], id[2], id[1], id[0]);
                std::snprintf(target, sizeof target, "%s/save/%s", profile, name);
            }
        }
    }
    if (!target[0] || !ExistingDir(target)) {
        // account.uid missing/unreadable: if there is exactly one old save folder, reuse it; else make a fresh root.
        char saves[960];
        std::snprintf(saves, sizeof saves, "%s/save", profile);
        DIR *d = opendir(saves);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
                char cand[1200];
                std::snprintf(cand, sizeof cand, "%s/%s", saves, e->d_name);
                if (ExistingDir(cand)) { std::snprintf(target, sizeof target, "%s", cand); break; }
            }
            closedir(d);
        }
    }
    if (target[0] && ExistingDir(target)) {
        if (symlink(target, save_0) == 0) return;
    }
    mkdir(save_0, 0755);
}

static void ConfigureLegacyData(const char *files) {
    char old_romfs[960];
    std::snprintf(old_romfs, sizeof old_romfs, "%s/game-v143/romfs.bin", files);
    if (access(old_romfs, R_OK) == 0) setenv("LARECOMP_ROMFS", old_romfs, 1);
    else unsetenv("LARECOMP_ROMFS");
    LinkLegacySaveRoot(files);
}

napi_value Start(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    char files[768] = {0};
    if (argc >= 1 && ArgString(env, arg, files, sizeof files) && files[0]) {
        // TOTKDroid's paths.c makes LARECOMP_DATA_ROOT the working directory, and its default game root is
        // <data root>/extracted. No ImGui launcher is built in this port, so boot the game directly.
        std::snprintf(g_files, sizeof g_files, "%s", files);
        setenv("LARECOMP_DATA_ROOT", files, 1);
        ConfigureLegacyData(files);
    }
    setenv("LARECOMP_NO_LAUNCHER", "1", 1);
    // Execution mode: native ARM64 code execution by default (the settings page can opt out with native_code=0;
    // LARECOMP_NATIVE in env-dev*.txt can override for A/B diagnostics).
    // Runtime settings come from the ArkTS Settings page's totkrecompandroid.ini (LARECOMP_SETTINGS); env.txt and
    // env-dev*.txt are loaded afterwards and can override any runtime variable for A/B diagnostics.
    ApplyRuntimeEnv();
    if (g_files[0]) LoadEnvFiles(g_files);
    return MakeString(env, "started (SDL3 runtime; libmain.so loads with the XComponent surface)");
}

napi_value SetDisplayMaxHz(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    int32_t hz = 0;
    if (argc >= 1) napi_get_value_int32(env, arg, &hz);
    if (hz > 0 && hz <= 1000) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%d", (int)hz);
        setenv("LARECOMP_DISPLAY_MAX_HZ", buf, 1);
        UpdateExpectedFpsFromIni();
    }
    return BoolVal(env, hz > 0);
}

napi_value SetDisplayHdrInfo(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t mask = 0, nits = 0;
    if (argc >= 1) napi_get_value_int32(env, args[0], &mask);
    if (argc >= 2) napi_get_value_int32(env, args[1], &nits);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d", (int)mask);
    setenv("LARECOMP_DISPLAY_HDR_MASK", buf, 1);
    std::snprintf(buf, sizeof buf, "%d", (int)(nits > 0 && nits <= 20000 ? nits : 0));
    setenv("LARECOMP_DISPLAY_HDR_NITS", buf, 1);
    return BoolVal(env, mask >= 0);
}

napi_value SetOpenGtxInfo(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] = {nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    char pkg[256] = {0}, ver[128] = {0};
    if (argc >= 1) ArgString(env, args[0], pkg, sizeof pkg);
    if (argc >= 2) ArgString(env, args[1], ver, sizeof ver);
    int32_t w = 0, h = 0;
    if (argc >= 3) napi_get_value_int32(env, args[2], &w);
    if (argc >= 4) napi_get_value_int32(env, args[3], &h);
    if (pkg[0]) setenv("LARECOMP_OPENGTX_PKG", pkg, 1);
    if (ver[0]) setenv("LARECOMP_OPENGTX_VER", ver, 1);
    char buf[32];
    if (w >= 360) { std::snprintf(buf, sizeof buf, "%d", (int)w); setenv("LARECOMP_OPENGTX_W", buf, 1); }
    if (h >= 360) { std::snprintf(buf, sizeof buf, "%d", (int)h); setenv("LARECOMP_OPENGTX_H", buf, 1); }
    return BoolVal(env, pkg[0] != 0);
}

napi_value IsStarted(napi_env env, napi_callback_info) { return BoolVal(env, RuntimeHandle() != nullptr); }
napi_value GameVersion(napi_env env, napi_callback_info) { return MakeString(env, "1.4.3"); }

napi_value GetTouchEpoch(napi_env env, napi_callback_info) {
    using Fn = unsigned (*)(void);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_epoch");
    return Num(env, fn ? (double)fn() : 0.0);
}

napi_value SetTouchButton(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value a[4] = {nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 4) return BoolVal(env, false);
    int32_t id = 0;
    bool down = false;
    double mask = 0, epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &mask);
    napi_get_value_bool(env, a[2], &down);
    napi_get_value_double(env, a[3], &epoch);
    using Fn = int (*)(int, uint64_t, int, unsigned);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_button");
    return BoolVal(env, fn && fn(id, (uint64_t)mask, down ? 1 : 0, (unsigned)epoch));
}

napi_value SetTouchStick(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value a[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 5) return BoolVal(env, false);
    int32_t id = 0, side = 0;
    double x = 0, y = 0, epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_int32(env, a[1], &side);
    napi_get_value_double(env, a[2], &x);
    napi_get_value_double(env, a[3], &y);
    napi_get_value_double(env, a[4], &epoch);
    using Fn = int (*)(int, int, float, float, unsigned);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_stick");
    return BoolVal(env, fn && fn(id, side, (float)x, (float)y, (unsigned)epoch));
}

napi_value AddTouchLook(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value a[4] = {nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 4) return BoolVal(env, false);
    int32_t id = 0;
    double dx = 0, dy = 0, epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &dx);
    napi_get_value_double(env, a[2], &dy);
    napi_get_value_double(env, a[3], &epoch);
    using Fn = int (*)(int, float, float, unsigned);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_look");
    return BoolVal(env, fn && fn(id, (float)dx, (float)dy, (unsigned)epoch));
}

napi_value ReleaseTouchPointer(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value a[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 2) return BoolVal(env, false);
    int32_t id = 0;
    double epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &epoch);
    using Fn = int (*)(int, unsigned, int);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_release");
    return BoolVal(env, fn && fn(id, (unsigned)epoch, 0));
}

napi_value CancelTouchPointer(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value a[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 2) return BoolVal(env, false);
    int32_t id = 0;
    double epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &epoch);
    using Fn = int (*)(int, unsigned, int);
    Fn fn = RuntimeSym<Fn>("totk_ohos_touch_release");
    return BoolVal(env, fn && fn(id, (unsigned)epoch, 1));
}

napi_value SetPadKey(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value a[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 2) return MakeString(env, "");
    int32_t bit = 0;
    bool down = false;
    napi_get_value_int32(env, a[0], &bit);
    napi_get_value_bool(env, a[1], &down);
    using Fn = void (*)(int, int);
    Fn fn = RuntimeSym<Fn>("totk_ohos_pad_key");
    if (fn) fn(bit, down ? 1 : 0);
    return MakeString(env, "");
}

napi_value GamepadStatus(napi_env env, napi_callback_info) {
    char name[96] = "";
    int count = -1;
    using Fn = int (*)(char *, size_t);
    Fn fn = RuntimeSym<Fn>("totk_ohos_gamepad_status");
    if (fn) count = fn(name, sizeof name);
    napi_value obj = nullptr;
    napi_create_object(env, &obj);
    napi_set_named_property(env, obj, "count", Num(env, count));
    napi_set_named_property(env, obj, "name", MakeString(env, name));
    return obj;
}

napi_value BootStatus(napi_env env, napi_callback_info) {
    char stage[192] = "", detail[256] = "";
    double done = 0, total = 0, frames = 0, elapsed = 0;
    int items = 0;
    using Fn = void (*)(char *, size_t, char *, size_t, double *, double *, int *, double *, double *);
    Fn fn = RuntimeSym<Fn>("totk_ohos_boot_status");
    if (fn) {
        fn(stage, sizeof stage, detail, sizeof detail, &done, &total, &items, &frames, &elapsed);
    } else {
        std::snprintf(stage, sizeof stage, "waiting for runtime");
        std::snprintf(detail, sizeof detail, "libmain.so loads when the game page surface is created");
    }
    napi_value obj = nullptr;
    napi_create_object(env, &obj);
    napi_set_named_property(env, obj, "stage", MakeString(env, stage));
    napi_set_named_property(env, obj, "detail", MakeString(env, detail));
    napi_set_named_property(env, obj, "done", Num(env, done));
    napi_set_named_property(env, obj, "total", Num(env, total));
    napi_set_named_property(env, obj, "items", BoolVal(env, items != 0));
    napi_set_named_property(env, obj, "frames", Num(env, frames));
    napi_set_named_property(env, obj, "elapsed", Num(env, elapsed));
    return obj;
}

napi_value SetForeground(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    bool on = true;
    if (argc >= 1) napi_get_value_bool(env, arg, &on);
    using Fn = void (*)(int);
    Fn fn = RuntimeSym<Fn>("totk_ohos_set_foreground");
    if (fn) fn(on ? 1 : 0);
    return MakeString(env, "");
}

// Lightweight performance sample for the ArkTS overlay (Performance settings -> show_fps): the runtime's own counters,
// no extra work on the render/render-thread path. FPS is derived from renderer_present_count() over >= 400 ms.
napi_value PerfStats(napi_env env, napi_callback_info) {
    using U64Fn = uint64_t (*)(void);
    using DFn = double (*)(void);
    using BFn = bool (*)(void);
    U64Fn framesFn = RuntimeSym<U64Fn>("renderer_present_count");
    U64Fn workFn = RuntimeSym<U64Fn>("vk_async_frame_work_ns");
    U64Fn cpuFn = RuntimeSym<U64Fn>("vk_async_frame_cpu_ns");
    DFn gpuFn = RuntimeSym<DFn>("vk_frame_gpu_ms");
    DFn dynFn = RuntimeSym<DFn>("output_scale_dynamic_factor");
    BFn asyncFn = RuntimeSym<BFn>("vk_async_on");
    BFn nativeFn = RuntimeSym<BFn>("native_on");
    uint64_t frames = framesFn ? framesFn() : 0;
    static uint64_t lastFrames = 0, lastNs = 0;
    static double fps = 0.0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if (lastNs == 0 || (now > lastNs && now - lastNs >= 400000000ull)) {
        if (lastNs != 0 && frames >= lastFrames && now > lastNs) {
            double inst = (double)(frames - lastFrames) * 1e9 / (double)(now - lastNs);
            fps = fps <= 0.0 ? inst : fps * 0.5 + inst * 0.5;
        }
        lastFrames = frames;
        lastNs = now;
    }
    napi_value obj = nullptr;
    napi_create_object(env, &obj);
    napi_set_named_property(env, obj, "fps", Num(env, fps));
    napi_set_named_property(env, obj, "frames", Num(env, (double)frames));
    napi_set_named_property(env, obj, "workMs", Num(env, workFn ? (double)workFn() / 1e6 : 0.0));
    napi_set_named_property(env, obj, "cpuMs", Num(env, cpuFn ? (double)cpuFn() / 1e6 : 0.0));
    napi_set_named_property(env, obj, "gpuMs", Num(env, gpuFn ? gpuFn() : -1.0));
    napi_set_named_property(env, obj, "dyn", Num(env, dynFn ? dynFn() : 1.0));
    napi_set_named_property(env, obj, "asyncOn", BoolVal(env, asyncFn ? asyncFn() : false));
    napi_set_named_property(env, obj, "nativeOn", BoolVal(env, nativeFn ? nativeFn() : false));
    return obj;
}

napi_value OnTextInput(napi_env env, napi_callback_info) { return BoolVal(env, false); }
napi_value TextInputDone(napi_env env, napi_callback_info) { return BoolVal(env, false); }

// ---- In-game load test (诊断) ---------------------------------------------------------------
// Samples renderer_present_count() once per millisecond for the requested seconds after a 3 s warm-up, then writes
// files/android/load-test.txt (magic TOTKLT1) with average FPS, frame-time percentiles and 1% Low. Runs on a detached
// pthread so neither the ArkTS UI thread nor the render path is disturbed; the settings page polls the file.
std::atomic<bool> g_loadTestRunning{false};

struct LoadTestArgs {
    int seconds;
};

static void LoadTestTimestamp(char *out, size_t cap) {
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    std::strftime(out, cap, "%Y-%m-%d %H:%M:%S", &tmv);
}

static void LoadTestIni(const char *ini, const char *key, const char *fallback, char *out, size_t cap) {
    if (!ReadIniValue(ini, key, out, cap) || !out[0]) std::snprintf(out, cap, "%s", fallback);
}

static void WriteLoadTestHeader(const char *path, const char *status, int requested) {
    char ini[1200], scene[64] = "1x", output[64] = "auto", frameRate[64] = "auto";
    char renderPin[32] = "1", gamePin[32] = "1", frameGen[32] = "0", hdr[32] = "off", ts[48] = "";
    std::snprintf(ini, sizeof ini, "%s/android/totkrecompandroid.ini", g_files);
    LoadTestIni(ini, "resolution", "1x", scene, sizeof scene);
    LoadTestIni(ini, "output", "auto", output, sizeof output);
    LoadTestIni(ini, "frame_rate", "auto", frameRate, sizeof frameRate);
    LoadTestIni(ini, "render_pin", "1", renderPin, sizeof renderPin);
    LoadTestIni(ini, "game_pin", "1", gamePin, sizeof gamePin);
    LoadTestIni(ini, "frame_generation", "0", frameGen, sizeof frameGen);
    LoadTestIni(ini, "hdr", "off", hdr, sizeof hdr);
    LoadTestTimestamp(ts, sizeof ts);
    FILE *f = std::fopen(path, "w");
    if (!f) return;
    std::fprintf(f, "TOTKLT1\nstatus=%s\nrequested_seconds=%d\nscene=%s\noutput=%s\nframe_rate=%s\n"
                    "render_pin=%s\ngame_pin=%s\nframe_gen=%s\nhdr=%s\ntimestamp=%s\n",
                 status, requested, scene, output, frameRate, renderPin, gamePin, frameGen, hdr, ts);
    std::fclose(f);
}

static void WriteLoadTestDone(const char *path, int requested, double sampledSeconds, uint64_t frames,
                              double fpsAvg, double ftAvg, double ftP50, double ftP95, double ftP99,
                              double ftMin, double ftMax, double low1) {
    char ini[1200], scene[64] = "1x", output[64] = "auto", frameRate[64] = "auto";
    char renderPin[32] = "1", gamePin[32] = "1", frameGen[32] = "0", hdr[32] = "off", ts[48] = "";
    std::snprintf(ini, sizeof ini, "%s/android/totkrecompandroid.ini", g_files);
    LoadTestIni(ini, "resolution", "1x", scene, sizeof scene);
    LoadTestIni(ini, "output", "auto", output, sizeof output);
    LoadTestIni(ini, "frame_rate", "auto", frameRate, sizeof frameRate);
    LoadTestIni(ini, "render_pin", "1", renderPin, sizeof renderPin);
    LoadTestIni(ini, "game_pin", "1", gamePin, sizeof gamePin);
    LoadTestIni(ini, "frame_generation", "0", frameGen, sizeof frameGen);
    LoadTestIni(ini, "hdr", "off", hdr, sizeof hdr);
    LoadTestTimestamp(ts, sizeof ts);
    FILE *f = std::fopen(path, "w");
    if (!f) return;
    std::fprintf(f, "TOTKLT1\nstatus=%s\nrequested_seconds=%d\nsampled_seconds=%.2f\nframes=%llu\n"
                    "fps_avg=%.2f\nframetime_avg_ms=%.3f\nframetime_p50_ms=%.3f\nframetime_p95_ms=%.3f\n"
                    "frametime_p99_ms=%.3f\nframetime_min_ms=%.3f\nframetime_max_ms=%.3f\nlow1_fps=%.2f\n"
                    "scene=%s\noutput=%s\nframe_rate=%s\nrender_pin=%s\ngame_pin=%s\nframe_gen=%s\nhdr=%s\n"
                    "timestamp=%s\n",
                 fpsAvg > 0.0 ? "done" : "failed", requested, sampledSeconds, (unsigned long long)frames,
                 fpsAvg, ftAvg, ftP50, ftP95, ftP99, ftMin, ftMax, low1, scene, output, frameRate, renderPin,
                 gamePin, frameGen, hdr, ts);
    std::fclose(f);
}

static double LoadTestNowNs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static double LoadTestPercentile(const std::vector<double> &sorted, double p) {
    if (sorted.empty()) return 0.0;
    double idx = p * (double)(sorted.size() - 1);
    size_t i0 = (size_t)idx;
    size_t i1 = i0 + 1 < sorted.size() ? i0 + 1 : i0;
    double frac = idx - (double)i0;
    return sorted[i0] * (1.0 - frac) + sorted[i1] * frac;
}

static void *LoadTestThread(void *arg) {
    int seconds = ((LoadTestArgs *)arg)->seconds;
    delete (LoadTestArgs *)arg;
    using U64Fn = uint64_t (*)(void);
    U64Fn framesFn = RuntimeSym<U64Fn>("renderer_present_count");
    char path[1200];
    std::snprintf(path, sizeof path, "%s/android/load-test.txt", g_files);
    if (!framesFn) {
        WriteLoadTestHeader(path, "failed", seconds);
        g_loadTestRunning.store(false);
        return nullptr;
    }
    // Wait up to 5 s for the game to present frames (in case the test is started during a loading transition).
    uint64_t first = framesFn();
    for (int i = 0; i < 5000 && first == 0; i++) {
        usleep(1000);
        first = framesFn();
    }
    if (first == 0) {
        WriteLoadTestHeader(path, "failed", seconds);
        g_loadTestRunning.store(false);
        return nullptr;
    }
    // 3 s warm-up (excluded).
    for (int i = 0; i < 300; i++) usleep(10000);
    double tStart = LoadTestNowNs();
    uint64_t fStart = framesFn();
    uint64_t lastFrames = fStart;
    double lastNs = tStart;
    std::vector<double> samples;
    samples.reserve((size_t)(seconds * 140 + 16));
    while (true) {
        usleep(1000);
        double now = LoadTestNowNs();
        uint64_t frames = framesFn();
        if (frames > lastFrames) {
            uint64_t df = frames - lastFrames;
            double dtMs = (now - lastNs) / 1e6;
            double per = dtMs / (double)df;
            if (per > 0.0 && per < 5000.0 && samples.size() < 2000000) samples.push_back(per);
            lastFrames = frames;
            lastNs = now;
        }
        if ((now - tStart) / 1e9 >= (double)seconds) break;
    }
    double tEnd = LoadTestNowNs();
    uint64_t fEnd = framesFn();
    double sampled = (tEnd - tStart) / 1e9;
    uint64_t frames = fEnd >= fStart ? fEnd - fStart : 0;
    if (samples.empty() || sampled <= 0.0 || frames == 0) {
        WriteLoadTestDone(path, seconds, sampled, frames, 0, 0, 0, 0, 0, 0, 0, 0);
        g_loadTestRunning.store(false);
        return nullptr;
    }
    double sum = 0.0;
    for (size_t i = 0; i < samples.size(); i++) sum += samples[i];
    double avg = sum / (double)samples.size();
    std::vector<double> sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    double p50 = LoadTestPercentile(sorted, 0.50);
    double p95 = LoadTestPercentile(sorted, 0.95);
    double p99 = LoadTestPercentile(sorted, 0.99);
    size_t worstN = std::max<size_t>(1, sorted.size() / 100);
    double worstSum = 0.0;
    for (size_t i = sorted.size() - worstN; i < sorted.size(); i++) worstSum += sorted[i];
    double worstAvg = worstSum / (double)worstN;
    double low1 = worstAvg > 0.0 ? 1000.0 / worstAvg : 0.0;
    double fpsAvg = sampled > 0.0 ? (double)frames / sampled : 0.0;
    WriteLoadTestDone(path, seconds, sampled, frames, fpsAvg, avg, p50, p95, p99, sorted.front(), sorted.back(), low1);
    g_loadTestRunning.store(false);
    return nullptr;
}

napi_value StartLoadTest(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    int32_t seconds = 60;
    if (argc >= 1) napi_get_value_int32(env, arg, &seconds);
    seconds = std::max(5, std::min(180, (int)seconds));
    using U64Fn = uint64_t (*)(void);
    if (!RuntimeSym<U64Fn>("renderer_present_count")) return BoolVal(env, false);
    bool expected = false;
    if (!g_loadTestRunning.compare_exchange_strong(expected, true)) return BoolVal(env, false);
    char path[1200];
    std::snprintf(path, sizeof path, "%s/android/load-test.txt", g_files);
    WriteLoadTestHeader(path, "running", seconds);
    LoadTestArgs *args = new LoadTestArgs();
    args->seconds = seconds;
    pthread_t th;
    if (pthread_create(&th, nullptr, LoadTestThread, args) != 0) {
        delete args;
        WriteLoadTestHeader(path, "failed", seconds);
        g_loadTestRunning.store(false);
        return BoolVal(env, false);
    }
    pthread_detach(th);
    return BoolVal(env, true);
}

// ---- Save editor (progress.sav) ---------------------------------------------------------------------------------
// Pure logic lives in save_editor_core.h (host-tested separately); these wrappers pass the absolute progress.sav
// path from ArkTS (filesDir isn't known to this module before totk.start) and return small JSON documents.
std::string JsonEscape(const char *s) {
    std::string out;
    if (!s) return out;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (*p < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", *p);
                    out += b;
                } else {
                    out += (char)*p;
                }
        }
    }
    return out;
}

std::string JsonNumber(double v) {
    if (!std::isfinite(v)) v = 0;
    char b[48];
    std::snprintf(b, sizeof b, "%.12g", v);
    return b;
}

napi_value SaveInspect(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    char path[1200] = {0};
    if (argc < 1 || !ArgString(env, arg, path, sizeof path) || !path[0])
        return MakeString(env, "{\"ok\":false,\"error\":\"bad path\",\"fields\":[]}");
    totk_save::InspectResult r = totk_save::InspectPath(path);
    if (!r.ok) {
        std::string j = "{\"ok\":false,\"error\":\"" + JsonEscape(r.error.c_str()) + "\",\"fields\":[]}";
        return MakeString(env, j.c_str());
    }
    std::string j = "{\"ok\":true,\"error\":\"\",\"size\":" + JsonNumber((double)r.size) + ",\"worn\":" +
                    JsonNumber(r.worn) + ",\"fields\":[";
    for (size_t i = 0; i < r.fields.size(); i++) {
        const totk_save::FieldInfo &f = r.fields[i];
        if (i) j += ",";
        j += "{\"key\":\"" + JsonEscape(f.key.c_str()) + "\",\"group\":\"" + JsonEscape(f.group.c_str()) +
             "\",\"isFloat\":" + (f.is_float ? "true" : "false") + ",\"value\":" + JsonNumber(f.value) +
             ",\"min\":" + JsonNumber(f.min_value) + ",\"max\":" + JsonNumber(f.max_value) +
             ",\"step\":" + JsonNumber(f.step) + ",\"editable\":" + (f.editable ? "true" : "false") +
             ",\"note\":\"" + JsonEscape(f.note.c_str()) + "\"}";
    }
    j += "]}";
    return MakeString(env, j.c_str());
}

std::string GetStdString(napi_env env, napi_value v) {
    size_t len = 0;
    if (napi_get_value_string_utf8(env, v, nullptr, 0, &len) != napi_ok) return std::string();
    std::string out(len, '\0');
    size_t got = 0;
    if (len > 0 && napi_get_value_string_utf8(env, v, &out[0], len + 1, &got) != napi_ok) return std::string();
    out.resize(got);
    return out;
}

void ReadEditsObject(napi_env env, napi_value obj, std::map<std::string, double> *edits) {
    napi_valuetype edits_type = napi_undefined;
    napi_typeof(env, obj, &edits_type);
    if (edits_type != napi_object) return;
    auto read_number = [&](const char *key, double *out) -> bool {
        bool has = false;
        if (napi_has_named_property(env, obj, key, &has) != napi_ok || !has) return false;
        napi_value v = nullptr;
        if (napi_get_named_property(env, obj, key, &v) != napi_ok) return false;
        napi_valuetype t = napi_undefined;
        napi_typeof(env, v, &t);
        if (t == napi_number) return napi_get_value_double(env, v, out) == napi_ok;
        if (t == napi_string) {
            char b[64] = {0};
            if (!ArgString(env, v, b, sizeof b)) return false;
            char *end = nullptr;
            double d = std::strtod(b, &end);
            if (end == b) return false;
            *out = d;
            return true;
        }
        return false;
    };
    size_t n = 0;
    const totk_save::ScalarDef *sd = totk_save::ScalarDefs(&n);
    for (size_t i = 0; i < n; i++) {
        double v = 0;
        if (read_number(sd[i].key, &v)) (*edits)[sd[i].key] = v;
    }
    const totk_save::SlotDef *sl = totk_save::SlotDefs(&n);
    for (size_t i = 0; i < n; i++) {
        double v = 0;
        if (read_number(sl[i].key, &v)) (*edits)[sl[i].key] = v;
    }
    const totk_save::ItemDef *it = totk_save::ItemDefs(&n);
    for (size_t i = 0; i < n; i++) {
        double v = 0;
        if (read_number(it[i].key, &v)) (*edits)[it[i].key] = v;
    }
}

std::string ApplyResultJson(const totk_save::ApplyResult &r) {
    return "{\"ok\":" + std::string(r.ok ? "true" : "false") + ",\"error\":\"" +
           JsonEscape(r.error.c_str()) + "\",\"changes\":" + JsonNumber(r.changes) +
           ",\"fields\":" + JsonNumber(r.fields) + ",\"repaired\":" + JsonNumber(r.repaired) + "}";
}

napi_value SaveApply(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] = {nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    char path[1200] = {0};
    if (argc < 1 || !ArgString(env, args[0], path, sizeof path) || !path[0])
        return MakeString(env, "{\"ok\":false,\"error\":\"bad path\"}");
    bool repair = false;
    if (argc >= 3) napi_get_value_bool(env, args[2], &repair);
    std::map<std::string, double> edits;
    if (argc >= 2) ReadEditsObject(env, args[1], &edits);
    totk_save::ApplyResult r = totk_save::ApplyPath(path, edits, repair);
    std::string j = ApplyResultJson(r);
    return MakeString(env, j.c_str());
}

napi_value SaveOps(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] = {nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    char path[1200] = {0};
    if (argc < 1 || !ArgString(env, args[0], path, sizeof path) || !path[0])
        return MakeString(env, "{\"ok\":false,\"error\":\"bad path\"}");
    std::string ops;
    if (argc >= 2) {
        napi_valuetype t = napi_undefined;
        napi_typeof(env, args[1], &t);
        if (t == napi_string) ops = GetStdString(env, args[1]);
    }
    std::map<std::string, double> edits;
    if (argc >= 3) ReadEditsObject(env, args[2], &edits);
    bool repair = false;
    if (argc >= 4) napi_get_value_bool(env, args[3], &repair);
    totk_save::ApplyResult r = totk_save::ApplyWithOpsPath(path, edits, ops, repair);
    std::string j = ApplyResultJson(r);
    return MakeString(env, j.c_str());
}

napi_value SaveInventory(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    char path[1200] = {0};
    if (argc < 1 || !ArgString(env, arg, path, sizeof path) || !path[0])
        return MakeString(env, "{\"ok\":false,\"error\":\"bad path\",\"stacks\":[],\"gears\":[],\"armors\":[]}");
    totk_save::InventoryInfo r = totk_save::InspectInventoryPath(path);
    if (!r.ok) {
        std::string j = "{\"ok\":false,\"error\":\"" + JsonEscape(r.error.c_str()) +
                        "\",\"stacks\":[],\"gears\":[],\"armors\":[]}";
        return MakeString(env, j.c_str());
    }
    std::string j = "{\"ok\":true,\"error\":\"\",\"size\":" + JsonNumber((double)r.size) +
                    ",\"caps\":{\"Weapon\":" + JsonNumber(r.cap_weapon) + ",\"Bow\":" +
                    JsonNumber(r.cap_bow) + ",\"Shield\":" + JsonNumber(r.cap_shield) +
                    "},\"stacks\":[";
    for (size_t i = 0; i < r.stacks.size(); i++) {
        const totk_save::StackSlotInfo &s = r.stacks[i];
        if (i) j += ",";
        j += "{\"pouch\":\"" + JsonEscape(s.pouch.c_str()) + "\",\"slot\":" + JsonNumber(s.slot) +
             ",\"id\":\"" + JsonEscape(s.id.c_str()) + "\",\"count\":" + JsonNumber(s.count) +
             ",\"editable\":" + (s.editable ? "true" : "false") +
             ",\"removable\":" + (s.removable ? "true" : "false") + "}";
    }
    j += "],\"gears\":[";
    for (size_t i = 0; i < r.gears.size(); i++) {
        const totk_save::GearSlotInfo &g = r.gears[i];
        if (i) j += ",";
        j += "{\"pouch\":\"" + JsonEscape(g.pouch.c_str()) + "\",\"slot\":" + JsonNumber(g.slot) +
             ",\"id\":\"" + JsonEscape(g.id.c_str()) + "\",\"life\":" + JsonNumber(g.life) +
             ",\"maxLife\":" + JsonNumber(g.max_life) + ",\"effectHash\":" + JsonNumber((double)g.effect_hash) +
             ",\"effect\":\"" + JsonEscape(g.effect.c_str()) + "\",\"effectValue\":" +
             JsonNumber(g.effect_value) + ",\"fuse\":\"" + JsonEscape(g.fuse.c_str()) +
             "\",\"extraLife\":" + JsonNumber(g.extra_life) + ",\"recordExtraLife\":" +
             JsonNumber(g.record_extra_life) + ",\"locked\":" + (g.locked ? "true" : "false") +
             ",\"removable\":" + (g.removable ? "true" : "false") + "}";
    }
    j += "],\"armors\":[";
    for (size_t i = 0; i < r.armors.size(); i++) {
        const totk_save::ArmorSlotInfo &a = r.armors[i];
        if (i) j += ",";
        j += "{\"slot\":" + JsonNumber(a.slot) + ",\"id\":\"" + JsonEscape(a.id.c_str()) +
             "\",\"worn\":" + (a.worn ? "true" : "false") + ",\"removable\":" +
             (a.removable ? "true" : "false") + "}";
    }
    j += "],\"towers\":{\"available\":" + std::string(r.has_towers ? "true" : "false") + ",\"items\":[";
    for (size_t i = 0; i < r.towers.size(); i++) {
        const totk_save::TowerInfo &t = r.towers[i];
        if (i) j += ",";
        j += "{\"n\":" + JsonNumber(t.n) + ",\"on\":" + (t.on ? "true" : "false") +
             ",\"locked\":" + (t.locked ? "true" : "false") + "}";
    }
    j += "]}}";
    return MakeString(env, j.c_str());
}

// ---- Cheat VM bridge (cheatvm.c in libmain.so) -------------------------------------------------------------------
// The Atmosphère-format cheat engine lives in the game runtime; these wrappers only resolve its C exports and build
// JSON for the ArkTS panel. Before the game page loads libmain.so every query returns a safe "runtime not loaded".
napi_value CheatState(napi_env env, napi_callback_info) {
    using LoadedFn = bool (*)(void);
    using CountFn = int (*)(void);
    using StrFn = const char *(*)(void);
    using NameFn = const char *(*)(int);
    using OnFn = bool (*)(int);
    using UsableFn = bool (*)(int, const char **);
    using ActiveFn = int (*)(void);
    LoadedFn loadedFn = RuntimeSym<LoadedFn>("cheatvm_loaded");
    CountFn countFn = RuntimeSym<CountFn>("cheatvm_count");
    StrFn fileFn = RuntimeSym<StrFn>("cheatvm_file");
    StrFn folderFn = RuntimeSym<StrFn>("cheatvm_folder");
    StrFn buildFn = RuntimeSym<StrFn>("cheatvm_build_id");
    NameFn nameFn = RuntimeSym<NameFn>("cheatvm_name");
    NameFn sectionFn = RuntimeSym<NameFn>("cheatvm_section");
    OnFn onFn = RuntimeSym<OnFn>("cheatvm_on");
    UsableFn usableFn = RuntimeSym<UsableFn>("cheatvm_usable");
    ActiveFn activeFn = RuntimeSym<ActiveFn>("cheatvm_active_count");
    if (!loadedFn || !countFn || !nameFn || !sectionFn || !onFn || !usableFn) {
        return MakeString(env,
                          "{\"runtime\":false,\"loaded\":false,\"count\":0,\"active\":0,\"file\":\"\",\"folder\":\"\","
                          "\"buildId\":\"277178b7dba1b6d4\",\"items\":[]}");
    }
    bool loaded = loadedFn();
    int count = loaded ? countFn() : 0;
    int active = loaded && activeFn ? activeFn() : 0;
    const char *folder = folderFn ? folderFn() : "";
    const char *bid = buildFn ? buildFn() : "";
    std::string j = std::string("{\"runtime\":true,\"loaded\":") + (loaded ? "true" : "false") +
                    ",\"count\":" + JsonNumber(count) + ",\"active\":" + JsonNumber(active) + ",\"file\":\"" +
                    JsonEscape(loaded && fileFn ? fileFn() : "") + "\",\"folder\":\"" +
                    JsonEscape(folder) + "\",\"buildId\":\"" +
                    JsonEscape(bid[0] ? bid : "277178b7dba1b6d4") + "\",\"items\":[";
    for (int i = 0; i < count; i++) {
        const char *why = nullptr;
        bool usable = usableFn(i, &why);
        if (i) j += ",";
        j += "{\"i\":" + JsonNumber(i) + ",\"section\":\"" + JsonEscape(sectionFn ? sectionFn(i) : "") +
             "\",\"name\":\"" + JsonEscape(nameFn(i)) + "\",\"on\":" + (onFn(i) ? "true" : "false") +
             ",\"usable\":" + (usable ? "true" : "false") + ",\"why\":\"" + JsonEscape(why ? why : "") + "\"}";
    }
    j += "]}";
    return MakeString(env, j.c_str());
}

napi_value CheatSet(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t index = -1;
    bool on = false;
    if (argc < 2 || napi_get_value_int32(env, args[0], &index) != napi_ok ||
        napi_get_value_bool(env, args[1], &on) != napi_ok)
        return BoolVal(env, false);
    using SetFn = void (*)(int, bool);
    using OnFn = bool (*)(int);
    SetFn setFn = RuntimeSym<SetFn>("cheatvm_set");
    OnFn onFn = RuntimeSym<OnFn>("cheatvm_on");
    if (!setFn || !onFn || index < 0) return BoolVal(env, false);
    setFn((int)index, on);
    return BoolVal(env, onFn((int)index) == on);
}

napi_value CheatDisableAll(napi_env env, napi_callback_info) {
    using DisableFn = void (*)(void);
    DisableFn fn = RuntimeSym<DisableFn>("cheatvm_disable_all");
    if (!fn) return BoolVal(env, false);
    fn();
    return BoolVal(env, true);
}

napi_value CheatReload(napi_env env, napi_callback_info) {
    using ReloadFn = void (*)(void);
    ReloadFn fn = RuntimeSym<ReloadFn>("cheatvm_request_reload");
    if (!fn) return BoolVal(env, false);
    fn();
    return BoolVal(env, true);
}

napi_value CheatActive(napi_env env, napi_callback_info) {
    using ActiveFn = int (*)(void);
    ActiveFn fn = RuntimeSym<ActiveFn>("cheatvm_active_count");
    return Num(env, fn ? (double)fn() : 0.0);
}

napi_value Init(napi_env env, napi_value exports) {
    // The runtime must not try to open its own start screen; the ArkTS launcher is the only start screen and
    // libmain.so is loaded later by SDL3 when the game page's XComponent surface is created.
    setenv("LARECOMP_NO_LAUNCHER", "1", 1);
    napi_property_descriptor desc[] = {
        {"start", nullptr, Start, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"isStarted", nullptr, IsStarted, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gameVersion", nullptr, GameVersion, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setEnv", nullptr, SetEnv, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setDisplayMaxHz", nullptr, SetDisplayMaxHz, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setDisplayHdrInfo", nullptr, SetDisplayHdrInfo, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setOpenGtxInfo", nullptr, SetOpenGtxInfo, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getTouchInputEpoch", nullptr, GetTouchEpoch, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setTouchButton", nullptr, SetTouchButton, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setTouchStick", nullptr, SetTouchStick, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addTouchLook", nullptr, AddTouchLook, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"releaseTouchPointer", nullptr, ReleaseTouchPointer, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cancelTouchPointer", nullptr, CancelTouchPointer, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setPadKey", nullptr, SetPadKey, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gamepadStatus", nullptr, GamepadStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"bootStatus", nullptr, BootStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setForeground", nullptr, SetForeground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"perfStats", nullptr, PerfStats, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"startLoadTest", nullptr, StartLoadTest, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"onTextInput", nullptr, OnTextInput, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"textInputDone", nullptr, TextInputDone, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveInspect", nullptr, SaveInspect, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveApply", nullptr, SaveApply, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveInventory", nullptr, SaveInventory, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveOps", nullptr, SaveOps, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cheatState", nullptr, CheatState, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cheatSet", nullptr, CheatSet, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cheatDisableAll", nullptr, CheatDisableAll, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cheatReload", nullptr, CheatReload, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cheatActive", nullptr, CheatActive, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof desc / sizeof *desc, desc);
    return exports;
}

napi_module totkrecomp_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "totkrecomp",
    .nm_priv = nullptr,
    .reserved = {0},
};

}  // namespace

__attribute__((constructor)) static void RegisterTotkRecompModule(void) {
    napi_module_register(&totkrecomp_module);
}