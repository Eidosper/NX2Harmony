/* Breath of the Wild 1.9.0: no game-code patch yet.
 *
 * game_patches_v143.c is ToTK 1.4.3's patch table: every entry names a main+offset and the original instruction word it
 * expects there. None of those offsets exist in BotW's main, so this build replaces that file with this one, which keeps
 * the same interface and changes nothing in the game. The runtime keeps calling these symbols, so they must exist even
 * while they do nothing.
 *
 * The reference tree already carries the shared "not ToTK" seams (GAME_BOTW in runtime/loader.c, services.c, input.c,
 * fs_host.h); the files they expect from a games/botw runtime layer (aoc_romfs.c, the frame-stepping patches) are not in
 * this checkout, so their entry points stand in here and report "nothing".
 *
 * What each one is meant to become (docs/DESIGN-BOTW.md stages 4-6), with offsets taken from the 1.9.0 patch tables
 * (nxnative's profile patches.py, BOTWRecompAndroid's tools/patches.py) and every site guarded by its original
 * instruction word first:
 *   runtime_game_patches        the 5 semantic sites (frame wait, vfr ratio, perspective matrix, aspect, frustum fov)
 *   runtime_frame_step_*        the 60 fps frame step
 *   runtime_output_res*         dynamic resolution / render size
 *   runtime_cutscene_*          present pacing during scripted camera actions
 *   runtime_aoc_*               the DLC volumes (aoc1/aoc2) as extra RomFS mounts
 * Until then: real time, native canvas, no patch, no override, no DLC.
 */
#include "game_patches.h"
#include "aspect_patch.h"   /* runtime_aspect_toggle (key 4): inert until a data-page slot is installed */
#include "fs_host.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Applied after relocation, before main's text is sealed. Nothing to apply yet. */
void runtime_game_patches(Module *m) { (void)m; }

/* loader.c (SIGTRAP diagnostics, TOTK_JQ_CHECK): 0 = not ours. */
int botw_jq_hook(void *context) { (void)context; return 0; }

/* input.c "ashot <path>": a game frame written in the background. Not implemented yet. */
void dm_gfx_ashot(const char *path) { (void)path; }

/* 0 = do not override the presenter's tick count. */
unsigned runtime_cutscene_present_ticks(unsigned ticks, uint64_t refresh_ns) { (void)refresh_ns; return ticks; }

/* Frame step: 0 (pinned to real time) unless a caller pins one; the adaptive picker is 1.4.3's. */
static double pinned_ms;
void runtime_frame_step_pin(double ms) { pinned_ms = ms; }

/* The present-locked guest clock that used to live here was reverted on 2026-12-04: with the step pinned at 33.33 ms the
   present interval still stepped 2 <-> 3 and neither symptom changed, and the pin made the load-time stretch run at a
   fraction of real time, which ended the process. The guest gets the real clock. */


/* The guest derives its own frame delta (nothing is patched here), so the number that matters is how far apart the
   presents really are. Log the distribution every 5 s. */
void runtime_frame_step_update(uint64_t now_ns) {
    static uint64_t last, window_start, count, sum;
    static unsigned hist[6];   /* <20, 20-28, 28-31, 31-36, 36-45, >=45 ms */
    if (!now_ns) return;
    if (last && now_ns > last) {
        uint64_t d = now_ns - last;
        unsigned b = d < 20000000ull ? 0 : d < 28000000ull ? 1 : d < 31000000ull ? 2
                   : d < 36000000ull ? 3 : d < 45000000ull ? 4 : 5;
        hist[b]++; count++; sum += d;
    }
    last = now_ns;
    if (!window_start) window_start = now_ns;
    if (now_ns - window_start >= 5000000000ull) {
        if (count) fprintf(stderr, "[botw] frame step: %.2f ms avg over %llu frames; <20:%u 20-28:%u 28-31:%u 31-36:%u 36-45:%u >=45:%u\n",
                           (double)sum / 1e6 / (double)count, (unsigned long long)count,
                           hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
        for (unsigned i = 0; i < 6; i++) hist[i] = 0;
        count = 0; sum = 0; window_start = now_ns;
    }
}
float runtime_frame_step_seconds(void) { return pinned_ms > 0 ? (float)(pinned_ms / 1000.0) : 0.0f; }

/* Render size: no override (0) — the guest's own canvas is used. */
int runtime_output_res(unsigned *w, unsigned *h) { (void)w; (void)h; return 0; }
uint64_t runtime_output_res_extra_bytes(void) { return 0; }
int runtime_render_res(unsigned *w, unsigned *h) { (void)w; (void)h; return 0; }
int runtime_output_res_toggle(void) { return 0; }
int runtime_output_mode_cycle(void) { return 0; }
uint64_t runtime_output_size_current(void) { return 0; }

/* Dynamic resolution / frame generation budgets: not sampled. */
void runtime_drs_framegen_budget(double ms) { (void)ms; }
uint64_t runtime_drs_framegen_level(void) { return 0; }

/* Diagnostics that poke 1.4.3's frame controller: refuse rather than write to an unknown offset. */
int runtime_diag_watch_trap(void *context) { (void)context; return 0; }
void runtime_diag_frm_watch(double secs, unsigned off, int in_x) { (void)secs; (void)off; (void)in_x; }
void runtime_diag_xpoke(unsigned off, float value) { (void)off; (void)value; }

/* Add-on content (fs_host.h, runtime/services.c under GAME_BOTW): the player's dump has aoc1/ (7,094 files) and aoc2/
 * (one placeholder), and the RomFS image packed so far holds the base game only. Until aoc_romfs.c mounts those volumes
 * as extra read-only layers, nothing is offered: 0 = "not an AOC path / no such handle", 2 = the nnsdk Result failure
 * code callers already expect from an unimplemented service. */
void runtime_aoc_announce(void) { fprintf(stderr, "[botw] add-on content: not mounted yet (base RomFS only)\n"); }
int runtime_aoc_count(void) { return 0; }
int runtime_aoc_list(int *out, int offset, int count) { (void)out; (void)offset; (void)count; return 0; }
unsigned runtime_aoc_cache_size(uint64_t *out, int index) { (void)index; if (out) *out = 0; return 2; }
unsigned runtime_aoc_mount(const char *name, int index, void *cache, uint64_t size) { (void)name; (void)index; (void)cache; (void)size; return 2; }
int runtime_aoc_owns(const char *path) { (void)path; return 0; }
int runtime_aoc_owns_name(const char *name) { (void)name; return 0; }
void runtime_aoc_unmount(const char *name) { (void)name; }
unsigned runtime_aoc_open(uint64_t *out, const char *path, int mode) { (void)out; (void)path; (void)mode; return 2; }
int runtime_aoc_handle(uint64_t h) { (void)h; return 0; }
unsigned runtime_aoc_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) { (void)out; (void)h; (void)offset; (void)buffer; (void)size; return 2; }
unsigned runtime_aoc_size(int64_t *out, uint64_t h) { (void)out; (void)h; return 2; }
void runtime_aoc_close(uint64_t h) { (void)h; }
unsigned runtime_aoc_entry_type(int *out, const char *path) { (void)out; (void)path; return 2; }
