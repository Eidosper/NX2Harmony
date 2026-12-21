// OHOS P0 compat header for widened Android code paths (AHardwareBuffer heap import is disabled on OHOS).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct AHardwareBuffer AHardwareBuffer;
static inline void AHardwareBuffer_release(AHardwareBuffer *b) { (void)b; }
#ifdef __cplusplus
}
#endif