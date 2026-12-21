// RT-P0: ray tracing capability probe / configuration / status for the BOTW recomp OHOS runtime.
//
// This module is deliberately free of Vulkan headers: the XEngine probe (ohos_xeg.c) and the device
// bring-up (nvn/vulkan/device.c) feed capabilities in, the runtime implementation (ohos_rt_render.c)
// reads the policy from here and reports its state back.  Everything is off by default.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Requested by the user (BOTW_RAYTRACING env or botwrecomp_launcher.ini raytracing=on/1/true).
// Cached after the first call: turning RT on or off requires restarting the game.
bool ohos_rt_requested(void);

// Requested effect mode: RT_MODE_OFF / RT_MODE_AO (default when requested).
enum {
    OHOS_RT_MODE_OFF = 0,
    OHOS_RT_MODE_AO = 1,
};
int ohos_rt_mode_requested(void);
const char *ohos_rt_mode_name(int mode);

// RTAO strength 0..100 (ini rt_ao_strength, default 70).
int ohos_rt_ao_strength(void);

// RT Shadow composite strength 0..100 (ini rt_shadow_strength, default 100; 0 keeps XEG shadow channel off).
int ohos_rt_shadow_strength(void);

// RT-P0 capability probe results, set by ohos_xeg_probe().
void ohos_rt_set_hw_support(bool vk_rt, bool xeg_rt_any, bool xeg_rt_shadow_ao, bool xeg_rt_reflection, bool xeg_rtgi);
bool ohos_rt_hw_supported(void);       // Vulkan RT extensions + features all present
bool ohos_rt_xeg_shadow_ao(void);       // XEG_rt_shadow_ao advertised
bool ohos_rt_xeg_reflection(void);      // XEG_rt_reflection advertised
bool ohos_rt_xeg_rtgi(void);            // XEG_rtgi advertised

// True when RT is requested, the hardware reports Vulkan RT + XEngine RTAO, and the runtime has not
// disabled itself (probe failure, unsupported SoC, device lost...).  The renderer uses this gate
// everywhere so an unsupported device allocates and records zero RT objects.
bool ohos_rt_effective(void);
bool ohos_rt_ao_available(void);        // effective + a RTAO mask was produced this frame

// Runtime reports (ohos_rt_render.c).
void ohos_rt_set_effective(bool on, const char *status);
void ohos_rt_set_mask_ready(bool ready);
bool ohos_rt_mask_ready(void);

// Appends the RT block to a text buffer (xeg-caps.txt, see ohos_xeg.c probe).
void ohos_rt_append_report(char *out, size_t cap, size_t *off);

#ifdef __cplusplus
}
#endif