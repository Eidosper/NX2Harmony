// botwrecomp NAPI bridge: the botwrecomp runtime (libmain.so, loaded by SDL3 when the XComponent surface is created)
// exports its input/boot bridge as hidden symbols; this module resolves them with dlsym(RTLD_NOLOAD) so ArkTS can
// drive the old nx2harmony PhoneControls/gamepad UI without changing the SDL3 XComponent startup path.
#include <napi/native_api.h>
#include <SDL3/SDL.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

extern "C" int botw_probe_movie_decode(const char *path, int max_packets, int disable_hw, char *out, size_t out_size);
extern "C" int botw_probe_codec_caps(char *out, size_t out_size);

namespace {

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

// Reads "key = value" from a small launcher ini (written by BotwSettings.launcherIni()).
void ReadIniValue(const char *path, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = std::fopen(path, "r");
    if (!f) return;
    const size_t keyLen = std::strlen(key);
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (std::strncmp(p, key, keyLen) != 0) continue;
        char *q = p + keyLen;
        while (*q == ' ' || *q == '\t') ++q;
        if (*q != '=') continue;
        ++q;
        while (*q == ' ' || *q == '\t') ++q;
        char *e = q + std::strlen(q);
        while (e > q && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) --e;
        *e = '\0';
        std::snprintf(out, cap, "%s", q);
        break;
    }
    std::fclose(f);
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

napi_value CodecCaps(napi_env env, napi_callback_info) {
    char out[512] = {0};
    botw_probe_codec_caps(out, sizeof out);
    return MakeString(env, out);
}

napi_value SdlVersion(napi_env env, napi_callback_info) {
    const int ver = SDL_GetVersion();
    char buf[256];
    std::snprintf(buf, sizeof buf, "SDL %u.%u.%u | platform %s | video %s | rev %s",
                  SDL_VERSIONNUM_MAJOR(ver), SDL_VERSIONNUM_MINOR(ver), SDL_VERSIONNUM_MICRO(ver),
                  SDL_GetPlatform() ? SDL_GetPlatform() : "?", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "(not initialized)",
                  SDL_GetRevision());
    return MakeString(env, buf);
}

napi_value MovieSelfTest(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] = {nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    char path[768] = {0};
    if (argc < 1 || !ArgString(env, args[0], path, sizeof path)) return MakeString(env, "{\"ok\":false,\"error\":\"bad path arg\"}");
    int32_t max_packets = 120;
    if (argc >= 2) napi_get_value_int32(env, args[1], &max_packets);
    bool disable_hw = false;
    if (argc >= 3) napi_get_value_bool(env, args[2], &disable_hw);
    char out[1024] = {0};
    botw_probe_movie_decode(path, max_packets, disable_hw ? 1 : 0, out, sizeof out);
    return MakeString(env, out);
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

napi_value Start(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    char files[768] = {0};
    if (argc >= 1 && ArgString(env, arg, files, sizeof files) && files[0]) {
        setenv("LARECOMP_DATA_ROOT", files, 1);
        // Host (docked) is the game's default; handheld tells the game (services/am.c GetOperationMode) to render
        // its native 1280x720 mode, while docked keeps its native 1600x900 mode.
        char iniPath[900] = {0};
        char consoleMode[32] = {0};
        std::snprintf(iniPath, sizeof iniPath, "%s/botwrecomp_launcher.ini", files);
        ReadIniValue(iniPath, "console_mode", consoleMode, sizeof consoleMode);
        if (consoleMode[0] != '\0') setenv("LARECOMP_HANDHELD", std::strcmp(consoleMode, "handheld") == 0 ? "1" : "0", 1);
    }
    setenv("LARECOMP_NO_LAUNCHER", "1", 1);
    return MakeString(env, "started (SDL3 runtime; libmain.so loads with the XComponent surface)");
}

napi_value IsStarted(napi_env env, napi_callback_info) { return BoolVal(env, RuntimeHandle() != nullptr); }
napi_value GameVersion(napi_env env, napi_callback_info) { return MakeString(env, "1.9.0"); }

napi_value GetTouchEpoch(napi_env env, napi_callback_info) {
    using Fn = unsigned (*)(void);
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_epoch");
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
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_button");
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
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_stick");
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
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_look");
    return BoolVal(env, fn && fn(id, (float)dx, (float)dy, (unsigned)epoch));
}

napi_value ReleaseTouchPointer(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value a[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 2) return BoolVal(env, false);
    int32_t id = 0; double epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &epoch);
    using Fn = int (*)(int, unsigned, int);
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_release");
    return BoolVal(env, fn && fn(id, (unsigned)epoch, 0));
}

napi_value CancelTouchPointer(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value a[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, a, nullptr, nullptr);
    if (argc < 2) return BoolVal(env, false);
    int32_t id = 0; double epoch = 0;
    napi_get_value_int32(env, a[0], &id);
    napi_get_value_double(env, a[1], &epoch);
    using Fn = int (*)(int, unsigned, int);
    Fn fn = RuntimeSym<Fn>("botw_ohos_touch_release");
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
    Fn fn = RuntimeSym<Fn>("botw_ohos_pad_key");
    if (fn) fn(bit, down ? 1 : 0);
    return MakeString(env, "");
}

napi_value GamepadStatus(napi_env env, napi_callback_info) {
    char name[96] = "";
    int count = -1;
    using Fn = int (*)(char *, size_t);
    Fn fn = RuntimeSym<Fn>("botw_ohos_gamepad_status");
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
    Fn fn = RuntimeSym<Fn>("botw_ohos_boot_status");
    if (fn) fn(stage, sizeof stage, detail, sizeof detail, &done, &total, &items, &frames, &elapsed);
    else { std::snprintf(stage, sizeof stage, "initializing game modules"); std::snprintf(detail, sizeof detail, "waiting for runtime"); }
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
    return MakeString(env, "");
}
napi_value OnTextInput(napi_env env, napi_callback_info) { return BoolVal(env, false); }
napi_value TextInputDone(napi_env env, napi_callback_info) { return BoolVal(env, false); }

napi_value Init(napi_env env, napi_value exports) {
    // The runtime must never show its own Android start screen: the ArkTS launcher is the only start screen, and
    // libmain.so is loaded later by SDL3 when the game page's XComponent surface is created.
    setenv("LARECOMP_NO_LAUNCHER", "1", 1);
    napi_property_descriptor desc[] = {
        {"sdlVersion", nullptr, SdlVersion, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"movieSelfTest", nullptr, MovieSelfTest, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"codecCaps", nullptr, CodecCaps, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setEnv", nullptr, SetEnv, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"start", nullptr, Start, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"isStarted", nullptr, IsStarted, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gameVersion", nullptr, GameVersion, nullptr, nullptr, nullptr, napi_default, nullptr},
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
        {"onTextInput", nullptr, OnTextInput, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"textInputDone", nullptr, TextInputDone, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof desc / sizeof *desc, desc);
    return exports;
}

napi_module botwrecomp_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "botwrecomp",
    .nm_priv = nullptr,
    .reserved = {0},
};

}  // namespace

__attribute__((constructor)) static void RegisterBotwRecompModule(void) {
    napi_module_register(&botwrecomp_module);
}