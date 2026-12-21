// totkrecomp OHOS: optional OpenGTX (Graphics Accelerate Kit, libopengtx.so) integration, default OFF.
// Enabled only when LARECOMP_OPENGTX=1 (Settings > OpenGTX 场景加速, opt-in). It tells the system the game's target
// FPS, resolution, package and main/render thread IDs so LTPO/frequency scheduling can see the workload; if the
// library, symbols or any call fails it logs and leaves the game untouched. No rendering or input change.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Call once per frame after both thread IDs are known. No-op unless LARECOMP_OPENGTX=1.
void ohos_opengtx_tick(int main_tid, int render_tid);

#ifdef __cplusplus
}
#endif