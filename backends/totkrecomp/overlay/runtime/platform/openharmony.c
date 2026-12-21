// OpenHarmony (OHOS) host layer for TOTKDroid (runtime/platform.h), arm64, musl libc.
// Adapted from upstream runtime/platform/android.c (MIT): the guest window, page write tracking, signals and child
// processes are the same Linux/musl code; Android-only pieces (JNI: vibrate, keep-alive service, wifi/multicast locks,
// device stats, ADPF, driver dialog, logcat) are dropped or stubbed. Logs go to hilog (tag TOTKRecomp) through the
// same stdio pipe pump, and optionally to <data root>/totkrecomp.log.
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <hilog/log.h>
#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/ucontext.h>
#include <sys/wait.h>
#include <sys/ucontext.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>

#include "../input_bind.h"
#include "../paths.h"
#include "../platform.h"
#include "../rt.h"
#include "../../android/common/guest_window.h"
#include "ohos_opengtx.h"

uint64_t g_guest_lo;  // the window's start (rt.h GUEST_LO), set by plat_reserve_guest before main()

#define OH_LOG_DOMAIN 0xD004
#define OH_LOG_TAG "TOTKRecomp"

// ---- log file (Settings: log file; diagnostics): <data root>/totkrecomp.log
static pthread_mutex_t g_logf_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_logf;
static char g_early[64 << 10];
static size_t g_early_n;

static void log_keep(char *buf, size_t cap, size_t *n, const char *stamp, size_t sn, const char *line, size_t ln) {
    if (*n + sn + ln + 1 > cap) return;
    memcpy(buf + *n, stamp, sn);
    memcpy(buf + *n + sn, line, ln);
    *n += sn + ln;
    buf[(*n)++] = '\n';
}

static void log_file_line(const char *line) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    char stamp[24];
    int sn = snprintf(stamp, sizeof stamp, "%02d:%02d:%02d.%03ld ", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000);
    size_t ln = strlen(line);
    pthread_mutex_lock(&g_logf_lock);
    if (g_logf) {
        fprintf(g_logf, "%s%s\n", stamp, line);
        fflush(g_logf);
    } else if (!g_early_n && g_early[0] != 2) {
        log_keep(g_early, sizeof g_early, &g_early_n, stamp, (size_t)sn, line, ln);
    }
    pthread_mutex_unlock(&g_logf_lock);
}

// The log in a file as well (device.c / launcher.mm call android_log_file under __ANDROID__; kept for the same
// setting on OHOS): on/off switches <data root>/totkrecomp.log.
void android_log_file(bool on) {
    char root[1100];
    snprintf(root, sizeof root, "%s/totkrecomp.log", rt_data_root());
    pthread_mutex_lock(&g_logf_lock);
    if (!on) {
        if (g_logf) fclose(g_logf);
        g_logf = NULL;
    } else if (!g_logf) {
        bool fresh = access(root, F_OK) != 0;
        g_logf = fopen(root, "a");
        if (g_logf && fresh) {
            if (g_early_n) fwrite(g_early, 1, g_early_n, g_logf);
            g_early_n = 0;
            g_early[0] = 2;  // (marker: early buffer handed over)
        }
    }
    pthread_mutex_unlock(&g_logf_lock);
}

// ---- no-op device hooks the shared runtime still calls (Android JNI services do not exist here)
void plat_game_running(bool on) { (void)on; }
void plat_multicast_lock(bool on) { (void)on; }
void plat_wifi_lock(bool on) { (void)on; }
// ---- thread placement: render thread on the fastest core; guest game threads on the big/Prime cluster.
// Kirin 9050 is 9 cores / 16 threads; tiers come from sysfs cpu_capacity (old backend's ohos_sched.c lesson on
// Kirin 9030 Pro: unpinned critical threads migrate to little cores at 560-1000 MHz). Render (vk-render async
// translation) gets one fastest logical CPU + nice -20; guest game main/workers get the remaining >=60% capacity
// CPUs + nice -10. Audio/VI/watch helper threads call plat_thread_unpin() at start and return to all cores.
static pthread_mutex_t g_pin_lock = PTHREAD_MUTEX_INITIALIZER;
static cpu_set_t g_all_cores;
static _Atomic int g_all_cores_ready;
static _Atomic int g_pin_any;
static int g_render_cpu = -1;
static int g_big_cpus[64];
static int g_n_big;
static bool g_big_ready;
static _Atomic int g_guest_pin_logged;
static _Atomic int g_main_tid;
static _Atomic int g_render_tid;

static int ohos_cpu_capacity(int cpu) {
    char path[128], buf[32];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpu_capacity", cpu);
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
        f = fopen(path, "r");
    }
    if (!f) return -1;
    int v = -1;
    if (fgets(buf, sizeof buf, f)) v = atoi(buf);
    fclose(f);
    return v;
}

static int ohos_find_fastest_cpu(int *cap_out) {
    DIR *d = opendir("/sys/devices/system/cpu");
    if (!d) return -1;
    int best = -1, best_cap = -1;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "cpu", 3) != 0 || e->d_name[3] < '0' || e->d_name[3] > '9') continue;
        char *end = NULL;
        long cpu = strtol(e->d_name + 3, &end, 10);
        if (!end || *end || cpu < 0 || cpu > 1024) continue;
        int cap = ohos_cpu_capacity((int)cpu);
        if (cap > best_cap || (cap == best_cap && (int)cpu > best)) {
            best_cap = cap;
            best = (int)cpu;
        }
    }
    closedir(d);
    if (cap_out) *cap_out = best_cap;
    return best;
}

// Caller holds g_pin_lock. Full online CPU set, built from sysfs so it never captures a half-pinned parent mask.
static void ohos_init_all_cores_locked(void) {
    if (g_all_cores_ready) return;
    CPU_ZERO(&g_all_cores);
    int n = 0;
    for (int c = 0; c < 64; c++) {
        if (ohos_cpu_capacity(c) > 0) { CPU_SET(c, &g_all_cores); n++; }
    }
    if (!n) {
        cpu_set_t cur;
        CPU_ZERO(&cur);
        if (sched_getaffinity(0, sizeof cur, &cur) == 0) g_all_cores = cur;
    }
    atomic_store(&g_all_cores_ready, 1);
}

// Caller holds g_pin_lock. CPUs with >=60% of the fastest cpu_capacity (Kirin 9030 Pro tiers were 245 / 723 / 1024,
// so 60% keeps big + middle and excludes little). Sorted fastest first; falls back to all CPUs if sysfs is absent.
static void ohos_compute_big_locked(void) {
    if (g_big_ready) return;
    struct { int cpu, cap; } a[64];
    int n = 0;
    for (int c = 0; c < 64; c++) {
        int cap = ohos_cpu_capacity(c);
        if (cap > 0 && n < 64) { a[n].cpu = c; a[n].cap = cap; n++; }
    }
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (a[j].cap > a[i].cap || (a[j].cap == a[i].cap && a[j].cpu > a[i].cpu)) { a[j].cpu ^= a[i].cpu; a[i].cpu ^= a[j].cpu; a[j].cpu ^= a[i].cpu; int t = a[j].cap; a[j].cap = a[i].cap; a[i].cap = t; }
    int maxcap = n ? a[0].cap : 0;
    g_n_big = 0;
    for (int i = 0; i < n; i++)
        if (a[i].cap * 100 >= maxcap * 60) g_big_cpus[g_n_big++] = a[i].cpu;
    if (!g_n_big)
        for (int i = 0; i < n && i < 64; i++) g_big_cpus[g_n_big++] = a[i].cpu;
    g_big_ready = true;
}

void plat_thread_unpin(void) {
    if (!atomic_load(&g_pin_any) || !atomic_load(&g_all_cores_ready)) return;
    sched_setaffinity(0, sizeof g_all_cores, &g_all_cores);
}

void plat_render_thread_pin(void) {
    atomic_store(&g_render_tid, (int)gettid());
    const char *off = getenv("LARECOMP_OHOS_NO_PIN");
    if (off && atoi(off) != 0) return;
    int cpu = -1, cap = -1;
    const char *ce = getenv("LARECOMP_OHOS_RENDER_CORE");
    if (ce && *ce) {
        cpu = atoi(ce);
        cap = ohos_cpu_capacity(cpu);
    } else if (g_render_cpu >= 0) {
        cpu = g_render_cpu;
        cap = ohos_cpu_capacity(cpu);
    } else {
        cpu = ohos_find_fastest_cpu(&cap);
    }
    if (cpu < 0 || cpu > 1024) {
        LOG("[ohos-pin] no CPU capacity info; render thread unpinned\n");
        return;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    int r = sched_setaffinity(0, sizeof set, &set);
    // Nice -20 helps the single-threaded renderer when another task competes for the same Prime core (may be
    // denied on retail builds; harmless to try).
    errno = 0;
    int pr = setpriority(PRIO_PROCESS, 0, -20);
    if (r == 0) {
        pthread_mutex_lock(&g_pin_lock);
        ohos_init_all_cores_locked();
        g_render_cpu = cpu;
        atomic_store(&g_pin_any, 1);
        pthread_mutex_unlock(&g_pin_lock);
        LOG("[ohos-pin] vk-render pinned to cpu%d (capacity %d%s)\n", cpu, cap,
            pr == 0 ? ", nice -20" : "");
    } else {
        LOG("[ohos-pin] vk-render pin to cpu%d failed: %s\n", cpu, strerror(errno));
    }
}

// Called at the start of every guest thread (kernel.c thread_main), after plat_thread_unpin(). Pins the game's
// main thread and job workers to the big cluster, leaving the render thread's fastest core out when possible.
void plat_guest_thread_pin(void) {
    const char *off = getenv("LARECOMP_OHOS_GAME_PIN");
    if (off && atoi(off) == 0) return;
    pthread_mutex_lock(&g_pin_lock);
    ohos_init_all_cores_locked();
    ohos_compute_big_locked();
    cpu_set_t set, big;
    CPU_ZERO(&set);
    CPU_ZERO(&big);
    const char *me = getenv("LARECOMP_OHOS_GAME_CPUS");
    if (me && *me) {
        char buf[128];
        snprintf(buf, sizeof buf, "%s", me);
        for (char *p = buf, *s; *p;) {
            while (*p == ',' || *p == ' ') p++;
            if (!*p) break;
            long c = strtol(p, &s, 10);
            if (s == p) break;
            if (c >= 0 && c < 64) CPU_SET((int)c, &set);
            p = *s == ',' ? s + 1 : s;
        }
    } else {
        for (int i = 0; i < g_n_big; i++) {
            int c = g_big_cpus[i];
            if (g_render_cpu >= 0 && c == g_render_cpu && g_n_big > 1) continue;
            CPU_SET(c, &big);
        }
        set = big;
    }
    if (CPU_COUNT(&set) == 0) {
        for (int c = 0; c < 64; c++) if (ohos_cpu_capacity(c) > 0) CPU_SET(c, &set);
    }
    int r = CPU_COUNT(&set) ? sched_setaffinity(0, sizeof set, &set) : -1;
    int pr = setpriority(PRIO_PROCESS, 0, -10);
    if (r == 0) atomic_store(&g_pin_any, 1);
    if (atomic_exchange(&g_guest_pin_logged, 1) == 0) {
        char cpus[192] = {0};
        size_t n = 0;
        for (int c = 0; c < 64; c++)
            if (CPU_ISSET(c, &set) && n + 8 < sizeof cpus) n += (size_t)snprintf(cpus + n, sizeof cpus - n, "%s%d", n ? "," : "", c);
        LOG("[ohos-pin] guest threads on big CPUs [%s] (render cpu%d, affinity %s, nice -10 %s)%s\n", cpus,
            g_render_cpu, r == 0 ? "ok" : strerror(errno), pr == 0 ? "ok" : strerror(errno),
            getenv("LARECOMP_OHOS_GAME_CPUS") ? " [env mask]" : "");
    }
    pthread_mutex_unlock(&g_pin_lock);
}

// Maleoon / Huawei vendor defaults: upstream TOTKDroid keys its tile-GPU defaults on ARM Mali's PCI vendor ID
// (0x13B5). Huawei Maleoon reports 0x19E5, so it misses them even though it is a tile-based GPU too. These
// switches keep their normal semantics (upstream-tested on Mali); setenv(..., 0) lets env-dev*/user override.
void plat_ohos_gpu_defaults(unsigned vendor, const char *name) {
    static int done;
    if (done) return;
    done = 1;
    if (vendor != 0x19E5 && !(name && strstr(name, "Maleoon"))) return;
    const char *to = getenv("LARECOMP_OHOS_TILER_OPTS");
    if (to && atoi(to) == 0) {
        LOG("[ohos-gpu] tiler defaults disabled by LARECOMP_OHOS_TILER_OPTS=0\n");
        return;
    }
    static const char *const defaults[][2] = {
        {"LARECOMP_DYN_GPU_TIME", "1"},
        {"LARECOMP_DEPTH_NONE", "1"},
        {"LARECOMP_FS_ELIDE", "1"},
        {"LARECOMP_DETACH", "1"},
        {"LARECOMP_BARRIER_FRAG", "1"},
        {"LARECOMP_HOST_BARRIER", "1"},
        {"LARECOMP_BUILD_BUMP", "1"},
        {"LARECOMP_FEEDBACK_DEPTH_BREAK", "1"},
        {"LARECOMP_VK_PRESENT", "fifo"},
    };
    char applied[256] = {0};
    for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; i++) {
        bool preset = getenv(defaults[i][0]) != NULL;
        if (!preset) setenv(defaults[i][0], defaults[i][1], 0);
        if (i) strncat(applied, ",", sizeof applied - strlen(applied) - 1);
        strncat(applied, defaults[i][0] + 9, sizeof applied - strlen(applied) - 1);  // drop "LARECOMP_"
        if (preset) strncat(applied, "(env)", sizeof applied - strlen(applied) - 1);
    }
    LOG("[ohos-gpu] tiler defaults for %s (vendor 0x%x): %s\n", name ? name : "?", vendor, applied);
}
float plat_max_refresh_hz(void) {
    // Set by the ArkTS shell from display.getDefaultDisplaySync().supportedRefreshRates (screenMaxRefreshHz in
    // common/Device.ets -> botw.setDisplayMaxHz): 120 on a 120 Hz panel. framepace_120_ok() needs >= 110.
    const char *e = getenv("LARECOMP_DISPLAY_MAX_HZ");
    float hz = e && *e ? (float)atof(e) : 0;
    return hz > 0 ? hz : 0;
}

static void log_line(const char *line) {
    OH_LOG_Print(LOG_APP, LOG_INFO, OH_LOG_DOMAIN, OH_LOG_TAG, "%{public}s", line);
    log_file_line(line);
}

// ---- stdio -> hilog: the runtime logs with fprintf(stderr); a thread forwards the lines (same as android.c)
static void *log_pump(void *arg) {
    int fd = (int)(intptr_t)arg;
    char buf[4096];
    size_t n = 0;
    const char *path = getenv("LARECOMP_LOG_FILE");
    int out = path ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
    for (;;) {
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - n);
        if (r <= 0) break;
        if (out >= 0 && write(out, buf + n, (size_t)r) < 0) { close(out); out = -1; }
        n += (size_t)r;
        char *start = buf, *nl;
        while ((nl = memchr(start, '\n', (size_t)(buf + n - start)))) {
            *nl = 0;
            log_line(start);
            start = nl + 1;
        }
        n = (size_t)(buf + n - start);
        memmove(buf, start, n);
        if (n == sizeof buf - 1) {
            buf[n] = 0;
            log_line(buf);
            n = 0;
        }
    }
    return NULL;
}

static void log_to_hilog(void) {
    static bool done;
    if (done) return;
    done = true;
    int p[2];
    if (pipe(p) != 0) return;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    dup2(p[1], STDOUT_FILENO);
    dup2(p[1], STDERR_FILENO);
    close(p[1]);
    pthread_t t;
    if (pthread_create(&t, NULL, log_pump, (void *)(intptr_t)p[0]) == 0) pthread_detach(t);
}

// ---- guest address space
// Same as android.c: the window goes in a free hole of the process's address space (guest_window.c, /proc/self/maps).
bool plat_reserve_guest(uint64_t lo, uint64_t hi) {
    log_to_hilog();
    if (!g_guest_lo) {
        uint64_t base = gw_reserve(hi - lo, GW_ALIGN, GW_FLOOR, GW_VA_LIMIT);
        if (!base) {
            fprintf(stderr, "FATAL: no room for the guest window (%#llx bytes below 2^39)\n", (unsigned long long)(hi - lo));
            return false;
        }
        g_guest_lo = base;
        fprintf(stderr, "[ohos] guest window %#llx-%#llx\n", (unsigned long long)base, (unsigned long long)(base + hi - lo));
        plat_crash_handler_install();
        return true;
    }
    void *p = mmap((void *)(uintptr_t)lo, hi - lo, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (p != (void *)(uintptr_t)lo) { munmap(p, hi - lo); return false; }
    return true;
}

static uint64_t wt_lo, wt_hi;  // (page write tracking, below)
static uint8_t *wt_state;
static void wt_lock(void);
static void wt_unlock(void);

bool plat_reset_guest(uint64_t lo, uint64_t hi) {
    if (wt_state && lo < wt_hi && hi > wt_lo) {
        uint64_t a = lo < wt_lo ? wt_lo : lo, e = hi > wt_hi ? wt_hi : hi;
        wt_lock();
        memset(wt_state + ((a - wt_lo) >> 12), 0, (size_t)((e - a) >> 12));
        wt_unlock();
    }
    return mmap((void *)(uintptr_t)lo, hi - lo, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED,
                -1, 0) == (void *)(uintptr_t)lo;
}

void plat_commit(uint64_t addr, uint64_t size) { (void)addr; (void)size; }

// (TOTKDroid: madvise, not a fresh mmap; partial pages at the ends zeroed by hand; vamm placed chunks kept)
void plat_discard(uint64_t addr, uint64_t size) {
    extern bool vk_vamm_clear(uint64_t addr, uint64_t size);
    if (vk_vamm_clear(addr, size)) return;
    if (wt_state && size && addr < wt_hi && addr + size > wt_lo) {
        uint64_t a = (addr < wt_lo ? wt_lo : addr) & ~0xFFFull, e = addr + size > wt_hi ? wt_hi : addr + size;
        wt_lock();
        for (uint64_t p = (a - wt_lo) >> 12; p < (e - wt_lo + 0xFFF) >> 12; p++)
            if (wt_state[p] == 1) wt_state[p] = 0;
        wt_unlock();
    }
    uint64_t pg = (uint64_t)sysconf(_SC_PAGESIZE), lo = (addr + pg - 1) & ~(pg - 1), hi = (addr + size) & ~(pg - 1);
    if (lo >= hi) {
        memset((void *)(uintptr_t)addr, 0, size);
        return;
    }
    memset((void *)(uintptr_t)addr, 0, lo - addr);
    memset((void *)(uintptr_t)hi, 0, addr + size - hi);
    if (madvise((void *)(uintptr_t)lo, hi - lo, MADV_DONTNEED) != 0) memset((void *)(uintptr_t)lo, 0, hi - lo);
}
// ---- page write tracking (plat_written_pages): same mprotect/SIGSEGV scheme as android.c (see there for the why)
static uint64_t wt_frun = 256;
static uint64_t wt_n_runs, wt_n_run_pages;
static atomic_flag wt_spin = ATOMIC_FLAG_INIT;
static bool wt_broken;
static void wt_lock(void) { while (atomic_flag_test_and_set_explicit(&wt_spin, memory_order_acquire)) {} }
static void wt_unlock(void) { atomic_flag_clear_explicit(&wt_spin, memory_order_release); }

void plat_write_tracking_enable(uint64_t lo, uint64_t hi) {
    if (wt_state || getenv("LARECOMP_NO_WRITE_TRACKING")) return;
    lo &= ~0xFFFull;
    hi = (hi + 0xFFF) & ~0xFFFull;
    uint8_t *s = calloc((size_t)((hi - lo) >> 12), 1);
    if (!s) return;
    wt_lo = lo; wt_hi = hi;
    wt_state = s;
    {
        const char *e = getenv("LARECOMP_WT_FAULT_RUN_KB");
        long kb = e ? atol(e) : 1024;
        wt_frun = kb < 4 ? 1 : (uint64_t)kb >> 2;
    }
    fprintf(stderr, "[ohos] page write tracking on %#llx-%#llx (a fault reopens up to %llu KB each way)\n",
            (unsigned long long)lo, (unsigned long long)hi, (unsigned long long)wt_frun << 2);
}

static uint64_t wt_odd, wt_odd_addr;
static int wt_odd_repeats;
static volatile int wt_reopened;

static bool wt_reopen_all(void) {
    if (mprotect((void *)(uintptr_t)wt_lo, wt_hi - wt_lo, PROT_READ | PROT_WRITE)) return false;
    memset(wt_state, 0, (size_t)((wt_hi - wt_lo) >> 12));
    wt_reopened++;
    return true;
}

static bool wt_fault(uint64_t a) {
    if (!wt_state || a < wt_lo || a >= wt_hi) return false;
    uint64_t p = (a - wt_lo) >> 12, np = (wt_hi - wt_lo) >> 12;
    bool ours = false;
    wt_lock();
    if (wt_state[p] == 1) wt_odd_repeats = 0;
    else if (wt_odd_addr == a && ++wt_odd_repeats > 8) { wt_unlock(); return false; }
    else if (wt_odd_addr != a) wt_odd_addr = a, wt_odd_repeats = 0;
    if (wt_state[p] != 1) wt_odd++;
    if (wt_state[p] == 1) {
        uint64_t s = p, e = p + 1;
        while (s > 0 && p - s < wt_frun && wt_state[s - 1] == 1) s--;
        while (e < np && e - p <= wt_frun && wt_state[e] == 1) e++;
        for (uint64_t k = s; k < e; k++) wt_state[k] = 2;
        wt_n_runs++, wt_n_run_pages += e - s;
        if (mprotect((void *)(uintptr_t)(wt_lo + (s << 12)), (size_t)(e - s) << 12, PROT_READ | PROT_WRITE))
            ours = wt_reopen_all();
        else ours = true;
        wt_unlock();
        return ours;
    }
    for (uint64_t k = p; k < p + 2 && k < np; k++) {
        if (k != p && wt_state[k] != 1) continue;
        if (k == p && wt_state[k] == 0) {
            if (mprotect((void *)(uintptr_t)(wt_lo + (k << 12)), 4096, PROT_READ | PROT_WRITE)) {
                if (errno == ENOMEM && wt_reopen_all()) ours = true;
                break;
            }
            ours = true;
            continue;
        }
        wt_state[k] = 2;
        if (mprotect((void *)(uintptr_t)(wt_lo + (k << 12)), 4096, PROT_READ | PROT_WRITE)) {
            ours = wt_reopen_all();
            break;
        }
        ours = true;
    }
    wt_unlock();
    return ours;
}

static int plat_write_tracking_state(uint64_t a, uint64_t *odd) {
    *odd = wt_odd;
    if (!wt_state || a < wt_lo || a >= wt_hi) return -1;
    return wt_state[(a - wt_lo) >> 12];
}

void plat_write_prepare(uint64_t addr, uint64_t size) {
    rt_range_watch_open(addr, size);  // (a debugging watch's closed pages too)
    plat_write_mark(addr, size);
}
void plat_write_mark(uint64_t addr, uint64_t size) {
    if (!wt_state || !size || addr + size <= wt_lo || addr >= wt_hi) return;
    uint64_t a = addr < wt_lo ? wt_lo : addr, e = addr + size > wt_hi ? wt_hi : addr + size;
    uint64_t p0 = (a - wt_lo) >> 12, p1 = (e - wt_lo + 0xFFF) >> 12;
    wt_lock();
    for (uint64_t p = p0; p < p1;) {
        if (wt_state[p] != 1) { p++; continue; }
        uint64_t q = p;
        while (q < p1 && wt_state[q] == 1) wt_state[q++] = 2;
        mprotect((void *)(uintptr_t)(wt_lo + (p << 12)), (q - p) << 12, PROT_READ | PROT_WRITE);
        p = q;
    }
    wt_unlock();
}

int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {
    if (!wt_state || addr < wt_lo || addr + size > wt_hi) return -1;
    *page = 4096;
    {
        static int logged;
        if (wt_reopened != logged) {
            logged = wt_reopened;
            fprintf(stderr, "[ohos] page write tracking: out of memory mappings, the window reopened whole (%d)\n", logged);
        }
    }
    uint64_t p0 = (addr - wt_lo) >> 12, p1 = (addr + size - wt_lo + 0xFFF) >> 12;
    int n = 0;
    wt_lock();
    for (uint64_t p = p0; p < p1;) {
        if (wt_state[p] == 1) { p++; continue; }
        uint64_t q = p;
        for (; q < p1 && wt_state[q] != 1; q++) {
            if (n < max) pages[n] = wt_lo + (q << 12);
            n++;
        }
        if (!wt_broken) {
            for (uint64_t k = p; k < q; k++) wt_state[k] = 1;
            if (mprotect((void *)(uintptr_t)(wt_lo + (p << 12)), (q - p) << 12, PROT_READ)) {
                if (errno == ENOMEM && wt_reopen_all()) { wt_unlock(); return -1; }
                for (uint64_t k = p; k < q; k++) wt_state[k] = 0;
                mprotect((void *)(uintptr_t)(wt_lo + (p << 12)), (q - p) << 12, PROT_READ | PROT_WRITE);
                wt_broken = true;
                fprintf(stderr, "[ohos] page write tracking: mprotect failed (%d), no new pages tracked\n", errno);
            }
        }
        p = q;
    }
    wt_unlock();
    return n > max ? max : n;
}

int plat_protect(uint64_t addr, uint64_t size, int prot) {
    int p = prot == PLAT_PROT_NONE ? PROT_NONE : prot == PLAT_PROT_READ ? PROT_READ : PROT_READ | PROT_WRITE;
    return mprotect((void *)(uintptr_t)addr, size, p);
}

// ---- time
uint64_t plat_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

void plat_sleep_until_ns(uint64_t t) {
    struct timespec ts = {.tv_sec = (time_t)(t / 1000000000u), .tv_nsec = (long)(t % 1000000000u)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

void plat_thread_realtime(uint64_t period_ns) {
    (void)period_ns;
    setpriority(PRIO_PROCESS, (id_t)gettid(), -8);  // (fails quietly if not allowed)
}

// ---- SoC topology diagnostics (mirrors BOTWRecomp SoC doc §1.5 / §3 probe plan; offline, default on, read-only)
// Writes files/android/soc-topology.txt next to totkrecompandroid.ini: CPU implementer/part, per-cpu capacity and
// max/min frequency, big-core set chosen for pinning, render core and the calling thread's affinity mask. Lets the
// 540p/120Hz tuning round verify Kirin 9050 Pro's tier capacities without hdc shell.
static void ohos_cpu_list(const cpu_set_t *set, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    size_t n = 0;
    for (int c = 0; c < 64; c++) {
        if (!CPU_ISSET(c, set)) continue;
        n += (size_t)snprintf(out + n, cap - n, "%s%d", n ? "," : "", c);
        if (n >= cap) break;
    }
    if (!out[0]) snprintf(out, cap, "none");
}

static void ohos_soc_dump(void) {
    char caps_path[1024] = "cache/soc-topology.txt";
    const char *ini = getenv("LARECOMP_SETTINGS");
    if (ini && *ini) {
        const char *slash = strrchr(ini, '/');
        if (slash) {
            size_t dirn = (size_t)(slash - ini);
            if (dirn + 32 < sizeof caps_path) {
                memcpy(caps_path, ini, dirn);
                snprintf(caps_path + dirn, sizeof caps_path - dirn, "/soc-topology.txt");
            }
        }
    }
    const char *slash = strrchr(caps_path, '/');
    if (slash && slash != caps_path) {
        char dir[1024];
        size_t dirn = (size_t)(slash - caps_path);
        if (dirn < sizeof dir) { memcpy(dir, caps_path, dirn); dir[dirn] = 0; mkdir(dir, 0755); }
    } else {
        mkdir("cache", 0755);
    }
    char tmp[1060];
    snprintf(tmp, sizeof tmp, "%s.tmp", caps_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "TOTKSOC1\n");
    FILE *kf = fopen("/proc/version", "r");
    if (kf) {
        char line[512];
        if (fgets(line, sizeof line, kf)) fprintf(f, "kernel=%s", line);
        fclose(kf);
    }
    // CPU identity lines from /proc/cpuinfo (deduplicated: one block per core would repeat them).
    FILE *cf = fopen("/proc/cpuinfo", "r");
    if (cf) {
        char line[512], last_type[128] = "";
        while (fgets(line, sizeof line, cf)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (!strncmp(p, "Hardware", 8) || !strncmp(p, "Model", 5) || !strncmp(p, "CPU implementer", 15) ||
                !strncmp(p, "CPU part", 8) || !strncmp(p, "CPU architecture", 16)) {
                char *nl = strchr(p, '\n');
                if (nl) *nl = 0;
                if (strncmp(last_type, p, sizeof last_type - 1) != 0) {
                    snprintf(last_type, sizeof last_type, "%s", p);
                    fprintf(f, "cpuinfo=%s\n", p);
                }
            }
        }
        fclose(cf);
    }
    pthread_mutex_lock(&g_pin_lock);
    ohos_init_all_cores_locked();
    ohos_compute_big_locked();
    int ncpu = 0;
    for (int c = 0; c < 64; c++) {
        int cap = ohos_cpu_capacity(c);
        if (cap <= 0) continue;
        char fp[128], buf[64] = "";
        int maxf = -1, minf = -1;
        snprintf(fp, sizeof fp, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        FILE *pf = fopen(fp, "r");
        if (pf) { if (fgets(buf, sizeof buf, pf)) maxf = atoi(buf); fclose(pf); }
        snprintf(fp, sizeof fp, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_min_freq", c);
        pf = fopen(fp, "r");
        if (pf) { if (fgets(buf, sizeof buf, pf)) minf = atoi(buf); fclose(pf); }
        fprintf(f, "cpu%d capacity=%d max_freq_khz=%d min_freq_khz=%d\n", c, cap, maxf, minf);
        ncpu++;
    }
    char bigs[256] = "";
    for (int i = 0; i < g_n_big && i < 64; i++) {
        size_t n = strlen(bigs);
        snprintf(bigs + n, sizeof bigs - n, "%s%d", n ? "," : "", g_big_cpus[i]);
    }
    char alls[256] = "";
    ohos_cpu_list(&g_all_cores, alls, sizeof alls);
    cpu_set_t cur;
    CPU_ZERO(&cur);
    char mains[256] = "";
    if (sched_getaffinity(0, sizeof cur, &cur) == 0) ohos_cpu_list(&cur, mains, sizeof mains);
    int rcore = g_render_cpu;
    pthread_mutex_unlock(&g_pin_lock);
    fprintf(f, "cpu_count=%d\n", ncpu);
    fprintf(f, "big_cpus=%s\n", bigs[0] ? bigs : "none");
    fprintf(f, "fastest_cpu=%d\n", ohos_find_fastest_cpu(NULL));
    fprintf(f, "render_cpu=%d\n", rcore);
    fprintf(f, "all_cpus=%s\n", alls[0] ? alls : "none");
    fprintf(f, "main_affinity=%s\n", mains[0] ? mains : "none");
    fprintf(f, "time_ns=%llu\n", (unsigned long long)plat_now_ns());
    bool ok = fflush(f) == 0;
    if (fclose(f) != 0) ok = false;
    if (ok) {
        remove(caps_path);
        if (rename(tmp, caps_path) != 0) remove(tmp);
    } else {
        remove(tmp);
    }
    LOG("[ohos-soc] topology -> %s cpus=%d big=%s fastest=%d main_affinity=%s\n", caps_path, ncpu,
        bigs[0] ? bigs : "none", ohos_find_fastest_cpu(NULL), mains[0] ? mains : "none");
}

// ---- process
void plat_init(void) {
    log_to_hilog();
    atomic_store(&g_main_tid, (int)gettid());
    ohos_soc_dump();
}

// "The executable": a file in the app's data root (files/res/totkrecompohos) so runtime/paths.c finds shipped
// resources (fonts, icon, ...) next to it as on the desktop.
bool plat_exe_path(char *buf, size_t size) {
    const char *root = getenv("LARECOMP_DATA_ROOT");
    if (!root || !*root) return false;
    return (size_t)snprintf(buf, size, "%s/res/totkrecompohos", root) < size;
}

void plat_exec(char *const argv[]) { (void)argv; }  // (an app process can't replace itself: the caller reports it)

// ---- diagnostics (same as android.c; no Android driver dialog)
static __thread char fatal_message[1024];
void rt_fatal_message(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(fatal_message, sizeof fatal_message, format, args);
    va_end(args);
    fprintf(stderr, "FATAL: %s", fatal_message);
    rt_fatal_trace();
}

const char *plat_symbol(uint64_t pc, uint64_t *offset) {
    Dl_info di = {0};
    if (!dladdr((void *)(uintptr_t)pc, &di) || !di.dli_sname) return NULL;
    if (offset) *offset = pc - (uint64_t)(uintptr_t)di.dli_saddr;
    return di.dli_sname;
}

void plat_fatal_notice(void) {
    fflush(stderr);
    char message[1400];
    snprintf(message, sizeof message, "TOTKRecomp stopped because of an error.\n\n%s\n\n"
             "Please include a screenshot of this message in your bug report.\nMore details: hilog, tag TOTKRecomp.",
             fatal_message[0] ? fatal_message : "The runtime encountered a fatal error.");
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "TOTKRecomp", message, NULL);
}

const char *rt_host_fn_name(uint64_t pc, uint64_t *offset);  // runtime/dispatch.c

typedef struct { void **pcs; int n, max; } Trace;
static _Unwind_Reason_Code trace_step(struct _Unwind_Context *ctx, void *arg) {
    Trace *t = arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && t->n < t->max) t->pcs[t->n++] = (void *)pc;
    return t->n < t->max ? _URC_NO_REASON : _URC_END_OF_STACK;
}

void plat_print_backtrace(void) {
    void *bt[64];
    Trace t = {bt, 0, 64};
    _Unwind_Backtrace(trace_step, &t);
    Dl_info self = {0};
    dladdr((void *)plat_print_backtrace, &self);
    for (int i = 0; i < t.n; i++) {
        uint64_t pc = (uint64_t)(uintptr_t)bt[i], off = 0;
        Dl_info di = {0};
        if (!dladdr(bt[i], &di)) di.dli_fname = NULL;
        bool ours = di.dli_fbase && di.dli_fbase == self.dli_fbase;
        const char *s = plat_symbol(pc, &off);
        if (!s && ours) s = rt_host_fn_name(pc, &off);
        const char *mod = di.dli_fname ? (strrchr(di.dli_fname, '/') ? strrchr(di.dli_fname, '/') + 1 : di.dli_fname) : "?";
        uint64_t moff = pc - (uint64_t)(uintptr_t)di.dli_fbase;
        if (s) fprintf(stderr, "  #%-2d %016llx %s+%llx (%s+%llx)\n", i, (unsigned long long)pc, s, (unsigned long long)off,
                       mod, (unsigned long long)moff);
        else fprintf(stderr, "  #%-2d %016llx %s+%llx\n", i, (unsigned long long)pc, mod, (unsigned long long)moff);
    }
}

// The game's code reading the null page (an address under 64 KB): the load answers zero and the code goes on.
// Same as android.c (aarch64 instruction decode; ucontext_t.uc_mcontext is the kernel sigcontext with _GNU_SOURCE).
static bool null_read(ucontext_t *uc, uint64_t fa, uint64_t pc) {
    static int off = -1;
    if (off < 0) off = getenv("LARECOMP_NO_NULL_READS") != NULL;
    if (off || fa >= 0x10000 || (pc & 3)) return false;
    bool game = pc >= GUEST_LO && pc < GUEST_HI;
    if (!game) {
        Dl_info di = {0};
        game = dladdr((void *)(uintptr_t)pc, &di) && di.dli_fname && strstr(di.dli_fname, "totkgame");
    }
    if (!game) return false;
    uint32_t in = *(const uint32_t *)(uintptr_t)pc;
    int rt = in & 31, rt2 = -1;
    if ((in & 0x3B000000u) == 0x39000000u) {
        int opc = (in >> 22) & 3, size = in >> 30;
        if (opc == 0 || (opc == 2 && size == 3)) return false;
    } else if ((in & 0x3B200C00u) == 0x38000000u || (in & 0x3B200C00u) == 0x38200800u) {
        int opc = (in >> 22) & 3, size = in >> 30;
        if (opc == 0 || (opc == 2 && size == 3)) return false;
    } else if ((in & 0x3BC00000u) == 0x29400000u) {
        rt2 = (in >> 10) & 31;
    } else return false;
    if (rt < 31) uc->uc_mcontext.regs[rt] = 0;
    if (rt2 >= 0 && rt2 < 31) uc->uc_mcontext.regs[rt2] = 0;
    uc->uc_mcontext.pc = pc + 4;
    static uint64_t seen[32];
    static int nseen;
    bool known = false;
    for (int i = 0; i < nseen && !known; i++) known = seen[i] == pc;
    if (!known && nseen < 32) {
        seen[nseen++] = pc;
        Dl_info di = {0};
        uint64_t mo = dladdr((void *)(uintptr_t)pc, &di) ? pc - (uint64_t)(uintptr_t)di.dli_fbase : pc;
        fprintf(stderr, "[ohos] the game's code read address %#llx: zero, and on (%s+%llx, lr %llx)\n",
                (unsigned long long)fa, game && pc >= GUEST_LO && pc < GUEST_HI ? "guest" : "botwgame.so",
                (unsigned long long)mo, (unsigned long long)uc->uc_mcontext.regs[30]);
    }
    return true;
}

static bool null_call_native(ucontext_t *uc, uint64_t pc) {
    static int off = -1;
    if (off < 0) off = getenv("LARECOMP_NO_NULL_CALLS") != NULL;
    uint64_t lr = uc->uc_mcontext.regs[30];
    if (off || pc >= 0x10000 || lr < GUEST_LO || lr >= GUEST_HI || (lr & 3)) return false;
    uc->uc_mcontext.regs[0] = 0;
    uc->uc_mcontext.pc = lr;
    static int n;
    if (n++ < 10) fprintf(stderr, "[ohos] the game's code called address %#llx: returned 0 (lr %llx)\n",
                          (unsigned long long)pc, (unsigned long long)lr);
    return true;
}

static void crash_handler(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = ctx;
    static volatile int depth;
    if (sig == SIGABRT && depth++ > 0) { signal(SIGABRT, SIG_DFL); abort(); }
    uint64_t fa = (uint64_t)(uintptr_t)si->si_addr;
    uint64_t pc = uc->uc_mcontext.pc, lr = uc->uc_mcontext.regs[30];
    if (sig == SIGSEGV && pc < 0x10000) {
        fprintf(stderr, "*** raw fault pc=%llx lr=%llx sp=%llx fp=%llx\n",
                (unsigned long long)pc, (unsigned long long)lr, (unsigned long long)uc->uc_mcontext.sp,
                (unsigned long long)uc->uc_mcontext.regs[29]);
        uint64_t fp = uc->uc_mcontext.regs[29];
        int nf = 0;
        while (fp >= 0x100000000ull && !(fp & 7) && nf < 24) {
            const uint64_t *fr = (const uint64_t *)(uintptr_t)fp;
            uint64_t next = fr[0], ret = fr[1];
            if (!ret) break;
            Dl_info di = {0};
            if (dladdr((void *)(uintptr_t)ret, &di) && di.dli_fname) {
                uint64_t off = ret - (uint64_t)(uintptr_t)di.dli_fbase;
                const char *bn = strrchr(di.dli_fname, '/');
                const char *s = plat_symbol(ret, NULL);
                fprintf(stderr, "*** fp[%d]=%s+%llx %s\n", nf, bn ? bn + 1 : di.dli_fname,
                        (unsigned long long)off, s ? s : "");
            } else {
                fprintf(stderr, "*** fp[%d]=%llx ?\n", nf, (unsigned long long)ret);
            }
            nf++;
            if (next <= fp) break;
            fp = next;
        }
    }
    int wnr = -1;
    {  // (the fault's ESR, when the kernel gives it: WnR, bit 6)
        extern int g_fault_wnr;
        struct _aarch64_ctx *h = (struct _aarch64_ctx *)(void *)uc->uc_mcontext.__reserved;
        for (int i = 0; i < 64 && h->magic && h->size; i++, h = (struct _aarch64_ctx *)((char *)h + h->size))
            if (h->magic == ESR_MAGIC) { wnr = (int)((((struct esr_context *)h)->esr >> 6) & 1); break; }
        g_fault_wnr = wnr;
    }
    uint64_t regs[32];  // (the registers at the fault, for the watches: native game code runs on the CPU)
    memcpy(regs, uc->uc_mcontext.regs, 31 * sizeof regs[0]);
    regs[31] = uc->uc_mcontext.sp;
    if (rt_fault_watch(fa, pc, wnr, regs)) return;
    {
        if (sig == SIGSEGV && pc < 0x10000 && null_call_native(uc, pc)) return;
        if (sig == SIGSEGV && wnr != 1 && null_read(uc, fa, pc)) return;
    }
    if (sig == SIGSEGV && wt_fault(fa)) return;
    if (sig == SIGSEGV) {
        extern int g_fault_wnr;
        uint64_t odd;
        int st = plat_write_tracking_state(fa, &odd);
        fprintf(stderr, "*** SIGSEGV code %d (%s), write %d, page tracking %d, odd write faults %llu\n", si->si_code,
                si->si_code == SEGV_ACCERR ? "no access" : si->si_code == SEGV_MAPERR ? "not mapped" : "other", g_fault_wnr,
                st, (unsigned long long)odd);
    }
    char what[32];
    snprintf(what, sizeof what, "signal %d", sig);
    if (pc >= GUEST_LO && pc < GUEST_HI) {
        extern Cpu *kernel_current_cpu(void);
        Cpu *c = kernel_current_cpu();
        if (c) {
            memcpy(c->x, uc->uc_mcontext.regs, 31 * sizeof c->x[0]);
            c->sp = uc->uc_mcontext.sp;
            c->pc = pc;
        }
    }
    rt_fault_report(what, fa, pc, lr);
}

void plat_crash_handler_install(void) {
    stack_t ss = {.ss_sp = malloc(1 << 20), .ss_size = 1 << 20};
    sigaltstack(&ss, NULL);
    struct sigaction sa = {0};
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
}

// ---- child processes (same as android.c; on the phone the sandbox normally refuses them: callers report failure)
extern char **environ;

PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, log_path ? log_path : "/dev/null",
                                     O_WRONLY | O_CREAT | (append_log ? O_APPEND : O_TRUNC), 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&at, 0);
    pid_t pid;
    int rc = posix_spawn(&pid, argv[0], &fa, &at, (char *const *)argv, environ);
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    return rc ? 0 : (PlatProc)pid;
}

void plat_proc_kill(PlatProc p) {
    kill(-(pid_t)p, SIGKILL);
    waitpid((pid_t)p, NULL, 0);
}

int plat_proc_wait(PlatProc p, bool block) {
    int st = 0;
    pid_t r = waitpid((pid_t)p, &st, block ? 0 : WNOHANG);
    if (r == 0) return -1;
    if (r < 0) return 255;
    return WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 255;
}

static int rm_entry(const char *path, const struct stat *sb, int flag, struct FTW *ftw) {
    (void)sb, (void)flag, (void)ftw;
    return remove(path);
}
bool plat_remove_tree(const char *dir) { return nftw(dir, rm_entry, 16, FTW_DEPTH | FTW_PHYS) == 0; }

void plat_terminate(void) {
    fflush(stderr);
    usleep(100000);
    _exit(0);
}
// ---- OHOS stubs for the mobile platform.h surface (stats/ADPF/vibration: not available yet; values read as unknown)
int __system_property_get(const char *name, char *value) {
    (void)name;
    if (value) value[0] = 0;
    return 0;
}

void plat_vibrate(int amplitude, int ms) { (void)amplitude; (void)ms; }

void plat_device_stats(PlatDeviceStats *out) {
    memset(out, 0, sizeof *out);
    out->batt_temp_c = -1;
    out->batt_pct = -1;
    out->thermal = -1;
    out->headroom = -1;
    // The performance overlay's memory row (perf_overlay.mm): this process's RSS and the system's MemAvailable.
    // Keep this cheap and fail-soft; battery/thermal hooks on OHOS are not wired yet and stay "--".
    FILE *f = fopen("/proc/self/statm", "r");
    if (f) {
        unsigned long size = 0, resident = 0;
        if (fscanf(f, "%lu %lu", &size, &resident) == 2) {
            long pg = sysconf(_SC_PAGESIZE);
            if (pg > 0) out->rss_mb = (uint32_t)((resident * (unsigned long)pg) / (1024 * 1024));
        }
        fclose(f);
    }
    f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[256];
        unsigned long kb = 0;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1) {
                out->avail_mb = (uint32_t)(kb / 1024);
                break;
            }
        }
        fclose(f);
    }
}

void plat_frame_work(uint64_t work_ns, uint64_t target_ns) { (void)work_ns; (void)target_ns; }
// Lightweight log-side performance summary (every 5 s) for hdc hilog capture; disable with LARECOMP_OHOS_PERF_LOG=0.
// The ArkTS overlay (perfStats) shows the same values live; this one survives in logs for comparing boots.
void plat_frame_work_gpu(uint64_t cpu_ns, uint64_t gpu_ns, uint64_t target_ns, uint64_t game_ns) {
    // Opt-in OpenGTX integration (default off: LARECOMP_OPENGTX only set when Settings opengtx=1).
    ohos_opengtx_tick(atomic_load(&g_main_tid), atomic_load(&g_render_tid));
    static int plog_on = -1;
    if (plog_on < 0) {
        const char *e = getenv("LARECOMP_OHOS_PERF_LOG");
        plog_on = !e || atoi(e) != 0;
    }
    if (!plog_on) return;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last_ns;
    static uint32_t frames;
    static double sum_cpu, sum_gpu, sum_game;
    uint64_t now = plat_now_ns();
    pthread_mutex_lock(&m);
    if (!last_ns) last_ns = now;
    frames++;
    sum_cpu += (double)cpu_ns;
    sum_gpu += (double)gpu_ns;
    sum_game += (double)game_ns;
    if (now - last_ns >= 5000000000ull) {
        extern double output_scale_dynamic_factor(void);
        extern bool vk_async_on(void);
        extern bool native_on(void);
        double secs = (double)(now - last_ns) / 1e9;
        double scale = 1.0;
        scale = output_scale_dynamic_factor();
        LOG("[ohos-perf] %.1f fps | cpu %.2f ms | gpu %.2f ms | game %.2f ms | target %.1f ms | res x%.2f | %s | %s | frames %u\n",
            (double)frames / secs, sum_cpu / frames / 1e6, sum_gpu / frames / 1e6, sum_game / frames / 1e6,
            (double)target_ns / 1e6, scale, vk_async_on() ? "async" : "sync",
            native_on() ? "native" : "static", frames);
        last_ns = now;
        frames = 0;
        sum_cpu = sum_gpu = sum_game = 0;
    }
    pthread_mutex_unlock(&m);
}
void plat_render_work(uint64_t work_ns, uint64_t target_ns) { (void)work_ns; (void)target_ns; }
void plat_adpf_stats(PlatAdpfStats *out) { memset(out, 0, sizeof *out); out->state = -1; }
void plat_gpu_clock_mhz(int *now_mhz, int *cap_mhz) { if (now_mhz) *now_mhz = 0; if (cap_mhz) *cap_mhz = 0; }
void plat_adpf_extra_threads(const int32_t *tids, int n) { (void)tids; (void)n; }
void plat_render_follow_clock(void) { }

// ---- TOTKRecompAndroid bits that do not apply on OHOS (no adrenotools driver loader)
void vk_android_load(void) {}
const char *vk_driver_rejected(void) { return ""; }  // (the driver system stood in for: none)
bool vk_driver_custom(void) { return false; }         // (a driver the user chose runs: never on OHOS for now)

// (hle/benchmark.c) app version string shown in the benchmark report; the ArkTS shell may set TOTKRECOMP_VERSION.
const char *launcher_app_version(void) {
    static char v[64];
    if (!v[0]) {
        const char *e = getenv("TOTKRECOMP_VERSION");
        snprintf(v, sizeof v, "%s", e && *e ? e : "0.1.0-ohos");
    }
    return v;
}

// ---- frame-rate helpers (upstream device.c's Android implementations; OHOS reads the panel rate reported by ArkTS,
// see totk_napi.cpp SetDisplayMaxHz -> LARECOMP_DISPLAY_MAX_HZ). ------------------------------------------------
static int between_for_ohos(float hz) { return hz > 110 ? 40 : hz > 80 ? 45 : hz > 50 ? 30 : 45; }

int vk_between_fps(void) {
    static int last = -1;
    float hz = plat_max_refresh_hz();
    int f = hz > 0 ? between_for_ohos(hz) : 45;
    if (f != last) {
        last = f;
        fprintf(stderr, "[vk] Frame rate 40 / 45: %d fps (panel max %.0f Hz via LARECOMP_DISPLAY_MAX_HZ)\n", f, hz);
    }
    return f;
}

int vk_between_target(void) {
    static int fps;
    if (!fps) {
        float hz = plat_max_refresh_hz();
        fps = hz > 0 ? between_for_ohos(hz) : -1;
        fprintf(stderr, "[vk] Frame rate 40 / 45: the screen offers up to %.0f Hz\n", hz);
    }
    return fps > 0 ? fps : vk_between_fps();
}

// Unlocked: the fastest refresh the screen offers, at most 120 and at least 60; LARECOMP_UNLOCKED_FPS overrides.
int vk_unlocked_fps(void) {
    static int fps;
    if (!fps) {
        const char *e = getenv("LARECOMP_UNLOCKED_FPS");
        float hz = e ? (float)atof(e) : plat_max_refresh_hz();
        fps = e ? (hz < 30 ? 30 : hz > 240 ? 240 : (int)(hz + 0.5f)) : hz > 119 ? 120 : hz > 60 ? (int)(hz + 0.5f) : 60;
        fprintf(stderr, "[vk] Frame rate Unlocked: up to %d fps (panel max %.0f Hz)\n", fps, hz);
    }
    return fps;
}
