// totkrecomp OHOS: XEngine / ray-tracing / frame-generation capability probe (diagnostic only, no rendering change).
// Ported from BOTWRecomp's ohos_xeg.c; writes xeg-caps.txt next to totkrecompandroid.ini (or cache/xeg-caps.txt).
#include "ohos_xeg.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rt.h"

#if defined(__OHOS__)
#include <dlfcn.h>
#include <volk.h>

#define XEG_CAPS_PATH "cache/xeg-caps.txt"
#define XEG_CAPS_TMP  "cache/xeg-caps.txt.tmp"
#define XEG_NAME_CAP 256
#define XEG_CAPS_MAX 4096

typedef struct {
    char extensionName[XEG_NAME_CAP];
    uint32_t version;
} OhosXegExtensionProperties;

typedef VkResult (VKAPI_PTR *PFN_OhosXegEnumerate)(VkPhysicalDevice, uint32_t*, OhosXegExtensionProperties*);

static bool g_xeg_probed;
static bool g_xeg_has_spatial;
static bool g_xeg_has_neural;
static void *g_xeg_lib;

bool ohos_xeg_has_spatial_upscale(void) { return g_xeg_probed && g_xeg_has_spatial; }
bool ohos_xeg_has_neural_upscale(void) { return g_xeg_probed && g_xeg_has_neural; }

static bool has_name(const char *const *names, uint32_t n, const char *want) {
    for (uint32_t i = 0; i < n; i++)
        if (names[i] && strcmp(names[i], want) == 0) return true;
    return false;
}

static void appendf(char *out, size_t cap, size_t *off, const char *fmt, ...) {
    if (*off >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0) *off += (size_t)n < cap - *off ? (size_t)n : cap - *off - 1;
}

void ohos_xeg_probe(void *vk_physical_device) {
    if (g_xeg_probed) return;
    g_xeg_probed = true;
    VkPhysicalDevice phys = (VkPhysicalDevice)vk_physical_device;

    char out[XEG_CAPS_MAX];
    size_t off = 0;
    memset(out, 0, sizeof out);

    // Vulkan device extensions and ray-tracing feature bits (driver truth, separate from XEngine wrappers).
    uint32_t ne = 0;
    const char *ext_names[256];
    uint32_t ext_n = 0;
    VkResult vk_ext_res = VK_INCOMPLETE;
    if (phys && vkEnumerateDeviceExtensionProperties) {
        vk_ext_res = vkEnumerateDeviceExtensionProperties(phys, NULL, &ne, NULL);
        if (vk_ext_res == VK_SUCCESS && ne > 0) {
            VkExtensionProperties *ep = calloc(ne, sizeof *ep);
            if (ep) {
                if (vkEnumerateDeviceExtensionProperties(phys, NULL, &ne, ep) == VK_SUCCESS) {
                    for (uint32_t i = 0; i < ne && ext_n < sizeof ext_names / sizeof *ext_names; i++)
                        ext_names[ext_n++] = ep[i].extensionName;
                }
                free(ep);
            }
        }
    }
    bool vk_rq = has_name(ext_names, ext_n, "VK_KHR_ray_query");
    bool vk_as = has_name(ext_names, ext_n, "VK_KHR_acceleration_structure");
    bool vk_rtp = has_name(ext_names, ext_n, "VK_KHR_ray_tracing_pipeline");
    bool vk_sr = has_name(ext_names, ext_n, "VK_EXT_super_resolution");

    int f_rq = -1, f_as = -1, f_rtp = -1;
#if defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (phys && vkGetPhysicalDeviceFeatures2 && (vk_rq || vk_as || vk_rtp)) {
        VkPhysicalDeviceRayQueryFeaturesKHR rq = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
        VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &rq};
        rq.pNext = &as;
        as.pNext = &rtp;
        vkGetPhysicalDeviceFeatures2(phys, &f2);
        f_rq = rq.rayQuery ? 1 : 0;
        f_as = as.accelerationStructure ? 1 : 0;
        f_rtp = rtp.rayTracingPipeline ? 1 : 0;
    }
#endif

    // XEngine extensions: libxengine.so + HMS_XEG_EnumerateDeviceExtensionProperties.
    bool lib_ok = false, sym_ok = false;
    VkResult xeg_res = VK_ERROR_FEATURE_NOT_PRESENT;
    uint32_t xeg_n = 0;
    char xeg_names[2048];
    xeg_names[0] = 0;
    size_t xeg_off = 0;
    g_xeg_lib = dlopen("libxengine.so", RTLD_NOW | RTLD_LOCAL);
    if (g_xeg_lib) {
        lib_ok = true;
        PFN_OhosXegEnumerate fn = (PFN_OhosXegEnumerate)dlsym(g_xeg_lib, "HMS_XEG_EnumerateDeviceExtensionProperties");
        if (fn && phys) {
            sym_ok = true;
            uint32_t count = 0;
            xeg_res = fn(phys, &count, NULL);
            if (xeg_res == VK_SUCCESS && count > 0 && count <= 128) {
                OhosXegExtensionProperties *props = calloc(count, sizeof *props);
                if (props) {
                    uint32_t got = count;
                    VkResult r2 = fn(phys, &got, props);
                    if (r2 == VK_SUCCESS || r2 == VK_INCOMPLETE) {
                        xeg_n = got < count ? got : count;
                        for (uint32_t i = 0; i < xeg_n; i++) {
                            if (i) appendf(xeg_names, sizeof xeg_names, &xeg_off, ",");
                            appendf(xeg_names, sizeof xeg_names, &xeg_off, "%s", props[i].extensionName);
                        }
                    }
                    free(props);
                }
            }
        }
    }

    g_xeg_has_spatial = strstr(xeg_names, "XEG_spatial_upscale") != NULL;
    g_xeg_has_neural = strstr(xeg_names, "XEG_neural_upscale") != NULL;
    // GraphicsAccelerateKit FrameGeneration (libframegeneration.so): the system frame interpolation/extrapolation API
// (HMS_FG_*_VK in graphics_game_sdk/frame_generation_vk.h). Probe the library/symbols here; the actual integration
// needs the game's color/depth images, camera matrices and a present loop (still to be wired behind frame_gen=on).
    bool fg_lib_ok = false, fg_sym_ok = false;
    int fg_syms = 0;
    int fg_gpu_interp = -1, fg_gpu_extrap = -1, fg_ai_interp = -1;
    void *fg_lib = dlopen("libframegeneration.so", RTLD_NOW | RTLD_LOCAL);
    if (fg_lib) {
        fg_lib_ok = true;
        static const char *const fg_need[] = {
            "HMS_FG_CreateContext_VK", "HMS_FG_SetAlgorithmMode_VK", "HMS_FG_SetResolution_VK",
            "HMS_FG_CreateImage_VK", "HMS_FG_Dispatch_VK", "HMS_FG_Activate_VK",
            "HMS_FG_IsFrameGenerationSupported",
        };
        for (unsigned i = 0; i < sizeof fg_need / sizeof *fg_need; i++)
            if (dlsym(fg_lib, fg_need[i])) fg_syms++;
        fg_sym_ok = fg_syms == (int)(sizeof fg_need / sizeof *fg_need);
        bool (*fg_supported)(int) = (bool (*)(int))dlsym(fg_lib, "HMS_FG_IsFrameGenerationSupported");
        if (fg_supported) {
            // FG_FeatureType: 1 INTERPOLATION_GPU_VULKAN, 3 EXTRAPOLATION_GPU_VULKAN, 4 INTERPOLATION_AI_VULKAN
            fg_gpu_interp = fg_supported(1) ? 1 : 0;
            fg_gpu_extrap = fg_supported(3) ? 1 : 0;
            fg_ai_interp = fg_supported(4) ? 1 : 0;
        }
    }

    // OpenGTX (Graphics Accelerate Kit, libopengtx.so): probe only. Actual opt-in use lives in ohos_opengtx.c.
    bool og_lib_ok = false, og_sym_ok = false;
    int og_syms = 0;
    void *og_lib = dlopen("libopengtx.so", RTLD_NOW | RTLD_LOCAL);
    if (og_lib) {
        og_lib_ok = true;
        static const char *const og_need[] = {
            "HMS_OpenGTX_CreateContext", "HMS_OpenGTX_SetConfiguration", "HMS_OpenGTX_DestroyContext",
            "HMS_OpenGTX_Activate", "HMS_OpenGTX_Deactivate", "HMS_OpenGTX_DispatchGameSceneInfo",
            "HMS_OpenGTX_DispatchFrameRenderInfo",
        };
        for (unsigned i = 0; i < sizeof og_need / sizeof *og_need; i++)
            if (dlsym(og_lib, og_need[i])) og_syms++;
        og_sym_ok = og_syms == (int)(sizeof og_need / sizeof *og_need);
    }

    const char *xeg_list[] = {
        "XEG_spatial_upscale", "XEG_neural_upscale", "XEG_temporal_upscale", "XEG_adaptive_vrs",
        "XEG_rt_reflection", "XEG_rt_shadow_ao", "XEG_rtgi", "XEG_hps_radix_sort",
    };
    appendf(out, sizeof out, &off, "magic=TOTKXEG1\n");
    appendf(out, sizeof out, &off, "lib=%s\n", lib_ok ? "ok" : "missing");
    appendf(out, sizeof out, &off, "symbol=%s\n", sym_ok ? "ok" : (lib_ok ? "missing" : "n/a"));
    appendf(out, sizeof out, &off, "xeg_count=%u\n", xeg_n);
    appendf(out, sizeof out, &off, "xeg_extensions=%s\n", xeg_names);
    for (unsigned i = 0; i < sizeof xeg_list / sizeof *xeg_list; i++) {
        char key[64];
        snprintf(key, sizeof key, "%s", xeg_list[i]);
        bool on = strstr(xeg_names, key) != NULL;
        appendf(out, sizeof out, &off, "xeg_%s=%d\n", key + 4, on ? 1 : 0);
    }
    appendf(out, sizeof out, &off, "vk_ray_query=%d\n", vk_rq ? 1 : 0);
    appendf(out, sizeof out, &off, "vk_acceleration_structure=%d\n", vk_as ? 1 : 0);
    appendf(out, sizeof out, &off, "vk_ray_tracing_pipeline=%d\n", vk_rtp ? 1 : 0);
    appendf(out, sizeof out, &off, "vk_ext_super_resolution=%d\n", vk_sr ? 1 : 0);
    appendf(out, sizeof out, &off, "feat_ray_query=%d\n", f_rq);
    appendf(out, sizeof out, &off, "feat_acceleration_structure=%d\n", f_as);
    appendf(out, sizeof out, &off, "feat_ray_tracing_pipeline=%d\n", f_rtp);
    int hw_rt_vk = (vk_rq && vk_as && vk_rtp && f_rq && f_as && f_rtp) ? 1 : 0;
    int xeg_spatial_ok = strstr(xeg_names, "XEG_spatial_upscale") != NULL ? 1 : 0;
    int xeg_neural_ok = strstr(xeg_names, "XEG_neural_upscale") != NULL ? 1 : 0;
    int fg_any = (fg_gpu_interp || fg_gpu_extrap || fg_ai_interp) ? 1 : 0;
    int opengtx_ok = (og_lib_ok && og_sym_ok) ? 1 : 0;
    appendf(out, sizeof out, &off, "hw_rt_vk=%d\n", hw_rt_vk);
    {
        extern int ohos_rt_enabled(void), ohos_rt_hw_ready(int), ohos_rt_log_once(int);
        appendf(out, sizeof out, &off, "raytracing_requested=%d\nrt_hw_ready=%d\nrt_path=placeholder\n",
                ohos_rt_enabled(), ohos_rt_hw_ready(hw_rt_vk));
        ohos_rt_log_once(hw_rt_vk);
    }
    appendf(out, sizeof out, &off, "xeg_spatial_supported=%d\n", xeg_spatial_ok);
    appendf(out, sizeof out, &off, "xeg_neural_supported=%d\n", xeg_neural_ok);
    appendf(out, sizeof out, &off, "fg_supported_any=%d\n", fg_any);
    appendf(out, sizeof out, &off, "opengtx_supported=%d\n", opengtx_ok);
    appendf(out, sizeof out, &off, "fg_lib=%s\n", fg_lib_ok ? "ok" : "missing");
    appendf(out, sizeof out, &off, "fg_symbol=%s\n", fg_sym_ok ? "ok" : (fg_lib_ok ? "missing" : "n/a"));
    appendf(out, sizeof out, &off, "fg_symbols=%d\n", fg_syms);
    appendf(out, sizeof out, &off, "fg_supported_gpu_interp=%d\n", fg_gpu_interp);
    appendf(out, sizeof out, &off, "fg_supported_gpu_extrap=%d\n", fg_gpu_extrap);
    appendf(out, sizeof out, &off, "fg_supported_ai_interp=%d\n", fg_ai_interp);
    appendf(out, sizeof out, &off, "opengtx_lib=%s\n", og_lib_ok ? "ok" : "missing");
    appendf(out, sizeof out, &off, "opengtx_symbol=%s\n", og_sym_ok ? "ok" : (og_lib_ok ? "missing" : "n/a"));
    appendf(out, sizeof out, &off, "opengtx_symbols=%d\n", og_syms);
    appendf(out, sizeof out, &off, "updated=%llu\n", (unsigned long long)(plat_now_ns() / 1000000000ull));

    // Prefer files/android/xeg-caps.txt (same directory as totkrecompandroid.ini); fall back to cache/xeg-caps.txt.
    char caps_path[1024] = XEG_CAPS_PATH, caps_tmp[1060] = XEG_CAPS_TMP;
    const char *ini = getenv("LARECOMP_SETTINGS");
    if (ini && *ini) {
        const char *slash = strrchr(ini, '/');
        if (slash && (size_t)(slash - ini) + 24 < sizeof caps_path) {
            size_t dirn = (size_t)(slash - ini);
            memcpy(caps_path, ini, dirn);
            snprintf(caps_path + dirn, sizeof caps_path - dirn, "/xeg-caps.txt");
            snprintf(caps_tmp, sizeof caps_tmp, "%s.tmp", caps_path);
        }
    }
    const char *out_dir = strrchr(caps_path, '/');
    if (out_dir && out_dir != caps_path) {
        char dir[1024];
        size_t dirn = (size_t)(out_dir - caps_path);
        if (dirn < sizeof dir) { memcpy(dir, caps_path, dirn); dir[dirn] = 0; mkdir(dir, 0755); }
    } else {
        mkdir("cache", 0755);
    }
    FILE *f = fopen(caps_tmp, "wb");
    if (f) {
        bool ok = fwrite(out, 1, off, f) == off && fflush(f) == 0;
        if (fclose(f) != 0) ok = false;
        if (ok) {
            remove(caps_path);
            if (rename(caps_tmp, caps_path) != 0) remove(caps_tmp);
        } else {
            remove(caps_tmp);
        }
    }
    LOG("[xeg] caps: hw_rt_vk=%d xeg_spatial_supported=%d xeg_neural_supported=%d fg_supported_any=%d opengtx_supported=%d\n",
        hw_rt_vk, xeg_spatial_ok, xeg_neural_ok, fg_any, opengtx_ok);
    LOG("[xeg] probe: lib=%d sym=%d xeg_n=%u rt_reflection=%d rt_shadow_ao=%d rtgi=%d spatial=%d neural=%d vrs=%d vk_rq=%d vk_as=%d vk_rtp=%d fg_lib=%d fg_sym=%d(%d) opengtx=%d(%d)\n",
        lib_ok ? 1 : 0, sym_ok ? 1 : 0, xeg_n,
        strstr(xeg_names, "XEG_rt_reflection") ? 1 : 0,
        strstr(xeg_names, "XEG_rt_shadow_ao") ? 1 : 0,
        strstr(xeg_names, "XEG_rtgi") ? 1 : 0,
        strstr(xeg_names, "XEG_spatial_upscale") ? 1 : 0,
        strstr(xeg_names, "XEG_neural_upscale") ? 1 : 0,
        strstr(xeg_names, "XEG_adaptive_vrs") ? 1 : 0,
        vk_rq ? 1 : 0, vk_as ? 1 : 0, vk_rtp ? 1 : 0,
        fg_lib_ok ? 1 : 0, fg_sym_ok ? 1 : 0, fg_syms,
        og_lib_ok ? 1 : 0, og_syms);
}
#else
void ohos_xeg_probe(void *vk_physical_device) { (void)vk_physical_device; }
bool ohos_xeg_has_spatial_upscale(void) { return false; }
bool ohos_xeg_has_neural_upscale(void) { return false; }
#endif