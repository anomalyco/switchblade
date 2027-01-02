// Standalone headless C11 test for gui2_linux_gpu_render / gui2_linux_gpu_last_presented
// swapchain return semantics (no Vulkan ICD or libwgpu_native.a required).
//
// Compile & run:
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     -I"${WGPU_NATIVE_PREFIX:-$HOME/.local/wgpu-native}/include" \
//     tests/wgpu_present_linux_test.c libs/gui2/linux/wgpu_linux_draw.c -lm \
//     -o /tmp/wgpu_present_linux_test && /tmp/wgpu_present_linux_test
#define _GNU_SOURCE
#include "wgpu_linux_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t g_now_ns = 1000000uLL;
static uint64_t g_step_ns = 50000uLL;

int clock_gettime(clockid_t clk_id, struct timespec *tp) {
    (void)clk_id;
    tp->tv_sec = (time_t)(g_now_ns / 1000000000uLL);
    tp->tv_nsec = (long)(g_now_ns % 1000000000uLL);
    g_now_ns += g_step_ns;
    return 0;
}

static int g_tag_dev, g_tag_q, g_tag_surf, g_tag_tex, g_tag_view, g_tag_buf, g_tag_bg, g_tag_enc, g_tag_rp, g_tag_cb;
static WGPUSurfaceGetCurrentTextureStatus g_acq_status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
static bool g_acq_has_tex = true;
static WGPUStatus g_present_status = WGPUStatus_Success;
static bool g_cfg_ok = true;
static bool g_bufs_ok = true;
static bool g_atlas_ok = true;
static uint32_t g_cfg_calls = 0u;
static uint32_t g_present_calls = 0u;
static uint32_t g_tex_releases = 0u;

// ---- wgpu_linux.c / text / icon / thumb / shell stubs ----

WGPURenderPipeline sb_wgpu_make_pso(
    WGPUDevice dev, WGPUPipelineLayout pl, WGPUShaderModule sm,
    const char *vs, const char *fs, WGPUTextureFormat fmt, bool blend_premul
) {
    (void)dev; (void)pl; (void)sm; (void)vs; (void)fs; (void)fmt; (void)blend_premul;
    return NULL;
}
bool sb_wgpu_configure_targets(Gui2LinuxGpu *g) {
    g_cfg_calls++;
    if (!g_cfg_ok) return false;
    g->surface_configured = true;
    return true;
}
bool sb_wgpu_ensure_blur_targets(Gui2LinuxGpu *g, bool need_scroll, bool need_panel) {
    (void)g; (void)need_scroll; (void)need_panel; return false;
}
bool sb_wgpu_ensure_draw_buffers(Gui2LinuxGpu *g) { (void)g; return g_bufs_ok; }
bool sb_wgpu_ensure_atlases(Gui2LinuxGpu *g, uint32_t gd, uint32_t iw, uint32_t ih, bool *gn, bool *in) {
    (void)g; (void)gd; (void)iw; (void)ih;
    if (gn) *gn = false;
    if (in) *in = false;
    return g_atlas_ok;
}

uint32_t gui2_linux_text_shape_runs(
    Gui2LinuxText *t, const TextRun *r, uint32_t rn, const uint8_t *tb, uint64_t tl,
    bool ov, float sc, GlyphInst *og, uint32_t gs, uint32_t gc,
    ClipRect *oc, uint32_t *ioc, uint32_t cc, uint32_t fc, bool *dirty
) {
    (void)t; (void)r; (void)rn; (void)tb; (void)tl; (void)ov; (void)sc;
    (void)og; (void)gs; (void)gc; (void)oc; (void)ioc; (void)cc; (void)fc; (void)dirty;
    return 0u;
}
const uint8_t *gui2_linux_text_atlas_pixels(const Gui2LinuxText *t) { (void)t; return NULL; }
uint32_t sb_text_atlas_dim(const Gui2LinuxText *t) { (void)t; return 0u; }
uint32_t sb_text_atlas_take_dirty(Gui2LinuxText *t, bool full, SbAtlasRect out[SB_ATLAS_DIRTY_MAX]) {
    (void)t; (void)full; (void)out; return 0u;
}
Gui2LinuxIcon *gui2_linux_icon_create(void) { return NULL; }
uint32_t gui2_linux_icon_shape_runs(
    Gui2LinuxIcon *ic, const IconRun *r, uint32_t rn, const uint8_t *tb, uint64_t tl,
    bool ov, float sc, GlyphInst *oi, uint32_t is, uint32_t icap,
    ClipRect *oc, uint32_t *ioc, uint32_t cc, uint32_t fc, bool *dirty
) {
    (void)ic; (void)r; (void)rn; (void)tb; (void)tl; (void)ov; (void)sc;
    (void)oi; (void)is; (void)icap; (void)oc; (void)ioc; (void)cc; (void)fc; (void)dirty;
    return 0u;
}
const uint8_t *gui2_linux_icon_atlas_pixels(const Gui2LinuxIcon *ic) { (void)ic; return NULL; }
void sb_icon_atlas_size(const Gui2LinuxIcon *ic, uint32_t *w, uint32_t *h) {
    (void)ic; if (w) *w = 0u; if (h) *h = 0u;
}
uint32_t sb_icon_atlas_take_dirty(Gui2LinuxIcon *ic, bool full, SbAtlasRect out[SB_ATLAS_DIRTY_MAX]) {
    (void)ic; (void)full; (void)out; return 0u;
}
SbThumbCache *sb_thumb_create(const SbThumbOps *ops, bool sync_mode, size_t max_bytes) {
    (void)ops; (void)sync_mode; (void)max_bytes; return NULL;
}
void sb_thumb_destroy(SbThumbCache *tc) { (void)tc; }
void sb_thumb_sync(SbThumbCache *tc) { (void)tc; }
void sb_thumb_release_hidden(SbThumbCache *tc) { (void)tc; }
uint64_t sb_thumb_resolve(SbThumbCache *tc, uint64_t k, const uint8_t *sp, uint64_t sl,
                          uint64_t w, uint64_t h, uint64_t r, float sc) {
    (void)tc; (void)k; (void)sp; (void)sl; (void)w; (void)h; (void)r; (void)sc; return 0u;
}
uint64_t sb_thumb_evict(SbThumbCache *tc, const uint8_t *p, uint64_t pl) {
    (void)tc; (void)p; (void)pl; return 0u;
}
uint64_t blood_ui_post_event(uint64_t h, uint64_t k, uint64_t m, int64_t a, int64_t b) {
    (void)h; (void)k; (void)m; (void)a; (void)b; return 0u;
}

// ---- Minimal wgpu-native stubs ----

void wgpuSurfaceGetCurrentTexture(WGPUSurface s, WGPUSurfaceTexture *out) {
    (void)s;
    out->status = g_acq_status;
    out->texture = g_acq_has_tex ? (WGPUTexture)&g_tag_tex : NULL;
}
WGPUStatus wgpuSurfacePresent(WGPUSurface s) {
    (void)s;
    g_present_calls++;
    return g_present_status;
}
uint32_t wgpuTextureGetWidth(WGPUTexture t) { assert(t != NULL); return 64u; }
uint32_t wgpuTextureGetHeight(WGPUTexture t) { assert(t != NULL); return 64u; }
void wgpuTextureRelease(WGPUTexture t) { (void)t; g_tex_releases++; }
void wgpuTextureDestroy(WGPUTexture t) { (void)t; }
WGPUTextureView wgpuTextureCreateView(WGPUTexture t, const WGPUTextureViewDescriptor *d) {
    (void)t; (void)d; return NULL;
}
void wgpuTextureViewRelease(WGPUTextureView v) { (void)v; }
WGPUTexture wgpuDeviceCreateTexture(WGPUDevice d, const WGPUTextureDescriptor *td) {
    (void)d; (void)td; return NULL;
}
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice d, const WGPUBufferDescriptor *bd) {
    (void)d; (void)bd; return NULL;
}
void wgpuBufferDestroy(WGPUBuffer b) { (void)b; }
void wgpuBufferRelease(WGPUBuffer b) { (void)b; }
WGPUBindGroupLayout wgpuDeviceCreateBindGroupLayout(WGPUDevice d, const WGPUBindGroupLayoutDescriptor *ld) {
    (void)d; (void)ld; return NULL;
}
void wgpuBindGroupLayoutRelease(WGPUBindGroupLayout l) { (void)l; }
WGPUPipelineLayout wgpuDeviceCreatePipelineLayout(WGPUDevice d, const WGPUPipelineLayoutDescriptor *ld) {
    (void)d; (void)ld; return NULL;
}
void wgpuPipelineLayoutRelease(WGPUPipelineLayout l) { (void)l; }
void wgpuRenderPipelineRelease(WGPURenderPipeline p) { (void)p; }
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice d, const WGPUBindGroupDescriptor *bd) {
    (void)d; (void)bd; return NULL;
}
void wgpuBindGroupRelease(WGPUBindGroup bg) { (void)bg; }
WGPUBool wgpuDevicePoll(WGPUDevice d, WGPUBool wait, const WGPUSubmissionIndex *idx) {
    (void)d; (void)wait; (void)idx; return 1;
}
WGPUCommandEncoder wgpuDeviceCreateCommandEncoder(WGPUDevice d, const WGPUCommandEncoderDescriptor *ed) {
    (void)d; (void)ed; return (WGPUCommandEncoder)&g_tag_enc;
}
WGPURenderPassEncoder wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder e, const WGPURenderPassDescriptor *d) {
    (void)e; (void)d; return (WGPURenderPassEncoder)&g_tag_rp;
}
void wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder e, const WGPUTexelCopyTextureInfo *s,
                                            const WGPUTexelCopyTextureInfo *d, const WGPUExtent3D *sz) {
    (void)e; (void)s; (void)d; (void)sz;
}
WGPUCommandBuffer wgpuCommandEncoderFinish(WGPUCommandEncoder e, const WGPUCommandBufferDescriptor *d) {
    (void)e; (void)d; return (WGPUCommandBuffer)&g_tag_cb;
}
void wgpuCommandEncoderRelease(WGPUCommandEncoder e) { (void)e; }
void wgpuCommandBufferRelease(WGPUCommandBuffer cb) { (void)cb; }
void wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder rp, WGPURenderPipeline p) { (void)rp; (void)p; }
void wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder rp, uint32_t i, WGPUBindGroup bg, size_t n, const uint32_t *o) {
    (void)rp; (void)i; (void)bg; (void)n; (void)o;
}
void wgpuRenderPassEncoderDraw(WGPURenderPassEncoder rp, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) {
    (void)rp; (void)vc; (void)ic; (void)fv; (void)fi;
}
void wgpuRenderPassEncoderEnd(WGPURenderPassEncoder rp) { (void)rp; }
void wgpuRenderPassEncoderRelease(WGPURenderPassEncoder rp) { (void)rp; }
void wgpuQueueWriteBuffer(WGPUQueue q, WGPUBuffer b, uint64_t off, const void *d, size_t sz) {
    (void)q; (void)b; (void)off; (void)d; (void)sz;
}
void wgpuQueueWriteTexture(WGPUQueue q, const WGPUTexelCopyTextureInfo *dst, const void *d,
                           size_t sz, const WGPUTexelCopyBufferLayout *lay, const WGPUExtent3D *ext) {
    (void)q; (void)dst; (void)d; (void)sz; (void)lay; (void)ext;
}
void wgpuQueueSubmit(WGPUQueue q, size_t n, const WGPUCommandBuffer *cbs) { (void)q; (void)n; (void)cbs; }

static uint64_t render_empty(Gui2LinuxGpu *g) {
    g_cfg_calls = 0u;
    g_present_calls = 0u;
    g_tex_releases = 0u;
    return gui2_linux_gpu_render(g, NULL, 0, NULL, 0, NULL, 0, NULL, 0, NULL, 0,
                                 NULL, 0, NULL, 0, NULL, 0, false);
}

int main(void) {
    assert(!gui2_linux_gpu_last_presented(NULL));
    assert(gui2_linux_gpu_render(NULL, NULL, 0, NULL, 0, NULL, 0, NULL, 0, NULL, 0,
                                 NULL, 0, NULL, 0, NULL, 0, false) == 0u);

    Gui2LinuxGpu g;
    memset(&g, 0, sizeof(g));
    g.device = (WGPUDevice)&g_tag_dev;
    g.queue = (WGPUQueue)&g_tag_q;
    g.surface = (WGPUSurface)&g_tag_surf;
    g.target_tex = (WGPUTexture)&g_tag_tex;
    g.target_view = (WGPUTextureView)&g_tag_view;
    g.uni_buf = (WGPUBuffer)&g_tag_buf;
    g.main_bg = (WGPUBindGroup)&g_tag_bg;
    g.width_pt = 64u; g.height_pt = 64u; g.px_w = 64u; g.px_h = 64u;
    g.scale = 1.0f;
    g.surface_configured = true;

    // SuccessOptimal and SuccessSuboptimal with WGPUStatus_Success report presented,
    // even on a sub-microsecond frame where elapsed us == 0.
    g_step_ns = 0uLL;
    g_acq_status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
    g_acq_has_tex = true;
    g_present_status = WGPUStatus_Success;
    assert(render_empty(&g) == 0u);
    assert(g_present_calls == 1u && g_tex_releases == 1u && gui2_linux_gpu_last_presented(&g));

    g_step_ns = 50000uLL;
    g_acq_status = WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    assert(render_empty(&g) > 0u);
    assert(g_present_calls == 1u && gui2_linux_gpu_last_presented(&g));

    // Outdated / Lost / Timeout / Error / Occluded return non-zero elapsed us yet MUST NOT
    // report last_presented (and must clear a prior true). Outdated and Lost reconfigure.
    const WGPUSurfaceGetCurrentTextureStatus bad[] = {
        WGPUSurfaceGetCurrentTextureStatus_Outdated,
        WGPUSurfaceGetCurrentTextureStatus_Lost,
        WGPUSurfaceGetCurrentTextureStatus_Timeout,
        WGPUSurfaceGetCurrentTextureStatus_Error,
        (WGPUSurfaceGetCurrentTextureStatus)WGPUSurfaceGetCurrentTextureStatus_Occluded,
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        g.last_presented = true;
        g_acq_status = bad[i];
        g_acq_has_tex = false;
        assert(render_empty(&g) > 0u);
        assert(g_present_calls == 0u && !gui2_linux_gpu_last_presented(&g));
        bool recfg = (bad[i] == WGPUSurfaceGetCurrentTextureStatus_Outdated ||
                      bad[i] == WGPUSurfaceGetCurrentTextureStatus_Lost);
        assert(g_cfg_calls == (recfg ? 2u : 1u));
    }

    // SuccessOptimal with a NULL texture does not present or dereference it.
    g.last_presented = true;
    g_acq_status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal;
    g_acq_has_tex = false;
    assert(render_empty(&g) > 0u);
    assert(g_present_calls == 0u && !gui2_linux_gpu_last_presented(&g));

    // wgpuSurfacePresent returning WGPUStatus_Error must NOT report last_presented.
    g.last_presented = true;
    g_acq_has_tex = true;
    g_present_status = WGPUStatus_Error;
    assert(render_empty(&g) > 0u);
    assert(g_present_calls == 1u && g_tex_releases == 1u && !gui2_linux_gpu_last_presented(&g));
    g_present_status = WGPUStatus_Success;

    // Early setup failures return 0 and clear a prior last_presented.
    g.last_presented = true; g_cfg_ok = false;
    assert(render_empty(&g) == 0u && !gui2_linux_gpu_last_presented(&g));
    g_cfg_ok = true;

    g.last_presented = true; g_bufs_ok = false;
    assert(render_empty(&g) == 0u && !gui2_linux_gpu_last_presented(&g));
    g_bufs_ok = true;

    g.last_presented = true; g_atlas_ok = false;
    assert(render_empty(&g) == 0u && !gui2_linux_gpu_last_presented(&g));
    g_atlas_ok = true;

    // Headless and missing-surface renders never present to a swapchain.
    g.last_presented = true; g.headless = true;
    assert(render_empty(&g) > 0u && g_present_calls == 0u && !gui2_linux_gpu_last_presented(&g));
    g.headless = false;

    g.last_presented = true; g.surface = NULL;
    assert(render_empty(&g) > 0u && g_present_calls == 0u && !gui2_linux_gpu_last_presented(&g));

    printf("wgpu_present_linux_test: ok\n");
    return 0;
}
