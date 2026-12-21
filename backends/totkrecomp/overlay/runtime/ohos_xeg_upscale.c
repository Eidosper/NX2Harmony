// totkrecomp OHOS: XEngine Kit GPU spatial upscaling (HMS_XEG_CreateSpatialUpscale / CmdRenderSpatialUpscale).
// Ported from BOTWRecomp's ohos_xeg_upscale.c. Dynamically loaded from libxengine.so; only used when the probe found
// XEG_spatial_upscale. Any failure returns false so exec.c can fall back to SGSR1 without touching the existing path.
#include "ohos_xeg_upscale.h"
#include "ohos_xeg.h"

#include <string.h>

#if defined(__OHOS__)
#include <dlfcn.h>
#include <stddef.h>
#include <volk.h>
#include "rt.h"

typedef void *OhosXegSpatialUpscale;
typedef struct {
    VkExtent2D inputSize;
    VkRect2D inputRegion;
    VkExtent2D outputSize;
    VkRect2D outputRegion;
    VkFormat format;
    float sharpness;
} OhosXegSpatialUpscaleCreateInfo;
typedef struct {
    VkImageView inputImage;
    VkImageView outputImage;
} OhosXegSpatialUpscaleDescription;
typedef VkResult (VKAPI_PTR *PFN_OhosXegCreateSpatial)(VkDevice, const OhosXegSpatialUpscaleCreateInfo *, OhosXegSpatialUpscale *);
typedef void (VKAPI_PTR *PFN_OhosXegCmdSpatial)(VkCommandBuffer, OhosXegSpatialUpscale, OhosXegSpatialUpscaleDescription *);
typedef void (VKAPI_PTR *PFN_OhosXegDestroySpatial)(OhosXegSpatialUpscale);

static void *g_up_lib;
static void *g_up_create;
static void *g_up_cmd;
static void *g_up_destroy;
static bool g_up_loaded;
static OhosXegSpatialUpscale g_up_handle;
static VkDevice g_up_dev;
static uint32_t g_up_iw, g_up_ih, g_up_ow, g_up_oh;
static VkFormat g_up_fmt;
static float g_up_sharp;
static bool g_up_failed_permanently;  // symbol/lib missing: don't retry every frame
static int g_up_fail_count;

static void up_destroy(void) {
    if (g_up_handle && g_up_destroy)
        ((PFN_OhosXegDestroySpatial)g_up_destroy)(g_up_handle);
    g_up_handle = NULL;
    g_up_dev = NULL;
    g_up_iw = g_up_ih = g_up_ow = g_up_oh = 0;
    g_up_fmt = VK_FORMAT_UNDEFINED;
    g_up_sharp = 0.0f;
}

static bool up_load(void) {
    if (g_up_loaded) return g_up_create && g_up_cmd && g_up_destroy;
    g_up_loaded = true;
    g_up_lib = dlopen("libxengine.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_up_lib) {
        g_up_failed_permanently = true;
        LOG("[xeg] spatial: dlopen(libxengine.so) failed: %s\n", dlerror() ? dlerror() : "?");
        return false;
    }
    g_up_create = dlsym(g_up_lib, "HMS_XEG_CreateSpatialUpscale");
    g_up_cmd = dlsym(g_up_lib, "HMS_XEG_CmdRenderSpatialUpscale");
    g_up_destroy = dlsym(g_up_lib, "HMS_XEG_DestroySpatialUpscale");
    if (!g_up_create || !g_up_cmd || !g_up_destroy) {
        g_up_failed_permanently = true;
        LOG("[xeg] spatial: symbols missing create=%d cmd=%d destroy=%d\n",
            g_up_create ? 1 : 0, g_up_cmd ? 1 : 0, g_up_destroy ? 1 : 0);
        return false;
    }
    LOG("[xeg] spatial: libxengine symbols ready\n");
    return true;
}

bool ohos_xeg_spatial_upscale(void *vk_dev, void *cb, void *src_view, void *dst_view,
                              uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh,
                              int vk_format, float sharpness) {
    if (!vk_dev || !cb || !src_view || !dst_view || iw < 2 || ih < 2 || ow < 2 || oh < 2) return false;
    if (!ohos_xeg_has_spatial_upscale()) return false;
    if (g_up_failed_permanently) return false;
    if (!up_load()) return false;
    VkDevice dev = (VkDevice)vk_dev;
    VkFormat fmt = (VkFormat)vk_format;
    if (sharpness < 0.0f) sharpness = 0.0f;
    if (sharpness > 1.0f) sharpness = 1.0f;

    if (g_up_handle && (g_up_dev != dev || g_up_iw != iw || g_up_ih != ih || g_up_ow != ow || g_up_oh != oh ||
                        g_up_fmt != fmt || g_up_sharp != sharpness)) {
        up_destroy();
    }
    if (!g_up_handle) {
        OhosXegSpatialUpscaleCreateInfo ci;
        memset(&ci, 0, sizeof ci);
        ci.inputSize = (VkExtent2D){iw, ih};
        ci.inputRegion = (VkRect2D){{0, 0}, {iw, ih}};
        ci.outputSize = (VkExtent2D){ow, oh};
        ci.outputRegion = (VkRect2D){{0, 0}, {ow, oh}};
        ci.format = fmt;
        ci.sharpness = sharpness;
        VkResult r = ((PFN_OhosXegCreateSpatial)g_up_create)(dev, &ci, &g_up_handle);
        if (r != VK_SUCCESS || !g_up_handle) {
            g_up_handle = NULL;
            g_up_fail_count++;
            LOG("[xeg] spatial: CreateSpatialUpscale failed r=%d (%ux%u -> %ux%u fmt=%d sharp=%.2f) fail#%d\n",
                (int)r, iw, ih, ow, oh, (int)fmt, sharpness, g_up_fail_count);
            if (g_up_fail_count >= 3) g_up_failed_permanently = true;  // stop trying if the driver rejects every config
            return false;
        }
        g_up_dev = dev;
        g_up_iw = iw; g_up_ih = ih; g_up_ow = ow; g_up_oh = oh;
        g_up_fmt = fmt; g_up_sharp = sharpness;
        LOG("[xeg] spatial: created %ux%u -> %ux%u fmt=%d sharp=%.2f\n", iw, ih, ow, oh, (int)fmt, sharpness);
    }
    OhosXegSpatialUpscaleDescription desc;
    desc.inputImage = (VkImageView)src_view;
    desc.outputImage = (VkImageView)dst_view;
    ((PFN_OhosXegCmdSpatial)g_up_cmd)((VkCommandBuffer)cb, g_up_handle, &desc);
    return true;
}

// ---- XEngine AI spatial upscale (XEG_neural_upscale, API 26): opt-in only, default off. Layouts copied from the
// DevEco SDK xeg_vulkan_neural_upscale.h / xeg_vulkan_common.h (sType 8 = create info, 9 = description). ----------
typedef void *OhosXegNeuralUpscale;
typedef struct {
    int32_t sType;                 // XEG_STRUCTURE_TYPE_NEURAL_UPSCALE_CREATE_INFO = 8
    const void *pNext;
    VkExtent2D inputSize;
    VkRect2D inputRegion;
    VkExtent2D outputSize;
    VkRect2D outputRegion;
    VkFormat outputFormat;
} OhosXegNeuralUpscaleCreateInfo;
typedef struct {
    int32_t sType;                 // XEG_STRUCTURE_TYPE_NEURAL_UPSCALE_DESCRIPTION = 9
    const void *pNext;
    VkImageView inputImage;
    VkImageView outputImage;
    float sharpness;
} OhosXegNeuralUpscaleDescription;
typedef VkResult (VKAPI_PTR *PFN_OhosXegCreateNeural)(VkDevice, const OhosXegNeuralUpscaleCreateInfo *,
                                                      OhosXegNeuralUpscale *);
typedef VkResult (VKAPI_PTR *PFN_OhosXegCmdNeural)(VkCommandBuffer, OhosXegNeuralUpscale,
                                                   const OhosXegNeuralUpscaleDescription *);
typedef void (VKAPI_PTR *PFN_OhosXegDestroyNeural)(OhosXegNeuralUpscale);

static void *g_nu_lib;
static void *g_nu_create;
static void *g_nu_cmd;
static void *g_nu_destroy;
static bool g_nu_loaded;
static OhosXegNeuralUpscale g_nu_handle;
static VkDevice g_nu_dev;
static uint32_t g_nu_iw, g_nu_ih, g_nu_ow, g_nu_oh;
static VkFormat g_nu_fmt;
static float g_nu_sharp;
static bool g_nu_failed_permanently;
static int g_nu_fail_count;

static void nu_destroy(void) {
    if (g_nu_handle && g_nu_destroy)
        ((PFN_OhosXegDestroyNeural)g_nu_destroy)(g_nu_handle);
    g_nu_handle = NULL;
    g_nu_dev = NULL;
    g_nu_iw = g_nu_ih = g_nu_ow = g_nu_oh = 0;
    g_nu_fmt = VK_FORMAT_UNDEFINED;
    g_nu_sharp = 0.0f;
}

static bool nu_load(void) {
    if (g_nu_loaded) return g_nu_create && g_nu_cmd && g_nu_destroy;
    g_nu_loaded = true;
    g_nu_lib = dlopen("libxengine.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_nu_lib) {
        g_nu_failed_permanently = true;
        LOG("[xeg] neural: dlopen(libxengine.so) failed: %s\n", dlerror() ? dlerror() : "?");
        return false;
    }
    g_nu_create = dlsym(g_nu_lib, "HMS_XEG_CreateNeuralUpscale");
    g_nu_cmd = dlsym(g_nu_lib, "HMS_XEG_CmdRenderNeuralUpscale");
    g_nu_destroy = dlsym(g_nu_lib, "HMS_XEG_DestroyNeuralUpscale");
    if (!g_nu_create || !g_nu_cmd || !g_nu_destroy) {
        g_nu_failed_permanently = true;
        LOG("[xeg] neural: symbols missing create=%d cmd=%d destroy=%d\n",
            g_nu_create ? 1 : 0, g_nu_cmd ? 1 : 0, g_nu_destroy ? 1 : 0);
        return false;
    }
    LOG("[xeg] neural: libxengine symbols ready\n");
    return true;
}

bool ohos_xeg_neural_upscale(void *vk_dev, void *cb, void *src_view, void *dst_view,
                             uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh,
                             int vk_format, float sharpness) {
    if (!vk_dev || !cb || !src_view || !dst_view || iw < 2 || ih < 2 || ow < 2 || oh < 2) return false;
    if (!ohos_xeg_has_neural_upscale()) return false;
    if (g_nu_failed_permanently) return false;
    if (!nu_load()) return false;
    VkDevice dev = (VkDevice)vk_dev;
    VkFormat fmt = (VkFormat)vk_format;
    if (sharpness < 0.0f) sharpness = 0.0f;
    if (sharpness > 1.0f) sharpness = 1.0f;

    if (g_nu_handle && (g_nu_dev != dev || g_nu_iw != iw || g_nu_ih != ih || g_nu_ow != ow || g_nu_oh != oh ||
                        g_nu_fmt != fmt || g_nu_sharp != sharpness)) {
        nu_destroy();
    }
    if (!g_nu_handle) {
        OhosXegNeuralUpscaleCreateInfo ci;
        memset(&ci, 0, sizeof ci);
        ci.sType = 8;  // XEG_STRUCTURE_TYPE_NEURAL_UPSCALE_CREATE_INFO
        ci.inputSize = (VkExtent2D){iw, ih};
        ci.inputRegion = (VkRect2D){{0, 0}, {iw, ih}};
        ci.outputSize = (VkExtent2D){ow, oh};
        ci.outputRegion = (VkRect2D){{0, 0}, {ow, oh}};
        ci.outputFormat = fmt;
        VkResult r = ((PFN_OhosXegCreateNeural)g_nu_create)(dev, &ci, &g_nu_handle);
        if (r != VK_SUCCESS || !g_nu_handle) {
            g_nu_handle = NULL;
            g_nu_fail_count++;
            LOG("[xeg] neural: CreateNeuralUpscale failed r=%d (%ux%u -> %ux%u fmt=%d) fail#%d\n",
                (int)r, iw, ih, ow, oh, (int)fmt, g_nu_fail_count);
            if (g_nu_fail_count >= 3) g_nu_failed_permanently = true;
            return false;
        }
        g_nu_dev = dev;
        g_nu_iw = iw; g_nu_ih = ih; g_nu_ow = ow; g_nu_oh = oh;
        g_nu_fmt = fmt; g_nu_sharp = sharpness;
        LOG("[xeg] neural: created %ux%u -> %ux%u fmt=%d sharp=%.2f\n", iw, ih, ow, oh, (int)fmt, sharpness);
    }
    OhosXegNeuralUpscaleDescription desc;
    memset(&desc, 0, sizeof desc);
    desc.sType = 9;  // XEG_STRUCTURE_TYPE_NEURAL_UPSCALE_DESCRIPTION
    desc.inputImage = (VkImageView)src_view;
    desc.outputImage = (VkImageView)dst_view;
    desc.sharpness = sharpness;
    VkResult r = ((PFN_OhosXegCmdNeural)g_nu_cmd)((VkCommandBuffer)cb, g_nu_handle, &desc);
    if (r != VK_SUCCESS) {
        LOG("[xeg] neural: CmdRenderNeuralUpscale failed r=%d (%ux%u -> %ux%u)\n", (int)r, iw, ih, ow, oh);
        return false;
    }
    return true;
}

#else
bool ohos_xeg_spatial_upscale(void *vk_dev, void *cb, void *src_view, void *dst_view,
                              uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh,
                              int vk_format, float sharpness) {
    (void)vk_dev; (void)cb; (void)src_view; (void)dst_view;
    (void)iw; (void)ih; (void)ow; (void)oh; (void)vk_format; (void)sharpness;
    return false;
}
bool ohos_xeg_neural_upscale(void *vk_dev, void *cb, void *src_view, void *dst_view,
                             uint32_t iw, uint32_t ih, uint32_t ow, uint32_t oh,
                             int vk_format, float sharpness) {
    (void)vk_dev; (void)cb; (void)src_view; (void)dst_view;
    (void)iw; (void)ih; (void)ow; (void)oh; (void)vk_format; (void)sharpness;
    return false;
}
#endif