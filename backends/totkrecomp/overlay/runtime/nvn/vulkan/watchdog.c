// OHOS P0 watchdog stub: watchdog diagnostics are deferred (mobile freeze watchdog, not needed for first build).
// The API in watchdog.h is kept so the widened Vulkan exec.c/objects.c call sites compile and link.
#include "watchdog.h"

WdMark vk_wd_enter(uint32_t stage, uint64_t arg) { (void)stage; (void)arg; WdMark m = {0}; return m; }
void vk_wd_leave(WdMark m) { (void)m; }
void vk_wd_set(uint32_t stage, uint64_t arg) { (void)stage; (void)arg; }
void vk_watchdog_start(void) {}
// nvn_background_paused() is defined by runtime/nvn/objects.c (now compiled for OHOS too).
// vk_async_wd_info is defined by runtime/nvn/vulkan/async.c (now compiled for OHOS);
// vk_wd_frames_done / vk_wd_frames_asked by the widened device.c counters.
void vk_device_fault_probe(void) {}