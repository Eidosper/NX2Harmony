// OHOS UI shims: the Android ImGui start screen / in-game menu / touch overlay are not built for OHOS in P0
// (the ArkTS shell + NAPI drives the runtime with --play). The core runtime still references a few menu_* hooks
// from device.c / input.c / swkbd.c; these no-op definitions keep the first OHOS libmain.so linkable.
#include <stdbool.h>
#include <stdint.h>

typedef union SDL_Event SDL_Event;

extern "C" {
bool menu_input_captured(void) { return false; }
bool menu_handle_event(const SDL_Event *e) { (void)e; return false; }
void menu_apply_window_requests(void *sdl_window) { (void)sdl_window; }
void menu_render(void *cmd, uint32_t target_w, uint32_t target_h) { (void)cmd; (void)target_w; (void)target_h; }
void menu_render_again(void *cmd) { (void)cmd; }
void menu_test_open(void) {}
bool menu_is_open(void) { return false; }
int menu_keyboard_run(const char *prompt, const char *initial, int max_len, char *out, int cap) {
    (void)prompt; (void)initial; (void)max_len; (void)out; (void)cap;
    return 0;
}
bool touch_controls_event(const SDL_Event *e) { (void)e; return false; }
void launcher_run(const char *root) { (void)root; }  // only called without --play / LARECOMP_NO_LAUNCHER
}