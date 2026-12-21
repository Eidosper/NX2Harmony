// TOTKRecomp OHOS: ray tracing placeholder (default off). There is no ray-traced scene path in the TOTK runtime yet;
// this module only records the user's opt-in request, logs it once, and reports hardware readiness (Vulkan RT extension
// and feature probe from ohos_xeg.c) into xeg-caps.txt so tomorrow's on-device check can confirm what the GPU offers.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int ohos_rt_enabled(void);
int ohos_rt_hw_ready(int hw_rt_vk);
void ohos_rt_log_once(int hw_rt_vk);

#ifdef __cplusplus
}
#endif