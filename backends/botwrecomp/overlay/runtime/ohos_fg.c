// OHOS experimental frame generation: Huawei GraphicsAccelerateKit FrameGeneration (libframegeneration.so, HMS_FG_*_VK).
// Default OFF (setting "frame_generation" / g_settings.lsfg). This backend plugs into the same present hook as the
// upstream LSFG path (vk_fg_status / vk_fg_frame in runtime/nvn/vulkan/device.c): each game frame's final image is
// copied into an RGBA8 input image, the captured G-buffer depth copy is fed as depth, and a predicted frame is written
// to an own RGBA8 image that the present draws before the real frame. The camera view-projection is captured from the
// scene UBO (vertex slot 5, u[32..47], same check as the old widescreen_scene_ubo). Any missing capability or API
// failure falls back to no frame generation and logs [ohos-fg].
#if defined(__OHOS__)
#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <volk.h>
#include "rt.h"
#include "vk.h"
#include "settings.h"
#include "ohos_fg.h"

typedef struct FG_Context_VK FG_Context_VK;
typedef struct FG_Image_VK FG_Image_VK;

typedef struct {
    VkInstance vkInstance;
    VkPhysicalDevice vkPhysicalDevice;
    VkDevice vkDevice;
    uint8_t framesInFlight;
    PFN_vkGetInstanceProcAddr fnVulkanLoaderFunction;
} OhosFGContextDesc;

typedef struct { int predictionMode; int meMode; } OhosFGAlgInfo;
typedef struct { uint32_t width, height; } OhosFGDim;
typedef struct { OhosFGDim inputColorResolution, inputDepthStencilResolution, outputColorResolution; } OhosFGResolution;
typedef struct { VkFormat inputColorFormat, inputDepthStencilFormat, outputColorFormat; } OhosFGImageFormat;
typedef struct {
    int presentMode;
    bool textureCachedByGame;
    bool needFlipInputColor;
    bool needFlipOutputColor;
} OhosFGIntegrationInfo;
typedef struct {
    VkAccessFlagBits accessMask;
    VkImageLayout layout;
    VkPipelineStageFlagBits stages;
} OhosFGImageSync;
typedef struct {
    FG_Image_VK *image;
    OhosFGImageSync initialSync, finalSync;
} OhosFGImageInfo;
typedef struct { float data[16]; } OhosFGMat4;
typedef struct {
    OhosFGImageInfo inputColorInfo, inputDepthStencilInfo, outputColorInfo;
    OhosFGMat4 viewProj, invViewProj;
    VkCommandBuffer vkCommandBuffer;
    uint8_t frameIdx;
} OhosFGDispatchDesc;

typedef FG_Context_VK *(*PFN_FG_Create)(const OhosFGContextDesc *);
typedef int (*PFN_FG_SetAlg)(FG_Context_VK *, const OhosFGAlgInfo *);
typedef int (*PFN_FG_SetRes)(FG_Context_VK *, const OhosFGResolution *);
typedef int (*PFN_FG_SetFmt)(FG_Context_VK *, const OhosFGImageFormat *);
typedef int (*PFN_FG_SetInteg)(FG_Context_VK *, const OhosFGIntegrationInfo *);
typedef int (*PFN_FG_SetCvv)(FG_Context_VK *, int);
typedef FG_Image_VK *(*PFN_FG_CreateImage)(FG_Context_VK *, VkImage, VkImageView);
typedef int (*PFN_FG_DestroyImage)(FG_Context_VK *, FG_Image_VK *);
typedef int (*PFN_FG_Activate)(FG_Context_VK *);
typedef int (*PFN_FG_Deactivate)(FG_Context_VK *);
typedef int (*PFN_FG_Dispatch)(FG_Context_VK *, const OhosFGDispatchDesc *);
typedef int (*PFN_FG_DestroyCtx)(FG_Context_VK **);
typedef bool (*PFN_FG_Supported)(int);

#define FG_MAX_GEN 1
#define FG_OK 0
#define FG_COLLECTING 1009500003

static struct {
    int looked;
    int lib_ok;
    void *lib;
    PFN_FG_Create create;
    PFN_FG_SetAlg set_alg;
    PFN_FG_SetRes set_res;
    PFN_FG_SetFmt set_fmt;
    PFN_FG_SetInteg set_integ;
    PFN_FG_SetCvv set_cvv;
    PFN_FG_CreateImage create_image;
    PFN_FG_DestroyImage destroy_image;
    PFN_FG_Activate activate;
    PFN_FG_Deactivate deactivate;
    PFN_FG_Dispatch dispatch;
    PFN_FG_DestroyCtx destroy_ctx;
    PFN_FG_Supported supported;

    int failed;
    char reason[512];
    FG_Context_VK *ctx;
    VkExtent2D color_ext, depth_ext;
    VkFormat depth_fmt;
    int use_scene_depth;

    VkImage in_color;
    VmaAllocation in_color_mem;
    VkImageView in_color_view;
    FG_Image_VK *in_color_fg;
    VkImage in_depth;  // dummy depth when the scene G-buffer depth is unavailable
    VmaAllocation in_depth_mem;
    VkImageView in_depth_view;
    FG_Image_VK *in_depth_fg;
    int dummy_need_clear;

    VkImage out_img[FG_MAX_GEN];
    VmaAllocation out_mem[FG_MAX_GEN];
    VkImageView out_view[FG_MAX_GEN];
    TexBackend out_tex[FG_MAX_GEN];
    FG_Image_VK *out_fg[FG_MAX_GEN];

    // persistent copy of the scene G-buffer depth (updated at the end of the scene pass)
    VkImage depth_copy;
    VmaAllocation depth_copy_mem;
    VkImageView depth_copy_view;
    VkExtent2D scene_depth_ext;
    VkFormat scene_depth_fmt;
    int scene_depth_valid;

    float vp_rows[16];  // last captured camera view-projection, row-major
    int have_vp;

    uint64_t frames;
    uint64_t fed;
    double last_t, interval;
    int generating, no_room, log_collect;
} FG;

static double mono_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void set_fail(const char *why) {
    FG.failed = 1;
    snprintf(FG.reason, sizeof FG.reason, "%s", why ? why : "unknown");
    LOG("[ohos-fg] unavailable: %s\n", FG.reason);
}

static int env_on(void) {
    const char *e = getenv("BOTW_FRAME_GEN");
    if (!e || !*e) e = getenv("LARECOMP_OHOS_FG");
    if (!e || !*e) return -1;
    return atoi(e) != 0;
}

static int fg_wanted(void) {
    int e = env_on();
    return e >= 0 ? e : (g_settings.lsfg ? 1 : 0);
}

static int load_lib(void) {
    if (FG.looked) return FG.lib_ok;
    FG.looked = 1;
    void *lib = dlopen("libframegeneration.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) { set_fail("libframegeneration.so not found"); return 0; }
    FG.lib = lib;
#define FG_SYM(field, name) do { memcpy(&FG.field, &(void *){dlsym(lib, name)}, sizeof FG.field); \
        if (!FG.field) { set_fail("missing symbol " name); return 0; } } while (0)
    FG_SYM(create, "HMS_FG_CreateContext_VK");
    FG_SYM(set_alg, "HMS_FG_SetAlgorithmMode_VK");
    FG_SYM(set_res, "HMS_FG_SetResolution_VK");
    FG_SYM(set_fmt, "HMS_FG_SetImageFormat_VK");
    FG_SYM(set_integ, "HMS_FG_SetIntegrationMode_VK");
    FG_SYM(set_cvv, "HMS_FG_SetCvvZSemantic_VK");
    FG_SYM(create_image, "HMS_FG_CreateImage_VK");
    FG_SYM(destroy_image, "HMS_FG_DestroyImage_VK");
    FG_SYM(activate, "HMS_FG_Activate_VK");
    FG_SYM(deactivate, "HMS_FG_Deactivate_VK");
    FG_SYM(dispatch, "HMS_FG_Dispatch_VK");
    FG_SYM(destroy_ctx, "HMS_FG_DestroyContext_VK");
    FG_SYM(supported, "HMS_FG_IsFrameGenerationSupported");
#undef FG_SYM
    if (!FG.supported(1)) { set_fail("HMS_FG_IsFrameGenerationSupported(INTERPOLATION_GPU_VULKAN) = false"); return 0; }
    FG.lib_ok = 1;
    return 1;
}

static int make_image(VkFormat fmt, VkExtent2D e, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                      VkImage *img, VmaAllocation *mem, VkImageView *view) {
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = fmt, .extent = {e.width, e.height, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(g_vk.vma, &ci, &ai, img, mem, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {aspect, 0, 1, 0, 1}};
    if (vkCreateImageView(g_vk.dev, &vi, NULL, view) != VK_SUCCESS) return 0;
    return 1;
}

static void teardown_context(void) {
    if (!FG.ctx) return;
    vkQueueWaitIdle(g_vk.queue);
    if (FG.deactivate) FG.deactivate(FG.ctx);
    for (int i = 0; i < FG_MAX_GEN; i++) {
        if (FG.destroy_image && FG.out_fg[i]) FG.destroy_image(FG.ctx, FG.out_fg[i]);
        FG.out_fg[i] = NULL;
        if (FG.out_tex[i].image) {
            extern void vk_texture_views_drop(TexBackend *);
            vk_texture_views_drop(&FG.out_tex[i]);
        }
        if (FG.out_view[i]) vkDestroyImageView(g_vk.dev, FG.out_view[i], NULL);
        if (FG.out_img[i]) vmaDestroyImage(g_vk.vma, FG.out_img[i], FG.out_mem[i]);
        FG.out_img[i] = VK_NULL_HANDLE, FG.out_view[i] = VK_NULL_HANDLE, FG.out_mem[i] = NULL;
        memset(&FG.out_tex[i], 0, sizeof FG.out_tex[i]);
    }
    if (FG.in_color_fg && FG.destroy_image) FG.destroy_image(FG.ctx, FG.in_color_fg);
    if (FG.in_depth_fg && FG.destroy_image) FG.destroy_image(FG.ctx, FG.in_depth_fg);
    FG.in_color_fg = FG.in_depth_fg = NULL;
    if (FG.in_color_view) vkDestroyImageView(g_vk.dev, FG.in_color_view, NULL);
    if (FG.in_depth_view) vkDestroyImageView(g_vk.dev, FG.in_depth_view, NULL);
    if (FG.in_color) vmaDestroyImage(g_vk.vma, FG.in_color, FG.in_color_mem);
    if (FG.in_depth) vmaDestroyImage(g_vk.vma, FG.in_depth, FG.in_depth_mem);
    FG.in_color = FG.in_depth = VK_NULL_HANDLE;
    FG.in_color_view = FG.in_depth_view = VK_NULL_HANDLE;
    FG.in_color_mem = FG.in_depth_mem = NULL;
    FG_Context_VK *ctx = FG.ctx;
    FG.ctx = NULL;
    if (FG.destroy_ctx) FG.destroy_ctx(&ctx);
    FG.fed = 0;
    FG.generating = 0;
    FG.no_room = 0;
    FG.log_collect = 0;
}

static int build_context(VkExtent2D e) {
    teardown_context();
    if (!load_lib()) return 0;
    VkExtent2D de = FG.scene_depth_valid ? FG.scene_depth_ext : e;
    VkFormat dfmt = FG.scene_depth_valid ? FG.scene_depth_fmt : VK_FORMAT_D32_SFLOAT;
    if (!FG.scene_depth_valid) de = e;

    OhosFGContextDesc cd;
    memset(&cd, 0, sizeof cd);
    cd.vkInstance = g_vk.inst;
    cd.vkPhysicalDevice = g_vk.phys;
    cd.vkDevice = g_vk.dev;
    cd.framesInFlight = 1;
    cd.fnVulkanLoaderFunction = vkGetInstanceProcAddr;
    FG.ctx = FG.create(&cd);
    if (!FG.ctx) { set_fail("HMS_FG_CreateContext_VK returned null"); return 0; }

    OhosFGIntegrationInfo ii = {.presentMode = 0, .textureCachedByGame = false,
                                .needFlipInputColor = false, .needFlipOutputColor = false};
    int r = FG.set_integ(FG.ctx, &ii);
    if (r != FG_OK) { snprintf(FG.reason, sizeof FG.reason, "SetIntegrationMode=%d", r); set_fail(FG.reason); teardown_context(); return 0; }
    OhosFGAlgInfo alg = {.predictionMode = 0 /* INTERPOLATION */, .meMode = 0 /* BASIC */};
    r = FG.set_alg(FG.ctx, &alg);
    if (r != FG_OK) { snprintf(FG.reason, sizeof FG.reason, "SetAlgorithmMode=%d", r); set_fail(FG.reason); teardown_context(); return 0; }
    OhosFGImageFormat fmt = {.inputColorFormat = VK_FORMAT_R8G8B8A8_UNORM,
                             .inputDepthStencilFormat = dfmt, .outputColorFormat = VK_FORMAT_R8G8B8A8_UNORM};
    r = FG.set_fmt(FG.ctx, &fmt);
    if (r != FG_OK) { snprintf(FG.reason, sizeof FG.reason, "SetImageFormat(%d)=%d", (int)dfmt, r); set_fail(FG.reason); teardown_context(); return 0; }
    OhosFGResolution res = {{e.width, e.height}, {de.width, de.height}, {e.width, e.height}};
    r = FG.set_res(FG.ctx, &res);
    if (r != FG_OK) { snprintf(FG.reason, sizeof FG.reason, "SetResolution=%d", r); set_fail(FG.reason); teardown_context(); return 0; }
    FG.set_cvv(FG.ctx, 3 /* ZERO_TO_ONE_FORWARD_Z */);

    const VkImageUsageFlags cu = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!make_image(VK_FORMAT_R8G8B8A8_UNORM, e, cu, VK_IMAGE_ASPECT_COLOR_BIT,
                    &FG.in_color, &FG.in_color_mem, &FG.in_color_view)) { set_fail("create input color image failed"); teardown_context(); return 0; }
    if (!make_image(dfmt, de, cu | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT,
                    &FG.in_depth, &FG.in_depth_mem, &FG.in_depth_view)) { set_fail("create input depth image failed"); teardown_context(); return 0; }
    FG.dummy_need_clear = !FG.scene_depth_valid || de.width != e.width || de.height != e.height;
    for (int i = 0; i < FG_MAX_GEN; i++) {
        if (!make_image(VK_FORMAT_R8G8B8A8_UNORM, e, cu, VK_IMAGE_ASPECT_COLOR_BIT,
                        &FG.out_img[i], &FG.out_mem[i], &FG.out_view[i])) { set_fail("create output image failed"); teardown_context(); return 0; }
        TexBackend *t = &FG.out_tex[i];
        memset(t, 0, sizeof *t);
        t->image = FG.out_img[i];
        t->format = VK_FORMAT_R8G8B8A8_UNORM;
        t->base_type = VK_IMAGE_VIEW_TYPE_2D;
        t->width = e.width, t->height = e.height, t->depth = 1, t->layers = 1, t->levels = 1, t->samples = 1;
        t->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        t->gpu_owned = true, t->uploaded = true;
    }
    FG.in_color_fg = FG.create_image(FG.ctx, FG.in_color, FG.in_color_view);
    FG.in_depth_fg = FG.create_image(FG.ctx, FG.in_depth, FG.in_depth_view);
    FG.out_fg[0] = FG.create_image(FG.ctx, FG.out_img[0], FG.out_view[0]);
    if (!FG.in_color_fg || !FG.in_depth_fg || !FG.out_fg[0]) { set_fail("HMS_FG_CreateImage_VK returned null"); teardown_context(); return 0; }
    r = FG.activate(FG.ctx);
    if (r != FG_OK) { snprintf(FG.reason, sizeof FG.reason, "HMS_FG_Activate_VK=%d", r); set_fail(FG.reason); teardown_context(); return 0; }

    FG.color_ext = e;
    FG.depth_ext = de;
    FG.depth_fmt = dfmt;
    FG.use_scene_depth = FG.scene_depth_valid;
    LOG("[ohos-fg] context ready: color %ux%u depth %ux%u fmt %d (%s), interpolation/basic, framesInFlight=1\n",
        e.width, e.height, de.width, de.height, (int)dfmt, FG.scene_depth_valid ? "scene G-buffer copy" : "dummy depth");
    return 1;
}

static int depth_copy_ensure(VkFormat fmt, uint32_t w, uint32_t h) {
    if (FG.depth_copy && FG.scene_depth_fmt == fmt && FG.scene_depth_ext.width == w && FG.scene_depth_ext.height == h)
        return 1;
    if (FG.depth_copy) {
        vkQueueWaitIdle(g_vk.queue);
        if (FG.depth_copy_view) vkDestroyImageView(g_vk.dev, FG.depth_copy_view, NULL);
        vmaDestroyImage(g_vk.vma, FG.depth_copy, FG.depth_copy_mem);
        FG.depth_copy = VK_NULL_HANDLE, FG.depth_copy_view = VK_NULL_HANDLE, FG.depth_copy_mem = NULL;
    }
    VkExtent2D e = {w, h};
    if (!make_image(fmt, e, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT, &FG.depth_copy, &FG.depth_copy_mem, &FG.depth_copy_view)) {
        LOG("[ohos-fg] create scene depth copy image failed (%ux%u fmt %d)\n", w, h, (int)fmt);
        return 0;
    }
    FG.scene_depth_fmt = fmt;
    FG.scene_depth_ext = e;
    return 1;
}

// Called after the scene G-buffer pass ends (exec.c): copy its depth target into our own persistent image, so the later
// present-time frame generation dispatch reads a stable image (the G-buffer depth texture itself may be rebound).
void ohos_fg_scene_depth(void *cb_arg, void *image_arg, int format, unsigned w, unsigned h, unsigned samples) {
    VkCommandBuffer cb = (VkCommandBuffer)cb_arg;
    VkImage src = (VkImage)image_arg;
    VkFormat fmt = (VkFormat)format;
    if (!fg_wanted() || !src || samples != 1 || !w || !h) return;
    if (!depth_copy_ensure(fmt, w, h)) return;
    VkImageCopy r;
    memset(&r, 0, sizeof r);
    r.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    r.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    r.extent = (VkExtent3D){w, h, 1};
    vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, FG.depth_copy, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    vk_full_barrier(cb);
    FG.scene_depth_valid = 1;
}

void ohos_fg_capture_vp(const float *u, unsigned long long size) {
    if (!u || size != 320 || !fg_wanted()) return;
    if (u[12] != 0 || u[13] != 0 || u[14] != 0 || u[15] != 1 || u[30] != -1 || u[31] != 0) return;
    memcpy(FG.vp_rows, u + 32, sizeof FG.vp_rows);
    FG.have_vp = 1;
}

static void mat4_from_rows_col_major(const float rows[16], OhosFGMat4 *out) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            out->data[c * 4 + r] = rows[r * 4 + c];
}

static int mat4_inv(const float in[16], float out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) { a[r][c] = in[r * 4 + c]; a[r][c + 4] = r == c ? 1.0 : 0.0; }
    }
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-12) return 0;
        if (piv != c) for (int k = 0; k < 8; k++) { double t = a[c][k]; a[c][k] = a[piv][k]; a[piv][k] = t; }
        double d = a[c][c];
        for (int k = 0; k < 8; k++) a[c][k] /= d;
        for (int r = 0; r < 4; r++) if (r != c) {
            double f = a[r][c];
            for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k];
        }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) out[r * 4 + c] = (float)a[r][c + 4];
    return 1;
}

int vk_fg_status(const char **why) {
    int on = fg_wanted();
    if (why) *why = FG.failed ? FG.reason : !on ? "off" : FG.generating ? "generating" :
                    FG.no_room ? "no room in the display refresh" : "on, collecting frames";
    return FG.failed ? -1 : !on ? 0 : FG.generating ? 1 : FG.no_room ? 3 : 2;
}

const char *vk_fg_dll_path(void) { return NULL; }

int vk_fg_frame(TexBackend *game, TexBackend **gen, uint64_t *hold_ns, uint64_t vsync_ns) {
    *hold_ns = 0;
    int on = fg_wanted();
    if (!on) {
        if (FG.ctx) { teardown_context(); LOG("[ohos-fg] frame generation off\n"); }
        FG.generating = 0;
        return 0;
    }
    if (FG.failed) return 0;
    if (!load_lib()) return 0;
    if (!game || !game->image || game->aspect != VK_IMAGE_ASPECT_COLOR_BIT || game->samples > 1 ||
        !game->width || !game->height) { FG.generating = 0; return 0; }
    VkExtent2D e = {game->width, game->height};
    VkFormat dfmt = FG.scene_depth_valid ? FG.scene_depth_fmt : VK_FORMAT_D32_SFLOAT;
    VkExtent2D de = FG.scene_depth_valid ? FG.scene_depth_ext : e;
    if (!FG.ctx || FG.color_ext.width != e.width || FG.color_ext.height != e.height ||
        FG.depth_fmt != dfmt || FG.depth_ext.width != de.width || FG.depth_ext.height != de.height ||
        FG.use_scene_depth != FG.scene_depth_valid) {
        if (!build_context(e)) return 0;
        FG.last_t = 0;
    }

    double now = mono_s();
    if (FG.last_t > 0) {
        double dt = now - FG.last_t;
        if (dt > 0.001 && dt < 0.5) FG.interval = FG.interval > 0 ? FG.interval * 0.9 + dt * 0.1 : dt;
    }
    FG.last_t = now;

    const VkAccessFlagBits any_access = (VkAccessFlagBits)(VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    OhosFGImageSync sync_in = {any_access, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
    OhosFGImageSync sync_out = {any_access, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
    OhosFGDispatchDesc d;
    memset(&d, 0, sizeof d);
    d.inputColorInfo.image = FG.in_color_fg;
    d.inputColorInfo.initialSync = d.inputColorInfo.finalSync = sync_in;
    d.inputDepthStencilInfo.image = FG.in_depth_fg;
    d.inputDepthStencilInfo.initialSync = d.inputDepthStencilInfo.finalSync = sync_in;
    d.outputColorInfo.image = FG.out_fg[0];
    d.outputColorInfo.initialSync = d.outputColorInfo.finalSync = sync_out;
    if (FG.have_vp) {
        mat4_from_rows_col_major(FG.vp_rows, &d.viewProj);
        float inv_rows[16];
        if (!mat4_inv(FG.vp_rows, inv_rows)) memset(inv_rows, 0, sizeof inv_rows);
        mat4_from_rows_col_major(inv_rows, &d.invViewProj);
    } else {
        for (int i = 0; i < 16; i++) {
            d.viewProj.data[i] = (i % 5 == 0) ? 1.0f : 0.0f;
            d.invViewProj.data[i] = (i % 5 == 0) ? 1.0f : 0.0f;
        }
    }

    VkCommandBuffer cb = vk_cmd();
    vk_full_barrier(cb);
    if (FG.dummy_need_clear) {
        VkClearDepthStencilValue cv = {.depth = 1.0f, .stencil = 0};
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        vkCmdClearDepthStencilImage(cb, FG.in_depth, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &rng);
        vk_full_barrier(cb);
        FG.dummy_need_clear = 0;
    }
    // Copy the game's final image into the FG input color image (same size; nearest).
    VkImageBlit blit;
    memset(&blit, 0, sizeof blit);
    blit.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = (VkOffset3D){(int32_t)e.width, (int32_t)e.height, 1};
    blit.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[1] = (VkOffset3D){(int32_t)e.width, (int32_t)e.height, 1};
    vkCmdBlitImage(cb, game->image, VK_IMAGE_LAYOUT_GENERAL, FG.in_color, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_NEAREST);
    if (FG.scene_depth_valid && FG.depth_copy) {
        VkImageBlit db;
        memset(&db, 0, sizeof db);
        db.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        db.srcOffsets[1] = (VkOffset3D){(int32_t)de.width, (int32_t)de.height, 1};
        db.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        db.dstOffsets[1] = (VkOffset3D){(int32_t)de.width, (int32_t)de.height, 1};
        // Depth images cannot be blitted on many drivers; copy when extents match (the common case).
        if (de.width == e.width && de.height == e.height) {
            VkImageCopy cp;
            memset(&cp, 0, sizeof cp);
            cp.srcSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            cp.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
            cp.extent = (VkExtent3D){de.width, de.height, 1};
            vkCmdCopyImage(cb, FG.depth_copy, VK_IMAGE_LAYOUT_GENERAL, FG.in_depth, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
        }
    }
    vk_full_barrier(cb);

    d.vkCommandBuffer = cb;
    d.frameIdx = 0;
    int r = FG.dispatch(FG.ctx, &d);
    FG.fed++;
    if (r == FG_COLLECTING) {
        if (!FG.log_collect++) LOG("[ohos-fg] collecting previous frames (%llu fed)\n", (unsigned long long)FG.fed);
        FG.generating = 0;
        return 0;
    }
    if (r != FG_OK) {
        char why[96];
        snprintf(why, sizeof why, "HMS_FG_Dispatch_VK=%d", r);
        set_fail(why);
        FG.generating = 0;
        return 0;
    }
    FG.log_collect = 0;
    vk_full_barrier(cb);

    double interval = FG.interval > 0 ? FG.interval : 1.0 / 30.0;
    int ng = 1;
    if (vsync_ns && interval * 1e9 / (double)vsync_ns < 1.8) {
        ng = 0;
        FG.no_room = 1;
    } else {
        FG.no_room = 0;
    }
    if (!ng) { FG.generating = 0; return 0; }
    gen[0] = &FG.out_tex[0];
    *hold_ns = (uint64_t)(interval * 1e9 * 0.5);
    if (!FG.generating) LOG("[ohos-fg] generating: interval %.1f ms, 1 predicted frame, vp=%s\n", interval * 1e3, FG.have_vp ? "scene" : "identity");
    FG.generating = 1;
    FG.frames++;
    return 1;
}
#else
int vk_fg_status(const char **why) { if (why) *why = "not OHOS"; return -1; }
int vk_fg_frame(void *game, void **gen, uint64_t *hold_ns, uint64_t vsync_ns) { (void)game, (void)gen, (void)vsync_ns; *hold_ns = 0; return 0; }
const char *vk_fg_dll_path(void) { return NULL; }
#endif