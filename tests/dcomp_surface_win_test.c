// Standalone C23 regression test for Windows IDCompositionSurface (D3D11On12) presentation
// in libs/ui/win/{d3d12_win,shell_win}.c (issue #382: avoid flip-model DXGI swap chains on
// non-overlay floating panels so windowed G-SYNC does not swing display refresh rate).
//
// Zero visible windows (every HWND stays hidden; never calls ShowWindow/SetForegroundWindow),
// zero real input, zero clipboard, zero registry writes, zero network.
//
//   clang -std=c23 -O2 -Wall -Wextra -Werror -fms-runtime-lib=dll -fuse-ld=lld \
//     -D_CRT_SECURE_NO_WARNINGS -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE \
//     -DCOBJMACROS -DUI_WIN_TEST -Ilibs/ui/win -Ilibs/ui/mac \
//     tests/dcomp_surface_win_test.c libs/ui/win/d3d12_win.c libs/ui/win/text_win.c \
//     libs/ui/win/shell_win.c libs/ui/win/uia_win.c -o dcomp_surface_win_test.exe \
//     -ld3d12 -ldxgi -ldwrite -ldcomp -ldwmapi -limm32 -lole32 -loleaut32 -ldxguid -luser32 -lgdi32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include <windows.h>
#include <dxgidebug.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_win.h"
#include "dcomp_c.h"

// UI_WIN_TEST hooks exported by d3d12_win.c and shell_win.c.
enum {
    FAIL_NONE               = 0u,
    FAIL_SETUP              = 1u,
    FAIL_BEGIN_DRAW         = 2u,
    FAIL_END_DRAW           = 3u,
    FAIL_COMMIT             = 4u,
    FAIL_SET_CONTENT        = 5u,
    FAIL_BEGIN_DRAW_REMOVED = 6u,
    FAIL_CHECK_STATE        = 7u,
    FAIL_RESIZE             = 8u,
};

void     ui_gpu_test_set_dcomp_fail(uint32_t mode);
void     ui_gpu_test_set_capture_backbuffer(UiGpu *g, bool enable);
uint64_t ui_gpu_test_read_backbuffer(UiGpu *g, uint8_t *dst, uint64_t dst_cap);
bool     ui_gpu_test_backbuffer_from_swapchain(const UiGpu *g);
void     ui_gpu_test_set_capture_dcomp_surface(UiGpu *g, bool enable);
uint64_t ui_gpu_test_read_dcomp_surface(const UiGpu *g, uint8_t *dst, uint64_t dst_cap);
void     ui_gpu_test_dcomp_stats(
    const UiGpu *g,
    uint64_t *out_sc_creates, uint64_t *out_surf_presents, uint64_t *out_fallbacks,
    int32_t *out_off_x, int32_t *out_off_y, uint32_t *out_tex_w, uint32_t *out_tex_h
);
bool     ui_win_test_uses_dcomp_surface(uint64_t host);
bool     ui_win_test_has_swapchain(uint64_t host);
float    ui_win_test_window_opacity(uint64_t host);
void     ui_win_test_invalidate_next_dcomp_dev(void);
uint64_t ui_win_test_dcomp_rebuild_count(void);

static int g_failures = 0;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: (%s) ", __FILE__, __LINE__, #cond); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
        g_failures++; \
    } \
} while (0)

#define REQUIRE(cond, ...) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: (%s) ", __FILE__, __LINE__, #cond); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
        g_failures++; \
        return; \
    } \
} while (0)

static const wchar_t *k_cls = L"SbDCompSurfaceWinTest";
static bool g_cls_reg = false;

static HWND make_hidden_hwnd(int w, int h) {
    HINSTANCE hi = GetModuleHandleW(NULL);
    if (!g_cls_reg) {
        WNDCLASSW wc = {
            .lpfnWndProc = DefWindowProcW,
            .hInstance = hi,
            .lpszClassName = k_cls,
        };
        if (RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_cls_reg = true;
        }
    }
    HWND hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        k_cls, L"", WS_POPUP, 0, 0, w, h, NULL, NULL, hi, NULL
    );
    if (hwnd) {
        CHECK(!IsWindowVisible(hwnd), "test HWND must never be visible");
    }
    return hwnd;
}

typedef struct DCompHarness {
    HWND                     hwnd;
    BloodDCompDesktopDevice *desktop;
    BloodDCompDevice        *dev1;
    BloodDCompTarget        *target;
    BloodDCompVisual        *visual;
} DCompHarness;

static bool harness_init(DCompHarness *h, int w, int h_px, bool with_hwnd) {
    memset(h, 0, sizeof(*h));
    if (FAILED(DCompositionCreateDevice2(NULL, &DCOMP_IID_DesktopDevice, (void **)&h->desktop)) || !h->desktop) {
        return false;
    }
    if (FAILED(h->desktop->lpVtbl->QueryInterface(h->desktop, &DCOMP_IID_Device, (void **)&h->dev1)) || !h->dev1) {
        h->desktop->lpVtbl->Release(h->desktop);
        memset(h, 0, sizeof(*h));
        return false;
    }
    if (with_hwnd) {
        h->hwnd = make_hidden_hwnd(w, h_px);
        if (!h->hwnd ||
            FAILED(h->dev1->lpVtbl->CreateTargetForHwnd(h->dev1, h->hwnd, TRUE, &h->target)) || !h->target ||
            FAILED(h->dev1->lpVtbl->CreateVisual(h->dev1, &h->visual)) || !h->visual ||
            FAILED(h->target->lpVtbl->SetRoot(h->target, h->visual))) {
            if (h->visual) h->visual->lpVtbl->Release(h->visual);
            if (h->target) h->target->lpVtbl->Release(h->target);
            if (h->hwnd) DestroyWindow(h->hwnd);
            h->dev1->lpVtbl->Release(h->dev1);
            h->desktop->lpVtbl->Release(h->desktop);
            memset(h, 0, sizeof(*h));
            return false;
        }
    }
    return true;
}

static void harness_destroy(DCompHarness *h) {
    if (h->visual) (void)h->visual->lpVtbl->SetContent(h->visual, NULL);
    if (h->target) (void)h->target->lpVtbl->SetRoot(h->target, NULL);
    if (h->dev1) (void)h->dev1->lpVtbl->Commit(h->dev1);
    if (h->visual) h->visual->lpVtbl->Release(h->visual);
    if (h->target) h->target->lpVtbl->Release(h->target);
    if (h->dev1) h->dev1->lpVtbl->Release(h->dev1);
    if (h->desktop) h->desktop->lpVtbl->Release(h->desktop);
    if (h->hwnd) {
        CHECK(!IsWindowVisible(h->hwnd), "test HWND became visible");
        DestroyWindow(h->hwnd);
    }
    memset(h, 0, sizeof(*h));
}

// QuadInst.fill takes linear-premultiplied RGBA in f16.
static QuadInst make_quad_srgb(float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, float a) {
    QuadInst q;
    memset(&q, 0, sizeof(q));
    q.rect = (blood_f32x4){ x, y, w, h };
    q.fill = ui_f16x4(
        ui_win_srgb_to_lin(r) * a,
        ui_win_srgb_to_lin(g) * a,
        ui_win_srgb_to_lin(b) * a,
        a
    );
    return q;
}

static uint64_t render_quads(UiGpu *g, const QuadInst *qs, uint32_t n, uint64_t flags) {
    return ui_gpu_render(g, qs, n, NULL, 0u, NULL, 0u, NULL, 0uLL, NULL, 0u, NULL, 0u, NULL, 0u, 0.0f, flags);
}

static bool near_u8(uint8_t got, uint8_t want, int tol) {
    int d = (int)got - (int)want;
    return d >= -tol && d <= tol;
}

static void check_px(const char *tag, const uint8_t *buf, uint32_t w, uint32_t x, uint32_t y,
                     uint8_t wb, uint8_t wg, uint8_t wr, uint8_t wa, int tol) {
    const uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    CHECK(near_u8(p[0], wb, tol) && near_u8(p[1], wg, tol) && near_u8(p[2], wr, tol) && near_u8(p[3], wa, tol),
          "%s px(%u,%u): got BGRA=(%u,%u,%u,%u) want=(%u,%u,%u,%u) tol=%d",
          tag, x, y, p[0], p[1], p[2], p[3], wb, wg, wr, wa, tol);
}

static void check_all_premul(const char *tag, const uint8_t *buf, uint32_t w, uint32_t h) {
    uint64_t bad = 0uLL;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        const uint8_t *p = buf + i * 4u;
        if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) bad++;
    }
    CHECK(bad == 0uLL, "%s: %llu pixels violated premultiplied RGB <= A", tag, (unsigned long long)bad);
}

static void test_draw_alpha_offset_and_resize(bool prefer_warp, const char *label) {
    printf("  [%s] draw, premul alpha, atlas offset, empty, offscreen, resize...\n", label);
    DCompHarness h;
    REQUIRE(harness_init(&h, 257, 131, true), "%s: harness_init", label);

    UiWinSurface surf = {
        .kind = UI_WIN_SURFACE_DCOMP,
        .hwnd = h.hwnd,
        .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = true,
        .dcomp_device = h.desktop,
        .dcomp_visual = h.visual,
    };
    UiGpu *g = ui_gpu_create(&surf, 257u, 131u, 1.0f);
    REQUIRE(g != NULL, "%s: ui_gpu_create", label);
    CHECK(ui_gpu_uses_dcomp_surface(g), "%s: expected IDCompositionSurface active", label);
    CHECK(ui_gpu_swapchain(g) == NULL, "%s: expected NULL swapchain", label);
    CHECK(ui_gpu_swapchain_gen(g) == 0uLL, "%s: expected swapchain_gen == 0", label);
    CHECK(ui_gpu_frame_latency_handle(g) == NULL, "%s: expected NULL frame latency handle", label);

    ui_gpu_test_set_capture_backbuffer(g, true);
    ui_gpu_test_set_capture_dcomp_surface(g, true);

    // Frame 1: transparent bg + opaque red + opaque green + 50% white + 50% sRGB(200,100,50).
    QuadInst q1[4] = {
        make_quad_srgb(10.0f, 10.0f, 40.0f, 40.0f, 255u, 0u, 0u, 1.0f),
        make_quad_srgb(60.0f, 10.0f, 40.0f, 40.0f, 0u, 255u, 0u, 1.0f),
        make_quad_srgb(110.0f, 10.0f, 40.0f, 40.0f, 255u, 255u, 255u, 0.5f),
        make_quad_srgb(160.0f, 10.0f, 40.0f, 40.0f, 200u, 100u, 50u, 0.5f),
    };
    CHECK(render_quads(g, q1, 4u, 0uLL) > 0uLL, "%s: frame 1 render", label);

    uint64_t nbytes = 257uLL * 131uLL * 4uLL;
    uint8_t *bb = malloc((size_t)nbytes);
    uint8_t *sp = malloc((size_t)nbytes);
    REQUIRE(bb && sp, "alloc");
    CHECK(ui_gpu_test_read_backbuffer(g, bb, nbytes) == nbytes, "%s: read resolve bb f1", label);
    CHECK(!ui_gpu_test_backbuffer_from_swapchain(g), "%s: bb must come from resolve tex, not swapchain", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, nbytes) == nbytes, "%s: read dcomp surf f1", label);
    CHECK(memcmp(bb, sp, (size_t)nbytes) == 0, "%s: dcomp surface atlas region must match resolve tex byte-for-byte", label);
    check_all_premul(label, sp, 257u, 131u);
    check_px("f1-bg", sp, 257u, 4u, 4u, 0u, 0u, 0u, 0u, 0);
    check_px("f1-red", sp, 257u, 30u, 30u, 0u, 0u, 255u, 255u, 1);
    check_px("f1-green", sp, 257u, 80u, 30u, 0u, 255u, 0u, 255u, 1);
    // Gamma-premultiplied 50% white is ~128 (NOT linear-premultiplied sRGB ~188).
    check_px("f1-white50", sp, 257u, 130u, 30u, 128u, 128u, 128u, 128u, 3);
    // Gamma-premultiplied 50% sRGB(200,100,50) is BGRA ~(25, 50, 100, 128).
    check_px("f1-col50", sp, 257u, 180u, 30u, 25u, 50u, 100u, 128u, 4);

    uint64_t sc_c = 0, sp_c = 0, fb_c = 0;
    int32_t ox1 = 0, oy1 = 0, ox2 = 0, oy2 = 0;
    uint32_t tw1 = 0, th1 = 0, tw2 = 0, th2 = 0;
    ui_gpu_test_dcomp_stats(g, &sc_c, &sp_c, &fb_c, &ox1, &oy1, &tw1, &th1);
    CHECK(sc_c == 0uLL && sp_c == 1uLL && fb_c == 0uLL, "%s: stats f1 sc=%llu sp=%llu fb=%llu",
          label, (unsigned long long)sc_c, (unsigned long long)sp_c, (unsigned long long)fb_c);
    CHECK(tw1 >= 257u && th1 >= 131u, "%s: atlas size %ux%u", label, tw1, th1);

    // Frame 2: distinct color (opaque blue) — DComp rotates to a new atlas offset on small surfaces.
    QuadInst q2 = make_quad_srgb(10.0f, 10.0f, 40.0f, 40.0f, 0u, 0u, 255u, 1.0f);
    CHECK(render_quads(g, &q2, 1u, 0uLL) > 0uLL, "%s: frame 2 render", label);
    CHECK(ui_gpu_test_read_backbuffer(g, bb, nbytes) == nbytes, "%s: read bb f2", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, nbytes) == nbytes, "%s: read sp f2", label);
    CHECK(memcmp(bb, sp, (size_t)nbytes) == 0, "%s: f2 surface matches resolve tex at new offset", label);
    check_px("f2-blue", sp, 257u, 30u, 30u, 255u, 0u, 0u, 255u, 1);
    check_px("f2-cleared-old", sp, 257u, 80u, 30u, 0u, 0u, 0u, 0u, 0);
    ui_gpu_test_dcomp_stats(g, &sc_c, &sp_c, &fb_c, &ox2, &oy2, &tw2, &th2);
    printf("    atlas f1=%ux%u@(%d,%d) f2=%ux%u@(%d,%d)\n", tw1, th1, ox1, oy1, tw2, th2, ox2, oy2);
    CHECK(ox1 > 0 || oy1 > 0 || ox2 > 0 || oy2 > 0 || tw1 > 257u || th1 > 131u,
          "%s: expected DComp atlas padding/offset", label);

    // ui_gpu_read_pixels (screenshot path) still returns the scene target.
    CHECK(ui_gpu_read_pixels(g, NULL, 0uLL) == ((257uLL << 32) | 131uLL), "%s: dims query", label);
    CHECK(ui_gpu_read_pixels(g, bb, nbytes) == nbytes, "%s: read_pixels", label);
    check_px("f2-readpx-blue", bb, 257u, 30u, 30u, 255u, 0u, 0u, 255u, 1);

    // Frame 3: empty frame clears entire surface to transparent.
    CHECK(render_quads(g, NULL, 0u, 0uLL) > 0uLL, "%s: empty frame", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, nbytes) == nbytes, "%s: read empty sp", label);
    bool all_zero = true;
    for (uint64_t i = 0; i < nbytes; i++) {
        if (sp[i] != 0u) { all_zero = false; break; }
    }
    CHECK(all_zero, "%s: empty frame must be all transparent zero", label);

    // Frame 4: UI_PRESENT_OFFSCREEN must not touch IDCompositionSurface or create a swapchain.
    ui_gpu_test_dcomp_stats(g, &sc_c, &sp_c, &fb_c, NULL, NULL, NULL, NULL);
    uint64_t prev_sp = sp_c;
    QuadInst q_off = make_quad_srgb(0.0f, 0.0f, 50.0f, 50.0f, 255u, 0u, 255u, 1.0f);
    CHECK(render_quads(g, &q_off, 1u, UI_PRESENT_OFFSCREEN) > 0uLL, "%s: offscreen frame", label);
    ui_gpu_test_dcomp_stats(g, &sc_c, &sp_c, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sp_c == prev_sp && sc_c == 0uLL, "%s: offscreen must not present to surface", label);
    CHECK(ui_gpu_read_pixels(g, bb, nbytes) == nbytes, "%s: offscreen read_pixels", label);
    check_px("f4-off-magenta", bb, 257u, 20u, 20u, 255u, 0u, 255u, 255u, 1);
    free(bb);
    free(sp);

    // Resize & DPR sequence (including padded non-atlas sizes, fractional DPR, and 1x1).
    struct { uint32_t w, h; float scale; uint8_t r, g, b; } steps[] = {
        { 750u, 460u, 1.0f, 255u, 128u, 0u },
        { 400u, 250u, 1.5f, 0u, 200u, 255u },
        { 129u, 65u,  2.0f, 120u, 255u, 80u },
        { 1u,   1u,   1.0f, 255u, 0u, 0u },
        { 300u, 200u, 1.0f, 64u, 128u, 255u },
    };
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        CHECK(ui_gpu_resize(g, steps[i].w, steps[i].h, steps[i].scale), "%s: resize %zu", label, i);
        uint32_t pw = (uint32_t)lroundf((float)steps[i].w * steps[i].scale);
        uint32_t ph = (uint32_t)lroundf((float)steps[i].h * steps[i].scale);
        QuadInst qr = make_quad_srgb(0.0f, 0.0f, (float)steps[i].w, (float)steps[i].h,
                                     steps[i].r, steps[i].g, steps[i].b, 1.0f);
        CHECK(render_quads(g, &qr, 1u, 0uLL) > 0uLL, "%s: render after resize %zu", label, i);
        CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s: still surface after resize %zu", label, i);
        uint64_t sz = (uint64_t)pw * (uint64_t)ph * 4uLL;
        uint8_t *rbb = malloc((size_t)sz);
        uint8_t *rsp = malloc((size_t)sz);
        REQUIRE(rbb && rsp, "alloc resize");
        CHECK(ui_gpu_test_read_backbuffer(g, rbb, sz) == sz, "%s: resize %zu bb", label, i);
        CHECK(ui_gpu_test_read_dcomp_surface(g, rsp, sz) == sz, "%s: resize %zu sp", label, i);
        CHECK(memcmp(rbb, rsp, (size_t)sz) == 0, "%s: resize %zu exact match", label, i);
        if (pw >= 4u && ph >= 4u) {
            check_px("resize", rsp, pw, pw / 2u, ph / 2u, steps[i].b, steps[i].g, steps[i].r, 255u, 2);
        }
        free(rbb);
        free(rsp);
    }

    // Pipelined burst (12 frames > 3x RING_COUNT) with staging capture disabled so D3D12 and
    // D3D11On12 submissions overlap in flight on shared->queue without any implicit Map stall.
    ui_gpu_test_set_capture_backbuffer(g, false);
    ui_gpu_test_set_capture_dcomp_surface(g, false);
    for (uint32_t f = 0u; f < 12u; f++) {
        if (f == 11u) {
            ui_gpu_test_set_capture_backbuffer(g, true);
            ui_gpu_test_set_capture_dcomp_surface(g, true);
        }
        QuadInst qf = make_quad_srgb(0.0f, 0.0f, 300.0f, 200.0f,
                                     (uint8_t)(f * 20u), (uint8_t)(255u - f * 15u), (uint8_t)(f * 10u), 1.0f);
        CHECK(render_quads(g, &qf, 1u, 0uLL) > 0uLL, "%s: burst f%u", label, f);
    }
    {
        uint64_t sz = 300uLL * 200uLL * 4uLL;
        uint8_t *rbb = malloc((size_t)sz);
        uint8_t *rsp = malloc((size_t)sz);
        REQUIRE(rbb && rsp, "alloc burst");
        CHECK(ui_gpu_test_read_backbuffer(g, rbb, sz) == sz, "%s: burst bb", label);
        CHECK(ui_gpu_test_read_dcomp_surface(g, rsp, sz) == sz, "%s: burst sp", label);
        CHECK(memcmp(rbb, rsp, (size_t)sz) == 0, "%s: burst final frame exact match", label);
        check_px("burst-last", rsp, 300u, 150u, 100u, 110u, 90u, 220u, 255u, 2);
        free(rbb);
        free(rsp);
    }

    ui_gpu_test_dcomp_stats(g, &sc_c, &sp_c, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 0uLL && fb_c == 0uLL, "%s: zero swapchains across all draws/resizes (sc=%llu fb=%llu)",
          label, (unsigned long long)sc_c, (unsigned long long)fb_c);
    uint64_t dbg_errs = ui_gpu_debug_error_count(g);
    CHECK(dbg_errs == 0uLL, "%s: draw/resize d3d12 debug errors=%llu", label, (unsigned long long)dbg_errs);

    ui_gpu_destroy(g);
    harness_destroy(&h);
}

static void test_windowless_and_concurrent(bool prefer_warp, const char *label) {
    printf("  [%s] windowless (no HWND/visual) & 2 concurrent UiGpu surfaces...\n", label);
    DCompHarness h1, h2;
    REQUIRE(harness_init(&h1, 128, 96, false), "%s: h1", label);
    REQUIRE(harness_init(&h2, 160, 80, true), "%s: h2", label);

    UiWinSurface s1 = {
        .kind = UI_WIN_SURFACE_DCOMP, .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = true, .dcomp_device = h1.desktop,
    };
    UiWinSurface s2 = {
        .kind = UI_WIN_SURFACE_DCOMP, .hwnd = h2.hwnd, .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = true, .dcomp_device = h2.desktop, .dcomp_visual = h2.visual,
    };
    UiGpu *g1 = ui_gpu_create(&s1, 128u, 96u, 1.0f);
    UiGpu *g2 = ui_gpu_create(&s2, 160u, 80u, 1.0f);
    REQUIRE(g1 && g2, "%s: create g1/g2", label);
    ui_gpu_test_set_capture_dcomp_surface(g1, true);
    ui_gpu_test_set_capture_dcomp_surface(g2, true);

    QuadInst q1 = make_quad_srgb(0, 0, 128, 96, 255, 0, 0, 1.0f);
    QuadInst q2 = make_quad_srgb(0, 0, 160, 80, 0, 255, 0, 1.0f);
    for (int i = 0; i < 3; i++) {
        CHECK(render_quads(g1, &q1, 1u, 0uLL) > 0uLL, "%s: g1 f%d", label, i);
        CHECK(render_quads(g2, &q2, 1u, 0uLL) > 0uLL, "%s: g2 f%d", label, i);
    }
    uint8_t *p1 = malloc(128u * 96u * 4u);
    uint8_t *p2 = malloc(160u * 80u * 4u);
    REQUIRE(p1 && p2, "alloc");
    CHECK(ui_gpu_test_read_dcomp_surface(g1, p1, 128u * 96u * 4u) == 128u * 96u * 4u, "%s: r1", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g2, p2, 160u * 80u * 4u) == 160u * 80u * 4u, "%s: r2", label);
    check_px("g1", p1, 128u, 64u, 48u, 0u, 0u, 255u, 255u, 1);
    check_px("g2", p2, 160u, 80u, 40u, 0u, 255u, 0u, 255u, 1);
    CHECK(ui_gpu_uses_dcomp_surface(g1) && ui_gpu_swapchain(g1) == NULL, "%s: g1 surf", label);
    CHECK(ui_gpu_uses_dcomp_surface(g2) && ui_gpu_swapchain(g2) == NULL, "%s: g2 surf", label);
    free(p1);
    free(p2);

    CHECK(ui_gpu_debug_error_count(g1) == 0uLL, "%s: concurrent g1 debug errors", label);
    CHECK(ui_gpu_debug_error_count(g2) == 0uLL, "%s: concurrent g2 debug errors", label);
    ui_gpu_destroy(g1);
    ui_gpu_destroy(g2);
    harness_destroy(&h1);
    harness_destroy(&h2);
}

static void test_device_recovery_and_host_swap(bool prefer_warp, const char *label) {
    printf("  [%s] device-removed recovery & DComp host replacement...\n", label);
    DCompHarness h;
    REQUIRE(harness_init(&h, 192, 128, true), "%s: harness", label);
    UiWinSurface surf = {
        .kind = UI_WIN_SURFACE_DCOMP, .hwnd = h.hwnd, .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = true, .dcomp_device = h.desktop, .dcomp_visual = h.visual,
    };
    UiGpu *g = ui_gpu_create(&surf, 192u, 128u, 1.0f);
    REQUIRE(g != NULL, "%s: create", label);
    ui_gpu_test_set_capture_dcomp_surface(g, true);

    uint64_t sz = 192uLL * 128uLL * 4uLL;
    uint8_t *sp = malloc((size_t)sz);
    REQUIRE(sp != NULL, "alloc");

    QuadInst qr = make_quad_srgb(0, 0, 192, 128, 255, 0, 0, 1.0f);
    QuadInst qg = make_quad_srgb(0, 0, 192, 128, 0, 255, 0, 1.0f);
    QuadInst qb = make_quad_srgb(0, 0, 192, 128, 0, 0, 255, 1.0f);
    QuadInst qy = make_quad_srgb(0, 0, 192, 128, 255, 255, 0, 1.0f);

    CHECK(render_quads(g, &qr, 1u, 0uLL) > 0uLL, "%s: initial", label);
    // Explicit device recovery keeps IDCompositionSurface (no downgrade to swapchain).
    CHECK(ui_gpu_recover_device_removed(g), "%s: recover 1", label);
    CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s: stays on surface after recover 1", label);
    CHECK(render_quads(g, &qg, 1u, 0uLL) > 0uLL, "%s: post-recover 1", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, sz) == sz, "%s: read post-recover 1", label);
    check_px("rec1", sp, 192u, 96u, 64u, 0u, 255u, 0u, 255u, 1);

    // DXGI_ERROR_DEVICE_REMOVED from BeginDraw must trigger recovery, NOT permanent swapchain fallback.
    ui_gpu_test_set_dcomp_fail(FAIL_BEGIN_DRAW_REMOVED);
    CHECK(render_quads(g, &qb, 1u, 0uLL) == 0uLL, "%s: removed BeginDraw returns 0", label);
    uint64_t sc_c = 0, fb_c = 0;
    ui_gpu_test_dcomp_stats(g, &sc_c, NULL, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 0uLL && fb_c == 0uLL, "%s: device removal must not disable surface (sc=%llu fb=%llu)",
          label, (unsigned long long)sc_c, (unsigned long long)fb_c);
    CHECK(ui_gpu_recover_device_removed(g), "%s: recover 2", label);
    CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s: stays on surface after recover 2", label);
    CHECK(render_quads(g, &qb, 1u, 0uLL) > 0uLL, "%s: post-recover 2", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, sz) == sz, "%s: read post-recover 2", label);
    check_px("rec2", sp, 192u, 96u, 64u, 255u, 0u, 0u, 255u, 1);

    // Replace DComp host (simulating DWM restart / shell tree rebuild) on the same HWND.
    ui_gpu_set_dcomp_host(g, NULL, NULL);
    (void)h.visual->lpVtbl->SetContent(h.visual, NULL);
    (void)h.target->lpVtbl->SetRoot(h.target, NULL);
    (void)h.dev1->lpVtbl->Commit(h.dev1);
    h.visual->lpVtbl->Release(h.visual); h.visual = NULL;
    h.target->lpVtbl->Release(h.target); h.target = NULL;
    h.dev1->lpVtbl->Release(h.dev1); h.dev1 = NULL;
    h.desktop->lpVtbl->Release(h.desktop); h.desktop = NULL;

    REQUIRE(SUCCEEDED(DCompositionCreateDevice2(NULL, &DCOMP_IID_DesktopDevice, (void **)&h.desktop)) && h.desktop, "new dd");
    REQUIRE(SUCCEEDED(h.desktop->lpVtbl->QueryInterface(h.desktop, &DCOMP_IID_Device, (void **)&h.dev1)) && h.dev1, "new dev1");
    REQUIRE(SUCCEEDED(h.dev1->lpVtbl->CreateTargetForHwnd(h.dev1, h.hwnd, TRUE, &h.target)) && h.target, "new tgt");
    REQUIRE(SUCCEEDED(h.dev1->lpVtbl->CreateVisual(h.dev1, &h.visual)) && h.visual, "new vis");
    REQUIRE(SUCCEEDED(h.target->lpVtbl->SetRoot(h.target, h.visual)), "new root");
    ui_gpu_set_dcomp_host(g, h.desktop, h.visual);
    CHECK(render_quads(g, &qy, 1u, 0uLL) > 0uLL, "%s: post-host-swap", label);
    CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s: still surface after host swap", label);
    CHECK(ui_gpu_test_read_dcomp_surface(g, sp, sz) == sz, "%s: read post-host-swap", label);
    check_px("hostswap", sp, 192u, 96u, 64u, 0u, 255u, 255u, 255u, 1);

    ui_gpu_test_dcomp_stats(g, &sc_c, NULL, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 0uLL && fb_c == 0uLL, "%s: zero swapchains across recovery/swap", label);

    CHECK(ui_gpu_debug_error_count(g) == 0uLL, "%s: recovery/swap debug errors", label);
    free(sp);
    ui_gpu_destroy(g);
    harness_destroy(&h);
}

static void test_fallback_case(bool prefer_warp, const char *label, uint32_t fail_mode, const char *mode_name) {
    DCompHarness h;
    REQUIRE(harness_init(&h, 160, 100, true), "%s/%s: harness", label, mode_name);
    UiWinSurface surf = {
        .kind = UI_WIN_SURFACE_DCOMP, .hwnd = h.hwnd, .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = true, .dcomp_device = h.desktop, .dcomp_visual = h.visual,
    };

    if (fail_mode == FAIL_SETUP) ui_gpu_test_set_dcomp_fail(FAIL_SETUP);
    UiGpu *g = ui_gpu_create(&surf, 160u, 100u, 1.0f);
    REQUIRE(g != NULL, "%s/%s: create", label, mode_name);
    ui_gpu_test_set_capture_backbuffer(g, true);

    QuadInst qr = make_quad_srgb(0, 0, 160, 100, 255, 0, 0, 1.0f);
    QuadInst qg = make_quad_srgb(0, 0, 240, 140, 0, 255, 0, 1.0f);
    QuadInst qb = make_quad_srgb(0, 0, 240, 140, 0, 0, 255, 1.0f);
    uint32_t w = 160u, hh = 100u;

    if (fail_mode == FAIL_SETUP) {
        CHECK(!ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) != NULL, "%s/%s: fallback on setup", label, mode_name);
        CHECK(render_quads(g, &qg, 1u, 0uLL) > 0uLL, "%s/%s: render", label, mode_name);
    } else if (fail_mode == FAIL_RESIZE) {
        CHECK(render_quads(g, &qr, 1u, 0uLL) > 0uLL, "%s/%s: f1", label, mode_name);
        CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s/%s: initially surface", label, mode_name);
        ui_gpu_test_set_dcomp_fail(FAIL_RESIZE);
        w = 240u; hh = 140u;
        CHECK(ui_gpu_resize(g, w, hh, 1.0f), "%s/%s: resize fallback", label, mode_name);
        CHECK(!ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) != NULL, "%s/%s: now swapchain", label, mode_name);
        CHECK(render_quads(g, &qg, 1u, 0uLL) > 0uLL, "%s/%s: f2", label, mode_name);
    } else {
        CHECK(render_quads(g, &qr, 1u, 0uLL) > 0uLL, "%s/%s: f1 red", label, mode_name);
        CHECK(ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) == NULL, "%s/%s: initially surface", label, mode_name);
        if (fail_mode == FAIL_SET_CONTENT) {
            // Resize leaves the new surface unbound until present_dcomp_surface calls SetContent.
            w = 240u; hh = 140u;
            CHECK(ui_gpu_resize(g, w, hh, 1.0f), "%s/%s: resize", label, mode_name);
        }
        ui_gpu_test_set_dcomp_fail(fail_mode);
        // Same-frame retry must succeed and place GREEN (not stale RED or blank) in the swapchain backbuffer.
        CHECK(render_quads(g, &qg, 1u, 0uLL) > 0uLL, "%s/%s: f2 retry succeeded", label, mode_name);
        CHECK(!ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) != NULL, "%s/%s: switched to swapchain", label, mode_name);
    }

    uint64_t sc_c = 0, fb_c = 0;
    ui_gpu_test_dcomp_stats(g, &sc_c, NULL, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 1uLL && fb_c == 1uLL, "%s/%s: sc=%llu fb=%llu",
          label, mode_name, (unsigned long long)sc_c, (unsigned long long)fb_c);
    CHECK(ui_gpu_test_backbuffer_from_swapchain(g), "%s/%s: capture came from swapchain backbuffer", label, mode_name);

    uint64_t sz = (uint64_t)w * (uint64_t)hh * 4uLL;
    uint8_t *bb = malloc((size_t)sz);
    REQUIRE(bb != NULL, "alloc");
    CHECK(ui_gpu_test_read_backbuffer(g, bb, sz) == sz, "%s/%s: read bb", label, mode_name);
    check_px(mode_name, bb, w, w / 2u, hh / 2u, 0u, 255u, 0u, 255u, 1);
    CHECK(ui_gpu_read_pixels(g, bb, sz) == sz, "%s/%s: read_pixels intact", label, mode_name);
    check_px(mode_name, bb, w, w / 2u, hh / 2u, 0u, 255u, 0u, 255u, 1);

    // Subsequent frame renders directly on the fallback swapchain without recreating it.
    CHECK(render_quads(g, &qb, 1u, 0uLL) > 0uLL, "%s/%s: f3 blue", label, mode_name);
    CHECK(ui_gpu_test_read_backbuffer(g, bb, sz) == sz, "%s/%s: read f3", label, mode_name);
    check_px(mode_name, bb, w, w / 2u, hh / 2u, 255u, 0u, 0u, 255u, 1);
    ui_gpu_test_dcomp_stats(g, &sc_c, NULL, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 1uLL && fb_c == 1uLL, "%s/%s: no extra swapchain/fallback", label, mode_name);

    CHECK(ui_gpu_debug_error_count(g) == 0uLL, "%s/%s: fallback debug errors", label, mode_name);
    free(bb);
    ui_gpu_test_set_dcomp_fail(FAIL_NONE);
    ui_gpu_destroy(g);
    harness_destroy(&h);
}

static void test_fallbacks_and_opt_out(bool prefer_warp, const char *label) {
    printf("  [%s] DXGI swapchain fallback (setup/begin/end/commit/setcontent/checkstate/resize) & opt-out...\n", label);
    test_fallback_case(prefer_warp, label, FAIL_SETUP, "setup");
    test_fallback_case(prefer_warp, label, FAIL_BEGIN_DRAW, "begin_draw");
    test_fallback_case(prefer_warp, label, FAIL_END_DRAW, "end_draw");
    test_fallback_case(prefer_warp, label, FAIL_COMMIT, "commit");
    test_fallback_case(prefer_warp, label, FAIL_SET_CONTENT, "set_content");
    test_fallback_case(prefer_warp, label, FAIL_CHECK_STATE, "check_state");
    test_fallback_case(prefer_warp, label, FAIL_RESIZE, "resize");

    // prefer_dcomp_surface == false uses SwapChainForComposition directly without counting a fallback.
    DCompHarness h;
    REQUIRE(harness_init(&h, 128, 64, true), "%s: opt-out harness", label);
    UiWinSurface surf = {
        .kind = UI_WIN_SURFACE_DCOMP, .hwnd = h.hwnd, .prefer_warp = prefer_warp,
        .prefer_dcomp_surface = false,
    };
    UiGpu *g = ui_gpu_create(&surf, 128u, 64u, 1.0f);
    REQUIRE(g != NULL, "%s: opt-out create", label);
    CHECK(!ui_gpu_uses_dcomp_surface(g) && ui_gpu_swapchain(g) != NULL, "%s: opt-out uses swapchain", label);
    uint64_t sc_c = 0, fb_c = 0;
    ui_gpu_test_dcomp_stats(g, &sc_c, NULL, &fb_c, NULL, NULL, NULL, NULL);
    CHECK(sc_c == 1uLL && fb_c == 0uLL, "%s: opt-out stats", label);
    CHECK(ui_gpu_debug_error_count(g) == 0uLL, "%s: opt-out debug errors", label);
    ui_gpu_destroy(g);
    harness_destroy(&h);
}

static void test_shell_routing_and_rebuild(void) {
    printf("  [shell] window-kind routing, opacity-preserving DComp rebuild, and commit fallback (all hidden)...\n");
    const uint8_t title[] = "Test";
    QuadInst q = make_quad_srgb(0, 0, 200, 120, 40, 160, 220, 1.0f);

    // 1. Non-overlay floating panel -> IDCompositionSurface, zero swapchain.
    uint64_t panel = blood_ui_open(200u, 120u, title, 4u,
        UI_WINDOW_FLOATING_PANEL | UI_WINDOW_START_HIDDEN | UI_WINDOW_NO_KEY);
    REQUIRE(panel != 0uLL, "open floating panel");
    HWND phwnd = (HWND)blood_win_hwnd_for_host(panel);
    CHECK(phwnd != NULL && !IsWindowVisible(phwnd), "panel HWND hidden");
    CHECK(ui_win_test_uses_dcomp_surface(panel), "floating panel must use IDCompositionSurface");
    CHECK(!ui_win_test_has_swapchain(panel), "floating panel must not create a DXGI swapchain");
    CHECK(blood_ui_present_frame(panel, &q, 1u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u,
                                 NULL, 0u, NULL, 0u, NULL, 0u, 0u, 0u) > 0uLL, "panel present 1");
    CHECK(blood_win_set_window_opacity(phwnd, 0.6f) == 1u, "panel set opacity");
    CHECK(blood_ui_set_ui_scale(panel, 1250u) == 1u, "panel ui scale 1.25x");
    CHECK(ui_win_test_uses_dcomp_surface(panel) && !ui_win_test_has_swapchain(panel), "panel stays on surface after scale");

    // Simulate invalidated DComp device (e.g. DWM restart): shell rebuilds tree and keeps opacity + surface.
    uint64_t rb0 = ui_win_test_dcomp_rebuild_count();
    ui_win_test_invalidate_next_dcomp_dev();
    CHECK(blood_ui_present_frame(panel, &q, 1u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u,
                                 NULL, 0u, NULL, 0u, NULL, 0u, 0u, 0u) > 0uLL, "panel present after rebuild");
    CHECK(ui_win_test_dcomp_rebuild_count() == rb0 + 1uLL, "expected DComp tree rebuild");
    CHECK(ui_win_test_uses_dcomp_surface(panel) && !ui_win_test_has_swapchain(panel), "panel stays on surface after rebuild");
    CHECK(fabsf(ui_win_test_window_opacity(panel) - 0.6f) < 0.001f, "opacity preserved across rebuild");

    // Simulate surface Commit failure through blood_ui_present_frame -> falls back to swapchain cleanly.
    ui_gpu_test_set_dcomp_fail(FAIL_COMMIT);
    CHECK(blood_ui_present_frame(panel, &q, 1u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u,
                                 NULL, 0u, NULL, 0u, NULL, 0u, 0u, 0u) > 0uLL, "panel present commit fallback");
    CHECK(!ui_win_test_uses_dcomp_surface(panel) && ui_win_test_has_swapchain(panel), "panel fell back to swapchain");
    CHECK(!IsWindowVisible(phwnd), "panel stayed hidden");
    CHECK(ui_win_debug_error_count(panel) == 0uLL, "panel shell debug errors");
    ui_gpu_test_set_dcomp_fail(FAIL_NONE);
    (void)blood_ui_close(panel);

    // 2. Overlay HUD -> keeps SwapChainForComposition.
    uint64_t ov = blood_ui_open(200u, 120u, title, 4u,
        UI_WINDOW_OVERLAY_HUD | UI_WINDOW_START_HIDDEN | UI_WINDOW_IGNORES_MOUSE);
    REQUIRE(ov != 0uLL, "open overlay");
    HWND ohwnd = (HWND)blood_win_hwnd_for_host(ov);
    CHECK(ohwnd != NULL && !IsWindowVisible(ohwnd), "overlay HWND hidden");
    CHECK(!ui_win_test_uses_dcomp_surface(ov) && ui_win_test_has_swapchain(ov), "overlay uses swapchain");
    (void)blood_ui_close(ov);

    // 3. Standard window -> keeps SwapChainForComposition.
    uint64_t stdw = blood_ui_open(200u, 120u, title, 4u,
        UI_WINDOW_STANDARD | UI_WINDOW_START_HIDDEN);
    REQUIRE(stdw != 0uLL, "open standard");
    HWND shwnd = (HWND)blood_win_hwnd_for_host(stdw);
    CHECK(shwnd != NULL && !IsWindowVisible(shwnd), "standard HWND hidden");
    CHECK(!ui_win_test_uses_dcomp_surface(stdw) && ui_win_test_has_swapchain(stdw), "standard uses swapchain");
    (void)blood_ui_close(stdw);

    // 4. Headless daemon -> neither surface nor swapchain nor HWND.
    uint64_t hl = blood_ui_open(200u, 120u, title, 4u, UI_WINDOW_HEADLESS_DAEMON);
    REQUIRE(hl != 0uLL, "open headless");
    CHECK(blood_win_hwnd_for_host(hl) == NULL, "headless has no HWND");
    CHECK(!ui_win_test_uses_dcomp_surface(hl) && !ui_win_test_has_swapchain(hl), "headless has no dcomp/swapchain");
    (void)blood_ui_close(hl);
}

static void check_dxgi_live_objects_if_debug(void) {
    char buf[8] = { 0 };
    DWORD n = GetEnvironmentVariableA("BLOOD_UI_D3D12_DEBUG", buf, (DWORD)sizeof(buf));
    if (n != 1u || buf[0] != '1') return;
    HMODULE mod = LoadLibraryExW(L"dxgidebug.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) return;
    typedef HRESULT (WINAPI *PfnGetDbg)(REFIID, void **);
    PfnGetDbg fn = (PfnGetDbg)(void *)GetProcAddress(mod, "DXGIGetDebugInterface");
    if (!fn) return;
    static const GUID iid_dbg = { 0x119E7452u, 0xDE9Eu, 0x40feu, { 0x88u, 0x06u, 0x88u, 0xF9u, 0x0Cu, 0x12u, 0xB4u, 0x41u } };
    static const GUID iid_iq  = { 0xD67441C7u, 0x672Au, 0x476fu, { 0x9Eu, 0x82u, 0xCDu, 0x55u, 0xB4u, 0x49u, 0x49u, 0xCEu } };
    static const GUID dbg_all = { 0xe48ae283u, 0xda80u, 0x490bu, { 0x87u, 0xe6u, 0x43u, 0xe9u, 0xa9u, 0xcfu, 0xdau, 0x08u } };
    IDXGIInfoQueue *iq = NULL;
    IDXGIDebug *dbg = NULL;
    (void)fn(&iid_iq, (void **)&iq);
    if (iq) IDXGIInfoQueue_ClearStoredMessages(iq, dbg_all);
    if (SUCCEEDED(fn(&iid_dbg, (void **)&dbg)) && dbg) {
        (void)IDXGIDebug_ReportLiveObjects(dbg, dbg_all, DXGI_DEBUG_RLO_DETAIL | DXGI_DEBUG_RLO_IGNORE_INTERNAL);
        IDXGIDebug_Release(dbg);
    }
    if (iq) {
        UINT64 cnt = IDXGIInfoQueue_GetNumStoredMessages(iq, dbg_all);
        for (UINT64 i = 0; i < cnt && i < 32u; i++) {
            SIZE_T len = 0;
            if (FAILED(IDXGIInfoQueue_GetMessage(iq, dbg_all, i, NULL, &len)) || len == 0) continue;
            DXGI_INFO_QUEUE_MESSAGE *m = malloc(len);
            if (m && SUCCEEDED(IDXGIInfoQueue_GetMessage(iq, dbg_all, i, m, &len))) {
                fprintf(stderr, "dxgi_live: %s\n", m->pDescription ? m->pDescription : "");
            }
            free(m);
        }
        CHECK(cnt == 0uLL, "DXGI live objects remaining after teardown: %llu", (unsigned long long)cnt);
        IDXGIInfoQueue_Release(iq);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("dcomp_surface_win_test: starting\n");

    // Verify headless D3D12 does not eagerly load d3d11.dll.
    {
        UiWinSurface hs = { .kind = UI_WIN_SURFACE_HEADLESS, .prefer_warp = true };
        UiGpu *hg = ui_gpu_create(&hs, 64u, 64u, 1.0f);
        CHECK(hg != NULL, "headless create");
        CHECK(GetModuleHandleW(L"d3d11.dll") == NULL, "headless must not load d3d11.dll");
        if (hg) {
            CHECK(!ui_gpu_uses_dcomp_surface(hg) && ui_gpu_swapchain(hg) == NULL, "headless flags");
            ui_gpu_destroy(hg);
        }
    }

    // Probe whether DirectComposition is available in this desktop session (e.g. skip cleanly on session 0).
    BloodDCompDesktopDevice *probe_dd = NULL;
    HRESULT phr = DCompositionCreateDevice2(NULL, &DCOMP_IID_DesktopDevice, (void **)&probe_dd);
    if (FAILED(phr) || !probe_dd) {
        printf("dcomp_surface_win_test: DCompositionCreateDevice2 unavailable (0x%08lx); skipping DComp cases\n",
               (unsigned long)phr);
        return g_failures == 0 ? 0 : 1;
    }
    probe_dd->lpVtbl->Release(probe_dd);

    // Detect whether a real hardware D3D12 adapter exists (avoid running WARP twice on GPU-less CI).
    bool has_hw = false;
    {
        UiWinSurface hs = { .kind = UI_WIN_SURFACE_HEADLESS, .prefer_warp = false };
        UiGpu *hg = ui_gpu_create(&hs, 16u, 16u, 1.0f);
        if (hg) {
            has_hw = !ui_gpu_is_warp(hg);
            ui_gpu_destroy(hg);
        }
    }

    if (has_hw) {
        test_draw_alpha_offset_and_resize(false, "HW");
        test_windowless_and_concurrent(false, "HW");
        test_device_recovery_and_host_swap(false, "HW");
        test_fallbacks_and_opt_out(false, "HW");
    } else {
        printf("  [HW] no hardware D3D12 adapter; skipping HW pass\n");
    }

    test_draw_alpha_offset_and_resize(true, "WARP");
    test_windowless_and_concurrent(true, "WARP");
    test_device_recovery_and_host_swap(true, "WARP");
    test_fallbacks_and_opt_out(true, "WARP");

    test_shell_routing_and_rebuild();

    check_dxgi_live_objects_if_debug();

    if (g_failures != 0) {
        fprintf(stderr, "dcomp_surface_win_test: FAILED (%d failures)\n", g_failures);
        return 1;
    }
    printf("dcomp_surface_win_test: PASS\n");
    return 0;
}
