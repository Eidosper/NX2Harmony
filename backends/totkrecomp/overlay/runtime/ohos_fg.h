// TOTKRecomp OHOS frame generation (Huawei FrameGeneration Vulkan), opt-in default off. See ohos_fg.c.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

int vk_fg_state(void);
const char *vk_fg_status(void);
bool vk_fg_built(void);
const char *vk_fg_dll_path(void);
void ohos_fg_scene_depth(void *cb_arg, void *image_arg, int format, unsigned w, unsigned h, unsigned samples);
void ohos_fg_capture_vp(const float *u, unsigned long long size);

#ifdef __cplusplus
}
#endif