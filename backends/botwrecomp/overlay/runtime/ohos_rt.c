// RT-P0: ray tracing policy, capability gate and status for the BOTW recomp OHOS runtime.
// No Vulkan calls live here; see ohos_rt_render.c for the capture/BLAS/TLAS/XEG RTAO implementation.
#include "ohos_rt.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LOG_RT(...) do { fprintf(stderr, "[rt] " __VA_ARGS__); fflush(stderr); } while (0)

static bool g_cfg_loaded;
static bool g_requested;
static int g_mode = OHOS_RT_MODE_OFF;
static int g_ao_strength = 70;
static int g_shadow_strength = 100;

static bool g_probed;
static bool g_hw_vk_rt;
static bool g_xeg_rt_any;
static bool g_xeg_shadow_ao;
static bool g_xeg_reflection;
static bool g_xeg_rtgi;

static bool g_effective;
static bool g_mask_ready;
static char g_status[160] = "off";
static char g_fail[160];

static bool ini_get(const char *ini, const char *key, char *out, size_t cap) {
    FILE *f = fopen(ini, "r");
    if (!f) return false;
    char line[512];
    size_t kl = strlen(key);
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '#' || *p == ';' || *p == '[') continue;
        if (strncasecmp(p, key, kl) != 0) continue;
        p += kl;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != '=' && *p != ':') continue;
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
        char *e = p + strlen(p);
        while (e > p && isspace((unsigned char)e[-1])) *--e = 0;
        snprintf(out, cap, "%s", p);
        found = true;
        break;
    }
    fclose(f);
    return found;
}

static bool truthy(const char *v) {
    if (!v) return false;
    return !strcasecmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes");
}

static void load_config(void) {
    if (g_cfg_loaded) return;
    g_cfg_loaded = true;
    char path[512];
    const char *root = getenv("LARECOMP_DATA_ROOT");
    if (root && *root) snprintf(path, sizeof path, "%s/botwrecomp_launcher.ini", root);
    else snprintf(path, sizeof path, "botwrecomp_launcher.ini");

    const char *env = getenv("BOTW_RAYTRACING");
    char v[64] = {0};
    if (env && *env) {
        g_requested = truthy(env);
    } else if (ini_get(path, "raytracing", v, sizeof v)) {
        g_requested = truthy(v);
    }
    if (ini_get(path, "rt_mode", v, sizeof v)) {
        if (!strcasecmp(v, "off") || !strcasecmp(v, "0")) g_mode = OHOS_RT_MODE_OFF;
        else if (!strcasecmp(v, "ao") || !strcasecmp(v, "rtao") || !strcasecmp(v, "rt_ao")) g_mode = OHOS_RT_MODE_AO;
    } else if (g_requested) {
        g_mode = OHOS_RT_MODE_AO;  // RT-P2a is AO-only; shadow/reflection arrive in later phases.
    }
    if (ini_get(path, "rt_ao_strength", v, sizeof v)) {
        int n = atoi(v);
        if (n >= 0 && n <= 100) g_ao_strength = n;
    }
    if (ini_get(path, "rt_shadow_strength", v, sizeof v)) {
        int n = atoi(v);
        if (n >= 0 && n <= 100) g_shadow_strength = n;
    }
    if (g_requested && g_mode == OHOS_RT_MODE_OFF) g_mode = OHOS_RT_MODE_AO;
    LOG_RT("config: requested=%d mode=%s ao_strength=%d%% shadow_strength=%d%% (%s)\n", g_requested ? 1 : 0,
           ohos_rt_mode_name(g_mode), g_ao_strength, g_shadow_strength, path);
}

bool ohos_rt_requested(void) {
    load_config();
    return g_requested;
}

int ohos_rt_mode_requested(void) {
    load_config();
    return g_requested ? g_mode : OHOS_RT_MODE_OFF;
}

const char *ohos_rt_mode_name(int mode) {
    switch (mode) {
    case OHOS_RT_MODE_AO: return "rtao";
    default: return "off";
    }
}

int ohos_rt_ao_strength(void) {
    load_config();
    return g_ao_strength;
}

int ohos_rt_shadow_strength(void) {
    load_config();
    return g_shadow_strength;
}

void ohos_rt_set_hw_support(bool vk_rt, bool xeg_rt_any, bool xeg_rt_shadow_ao, bool xeg_rt_reflection, bool xeg_rtgi) {
    g_probed = true;
    g_hw_vk_rt = vk_rt;
    g_xeg_rt_any = xeg_rt_any;
    g_xeg_shadow_ao = xeg_rt_shadow_ao;
    g_xeg_reflection = xeg_rt_reflection;
    g_xeg_rtgi = xeg_rtgi;
    LOG_RT("caps: vk_rt=%d xeg_rt=%d shadow_ao=%d reflection=%d rtgi=%d\n", vk_rt ? 1 : 0, xeg_rt_any ? 1 : 0,
           xeg_rt_shadow_ao ? 1 : 0, xeg_rt_reflection ? 1 : 0, xeg_rtgi ? 1 : 0);
}

bool ohos_rt_hw_supported(void) { return g_probed && g_hw_vk_rt && g_xeg_shadow_ao; }
bool ohos_rt_xeg_shadow_ao(void) { return g_probed && g_xeg_shadow_ao; }
bool ohos_rt_xeg_reflection(void) { return g_probed && g_xeg_reflection; }
bool ohos_rt_xeg_rtgi(void) { return g_probed && g_xeg_rtgi; }

// The renderer (ohos_rt_render.c) decides the real state: requested + hardware gate + successful init.
bool ohos_rt_effective(void) { return g_effective; }
bool ohos_rt_ao_available(void) { return g_effective && g_mask_ready; }
bool ohos_rt_mask_ready(void) { return g_effective && g_mask_ready; }

void ohos_rt_set_effective(bool on, const char *status) {
    if (on && g_fail[0]) on = false;  // a runtime failure is sticky for this session (safe fallback)
    g_effective = on;
    if (status && *status) {
        snprintf(g_status, sizeof g_status, "%s", status);
        if (!on) snprintf(g_fail, sizeof g_fail, "%s", status);
    }
    if (!on) g_mask_ready = false;
}

void ohos_rt_set_mask_ready(bool ready) { g_mask_ready = ready; }

static void rappend(char *out, size_t cap, size_t *off, const char *fmt, ...) {
    if (!out || !off || *off >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n > 0) *off += (size_t)n < cap - *off ? (size_t)n : cap - *off - 1;
}

void ohos_rt_append_report(char *out, size_t cap, size_t *off) {
    if (!out || !off) return;
    load_config();
    const char *rt_status = g_fail[0] ? g_fail : g_status;
    bool eff = g_effective && !g_fail[0];
    rappend(out, cap, off, "raytracing_requested=%d\n", g_requested ? 1 : 0);
    rappend(out, cap, off, "hw_rt_vk=%d\n", (g_probed && g_hw_vk_rt) ? 1 : 0);
    rappend(out, cap, off, "rt_supported=%d\n", ohos_rt_hw_supported() ? 1 : 0);
    rappend(out, cap, off, "rt_mode_requested=%s\n", ohos_rt_mode_name(g_mode));
    rappend(out, cap, off, "rt_ao_strength=%d\n", g_ao_strength);
    rappend(out, cap, off, "rt_shadow_strength=%d\n", g_shadow_strength);
    rappend(out, cap, off, "rt_xeg_rt_shadow_ao=%d\n", g_xeg_shadow_ao ? 1 : 0);
    rappend(out, cap, off, "rt_xeg_rt_reflection=%d\n", g_xeg_reflection ? 1 : 0);
    rappend(out, cap, off, "rt_xeg_rtgi=%d\n", g_xeg_rtgi ? 1 : 0);
    rappend(out, cap, off, "rt_effective=%d\n", eff ? 1 : 0);
    rappend(out, cap, off, "rt_status=%s\n", rt_status);
    rappend(out, cap, off, "rt_render_path=%s\n", eff ? "maxwell-capture/gbuffer -> blas/tlas -> xeg-rtao+rt-shadow -> post-composite" : "off");
}