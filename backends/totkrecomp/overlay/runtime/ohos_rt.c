// TOTKRecomp OHOS: ray tracing placeholder (see ohos_rt.h). Default off (`raytracing = 0` in the ini or
// LARECOMP_RAYTRACING=1). No rendering change is made; the probe results live in xeg-caps.txt.
#include "ohos_rt.h"

#include <stdlib.h>
#include <string.h>

#include "rt.h"
#include "settings.h"

int ohos_rt_enabled(void) {
    const char *e = getenv("LARECOMP_RAYTRACING");
    if (e && *e) return atoi(e) != 0;
    return g_settings.raytracing ? 1 : 0;
}

int ohos_rt_hw_ready(int hw_rt_vk) { return hw_rt_vk && ohos_rt_enabled(); }

void ohos_rt_log_once(int hw_rt_vk) {
    static int logged;
    if (logged) return;
    logged = 1;
    if (!ohos_rt_enabled()) return;
    LOG("[rt] placeholder enabled (raytracing=1): no ray-traced scene path on OHOS yet; hw_rt_vk=%d (%s). "
        "Vulkan RT caps are recorded in xeg-caps.txt; see Settings > 性能 > 光线追踪（占位）.\n",
        hw_rt_vk ? 1 : 0, hw_rt_vk ? "hardware RT extensions present, renderer not wired" : "extensions missing or features off");
}