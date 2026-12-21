// totkrecomp OHOS: optional OpenGTX integration (libopengtx.so, Graphics Accelerate Kit, API 12).
// Default OFF; opt-in via Settings -> 性能 -> OpenGTX 场景加速 (opengtx=1 -> LARECOMP_OPENGTX=1).
// Dynamic loading only: no build-time dependency on libopengtx.so. Failures are logged once and never affect play.
#include "ohos_opengtx.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rt.h"

#if defined(__OHOS__)
#include <dlfcn.h>

// Layouts copied from DevEco SDK graphics_game_sdk/opengtx_base.h (API 12). Keep in sync with the header.
typedef struct {
    int32_t mode;                    // OpenGTX_LTPO_Mode: 0x0001 SCENE_MODE, 0x0010 TOUCH_MODE, 0x0100 ADAPTIVE_MODE
    int32_t targetFPS;               // [30, 144]
    char *packageName;
    char *appVersion;
    int32_t engineType;              // OpenGTX_EngineType: 100 OTHERS_ENGINE
    char *engineVersion;
    int32_t gameType;                // OpenGTX_GameType: 100 OTHERS_TYPE
    int32_t pictureQualityMaxLevel;  // 1 SD .. 5 UHD
    struct { int32_t height; int32_t width; } resolutionMaxValue;
    int32_t gameMainThreadId;
    int32_t gameRenderThreadId;
    int32_t gameKeyThreadIds[5];
    bool vulkanSupport;
} OhosOpenGtxConfig;

typedef struct {
    int32_t sceneID;                 // OpenGTX_SceneID: 4 PLAYING
    char *description;
    int32_t recommendFPS;
    int32_t minFPS;
    int32_t maxFPS;
    struct { int32_t height; int32_t width; } resolutionCurValue;
} OhosOpenGtxGameSceneInfo;

typedef void *(*PFN_OhosOpenGtxCreateContext)(void (*)(int32_t));
typedef int32_t (*PFN_OhosOpenGtxSetConfiguration)(void *, const OhosOpenGtxConfig *);
typedef int32_t (*PFN_OhosOpenGtxDestroyContext)(void **);
typedef int32_t (*PFN_OhosOpenGtxActivate)(void *);
typedef int32_t (*PFN_OhosOpenGtxDeactivate)(void *);
typedef int32_t (*PFN_OhosOpenGtxDispatchGameSceneInfo)(void *, const OhosOpenGtxGameSceneInfo *);

static int g_og_enabled = -1;
static int g_og_tried;
static void *g_og_ctx;
static PFN_OhosOpenGtxDestroyContext g_og_destroy;

static void opengtx_temp_cb(int32_t level) {
    LOG("[opengtx] device temp level %d\n", (int)level);
}

void ohos_opengtx_tick(int main_tid, int render_tid) {
    if (g_og_enabled < 0) {
        const char *e = getenv("LARECOMP_OPENGTX");
        g_og_enabled = e && atoi(e) != 0;
    }
    if (!g_og_enabled || g_og_tried) return;
    if (main_tid <= 0 || render_tid <= 0) return;  // wait until both the game main and vk-render threads exist
    g_og_tried = 1;

    void *lib = dlopen("libopengtx.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        LOG("[opengtx] dlopen(libopengtx.so) failed: %s (setting ignored)\n", dlerror() ? dlerror() : "?");
        return;
    }
    PFN_OhosOpenGtxCreateContext create_ctx =
        (PFN_OhosOpenGtxCreateContext)dlsym(lib, "HMS_OpenGTX_CreateContext");
    PFN_OhosOpenGtxSetConfiguration set_cfg =
        (PFN_OhosOpenGtxSetConfiguration)dlsym(lib, "HMS_OpenGTX_SetConfiguration");
    g_og_destroy = (PFN_OhosOpenGtxDestroyContext)dlsym(lib, "HMS_OpenGTX_DestroyContext");
    PFN_OhosOpenGtxActivate activate = (PFN_OhosOpenGtxActivate)dlsym(lib, "HMS_OpenGTX_Activate");
    PFN_OhosOpenGtxDeactivate deactivate = (PFN_OhosOpenGtxDeactivate)dlsym(lib, "HMS_OpenGTX_Deactivate");
    PFN_OhosOpenGtxDispatchGameSceneInfo scene_info =
        (PFN_OhosOpenGtxDispatchGameSceneInfo)dlsym(lib, "HMS_OpenGTX_DispatchGameSceneInfo");
    if (!create_ctx || !set_cfg || !g_og_destroy || !activate) {
        LOG("[opengtx] symbols missing create=%d set=%d destroy=%d activate=%d scene=%d\n",
            create_ctx ? 1 : 0, set_cfg ? 1 : 0, g_og_destroy ? 1 : 0, activate ? 1 : 0, scene_info ? 1 : 0);
        return;
    }

    char pkg[256] = "nx2h.u000000.totk", ver[128] = "1.4.3";
    const char *e;
    if ((e = getenv("LARECOMP_OPENGTX_PKG")) && *e) snprintf(pkg, sizeof pkg, "%s", e);
    if ((e = getenv("LARECOMP_OPENGTX_VER")) && *e) snprintf(ver, sizeof ver, "%s", e);
    int fps = 120;
    if ((e = getenv("LARECOMP_OPENGTX_FPS")) && atoi(e) >= 30) fps = atoi(e);
    if (fps < 30) fps = 30;
    if (fps > 144) fps = 144;
    int w = 2442, h = 1140;
    if ((e = getenv("LARECOMP_OPENGTX_W")) && atoi(e) >= 360) w = atoi(e);
    if ((e = getenv("LARECOMP_OPENGTX_H")) && atoi(e) >= 360) h = atoi(e);

    OhosOpenGtxConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.mode = 0x0001;  // SCENE_MODE: game-scene LTPO control
    cfg.targetFPS = fps;
    cfg.packageName = pkg;
    cfg.appVersion = ver;
    cfg.engineType = 100;  // OTHERS_ENGINE
    cfg.engineVersion = (char *)"totkrecomp";
    cfg.gameType = 100;    // OTHERS_TYPE
    cfg.pictureQualityMaxLevel = w >= 2560 ? 4 : (w >= 1920 ? 3 : 2);
    cfg.resolutionMaxValue.height = h;
    cfg.resolutionMaxValue.width = w;
    cfg.gameMainThreadId = main_tid;
    cfg.gameRenderThreadId = render_tid;
    cfg.gameKeyThreadIds[0] = main_tid;
    cfg.gameKeyThreadIds[1] = render_tid;
    cfg.vulkanSupport = true;

    g_og_ctx = create_ctx(opengtx_temp_cb);
    if (!g_og_ctx) {
        LOG("[opengtx] CreateContext failed (setting ignored)\n");
        return;
    }
    int32_t r = set_cfg(g_og_ctx, &cfg);
    LOG("[opengtx] SetConfiguration r=%d mode=scene target=%d pkg=%s ver=%s res=%dx%d main_tid=%d render_tid=%d\n",
        (int)r, fps, pkg, ver, w, h, main_tid, render_tid);
    if (r != 0) {
        g_og_destroy(&g_og_ctx);
        g_og_ctx = NULL;
        return;
    }
    r = activate(g_og_ctx);
    LOG("[opengtx] Activate r=%d\n", (int)r);
    if (r != 0) {
        g_og_destroy(&g_og_ctx);
        g_og_ctx = NULL;
        return;
    }
    if (scene_info) {
        OhosOpenGtxGameSceneInfo si;
        memset(&si, 0, sizeof si);
        si.sceneID = 4;  // PLAYING
        si.description = (char *)"totkrecomp";
        si.recommendFPS = fps;
        si.minFPS = fps;
        si.maxFPS = fps;
        si.resolutionCurValue.height = h;
        si.resolutionCurValue.width = w;
        int32_t sr = scene_info(g_og_ctx, &si);
        LOG("[opengtx] DispatchGameSceneInfo r=%d scene=PLAYING\n", (int)sr);
    }
    (void)deactivate;
}

#else
void ohos_opengtx_tick(int main_tid, int render_tid) { (void)main_tid; (void)render_tid; }
#endif