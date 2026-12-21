// Atmosphère-format Cheat VM with live ARM64 .text / .rodata / code-cave hot-patching
// and reverse-order auto-restore on toggle-off.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CHEATVM_MAX 256
#define CHEATVM_WORDS 0x400
#define CHEATVM_NAME 96
#define CHEATVM_SECTION 64

#ifdef __cplusplus
extern "C" {
#endif

// ---- UI & runtime API (thread-safe)
bool cheatvm_loaded(void);
int cheatvm_count(void);
const char *cheatvm_name(int i);
const char *cheatvm_section(int i);
bool cheatvm_on(int i);
void cheatvm_set(int i, bool on);
void cheatvm_disable_all(void);
int cheatvm_active_count(void);
bool cheatvm_usable(int i, const char **why);
bool cheatvm_any_on(void);
const char *cheatvm_folder(void);
const char *cheatvm_build_id(void);
const char *cheatvm_file(void);
void cheatvm_request_reload(void);
void cheatvm_frame(void);
size_t cheatvm_collect_text(char *out, size_t cap);

// ---- Hook collision & host test API
bool cheatvm_is_hook_addr(uint64_t main_off, uint64_t size);

typedef struct {
    uint64_t main_base, heap_base, alias_base, keys;
    uint64_t main_text_end, main_ro_end;  // [main_base, main_text_end) is .text; [main_text_end, main_ro_end) is .rodata
    void *user;
    bool (*ok)(void *user, uint64_t addr, uint64_t size, bool write);
    // Optional: host-test hook for code/rodata patching; when NULL on runtime, built-in mprotect+icache patcher is used
    bool (*code_write)(void *user, int cheat_idx, uint64_t addr, int width, uint64_t val, bool is_text);
} CheatHost;

void cheatvm_unload(void);
int cheatvm_parse(const char *text, size_t len);
bool cheatvm_has_master(void);
void cheatvm_tick(const CheatHost *h);
uint64_t cheatvm_reg(int i, int r);
void cheatvm_restore_entry(int i, const CheatHost *h);

#ifdef __cplusplus
}
#endif
