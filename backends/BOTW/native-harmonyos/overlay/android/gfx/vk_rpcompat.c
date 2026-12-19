/* totk-ohos vk_rpcompat.c: classic render passes instead of VK_KHR_dynamic_rendering, ported from
   BOTWRecompAndroid (mamcjr) commit 6c357a1 "Maleoon: classic render passes on Automatic".
   Why: Huawei Maleoon (vendorID 0x19e5) breaks inside its vkCmdBeginRendering path -- the reference
   project's Maleoon 920C crashed in libmaleoon_v200.so vk_begin_rendering+0x54 15-20 ms after the first
   "a draw samples an attachment its own pass targets" (the game's scatter/fog blur chain), and the 910
   has no dynamic rendering at all. Our device is a Maleoon 955; its fog-block artifacts sit in exactly
   that feedback pattern. So on Huawei the whole renderer runs through classic VkRenderPass +
   VkFramebuffer here (what yuzu/Citra/Ryujinx do), while every other vendor keeps vkCmdBeginRendering.
   TOTK_VK_NO_DYNAMIC_RENDERING=1 forces classic everywhere, =0 forces dynamic rendering even on Huawei.
   Pipelines take a compatible render pass (vk_rp_compat: LOAD/STORE ops and GENERAL layouts, so every
   render pass built from the same formats and samples stays compatible with it). Framebuffers are cached
   by render pass + views + size; a view's framebuffers are dropped when the view dies (vk_rp_forget_view,
   from the same GPU-safe retirement that destroys the view) and the dropped ones are destroyed after a
   vkDeviceWaitIdle (vk_rp_collect, called from the present drain). */
#include "vk_int.h"
#include "vk_framegen.h"
#include <pthread.h>

static int g_classic = -1;   /* -1 uninitialised, 0 dynamic rendering, 1 classic render passes */

enum { FB_VIEWS = 9 };       /* 8 colours and a depth / stencil */
enum { RP_INIT_CAP = 1024 }; /* power of two, grows past 50% load */
enum { FB_MAX = 8192 };      /* power of two; swept whole past 75% load */

typedef struct {
    uint32_t ncolor;
    VkFormat color[8], ds;
    VkSampleCountFlagBits samples;
    uint32_t load[FB_VIEWS], store[FB_VIEWS], sload, sstore;   /* index 8: depth (VkAttachmentLoadOp / StoreOp) */
    VkImageLayout layout[FB_VIEWS];
    uint8_t depth, stencil;
} RpKey;

typedef struct { RpKey k; VkRenderPass rp; uint8_t used; } RpEnt;
static RpEnt *rps; static uint32_t rp_cap; static int nrps;

typedef struct { VkRenderPass rp; VkImageView v[FB_VIEWS]; uint32_t w, h; VkFramebuffer fb; uint8_t live; } FbEnt;
static FbEnt fbs[FB_MAX];
static int fb_live;
static struct { VkImageView v; uint32_t n; } vset[FB_MAX];
static VkFramebuffer *gone; static int ngone, capgone;   /* destroyed by vk_rp_collect after vkDeviceWaitIdle */

static pthread_mutex_t rp_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t mix64(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3ull; }

void vk_rp_init(void) {
    if (g_classic >= 0) return;
    const char *e = getenv("TOTK_VK_NO_DYNAMIC_RENDERING");
    g_classic = e && *e ? (atoi(e) != 0) : V.props.vendorID == 0x19e5;
    LOGV("render passes: %s%s", g_classic ? "classic VkRenderPass (no vkCmdBeginRendering)" : "dynamic rendering",
         !e && g_classic ? " (Huawei Maleoon automatic)" : e ? " (TOTK_VK_NO_DYNAMIC_RENDERING)" : "");
    if (g_classic && vk_fg_enabled()) LOGV("render passes: WARNING frame generation is on; its passes still begin through dynamic rendering");
}

int vk_rp_classic(void) { return g_classic == 1; }

static VkRenderPass make_rp(const RpKey *k) {
    VkAttachmentDescription a[FB_VIEWS];
    VkAttachmentReference cr[8], dr = {VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL};
    uint32_t n = 0;
    for (uint32_t i = 0; i < k->ncolor; i++) {
        cr[i] = (VkAttachmentReference){VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL};
        if (k->color[i] == VK_FORMAT_UNDEFINED) continue;
        a[n] = (VkAttachmentDescription){.format = k->color[i], .samples = k->samples, .loadOp = k->load[i], .storeOp = k->store[i],
                                         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                         .initialLayout = k->layout[i], .finalLayout = k->layout[i]};
        cr[i] = (VkAttachmentReference){n++, k->layout[i]};
    }
    if (k->ds != VK_FORMAT_UNDEFINED) {
        a[n] = (VkAttachmentDescription){.format = k->ds, .samples = k->samples,
                                         .loadOp = k->depth ? k->load[8] : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                         .storeOp = k->depth ? k->store[8] : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                         .stencilLoadOp = k->stencil ? k->sload : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                         .stencilStoreOp = k->stencil ? k->sstore : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                         .initialLayout = k->layout[8], .finalLayout = k->layout[8]};
        dr = (VkAttachmentReference){n++, k->layout[8]};
    }
    VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = k->ncolor,
                               .pColorAttachments = cr, .pDepthStencilAttachment = &dr};
    /* (a barrier inside the pass needs one: the attachments' writes reach fragment work after them, per region) */
    const VkPipelineStageFlags fb_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    VkSubpassDependency dep = {.srcSubpass = 0, .dstSubpass = 0, .srcStageMask = fb_stages, .dstStageMask = fb_stages,
                               .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                               .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                               .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT};
    VkRenderPassCreateInfo ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = n, .pAttachments = a,
                                 .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep};
    VkRenderPass rp = VK_NULL_HANDLE;
    if (vkCreateRenderPass(V.dev, &ci, NULL, &rp)) { LOGV("[rpcompat] render pass (%u colors, ds %d) failed", k->ncolor, (int)k->ds); return VK_NULL_HANDLE; }
    return rp;
}

static VkRenderPass rp_get(const RpKey *k) {   /* rp_mu held */
    if (!rp_cap) {
        rp_cap = RP_INIT_CAP;
        rps = calloc(rp_cap, sizeof *rps);
        if (!rps) DIE("[rpcompat] render pass table OOM");
    }
    uint32_t h = (uint32_t)0xcbf29ce484222325ull;
    for (size_t i = 0; i < sizeof *k; i += 4) { uint32_t w; memcpy(&w, (const char *)k + i, 4); h = (uint32_t)mix64(h, w); }
    uint32_t mask = rp_cap - 1u, s0 = h & mask, free_slot = ~0u;
    for (uint32_t i = 0; i < rp_cap; i++) {
        uint32_t s = (s0 + i) & mask;
        if (!rps[s].used) { free_slot = s; break; }
        if (!memcmp(&rps[s].k, k, sizeof *k)) return rps[s].rp;
    }
    if ((uint32_t)(nrps + 1) * 2 > rp_cap) {   /* grow, rehash */
        uint32_t ncap = rp_cap * 2; RpEnt *nt = calloc(ncap, sizeof *nt);
        if (!nt) DIE("[rpcompat] render pass table grow OOM");
        for (uint32_t i = 0; i < rp_cap; i++) {
            if (!rps[i].used) continue;
            uint32_t v = (uint32_t)0xcbf29ce484222325ull;
            for (size_t b = 0; b < sizeof(RpKey); b += 4) { uint32_t w; memcpy(&w, (const char *)&rps[i].k + b, 4); v = (uint32_t)mix64(v, w); }
            uint32_t s = v & (ncap - 1); while (nt[s].used) s = (s + 1) & (ncap - 1);
            nt[s] = rps[i];
        }
        free(rps); rps = nt; rp_cap = ncap;
        mask = ncap - 1; free_slot = ~0u;
        for (uint32_t i = 0; i < ncap && free_slot == ~0u; i++) if (!rps[(s0 + i) & mask].used) free_slot = (s0 + i) & mask;
        static int glog; if (glog++ < 4) LOGV("[rpcompat] render pass table grew to %u (%d passes)", rp_cap, nrps);
    }
    if (free_slot == ~0u) DIE("[rpcompat] render pass table full");
    VkRenderPass rp = make_rp(k);
    if (!rp) return VK_NULL_HANDLE;
    rps[free_slot].k = *k; rps[free_slot].rp = rp; rps[free_slot].used = 1; nrps++;
    return rp;
}

VkRenderPass vk_rp_compat(uint32_t ncolor, const VkFormat *colors, VkFormat depth, VkFormat stencil, VkSampleCountFlagBits samples) {
    if (!vk_rp_classic()) return VK_NULL_HANDLE;
    RpKey k; memset(&k, 0, sizeof k);
    k.ncolor = ncolor > 8 ? 8 : ncolor;
    for (uint32_t i = 0; i < k.ncolor; i++) k.color[i] = colors ? colors[i] : VK_FORMAT_UNDEFINED;
    k.ds = depth != VK_FORMAT_UNDEFINED ? depth : stencil;
    k.depth = depth != VK_FORMAT_UNDEFINED; k.stencil = stencil != VK_FORMAT_UNDEFINED;
    k.samples = samples ? samples : VK_SAMPLE_COUNT_1_BIT;
    for (int i = 0; i < FB_VIEWS; i++) { k.load[i] = VK_ATTACHMENT_LOAD_OP_LOAD; k.store[i] = VK_ATTACHMENT_STORE_OP_STORE; k.layout[i] = VK_IMAGE_LAYOUT_GENERAL; }
    k.sload = VK_ATTACHMENT_LOAD_OP_LOAD; k.sstore = VK_ATTACHMENT_STORE_OP_STORE;
    pthread_mutex_lock(&rp_mu);
    VkRenderPass rp = rp_get(&k);
    pthread_mutex_unlock(&rp_mu);
    return rp;
}

/* ---- framebuffers ---- */
static uint32_t vslot(VkImageView v) {
    uint32_t h = (uint32_t)(mix64(0xcbf29ce484222325ull, (uint64_t)(uintptr_t)v) >> 17);
    for (uint32_t i = 0; i < FB_MAX; i++) { uint32_t s = (h + i) & (FB_MAX - 1); if (vset[s].v == v || !vset[s].v) return s; }
    return ~0u;
}

static void fb_drop_late(VkFramebuffer fb) {
    if (ngone == capgone) { int nc = capgone ? capgone * 2 : 256; VkFramebuffer *ng = realloc(gone, (size_t)nc * sizeof *ng); if (!ng) return; gone = ng; capgone = nc; }
    gone[ngone++] = fb;
}

static VkFramebuffer fb_get(VkRenderPass rp, const VkImageView *v, uint32_t nv, uint32_t w, uint32_t h) {   /* rp_mu held */
    uint64_t hh = mix64(mix64(0xcbf29ce484222325ull, (uint64_t)(uintptr_t)rp), ((uint64_t)w << 32) | h);
    for (uint32_t i = 0; i < nv; i++) hh = mix64(hh, (uint64_t)(uintptr_t)v[i]);
    uint32_t s0 = (uint32_t)(hh >> 20), free_slot = ~0u;
    int used = 0;
    for (uint32_t i = 0; i < FB_MAX; i++) {
        FbEnt *e = &fbs[(s0 + i) & (FB_MAX - 1)];
        if (!e->rp) { if (free_slot == ~0u) free_slot = (s0 + i) & (FB_MAX - 1); continue; }
        used++;
        int same = e->rp == rp && e->w == w && e->h == h;
        for (uint32_t j = 0; same && j < nv; j++) same = e->v[j] == v[j];
        if (same) { for (uint32_t j = nv; j < FB_VIEWS && same; j++) same = e->v[j] == VK_NULL_HANDLE; }
        if (same) return e->fb;
    }
    if (used >= FB_MAX * 3 / 4) {   /* sweep whole: everything goes once the GPU is past it */
        for (int i = 0; i < FB_MAX; i++) if (fbs[i].rp) { fb_drop_late(fbs[i].fb); memset(&fbs[i], 0, sizeof fbs[i]); }
        memset(vset, 0, sizeof vset); fb_live = 0;
        free_slot = s0 & (FB_MAX - 1);
        LOGV("[rpcompat] framebuffer table full, queued %d drops for the next vk_rp_collect", ngone);
    }
    VkFramebufferCreateInfo ci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = nv,
                                  .pAttachments = v, .width = w, .height = h, .layers = 1};
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (vkCreateFramebuffer(V.dev, &ci, NULL, &fb)) { LOGV("[rpcompat] framebuffer %ux%u (%u views) failed", w, h, nv); return VK_NULL_HANDLE; }
    if (free_slot == ~0u) {   /* no empty slot: evict one in the way (it will be recreated on demand) */
        free_slot = s0 & (FB_MAX - 1);
        if (fbs[free_slot].rp) fb_drop_late(fbs[free_slot].fb);
        memset(&fbs[free_slot], 0, sizeof fbs[free_slot]);
    }
    FbEnt *e = &fbs[free_slot];
    e->rp = rp; e->w = w; e->h = h; e->fb = fb; e->live = 1;
    for (uint32_t i = 0; i < nv; i++) e->v[i] = v[i];
    for (uint32_t i = nv; i < FB_VIEWS; i++) e->v[i] = VK_NULL_HANDLE;
    fb_live++;
    for (uint32_t i = 0; i < nv; i++) { uint32_t s = vslot(v[i]); if (s != ~0u) { vset[s].v = v[i]; vset[s].n++; } }
    return fb;
}

/* A view is gone (the same retirement that destroys it; the GPU is already past its last use). */
void vk_rp_forget_view(VkImageView v) {
    if (!vk_rp_classic() || !v) return;
    pthread_mutex_lock(&rp_mu);
    uint32_t s = vslot(v);
    if (s != ~0u && vset[s].v == v && vset[s].n) {
        for (int i = 0; i < FB_MAX; i++) {
            FbEnt *e = &fbs[i];
            if (!e->rp || !e->live) continue;
            int has = 0;
            for (int j = 0; j < FB_VIEWS && !has; j++) has = e->v[j] == v;
            if (!has) continue;
            fb_drop_late(e->fb);
            for (int j = 0; j < FB_VIEWS; j++) {
                if (!e->v[j] || e->v[j] == v) continue;
                uint32_t o = vslot(e->v[j]);
                if (o != ~0u && vset[o].v == e->v[j] && vset[o].n) vset[o].n--;
            }
            memset(e, 0, sizeof *e);
            fb_live--;
        }
        vset[s].n = 0;   /* the slot stays taken so the other views' probes still run through it */
    }
    pthread_mutex_unlock(&rp_mu);
}

/* Called after vkDeviceWaitIdle (the present drain): every queued framebuffer is past the GPU now. */
void vk_rp_collect(void) {
    if (!ngone) return;
    pthread_mutex_lock(&rp_mu);
    for (int i = 0; i < ngone; i++) vkDestroyFramebuffer(V.dev, gone[i], NULL);
    ngone = 0;
    pthread_mutex_unlock(&rp_mu);
}

/* ---- begin / end. The mode is fixed for the whole run, so every begin has its matching end here. */
int vk_rp_begin(VkCommandBuffer cb, const VkRenderingInfo *ri, const VkFormat *colors, VkFormat ds_format, VkSampleCountFlagBits samples) {
    if (!vk_rp_classic()) { vkCmdBeginRendering(cb, ri); return 0; }
    RpKey k; memset(&k, 0, sizeof k);
    k.ncolor = ri->colorAttachmentCount > 8 ? 8 : ri->colorAttachmentCount;
    k.samples = samples ? samples : VK_SAMPLE_COUNT_1_BIT;
    VkImageView views[FB_VIEWS]; VkClearValue clears[FB_VIEWS];
    uint32_t nv = 0;
    for (uint32_t i = 0; i < k.ncolor; i++) {
        const VkRenderingAttachmentInfo *a = &ri->pColorAttachments[i];
        if (!a->imageView || !colors || colors[i] == VK_FORMAT_UNDEFINED) continue;   /* an unused slot */
        k.color[i] = colors[i];
        k.load[i] = a->loadOp; k.store[i] = a->storeOp; k.layout[i] = a->imageLayout;
        clears[nv] = a->clearValue; views[nv++] = a->imageView;
    }
    const VkRenderingAttachmentInfo *d = ri->pDepthAttachment && ri->pDepthAttachment->imageView ? ri->pDepthAttachment : NULL;
    const VkRenderingAttachmentInfo *st = ri->pStencilAttachment && ri->pStencilAttachment->imageView ? ri->pStencilAttachment : NULL;
    if ((d || st) && ds_format != VK_FORMAT_UNDEFINED) {
        const VkRenderingAttachmentInfo *a = d ? d : st;
        k.ds = ds_format; k.depth = d != NULL; k.stencil = st != NULL;
        if (d) { k.load[8] = d->loadOp; k.store[8] = d->storeOp; }
        if (st) { k.sload = st->loadOp; k.sstore = st->storeOp; }
        k.layout[8] = a->imageLayout;
        clears[nv] = a->clearValue;
        if (d && st) clears[nv].depthStencil.stencil = st->clearValue.depthStencil.stencil;
        views[nv++] = a->imageView;
    }
    uint32_t w = ri->renderArea.offset.x + ri->renderArea.extent.width, h = ri->renderArea.offset.y + ri->renderArea.extent.height;
    pthread_mutex_lock(&rp_mu);
    VkRenderPass rp = rp_get(&k);
    VkFramebuffer fb = rp ? fb_get(rp, views, nv, w, h) : VK_NULL_HANDLE;
    pthread_mutex_unlock(&rp_mu);
    if (!fb) DIE("[rpcompat] no framebuffer for a %ux%u pass (%u colors, ds %d): classic mode cannot fall back mid-frame", w, h, k.ncolor, (int)k.ds);
    VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
                                .renderArea = ri->renderArea, .clearValueCount = nv, .pClearValues = clears};
    vkCmdBeginRenderPass(cb, &bi, ri->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT
                         ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    return 1;
}

void vk_rp_end(VkCommandBuffer cb) {
    if (vk_rp_classic()) vkCmdEndRenderPass(cb); else vkCmdEndRendering(cb);
}
