// totkrecomp OHOS: diagnostic probe of XEngine (libxengine.so) capabilities on the current GPU.
// Ported from BOTWRecomp. Writes xeg-caps.txt next to totkrecompandroid.ini and a log line; it never changes rendering.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void ohos_xeg_probe(void *vk_physical_device);

// Set by ohos_xeg_probe() when HMS_XEG_EnumerateDeviceExtensionProperties() reported XEG_spatial_upscale.
bool ohos_xeg_has_spatial_upscale(void);
// Same for XEG_neural_upscale (AI spatial upscale, API 26; default off).
bool ohos_xeg_has_neural_upscale(void);

#ifdef __cplusplus
}
#endif