// OHOS P0 link stubs for Android-only mobile features not yet ported (async render thread, GPU placed heap /
// AHardwareBuffer import, BC shadow textures, Android driver probes, touch HUD). Compile-only P0 goal: link
// succeeds with these features disabled; each is a TODO to replace with the real OHOS path (or widened upstream
// implementation) in P0 follow-ups. See doc-totk/06 and backends/totkrecomp/README.md.
#include "vk.h"
#include <android/hardware_buffer.h>

int g_ahb_cpu_rarely = -1;  // (memfd_probe.c)
// g_present_interval is now defined by the widened TOTK objects.c present block (runtime/nvn/objects.c).

bool touch_hud_top(void) { return false; }  // (ui/touch_controls.mm)

// ---- AHardwareBuffer heap import (memfd_probe.c / gralloc): disabled ----
int vk_ahb_alloc(uint64_t size, AHardwareBuffer **out, const char **why) {
    (void)size;
    if (out) *out = NULL;
    if (why) *why = "Android hardware buffer not available on OHOS";
    return -1;
}
bool vk_ahb_import(AHardwareBuffer *ahb, uint64_t size, VkBufferUsageFlags usage, bool bda, VkBuffer *pbuf,
                   VkDeviceMemory *pmem, int *ptype, const char **why) {
    (void)ahb; (void)size; (void)usage; (void)bda; (void)pbuf; (void)pmem; (void)ptype;
    if (why) *why = "Android hardware buffer not available on OHOS";
    return false;
}
bool vk_ahb_coherent(uint8_t *p, VkBuffer buf, VkDeviceMemory mem, uint64_t off, VkBufferUsageFlags usage,
                     const char **why) {
    (void)p; (void)buf; (void)mem; (void)off; (void)usage;
    if (why) *why = "Android hardware buffer not available on OHOS";
    return false;
}
void vk_memfd_probe(void) {}

// ---- VAMM alias memory (alias_memory.c): disabled, platform falls back to madvise/memset ----
uint64_t vk_vamm_last_read_seq(void) { return 0; }  // (sync-lag alias-read guard in widened objects.c; no alias reads)
void vk_vamm_before_map(uint64_t addr, uint64_t size) { (void)addr; (void)size; }
bool vk_vamm_buffer(uint64_t addr, uint64_t size, VkBuffer *buf, VkDeviceSize *off) {
    (void)addr; (void)size; (void)buf; (void)off;
    return false;
}
bool vk_vamm_clear(uint64_t addr, uint64_t size) { (void)addr; (void)size; return false; }
void vk_vamm_reset(void) {}

// ---- GPU floor / turbo (gpu_floor.c is Android KGSL-only): stubs needed by the async present game-half ----
void vk_gpu_floor_frame(uint64_t frame) { (void)frame; }
void vk_gpu_floor_clock_log(void) {}

// async.c is now compiled for OHOS: its vk_async_* implementation replaces the former stubs.

// ---- BC shadow textures: now provided by the widened runtime/nvn/vulkan/textures.c (BC CPU decode active on OHOS) ----

// ---- Driver queries / frame pacing helpers (device.c) ----
bool vk_driver_is_qualcomm(void) { return false; }
bool vk_driver_is_turnip(void) { return false; }
bool vk_driver_is_panvk(void) { return false; }
bool vk_driver_is_radv(void) { return false; }
bool vk_driver_is_xclipse530(void) { return false; }
int vk_driver_arm_major(void) { return 0; }
bool vk_turnip_path_on(int setting) { (void)setting; return false; }
bool vk_inplace_auto(void) { return false; }
// vk_between_fps / vk_unlocked_fps / vk_between_target are implemented in runtime/platform/openharmony.c.
void vk_wait_ready(void) {}