// Atmosphère-format Cheat VM with live ARM64 .text / .rodata / code-cave hot-patching,
// reverse-order auto-restore on toggle-off, native hook protection, and auto-index discovery.
// Ported from gardenia-h/TOTKDroid-Cheats (MIT); build-id lookup uses this runtime's fixed TotK 1.4.3 id and
// hook protection additionally consults native_fix_offsets() from native.c so newly added hooks cannot collide.
#include "cheatvm.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef CHEATVM_TEST
#define LOG(...) fprintf(stderr, __VA_ARGS__)
#else
#include <dirent.h>
#include <pthread.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "hle.h"
#include "kernel.h"
#include "paths.h"
#include "rt.h"
#endif

#define CV_LOGS 20
#define CV_STEPS 100000
#define CV_STATIC 0x80
#define CV_MAX_TOUCHED 256
#define CV_MAX_ORIG 2048
#define CV_MAX_PAGES 512

// Exact 171 TOTKDroid native hook offsets (runtime/native.c + runtime/hle/cam_direct.c), strictly sorted.
static const uint32_t k_totkdroid_hooks[] = {
    0x00a7ac4, 0x00bf354, 0x00bf358, 0x00bf35c, 0x00bf360, 0x00bf364, 0x00bf36c, 0x00c40e4,
    0x00c40e8, 0x00c40f0, 0x00c40fc, 0x00c417c, 0x018e444, 0x018ea34, 0x018f108, 0x01c02ec,
    0x01c0300, 0x01c030c, 0x01c0318, 0x01c0324, 0x01c0328, 0x0246eac, 0x0249448, 0x028bc94,
    0x02b036c, 0x02daa54, 0x02daa6c, 0x02daa70, 0x02daa78, 0x02db204, 0x02db22c, 0x02db238,
    0x02db2b8, 0x02db340, 0x02db34c, 0x02db354, 0x02db3f0, 0x0345904, 0x03e5658, 0x042c3bc,
    0x045c700, 0x05848a8, 0x0584a70, 0x0584b70, 0x0584b94, 0x0585e48, 0x0585e54, 0x0586944,
    0x06155e4, 0x0615660, 0x06287bc, 0x06287c8, 0x06287d4, 0x0628c14, 0x0628c20, 0x0628c24,
    0x0628c30, 0x0628c74, 0x0628ca4, 0x0628ca8, 0x0683418, 0x06834f8, 0x06834fc, 0x0683500,
    0x0683504, 0x0683518, 0x068351c, 0x06835a4, 0x0683604, 0x068362c, 0x0683694, 0x0683698,
    0x06836a0, 0x06836a4, 0x06836a8, 0x06836cc, 0x06836fc, 0x0683700, 0x0683704, 0x0683714,
    0x0683720, 0x0683724, 0x0760cb8, 0x0760cbc, 0x0760cc0, 0x0760cc4, 0x0760cc8, 0x0760ccc,
    0x0874cb4, 0x0874d7c, 0x095dd24, 0x0a5a188, 0x0a5a670, 0x0b43460, 0x0b866b0, 0x0b866b4,
    0x0b866b8, 0x0b866bc, 0x0b866c0, 0x0b866c4, 0x0b87574, 0x1d59460, 0x1ff04f4, 0x23beb94,
    0x23bebc8, 0x23bee2c, 0x23beeec, 0x23c0a10, 0x23c0a1c, 0x23c0b00, 0x23c0e80, 0x23c2890,
    0x23c28b4, 0x23c2934, 0x23c2964, 0x23c3d64, 0x23c3d70, 0x23c3dd0, 0x23c3dd8, 0x23c542c,
    0x23c546c, 0x23c54d4, 0x23c5554, 0x23c90ac, 0x23c90d8, 0x23c9140, 0x23c9170, 0x23cb274,
    0x23cb2a0, 0x23cb3f8, 0x23cb424, 0x23cc4b4, 0x23cecb4, 0x23cecf8, 0x23ced0c, 0x23ced4c,
    0x23d0100, 0x23d0104, 0x23d02ac, 0x23d087c, 0x23d0a34, 0x23d2eec, 0x23d2ef4, 0x23d2f30,
    0x23d2f5c, 0x23d2f6c, 0x23d2f98, 0x23d3158, 0x23d3210, 0x23d34cc, 0x23d4b14, 0x23d4b1c,
    0x23d4f34, 0x23d5028, 0x23d756c, 0x23d7594, 0x23d75b4, 0x23d75c4, 0x23d7998, 0x23d79b8,
    0x23d79c8, 0x23da694, 0x23da698, 0x23da840, 0x23da894, 0x23daed8, 0x23dced8, 0x23dd008,
    0x23dd070, 0x253fbb0, 0x2b23c7c,
};

#ifndef CHEATVM_TEST
// runtime/native.c: offsets (relative to main) of every text site rewritten by the native execution fixes, plus
// cam_direct_sites() and alt addresses. Keeping this runtime-generated keeps the protection list in sync.
extern int native_fix_offsets(uint64_t *out, int max);
#endif

bool cheatvm_is_hook_addr(uint64_t main_off, uint64_t size) {
    if (!size) return false;
    int lo = 0, hi = (int)(sizeof k_totkdroid_hooks / sizeof *k_totkdroid_hooks) - 1;
    uint64_t end = main_off + size;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        uint64_t h = k_totkdroid_hooks[mid];
        if (end <= h) hi = mid - 1;
        else if (main_off >= h + 4) lo = mid + 1;
        else return true;
    }
#ifndef CHEATVM_TEST
    uint64_t hooks[512];
    int n = native_fix_offsets(hooks, (int)(sizeof hooks / sizeof hooks[0]));
    for (int i = 0; i < n; i++) {
        uint64_t h = hooks[i];
        if (main_off < h + 4 && end > h) return true;
    }
#endif
    return false;
}

typedef struct {
    char name[CHEATVM_NAME];
    char section[CHEATVM_SECTION];
    uint32_t *code;
    int n;
    bool master, too_long;
    _Atomic bool on;
    _Atomic bool need_restore;
    bool usable;
    const char *why;
    char whybuf[128];
    bool err_logged, pause_logged;
    unsigned logs;
    uint8_t latch[CHEATVM_WORDS / 8];
    uint64_t last_r[16];
    uint64_t touched[CV_MAX_TOUCHED];
    int ntouched;
} Cheat;

static Cheat g_c[CHEATVM_MAX];
static int g_n;
static uint64_t g_sreg[CV_STATIC];

typedef struct {
    uint64_t addr;
    uint32_t orig;
    bool is_text;
} OrigWord;
static OrigWord g_orig_code[CV_MAX_ORIG];
static int g_norig;

#ifndef CHEATVM_TEST
static uint64_t g_rwx_pages[CV_MAX_PAGES];
static int g_nrwx;
static pthread_mutex_t g_cv_lock = PTHREAD_MUTEX_INITIALIZER;
#define CV_LOCK() pthread_mutex_lock(&g_cv_lock)
#define CV_UNLOCK() pthread_mutex_unlock(&g_cv_lock)
#else
#define CV_LOCK() ((void)0)
#define CV_UNLOCK() ((void)0)
#endif

static int pub(int i) { return i + (g_n && g_c[0].master); }
static int nyb(uint32_t w, int i) { return (int)((w >> (28 - 4 * i)) & 0xf); }
static uint64_t wmask(int t) { return t >= 8 ? ~0ull : (1ull << (8 * t)) - 1; }
static bool width_ok(int t) { return t == 1 || t == 2 || t == 4 || t == 8; }
static uint64_t addr_hi(uint32_t w0, uint32_t w1) { return ((uint64_t)(w0 & 0xff) << 32) | w1; }
static uint64_t addr_hi4(uint32_t w0, uint32_t w1) { return ((uint64_t)(w0 & 0xf) << 32) | w1; }

static bool is_cond_begin(uint32_t w) {
    uint32_t top = w >> 28, b = w >> 24;
    return top == 1 || top == 8 || b == 0xc0 || b == 0xc4;
}

static int insn_len(const uint32_t *p, int avail, const char **why) {
    uint32_t w = p[0];
    int len = 0, t = nyb(w, 1);
    *why = "";
    switch (w >> 28) {
    case 0x0: if (!width_ok(t)) { *why = "a width that is not 1, 2, 4 or 8"; return 0; } len = t == 8 ? 4 : 3; break;
    case 0x1:
        if (!width_ok(t) || nyb(w, 3) < 1 || nyb(w, 3) > 6 || nyb(w, 4) > 1) { *why = "a bad conditional"; return 0; }
        len = t == 8 ? 4 : 3;
        break;
    case 0x2: if (nyb(w, 1) > 1) { *why = "a bad end of block"; return 0; } len = 1; break;
    case 0x3: if (nyb(w, 1) > 1) { *why = "a bad loop"; return 0; } len = nyb(w, 1) ? 1 : 2; break;
    case 0x4: len = 3; break;
    case 0x5: if (!width_ok(t) || nyb(w, 4) > 3) { *why = "a bad register load"; return 0; } len = 2; break;
    case 0x6: if (!width_ok(t)) { *why = "a width that is not 1, 2, 4 or 8"; return 0; } len = 3; break;
    case 0x7: if (!width_ok(t) || nyb(w, 4) > 4) { *why = "a bad arithmetic code"; return 0; } len = 2; break;
    case 0x8: len = 1; break;
    case 0x9: {
        int c = nyb(w, 2);
        if (!width_ok(t) || c > 13 || nyb(w, 5) > 1 || (c >= 10 && t != 4 && t != 8)) { *why = "a bad arithmetic code"; return 0; }
        len = nyb(w, 5) ? (t == 8 ? 3 : 2) : 1;
        break;
    }
    case 0xa: if (!width_ok(nyb(w, 1)) || nyb(w, 5) > 5) { *why = "a bad register store"; return 0; }
        len = (nyb(w, 5) == 2 || nyb(w, 5) == 4 || nyb(w, 5) == 5) ? 2 : 1;
        break;
    case 0xc:
        switch (w >> 24) {
        case 0xc0: {
            int x = nyb(w, 5), c = nyb(w, 3);
            if (!width_ok(nyb(w, 2)) || c < 1 || c > 6 || x > 5) { *why = "a bad register conditional"; return 0; }
            len = x == 0 || x == 2 ? 2 : x == 4 ? (nyb(w, 2) == 8 ? 3 : 2) : 1;
            break;
        }
        case 0xc1: if (nyb(w, 6) > 3) { *why = "a bad register save"; return 0; } len = 1; break;
        case 0xc2: if (nyb(w, 2) > 3) { *why = "a bad register save"; return 0; } len = 1; break;
        case 0xc3: len = 1; break;
        case 0xc4: len = 3; break;
        default: *why = "a code this port doesn't have"; return 0;
        }
        break;
    case 0xf:
        if ((w >> 20) == 0xff0 || (w >> 20) == 0xff1) { len = 1; break; }
        if ((w >> 20) == 0xfff) {
            int x = nyb(w, 5);
            if (!width_ok(nyb(w, 3)) || x > 4) { *why = "a bad debug log"; return 0; }
            len = x == 0 || x == 2 ? 2 : 1;
            break;
        }
        *why = "a code this port doesn't have";
        return 0;
    default: *why = "a code this port doesn't have"; return 0;
    }
    if (len > avail) { *why = "an instruction cut off at the end"; return 0; }
    return len;
}

static int region_of_insn(const uint32_t *p) {
    uint32_t w = p[0];
    switch (w >> 28) {
    case 0x0: case 0x1: return nyb(w, 2);
    case 0x5: return nyb(w, 4) == 0 || nyb(w, 4) == 3 ? nyb(w, 2) : -1;
    case 0xa: return nyb(w, 5) >= 3 ? nyb(w, 6) : -1;
    case 0xc: if ((w >> 24) == 0xc0 && nyb(w, 5) <= 1) return nyb(w, 6); return -1;
    case 0xf: if ((w >> 20) == 0xfff && nyb(w, 5) <= 1) return nyb(w, 6); return -1;
    }
    return -1;
}

static void validate(Cheat *c) {
    c->usable = true;
    c->why = "";
    if (!c->n) { c->usable = false; c->why = "it has no codes"; return; }
    for (int pc = 0; pc < c->n;) {
        const char *why;
        int len = insn_len(c->code + pc, c->n - pc, &why);
        if (!len) {
            c->usable = false, c->why = c->whybuf;
            snprintf(c->whybuf, sizeof c->whybuf, "it has %s (word %d)", why, pc);
            return;
        }
        int m = region_of_insn(c->code + pc);
        if (m == 3) {
            c->usable = false;
            c->why = "it uses the ASLR memory region, which this port doesn't have";
            return;
        }
        if (m > 4) {
            c->usable = false, c->why = c->whybuf;
            snprintf(c->whybuf, sizeof c->whybuf, "it names memory region %d (word %d)", m, pc);
            return;
        }
        pc += len;
    }
}

// Replace Switch PUA button icons (U+E0E0..U+E105) with readable ASCII labels.
static void sanitize_name(const char *src, char *dst, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; src[i] && o + 8 < cap;) {
        unsigned char c0 = (unsigned char)src[i];
        if (c0 == 0xEE && (unsigned char)src[i + 1] >= 0x83 && (unsigned char)src[i + 2] >= 0x80) {
            uint32_t cp = ((uint32_t)(c0 & 0x0F) << 12) | ((uint32_t)(src[i + 1] & 0x3F) << 6) | (uint32_t)(src[i + 2] & 0x3F);
            const char *rep = NULL;
            switch (cp) {
            case 0xE0E0: rep = "[A]"; break;
            case 0xE0E1: rep = "[B]"; break;
            case 0xE0E2: rep = "[X]"; break;
            case 0xE0E3: rep = "[Y]"; break;
            case 0xE0E4: rep = "[L]"; break;
            case 0xE0E5: rep = "[R]"; break;
            case 0xE0E6: rep = "[ZL]"; break;
            case 0xE0E7: rep = "[ZR]"; break;
            case 0xE0EA: rep = "[Up]"; break;
            case 0xE0EB: rep = "[Down]"; break;
            case 0xE0EC: rep = "[Left]"; break;
            case 0xE0ED: rep = "[Right]"; break;
            case 0xE0EF: rep = "[+]"; break;
            case 0xE0F0: rep = "[-]"; break;
            case 0xE104: rep = "[L3]"; break;
            case 0xE105: rep = "[R3]"; break;
            }
            if (rep) {
                size_t rl = strlen(rep);
                memcpy(dst + o, rep, rl);
                o += rl;
                i += 3;
                continue;
            }
        }
        dst[o++] = src[i++];
    }
    dst[o] = 0;
}

static bool parse_words(const char *s, uint32_t *out, int max, int *n) {
    *n = 0;
    while (*s) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        const char *e = s;
        uint32_t v = 0;
        while (isxdigit((unsigned char)*e)) {
            if (e - s >= 8) return false;
            v = v << 4 | (uint32_t)(isdigit((unsigned char)*e) ? *e - '0' : (tolower((unsigned char)*e) - 'a' + 10));
            e++;
        }
        if (e == s || (*e && *e != ' ' && *e != '\t')) return false;
        if (*n == max) return false;
        out[(*n)++] = v;
        s = e;
    }
    return true;
}

static void drop_last_entry(void) {
    if (g_n <= 0) return;
    g_n--;
    free(g_c[g_n].code);
    memset(&g_c[g_n], 0, sizeof g_c[g_n]);
}

void cheatvm_unload(void) {
    for (int i = 0; i < g_n; i++) free(g_c[i].code);
    memset(g_c, 0, sizeof g_c);
    memset(g_sreg, 0, sizeof g_sreg);
    g_n = 0;
    g_norig = 0;
}

int cheatvm_parse(const char *text, size_t len) {
    cheatvm_unload();
    Cheat *cur = NULL;
    char cur_section[CHEATVM_SECTION] = "";
    int lineno = 0, bad = 0, dropped = 0;
    bool skipping = false;
    const char *p = text, *end = text + len;

    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t ll = nl ? (size_t)(nl - p) : (size_t)(end - p);
        char line[512];
        lineno++;
        if (ll >= sizeof line) ll = sizeof line - 1;
        memcpy(line, p, ll), line[ll] = 0;
        p = nl ? nl + 1 : end;
        char *s = line;
        while (*s == ' ' || *s == '\t' || *s == '\r' || (unsigned char)*s == 0xef) s++;
        if ((unsigned char)s[0] == 0xbb && (unsigned char)s[1] == 0xbf) s += 2;
        for (char *e = s + strlen(s); e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'); e--) e[-1] = 0;
        if (!*s) continue;

        if (*s == '[' || *s == '{') {
            char close = *s == '[' ? ']' : '}';
            char *e = strchr(s + 1, close);
            if (!e) {
                if (bad++ < 8) LOG("[cheatvm] line %d: a name with no %c: left out\n", lineno, close);
                cur = NULL, skipping = true;
                continue;
            }
            *e = 0;
            const char *raw_name = s + 1;

            // If the previous entry had 0 code words (e.g. a title banner or credit line), drop it
            if (cur && !cur->master && cur->n == 0 && !cur->too_long) drop_last_entry();

            // Section markers: [--SectionStart:Name--] / [--SectionEnd:Name--]
            if (!strncmp(raw_name, "--SectionStart:", 15)) {
                const char *sec = raw_name + 15;
                size_t sl = strlen(sec);
                if (sl >= 2 && sec[sl - 2] == '-' && sec[sl - 1] == '-') sl -= 2;
                char tmp[CHEATVM_SECTION];
                if (sl >= sizeof tmp) sl = sizeof tmp - 1;
                memcpy(tmp, sec, sl), tmp[sl] = 0;
                sanitize_name(tmp, cur_section, sizeof cur_section);
                cur = NULL, skipping = true;
                continue;
            }
            if (!strncmp(raw_name, "--SectionEnd:", 13)) {
                cur_section[0] = 0;
                cur = NULL, skipping = true;
                continue;
            }
            // Skip restore-code entries (auto-restore handles reverting when toggles turn off)
            if (!strcmp(raw_name, "\xE6\x81\xA2\xE5\xBE\xA9\xE4\xBB\xA3\xE7\xA2\xBC") ||
                !strcmp(raw_name, "\xE6\x81\xA2\xE5\xA4\x8D\xE4\xBB\xA3\xE7\xA0\x81")) {
                cur = NULL, skipping = true;
                continue;
            }

            bool master = *s == '{';
            skipping = false;
            cur = NULL;
            if (g_n == CHEATVM_MAX) {
                if (!dropped++) LOG("[cheatvm] more than %d entries: the rest are left out\n", CHEATVM_MAX);
                skipping = true;
                continue;
            }
            if (master && g_n) {
                LOG("[cheatvm] line %d: {%s} is not the first entry: left out\n", lineno, raw_name);
                skipping = true;
                continue;
            }
            cur = &g_c[g_n++];
            memset(cur, 0, sizeof *cur);
            cur->master = master;
            sanitize_name(raw_name, cur->name, sizeof cur->name);
            snprintf(cur->section, sizeof cur->section, "%s", cur_section);
            continue;
        }

        if (skipping) continue;
        uint32_t w[64];
        int nw;
        if (!parse_words(s, w, 64, &nw)) {
            if (bad++ < 8) LOG("[cheatvm] line %d: not hex words: left out\n", lineno);
            continue;
        }
        if (!cur) {
            if (bad++ < 8) LOG("[cheatvm] line %d: codes before any [name]: left out\n", lineno);
            continue;
        }
        if (cur->too_long || cur->n + nw > CHEATVM_WORDS) { cur->too_long = true; continue; }
        if (!cur->code) cur->code = malloc(CHEATVM_WORDS * sizeof(uint32_t));
        if (!cur->code) continue;
        memcpy(cur->code + cur->n, w, (size_t)nw * 4);
        cur->n += nw;
    }

    if (cur && !cur->master && cur->n == 0 && !cur->too_long) drop_last_entry();
    if (bad > 8) LOG("[cheatvm] %d lines in all were left out\n", bad);

    int usable = 0;
    for (int i = 0; i < g_n; i++) {
        Cheat *c = &g_c[i];
        if (c->too_long) {
            c->usable = false, c->why = "it is longer than this port runs";
        } else {
            validate(c);
        }
        usable += c->usable;
        if (!c->usable) LOG("[cheatvm] %s: unusable: %s\n", c->name, c->why);
    }
    LOG("[cheatvm] %d entries, %d usable%s\n", g_n, usable, g_n && g_c[0].master ? ", with a master code" : "");
    return g_n;
}

bool cheatvm_has_master(void) { return g_n && g_c[0].master; }

// ---- Live code/rodata patching & reverse-order auto-restore
static OrigWord *find_orig(uint64_t waddr) {
    for (int i = 0; i < g_norig; i++)
        if (g_orig_code[i].addr == waddr) return &g_orig_code[i];
    return NULL;
}

static void record_touched(Cheat *c, uint64_t waddr) {
    for (int i = 0; i < c->ntouched; i++)
        if (c->touched[i] == waddr) return;
    if (c->ntouched < CV_MAX_TOUCHED) c->touched[c->ntouched++] = waddr;
}

#ifndef CHEATVM_TEST
static bool page_is_rwx(uint64_t page) {
    for (int i = 0; i < g_nrwx; i++)
        if (g_rwx_pages[i] == page) return true;
    return false;
}

static bool write_code_word(uint64_t waddr, uint32_t new_val, bool is_text) {
    uint32_t cur = __atomic_load_n((const uint32_t *)(uintptr_t)waddr, __ATOMIC_RELAXED);
    if (cur == new_val) return true;

    uint64_t page = waddr & ~0xFFFull;
    bool cached = page_is_rwx(page);
    bool temp_rx = false;
    if (!cached) {
        int prot = is_text ? (PROT_READ | PROT_WRITE | PROT_EXEC) : (PROT_READ | PROT_WRITE);
        if (mprotect((void *)(uintptr_t)page, 4096, prot) == 0) {
            if (g_nrwx < CV_MAX_PAGES) g_rwx_pages[g_nrwx++] = page;
        } else if (is_text && mprotect((void *)(uintptr_t)page, 4096, PROT_READ | PROT_WRITE) == 0) {
            temp_rx = true;
        } else {
            return false;
        }
    }

    __atomic_store_n((uint32_t *)(uintptr_t)waddr, new_val, __ATOMIC_RELEASE);
    if (is_text) __builtin___clear_cache((char *)(uintptr_t)waddr, (char *)(uintptr_t)(waddr + 4));
    if (temp_rx) mprotect((void *)(uintptr_t)page, 4096, PROT_READ | PROT_EXEC);
    return true;
}
#endif

static bool patch_code_mem(Cheat *c, int cheat_idx, const CheatHost *h, uint64_t addr, int w, uint64_t x) {
    if (addr >= h->main_base && addr < h->main_ro_end && cheatvm_is_hook_addr(addr - h->main_base, (uint64_t)w)) {
        return false;
    }
    bool is_text = addr < h->main_text_end;
    if (h->code_write) {
        // Record original words and touched list in host-test mode too
        for (int off = 0; off < w; off += 4) {
            uint64_t wa = (addr + (uint64_t)off) & ~3ull;
            uint32_t nv = (uint32_t)(x >> (off * 8));
            if (!find_orig(wa) && g_norig < CV_MAX_ORIG) {
                uint32_t cur = 0;
                memcpy(&cur, (const void *)(uintptr_t)wa, 4);
                g_orig_code[g_norig++] = (OrigWord){wa, cur, is_text};
            }
            record_touched(c, wa);
            if (!h->code_write(h->user, cheat_idx, wa, 4, nv, is_text)) return false;
        }
        return true;
    }
#ifndef CHEATVM_TEST
    if (w == 4 && (addr & 3) == 0) {
        uint32_t cur = __atomic_load_n((const uint32_t *)(uintptr_t)addr, __ATOMIC_RELAXED);
        if (!find_orig(addr) && g_norig < CV_MAX_ORIG) g_orig_code[g_norig++] = (OrigWord){addr, cur, is_text};
        record_touched(c, addr);
        return write_code_word(addr, (uint32_t)x, is_text);
    }
    if (w == 8 && (addr & 3) == 0) {
        for (int part = 0; part < 2; part++) {
            uint64_t wa = addr + (uint64_t)part * 4;
            uint32_t nv = (uint32_t)(x >> (part * 32));
            uint32_t cur = __atomic_load_n((const uint32_t *)(uintptr_t)wa, __ATOMIC_RELAXED);
            if (!find_orig(wa) && g_norig < CV_MAX_ORIG) g_orig_code[g_norig++] = (OrigWord){wa, cur, is_text};
            record_touched(c, wa);
            if (!write_code_word(wa, nv, is_text)) return false;
        }
        return true;
    }
    // Sub-word or unaligned write into code/rodata: RMW enclosing 4-byte words
    uint64_t lo = addr & ~3ull, hi = (addr + (uint64_t)w + 3ull) & ~3ull;
    for (uint64_t wa = lo; wa < hi; wa += 4) {
        uint32_t cur = __atomic_load_n((const uint32_t *)(uintptr_t)wa, __ATOMIC_RELAXED);
        if (!find_orig(wa) && g_norig < CV_MAX_ORIG) g_orig_code[g_norig++] = (OrigWord){wa, cur, is_text};
        record_touched(c, wa);
        uint32_t nv = cur;
        for (int b = 0; b < 4; b++) {
            uint64_t ba = wa + (uint64_t)b;
            if (ba >= addr && ba < addr + (uint64_t)w) {
                uint8_t byte_v = (uint8_t)(x >> ((ba - addr) * 8));
                nv = (nv & ~(0xFFu << (b * 8))) | ((uint32_t)byte_v << (b * 8));
            }
        }
        if (!write_code_word(wa, nv, is_text)) return false;
    }
    return true;
#else
    return false;
#endif
}

void cheatvm_restore_entry(int i, const CheatHost *h) {
    if (i < 0 || i >= g_n) return;
    Cheat *c = &g_c[i];
    // Reverse order: branch hooks written earlier are restored before code caves, or vice-versa cleanly
    for (int k = c->ntouched - 1; k >= 0; k--) {
        uint64_t wa = c->touched[k];
        OrigWord *ow = find_orig(wa);
        if (!ow) continue;
        if (h && h->code_write) {
            h->code_write(h->user, i, wa, 4, ow->orig, ow->is_text);
        }
#ifndef CHEATVM_TEST
        else {
            write_code_word(wa, ow->orig, ow->is_text);
        }
#endif
    }
    c->ntouched = 0;
}

// ---- VM execution
typedef struct {
    Cheat *c;
    int cheat_idx;
    const CheatHost *h;
    uint64_t r[16], saved[16];
    int lstart[16];
    uint64_t lcount[16];
} Vm;

static bool vm_base(const Vm *v, int m, uint64_t *b) {
    switch (m) {
    case 0: *b = v->h->main_base; return *b != 0;
    case 1: *b = v->h->heap_base; return *b != 0;
    case 2: *b = v->h->alias_base; return *b != 0;
    case 4: *b = 0; return true;
    }
    return false;
}

static bool vm_read(const Vm *v, uint64_t a, int w, uint64_t *out) {
    if (a + (uint64_t)w < a || !v->h->ok(v->h->user, a, (uint64_t)w, false)) return false;
    uint64_t x = 0;
    memcpy(&x, (const void *)(uintptr_t)a, (size_t)w);
    *out = x;
    return true;
}

static bool vm_write(const Vm *v, uint64_t a, int w, uint64_t x) {
    if (a + (uint64_t)w < a) return false;
    if (v->h->main_base && a >= v->h->main_base && a + (uint64_t)w <= v->h->main_ro_end) {
        return patch_code_mem(v->c, v->cheat_idx, v->h, a, w, x);
    }
    if (!v->h->ok(v->h->user, a, (uint64_t)w, true)) return false;
    memcpy((void *)(uintptr_t)a, &x, (size_t)w);
    return true;
}

static uint64_t arith(int t, int op, uint64_t a, uint64_t b) {
    uint64_t m = wmask(t), bits = (uint64_t)t * 8;
    a &= m, b &= m;
    uint64_t r = 0;
    switch (op) {
    case 0: r = a + b; break;
    case 1: r = a - b; break;
    case 2: r = a * b; break;
    case 3: r = b >= bits ? 0 : a << b; break;
    case 4: r = b >= bits ? 0 : a >> b; break;
    case 5: r = a & b; break;
    case 6: r = a | b; break;
    case 7: r = ~a; break;
    case 8: r = a ^ b; break;
    case 9: r = a; break;
    default:
        if (t == 4) {
            float x, y, z;
            uint32_t xa = (uint32_t)a, xb = (uint32_t)b, xz;
            memcpy(&x, &xa, 4), memcpy(&y, &xb, 4);
            z = op == 10 ? x + y : op == 11 ? x - y : op == 12 ? x * y : x / y;
            memcpy(&xz, &z, 4);
            r = xz;
        } else {
            double x, y, z;
            memcpy(&x, &a, 8), memcpy(&y, &b, 8);
            z = op == 10 ? x + y : op == 11 ? x - y : op == 12 ? x * y : x / y;
            memcpy(&r, &z, 8);
        }
    }
    return r & m;
}

static bool compare(int cond, uint64_t a, uint64_t b) {
    switch (cond) {
    case 1: return a > b;
    case 2: return a >= b;
    case 3: return a < b;
    case 4: return a <= b;
    case 5: return a == b;
    default: return a != b;
    }
}

static int skip_block(const Cheat *c, int pc, bool else_ok) {
    int depth = 0;
    while (pc < c->n) {
        const char *why;
        int len = insn_len(c->code + pc, c->n - pc, &why);
        uint32_t w = c->code[pc];
        if (!len) return -1;
        if (is_cond_begin(w)) depth++;
        else if (w >> 28 == 2) {
            if (nyb(w, 1) == 0) {
                if (!depth) return pc;
                depth--;
            } else if (!depth && else_ok) {
                return pc;
            }
        }
        pc += len;
    }
    return -1;
}

static int skip_loop(const Cheat *c, int pc) {
    int depth = 0;
    while (pc < c->n) {
        const char *why;
        int len = insn_len(c->code + pc, c->n - pc, &why);
        uint32_t w = c->code[pc];
        if (!len) return -1;
        if (w >> 28 == 3) {
            if (nyb(w, 1) == 0) depth++;
            else if (!depth) return pc;
            else depth--;
        }
        pc += len;
    }
    return -1;
}

#define FAIL(...) do { err = 1; snprintf(msg, sizeof msg, __VA_ARGS__); goto done; } while (0)

static void run_cheat(Cheat *c, int cheat_idx, const CheatHost *h) {
    Vm v;
    memset(&v, 0, sizeof v);
    v.c = c, v.cheat_idx = cheat_idx, v.h = h;
    for (int i = 0; i < 16; i++) v.lstart[i] = -1;
    int pc = 0, depth = 0, steps = 0, err = 0;
    char msg[160] = "";

    while (pc < c->n) {
        if (++steps > CV_STEPS) FAIL("ran more than %d instructions in a frame", CV_STEPS);
        const char *why;
        int len = insn_len(c->code + pc, c->n - pc, &why);
        const uint32_t *p = c->code + pc;
        uint32_t w = p[0], w1 = len > 1 ? p[1] : 0, w2 = len > 2 ? p[2] : 0, w3 = len > 3 ? p[3] : 0;
        int t = nyb(w, 1), at = pc;
        uint64_t base = 0, a, x;
        pc += len;
        switch (w >> 28) {
        case 0x0:
            if (!vm_base(&v, nyb(w, 2), &base)) FAIL("word %d: unmapped region", at);
            a = base + v.r[nyb(w, 3)] + addr_hi(w, w1);
            x = t == 8 ? ((uint64_t)w2 << 32 | w3) : w2;
            if (!vm_write(&v, a, t, x)) FAIL("word %d: write blocked at %llx", at, (unsigned long long)a);
            break;
        case 0x1: {
            if (!vm_base(&v, nyb(w, 2), &base)) FAIL("word %d: unmapped region", at);
            a = base + (nyb(w, 4) == 1 ? v.r[nyb(w, 5)] : 0) + addr_hi(w, w1);
            if (!vm_read(&v, a, t, &x)) FAIL("word %d: read failed at %llx", at, (unsigned long long)a);
            uint64_t val = t == 8 ? ((uint64_t)w2 << 32 | w3) : w2;
            if (compare(nyb(w, 3), x, val & wmask(t))) depth++;
            else {
                int e = skip_block(c, pc, true);
                if (e < 0) goto done;
                pc = e + 1;
                if (nyb(c->code[e], 1) == 1) depth++;
            }
            break;
        }
        case 0x2:
            if (nyb(w, 1) == 0) { if (depth) depth--; }
            else if (depth) {
                int e = skip_block(c, pc, false);
                if (e < 0) goto done;
                pc = e + 1, depth--;
            }
            break;
        case 0x3:
            if (t == 0) {
                int r = nyb(w, 3);
                if (!w1) {
                    int e = skip_loop(c, pc);
                    if (e < 0) goto done;
                    pc = e + 1;
                } else {
                    v.r[r] = 0, v.lstart[r] = pc, v.lcount[r] = w1;
                }
            } else {
                int r = nyb(w, 3);
                if (v.lstart[r] >= 0 && ++v.r[r] < v.lcount[r]) pc = v.lstart[r];
            }
            break;
        case 0x4: v.r[nyb(w, 3)] = (uint64_t)w1 << 32 | w2; break;
        case 0x5: {
            int mode = nyb(w, 4), rd = nyb(w, 3);
            if (mode == 0 || mode == 3) {
                if (!vm_base(&v, nyb(w, 2), &base)) FAIL("word %d: unmapped region", at);
                a = base + (mode == 3 ? v.r[nyb(w, 5)] : 0) + addr_hi(w, w1);
            } else {
                a = v.r[mode == 1 ? rd : nyb(w, 5)] + addr_hi(w, w1);
            }
            if (!vm_read(&v, a, t, &x)) FAIL("word %d: read failed at %llx", at, (unsigned long long)a);
            v.r[rd] = x;
            break;
        }
        case 0x6: {
            int rb = nyb(w, 3);
            a = v.r[rb] + (nyb(w, 5) ? v.r[nyb(w, 6)] : 0);
            x = (uint64_t)w1 << 32 | w2;
            if (!vm_write(&v, a, t, x)) FAIL("word %d: write blocked at %llx", at, (unsigned long long)a);
            if (nyb(w, 4)) v.r[rb] += (uint64_t)t;
            break;
        }
        case 0x7: v.r[nyb(w, 3)] = arith(t, nyb(w, 4), v.r[nyb(w, 3)], w1); break;
        case 0x8:
            if (((w & 0x0fffffff) & ~h->keys) == 0) depth++;
            else {
                int e = skip_block(c, pc, true);
                if (e < 0) goto done;
                pc = e + 1;
                if (nyb(c->code[e], 1) == 1) depth++;
            }
            break;
        case 0x9: {
            int op = nyb(w, 2), rd = nyb(w, 3), rs = nyb(w, 4);
            uint64_t rhs = nyb(w, 5) ? (t == 8 ? ((uint64_t)w1 << 32 | w2) : w1) : v.r[nyb(w, 6)];
            v.r[rd] = arith(t, op, v.r[rs], rhs);
            break;
        }
        case 0xa: {
            int rs = nyb(w, 2), rb = nyb(w, 3), o = nyb(w, 5), xr = nyb(w, 6);
            uint64_t fixed = ((uint64_t)nyb(w, 7) << 32) | w1;
            switch (o) {
            case 0: a = v.r[rb]; break;
            case 1: a = v.r[rb] + v.r[xr]; break;
            case 2: a = v.r[rb] + fixed; break;
            default:
                if (!vm_base(&v, xr, &base)) FAIL("word %d: unmapped region", at);
                a = o == 3 ? base + v.r[rb] : o == 4 ? base + fixed : base + fixed + v.r[rb];
            }
            if (!vm_write(&v, a, t, v.r[rs])) FAIL("word %d: write blocked at %llx", at, (unsigned long long)a);
            if (nyb(w, 4)) v.r[rb] += (uint64_t)t;
            break;
        }
        case 0xc:
            switch (w >> 24) {
            case 0xc0: {
                int tw = nyb(w, 2), cond = nyb(w, 3), rs = nyb(w, 4), xt = nyb(w, 5);
                uint64_t rhs = 0;
                bool ok = true;
                switch (xt) {
                case 0: case 1:
                    if (!vm_base(&v, nyb(w, 6), &base)) FAIL("word %d: unmapped region", at);
                    a = base + (xt == 0 ? addr_hi4(w, w1) : v.r[nyb(w, 7)]);
                    ok = vm_read(&v, a, tw, &rhs);
                    break;
                case 2: case 3:
                    a = v.r[nyb(w, 6)] + (xt == 2 ? addr_hi4(w, w1) : v.r[nyb(w, 7)]);
                    ok = vm_read(&v, a, tw, &rhs);
                    break;
                case 4: rhs = tw == 8 ? ((uint64_t)w1 << 32 | w2) : w1; break;
                default: rhs = v.r[nyb(w, 6)]; break;
                }
                if (!ok) FAIL("word %d: read failed at %llx", at, (unsigned long long)a);
                if (compare(cond, v.r[rs] & wmask(tw), rhs & wmask(tw))) depth++;
                else {
                    int e = skip_block(c, pc, true);
                    if (e < 0) goto done;
                    pc = e + 1;
                    if (nyb(c->code[e], 1) == 1) depth++;
                }
                break;
            }
            case 0xc1: {
                int d = nyb(w, 3), s = nyb(w, 5);
                switch (nyb(w, 6)) {
                case 0: v.r[d] = v.saved[s]; break;
                case 1: v.saved[d] = v.r[s]; break;
                case 2: v.saved[d] = 0; break;
                default: v.r[d] = 0;
                }
                break;
            }
            case 0xc2:
                for (int i = 0; i < 16; i++) {
                    if (!(w >> i & 1)) continue;
                    switch (nyb(w, 2)) {
                    case 0: v.r[i] = v.saved[i]; break;
                    case 1: v.saved[i] = v.r[i]; break;
                    case 2: v.saved[i] = 0; break;
                    default: v.r[i] = 0;
                    }
                }
                break;
            case 0xc3: {
                int sr = (int)(w >> 4 & 0xff), rr = nyb(w, 7);
                if (sr < CV_STATIC) v.r[rr] = g_sreg[sr];
                else if (sr - CV_STATIC < CV_STATIC) g_sreg[sr - CV_STATIC] = v.r[rr];
                break;
            }
            default: {
                uint64_t mask = (uint64_t)w1 << 32 | w2;
                bool held = (mask & ~h->keys) == 0 && mask, run;
                bool repeat = nyb(w, 2) != 0;
                uint8_t bit = (uint8_t)(1u << (at & 7));
                bool was = c->latch[at >> 3] & bit;
                run = held && (repeat || !was);
                if (held) c->latch[at >> 3] |= bit;
                else c->latch[at >> 3] &= (uint8_t)~bit;
                if (run) depth++;
                else {
                    int e = skip_block(c, pc, true);
                    if (e < 0) goto done;
                    pc = e + 1;
                    if (nyb(c->code[e], 1) == 1) depth++;
                }
            }
            }
            break;
        default:
            if ((w >> 20) == 0xfff) {
                int tw = nyb(w, 3), id = nyb(w, 4), xt = nyb(w, 5);
                bool ok = true;
                a = 0;
                switch (xt) {
                case 0: case 1:
                    if (!vm_base(&v, nyb(w, 6), &base)) FAIL("word %d: unmapped region", at);
                    a = base + (xt == 0 ? addr_hi4(w, w1) : v.r[nyb(w, 7)]);
                    ok = vm_read(&v, a, tw, &x);
                    break;
                case 2: case 3:
                    a = v.r[nyb(w, 6)] + (xt == 2 ? addr_hi4(w, w1) : v.r[nyb(w, 7)]);
                    ok = vm_read(&v, a, tw, &x);
                    break;
                default: x = v.r[nyb(w, 6)] & wmask(tw);
                }
                if (!ok) FAIL("word %d: read failed at %llx", at, (unsigned long long)a);
                if (c->logs < CV_LOGS) {
                    c->logs++;
                    LOG("[cheatvm] %s: log %d = %llx (%d bytes%s)\n", c->name, id, (unsigned long long)x, tw, xt == 4 ? ", reg" : "");
                }
            } else if (!c->pause_logged) {
                c->pause_logged = true;
                LOG("[cheatvm] %s: pause/resume ignored in native runtime\n", c->name);
            }
            break;
        }
    }

done:
    memcpy(c->last_r, v.r, sizeof c->last_r);
    if (err && !c->err_logged) {
        c->err_logged = true;
        LOG("[cheatvm] %s: %s: stopped for this frame\n", c->name, msg);
    }
}

void cheatvm_tick(const CheatHost *h) {
    // 1. Restore any entry that was toggled off
    for (int i = 0; i < g_n; i++) {
        if (atomic_exchange(&g_c[i].need_restore, false)) cheatvm_restore_entry(i, h);
    }
    // 2. Run master code + active entries
    for (int i = 0; i < g_n; i++) {
        Cheat *c = &g_c[i];
        if (c->usable && (c->master || atomic_load(&c->on))) run_cheat(c, i, h);
    }
}

uint64_t cheatvm_reg(int i, int r) {
    int k = i < 0 ? 0 : pub(i);
    return k < g_n && r >= 0 && r < 16 ? g_c[k].last_r[r] : 0;
}

// ---- Runtime file discovery, lifecycle & frame loop
#ifndef CHEATVM_TEST
static _Atomic bool g_loaded;
static _Atomic bool g_reload_pending;
static bool g_scanned;
static char g_folder[1024], g_bid[17], g_file[1200];

// This runtime supports one game version (TotK 1.4.3) and does not keep the NSO build id in memory; its build id
// is fixed (same fallback the reference fork uses for GAME_V_143).
static bool known_build_id(char *out, size_t cap) {
    if (rt_game_version() != GAME_V_143) return false;
    snprintf(out, cap, "277178b7dba1b6d4");
    return true;
}

static bool name_matches(const char *f, const char *bid) {
    return !strncasecmp(f, bid, 16) && !strcasecmp(f + 16, ".txt");
}

static char *read_cheat_file_in(const char *folder, const char *bid, char *out, size_t cap, size_t *len) {
    DIR *d = opendir(folder);
    if (!d) return NULL;
    char found[256] = "";
    struct dirent *e;
    while ((e = readdir(d)))
        if (name_matches(e->d_name, bid) && (!found[0] || strcmp(e->d_name, found) < 0))
            snprintf(found, sizeof found, "%s", e->d_name);
    closedir(d);
    if (!found[0]) return NULL;
    snprintf(out, cap, "%s/%s", folder, found);
    FILE *f = fopen(out, "rb");
    long sz = 0;
    if (f && !fseek(f, 0, SEEK_END)) sz = ftell(f), fseek(f, 0, SEEK_SET);
    if (!f || sz < 0 || sz > (2 << 20)) {
        if (f) fclose(f);
        return NULL;
    }
    char *buf = malloc((size_t)sz + 1);
    size_t got = buf ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (!buf) return NULL;
    buf[got] = 0;
    *len = got;
    return buf;
}

static void load_from_disk_locked(void) {
    g_scanned = true;
    const char *root = rt_data_root();
    snprintf(g_folder, sizeof g_folder, "%s/cheats", root ? root : ".");

    if (!known_build_id(g_bid, sizeof g_bid)) {
        g_bid[0] = 0;
        g_file[0] = 0;
        atomic_store(&g_loaded, false);
        return;
    }

    // HarmonyOS sandbox: only the app's own files dir (<data root>/cheats). Android /sdcard paths from the fork
    // are not reachable here; text/zip imports are copied into g_folder by the ArkTS panel.
    const char *dirs[] = {g_folder};
    char *buf = NULL;
    size_t len = 0;
    g_file[0] = 0;
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs && !buf; i++) {
        buf = read_cheat_file_in(dirs[i], g_bid, g_file, sizeof g_file, &len);
    }
    if (!buf) {
        cheatvm_unload();
        g_file[0] = 0;
        atomic_store(&g_loaded, false);
        LOG("[cheatvm] no %s.txt found in %s or auto-index folders\n", g_bid, g_folder);
        return;
    }
    int n = cheatvm_parse(buf, len);
    LOG("[cheatvm] loaded %d cheats from %s\n", n - cheatvm_has_master(), g_file);
    atomic_store(&g_loaded, true);
    free(buf);
}

static void ensure_loaded_locked(void) {
    if (!g_scanned) load_from_disk_locked();
}

void cheatvm_request_reload(void) {
    if (g_nmodules == 0) {
        CV_LOCK();
        load_from_disk_locked();
        CV_UNLOCK();
    } else {
        atomic_store(&g_reload_pending, true);
    }
}

RT_ON_RESET(cheatvm_reset) {
    CV_LOCK();
    for (int i = 0; i < g_n; i++) {
        atomic_store(&g_c[i].on, false);
        atomic_store(&g_c[i].need_restore, false);
        g_c[i].ntouched = 0;
        memset(g_c[i].latch, 0, sizeof g_c[i].latch);
    }
    g_norig = 0;
    g_nrwx = 0;
    g_scanned = false;
    atomic_store(&g_reload_pending, false);
    CV_UNLOCK();
}

bool cheatvm_loaded(void) {
    CV_LOCK();
    ensure_loaded_locked();
    bool r = atomic_load(&g_loaded);
    CV_UNLOCK();
    return r;
}

const char *cheatvm_folder(void) {
    CV_LOCK();
    ensure_loaded_locked();
    CV_UNLOCK();
    return g_folder;
}

const char *cheatvm_build_id(void) {
    CV_LOCK();
    ensure_loaded_locked();
    CV_UNLOCK();
    return g_bid;
}

const char *cheatvm_file(void) {
    CV_LOCK();
    ensure_loaded_locked();
    CV_UNLOCK();
    return g_file;
}

size_t cheatvm_collect_text(char *out, size_t cap) {
    if (!cap) return 0;
    size_t pos = 0;
    CV_LOCK();
    ensure_loaded_locked();
    for (int i = 0; i < g_n && pos + 2 < cap; i++) {
        int n = snprintf(out + pos, cap - pos, "%s %s ", g_c[i].section, g_c[i].name);
        if (n < 0 || (size_t)n >= cap - pos) break;
        pos += (size_t)n;
    }
    CV_UNLOCK();
    out[pos] = 0;
    return pos;
}
#else
bool cheatvm_loaded(void) { return g_n > 0; }
const char *cheatvm_folder(void) { return "."; }
const char *cheatvm_build_id(void) { return "277178b7dba1b6d4"; }
const char *cheatvm_file(void) { return ""; }
void cheatvm_request_reload(void) {}
size_t cheatvm_collect_text(char *out, size_t cap) { if (cap) out[0] = 0; return 0; }
#endif

int cheatvm_count(void) {
    CV_LOCK();
#ifndef CHEATVM_TEST
    ensure_loaded_locked();
#endif
    int n = g_n - (g_n && g_c[0].master);
    CV_UNLOCK();
    return n;
}

const char *cheatvm_name(int i) {
    CV_LOCK();
    const char *s = (i >= 0 && i < g_n - (g_n && g_c[0].master)) ? g_c[pub(i)].name : "";
    CV_UNLOCK();
    return s;
}

const char *cheatvm_section(int i) {
    CV_LOCK();
    const char *s = (i >= 0 && i < g_n - (g_n && g_c[0].master)) ? g_c[pub(i)].section : "";
    CV_UNLOCK();
    return s;
}

bool cheatvm_on(int i) {
    CV_LOCK();
    bool r = (i >= 0 && i < g_n - (g_n && g_c[0].master)) && atomic_load(&g_c[pub(i)].on);
    CV_UNLOCK();
    return r;
}

bool cheatvm_usable(int i, const char **why) {
    CV_LOCK();
    int cnt = g_n - (g_n && g_c[0].master);
    if (i < 0 || i >= cnt) {
        if (why) *why = "";
        CV_UNLOCK();
        return false;
    }
    if (why) *why = g_c[pub(i)].why;
    bool u = g_c[pub(i)].usable;
    CV_UNLOCK();
    return u;
}

void cheatvm_set(int i, bool on) {
    CV_LOCK();
    int cnt = g_n - (g_n && g_c[0].master);
    if (i < 0 || i >= cnt) { CV_UNLOCK(); return; }
    Cheat *c = &g_c[pub(i)];
    if ((on && !c->usable) || atomic_exchange(&c->on, on) == on) { CV_UNLOCK(); return; }
    if (on) {
        c->err_logged = false, c->pause_logged = false;
        atomic_store(&c->need_restore, false);
        memset(c->latch, 0, sizeof c->latch);
    } else if (c->ntouched > 0) {
        atomic_store(&c->need_restore, true);
    }
    LOG("[cheatvm] %s %s\n", c->name, on ? "on" : "off");
    CV_UNLOCK();
}

void cheatvm_disable_all(void) {
    CV_LOCK();
    int cnt = g_n - (g_n && g_c[0].master);
    for (int i = 0; i < cnt; i++) {
        Cheat *c = &g_c[pub(i)];
        if (atomic_exchange(&c->on, false) && c->ntouched > 0) atomic_store(&c->need_restore, true);
    }
    LOG("[cheatvm] all cheats disabled\n");
    CV_UNLOCK();
}

int cheatvm_active_count(void) {
    CV_LOCK();
    int cnt = g_n - (g_n && g_c[0].master), active = 0;
    for (int i = 0; i < cnt; i++)
        if (atomic_load(&g_c[pub(i)].on)) active++;
    CV_UNLOCK();
    return active;
}

bool cheatvm_any_on(void) {
    CV_LOCK();
    bool any = false;
    for (int i = 0; i < g_n; i++) {
        if (g_c[i].usable && (g_c[i].master || atomic_load(&g_c[i].on) || atomic_load(&g_c[i].need_restore))) {
            any = true;
            break;
        }
    }
    CV_UNLOCK();
    return any;
}

#ifndef CHEATVM_TEST
extern uint64_t input_buttons_now(void);
int kernel_data_regions(uint64_t *addr, uint64_t *size, int max);

typedef struct { uint64_t lo, hi; bool wr; } Range;
static Range g_range[160];
static int g_nrange;

static bool range_ok(void *u, uint64_t a, uint64_t n, bool write) {
    (void)u;
    uint64_t e = a + n;
    for (int i = 0; i < g_nrange; i++)
        if (a >= g_range[i].lo && e <= g_range[i].hi && (!write || g_range[i].wr)) return true;
    return false;
}

void cheatvm_frame(void) {
    CV_LOCK();
    if (atomic_exchange(&g_reload_pending, false)) {
        for (int i = g_n - 1; i >= 0; i--)
            if (g_c[i].ntouched > 0) cheatvm_restore_entry(i, NULL);
        load_from_disk_locked();
    }
    bool run = false;
    for (int i = 0; i < g_n; i++) {
        if (g_c[i].usable && (g_c[i].master || atomic_load(&g_c[i].on) || atomic_load(&g_c[i].need_restore))) {
            run = true;
            break;
        }
    }
    if (!run) { CV_UNLOCK(); return; }

    g_nrange = 0;
    for (int i = 0; i < g_nmodules && g_nrange < 12; i++) {
        const Module *m = &g_modules[i];
        uint64_t data = m->base + m->data_off;
        g_range[g_nrange++] = (Range){m->base, m->base + m->size, false};
        if (data < m->base + m->size) g_range[g_nrange++] = (Range){data, m->base + m->size, true};
    }
    uint64_t heap = kernel_heap_size();
    if (heap) g_range[g_nrange++] = (Range){HEAP_BASE, HEAP_BASE + heap, true};
    uint64_t a[128], s[128];
    int n = kernel_data_regions(a, s, 128);
    for (int i = 0; i < n && g_nrange < (int)(sizeof g_range / sizeof *g_range); i++)
        if (a[i] >= GUEST_LO && s[i] <= GUEST_HI - a[i]) g_range[g_nrange++] = (Range){a[i], a[i] + s[i], true};

    uint64_t text_end = g_nmodules ? g_modules[0].base + g_modules[0].ro_off : 0;
    uint64_t ro_end = g_nmodules ? g_modules[0].base + g_modules[0].ro_off + g_modules[0].ro_size : 0;
    CheatHost h = {
        g_nmodules ? g_modules[0].base : 0,
        heap ? HEAP_BASE : 0,
        ALIAS_BASE,
        input_buttons_now(),
        text_end,
        ro_end,
        NULL,
        range_ok,
        NULL
    };
    cheatvm_tick(&h);
    CV_UNLOCK();
}
#endif
