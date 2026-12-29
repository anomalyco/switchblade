// Unit tests for Wayland fractional-scale math, layer-shell gating, self-contained Wayland
// protocol descriptors, and optional librsvg dlopen / nanosvg fallback (no display required):
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/wayland_svg_linux_test.c \
//     libs/gui2/linux/icon_linux_render.c libs/gui2/linux/build/svg_linux.o \
//     $(pkg-config --cflags --libs cairo wayland-client xcb) -ldl -lpthread -lm \
//     -o .build/wayland_svg_linux_test && .build/wayland_svg_linux_test
#define _GNU_SOURCE
#include "gui2_linux.h"
#include "icon_linux_internal.h"
#include "icon_linux_rsvg.h"
#include "shell_linux_display_util.h"
#include "shell_linux_wayland_proto.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Stub so icon_linux_render.c links standalone without os_linux_apps.c.
bool gui2_linux_find_desktop_icon(const char *desktop_path, char *out, uint64_t out_sz) {
    (void)desktop_path; (void)out; (void)out_sz;
    return false;
}

static void test_layer_shell_gating(void) {
    assert(!sb_sh_wayland_use_layer_shell(false, true, NULL));
    assert(!sb_sh_wayland_use_layer_shell(false, true, "1"));
    assert(sb_sh_wayland_use_layer_shell(true, true, NULL));
    assert(sb_sh_wayland_use_layer_shell(true, true, ""));
    assert(!sb_sh_wayland_use_layer_shell(true, false, NULL));
    assert(!sb_sh_wayland_use_layer_shell(true, true, "0"));
    assert(!sb_sh_wayland_use_layer_shell(true, true, "false"));
    assert(!sb_sh_wayland_use_layer_shell(true, true, "no"));
    assert(sb_sh_wayland_use_layer_shell(true, false, "1"));
    assert(sb_sh_wayland_use_layer_shell(true, false, "true"));
    assert(sb_sh_wayland_use_layer_shell(true, false, "yes"));
}

static void test_fractional_scale_pick(void) {
    uint32_t bs = 99u;

    // With wp_viewporter: preferred_scale / 120.0, buffer_scale always 1.
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 120u, 1, 4u, &bs) - 1.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 150u, 2, 4u, &bs) - 1.25f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 180u, 2, 4u, &bs) - 1.5f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 210u, 2, 4u, &bs) - 1.75f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 240u, 2, 4u, &bs) - 2.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 60u, 1, 4u, &bs) - 1.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 960u, 2, 4u, &bs) - 4.0f) < 1e-5f && bs == 1u);

    // Before preferred_scale arrives (0), fall back to wl_output.scale while keeping buffer_scale 1.
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 0u, 2, 4u, &bs) - 2.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 0u, 0, 4u, &bs) - 1.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, true, 0u, 9, 4u, &bs) - 4.0f) < 1e-5f && bs == 1u);

    // SWITCHBLADE_SCALE wins over both preferred_scale and wl_output.scale.
    assert(fabsf(sb_sh_wayland_pick_scale("1.5", true, 150u, 2, 4u, &bs) - 1.5f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale("2", true, 150u, 1, 4u, &bs) - 2.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale("0.5", true, 180u, 2, 4u, &bs) - 1.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale("8", true, 180u, 2, 4u, &bs) - 4.0f) < 1e-5f && bs == 1u);
    // Invalid env string is ignored.
    assert(fabsf(sb_sh_wayland_pick_scale("abc", true, 180u, 1, 4u, &bs) - 1.5f) < 1e-5f && bs == 1u);

    // Without wp_viewporter: ignore fractional scale and use integer wl_output.scale + buffer_scale.
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, false, 180u, 2, 4u, &bs) - 2.0f) < 1e-5f && bs == 2u);
    assert(fabsf(sb_sh_wayland_pick_scale(NULL, false, 180u, 2, 2u, &bs) - 2.0f) < 1e-5f && bs == 1u);
    assert(fabsf(sb_sh_wayland_pick_scale("3", false, 180u, 1, 4u, &bs) - 3.0f) < 1e-5f && bs == 3u);
    assert(fabsf(sb_sh_wayland_pick_scale("1.75", false, 0u, 1, 4u, &bs) - 2.0f) < 1e-5f && bs == 2u);
}

static void test_fractional_surface_dims(void) {
    // Concrete 1.25x, 1.5x, 1.75x checks including compact panel height (56 pt).
    int32_t lw = 0, lh = 0;
    uint32_t pw = 0, ph = 0;
    sb_sh_wayland_surface_dims_ex(750u, 460u, 1.0f, 1.25f, 1u, true, &lw, &lh, &pw, &ph);
    assert(lw == 750 && lh == 460 && pw == 938u && ph == 575u);

    sb_sh_wayland_surface_dims_ex(750u, 56u, 1.0f, 1.5f, 1u, true, &lw, &lh, &pw, &ph);
    assert(lw == 750 && lh == 56 && pw == 1125u && ph == 84u);

    sb_sh_wayland_surface_dims_ex(750u, 56u, 1.25f, 1.875f, 1u, true, &lw, &lh, &pw, &ph);
    assert(lw == 938 && lh == 70 && pw == 1406u && ph == 105u);

    // Sweep scales x ui_scales x compact/full heights against sb_wgpu_configure_targets (bs == 1).
    const uint32_t frac120[] = { 120u, 150u, 180u, 210u, 240u, 360u };
    const float ui_scales[] = { 0.75f, 1.0f, 1.25f, 1.5f, 1.6f };
    const uint32_t heights[] = { 56u, 57u, 123u, 240u, 460u };
    for (size_t fi = 0; fi < sizeof(frac120) / sizeof(frac120[0]); fi++) {
        uint32_t bs = 0u;
        float base = sb_sh_wayland_pick_scale(NULL, true, frac120[fi], 1, 4u, &bs);
        assert(bs == 1u);
        for (size_t ui = 0; ui < sizeof(ui_scales) / sizeof(ui_scales[0]); ui++) {
            float sc = base * ui_scales[ui];
            for (size_t hi = 0; hi < sizeof(heights) / sizeof(heights[0]); hi++) {
                sb_sh_wayland_surface_dims_ex(750u, heights[hi], ui_scales[ui], sc, bs, true, &lw, &lh, &pw, &ph);
                assert(lw == (int32_t)fmaxf(1.0f, roundf(750.0f * ui_scales[ui])));
                assert(lh == (int32_t)fmaxf(1.0f, roundf((float)heights[hi] * ui_scales[ui])));
                assert(pw == (uint32_t)fmaxf(1.0f, roundf(750.0f * sc)));
                assert(ph == (uint32_t)fmaxf(1.0f, roundf((float)heights[hi] * sc)));
            }
        }
    }

    // Without viewport, delegates identically to sb_sh_wayland_surface_dims.
    int32_t lw2 = 0, lh2 = 0;
    uint32_t pw2 = 0, ph2 = 0;
    sb_sh_wayland_surface_dims(750u, 123u, 1.25f, 2.5f, 2u, &lw2, &lh2, &pw2, &ph2);
    sb_sh_wayland_surface_dims_ex(750u, 123u, 1.25f, 2.5f, 2u, false, &lw, &lh, &pw, &ph);
    assert(lw == lw2 && lh == lh2 && pw == pw2 && ph == ph2);
}

static void check_msg(const struct wl_message *m, const char *name, const char *sig) {
    assert(strcmp(m->name, name) == 0);
    assert(strcmp(m->signature, sig) == 0);
    assert(m->types != NULL);
}

static void test_protocol_descriptors(void) {
    // wp_viewporter / wp_viewport
    assert(strcmp(sb_wp_viewporter_interface.name, "wp_viewporter") == 0);
    assert(sb_wp_viewporter_interface.version == 1);
    assert(sb_wp_viewporter_interface.method_count == 2 && sb_wp_viewporter_interface.event_count == 0);
    check_msg(&sb_wp_viewporter_interface.methods[SB_WP_VIEWPORTER_DESTROY], "destroy", "");
    check_msg(&sb_wp_viewporter_interface.methods[SB_WP_VIEWPORTER_GET_VIEWPORT], "get_viewport", "no");
    assert(sb_wp_viewporter_interface.methods[1].types[0] == &sb_wp_viewport_interface);
    assert(sb_wp_viewporter_interface.methods[1].types[1] == &wl_surface_interface);

    assert(strcmp(sb_wp_viewport_interface.name, "wp_viewport") == 0);
    assert(sb_wp_viewport_interface.version == 1);
    assert(sb_wp_viewport_interface.method_count == 3 && sb_wp_viewport_interface.event_count == 0);
    check_msg(&sb_wp_viewport_interface.methods[SB_WP_VIEWPORT_DESTROY], "destroy", "");
    check_msg(&sb_wp_viewport_interface.methods[SB_WP_VIEWPORT_SET_SOURCE], "set_source", "ffff");
    check_msg(&sb_wp_viewport_interface.methods[SB_WP_VIEWPORT_SET_DEST], "set_destination", "ii");

    // wp_fractional_scale_manager_v1 / wp_fractional_scale_v1
    assert(strcmp(sb_wp_fractional_scale_manager_v1_interface.name, "wp_fractional_scale_manager_v1") == 0);
    assert(sb_wp_fractional_scale_manager_v1_interface.version == 1);
    assert(sb_wp_fractional_scale_manager_v1_interface.method_count == 2);
    assert(sb_wp_fractional_scale_manager_v1_interface.event_count == 0);
    check_msg(&sb_wp_fractional_scale_manager_v1_interface.methods[SB_WP_FRAC_MGR_DESTROY], "destroy", "");
    check_msg(&sb_wp_fractional_scale_manager_v1_interface.methods[SB_WP_FRAC_MGR_GET_FRACTIONAL_SCALE],
              "get_fractional_scale", "no");
    assert(sb_wp_fractional_scale_manager_v1_interface.methods[1].types[0] == &sb_wp_fractional_scale_v1_interface);
    assert(sb_wp_fractional_scale_manager_v1_interface.methods[1].types[1] == &wl_surface_interface);

    assert(strcmp(sb_wp_fractional_scale_v1_interface.name, "wp_fractional_scale_v1") == 0);
    assert(sb_wp_fractional_scale_v1_interface.version == 1);
    assert(sb_wp_fractional_scale_v1_interface.method_count == 1);
    assert(sb_wp_fractional_scale_v1_interface.event_count == 1);
    check_msg(&sb_wp_fractional_scale_v1_interface.methods[SB_WP_FRAC_SCALE_DESTROY], "destroy", "");
    check_msg(&sb_wp_fractional_scale_v1_interface.events[0], "preferred_scale", "u");

    // zwlr_layer_shell_v1 / zwlr_layer_surface_v1
    assert(strcmp(sb_zwlr_layer_shell_v1_interface.name, "zwlr_layer_shell_v1") == 0);
    assert(sb_zwlr_layer_shell_v1_interface.version == 4);
    assert(sb_zwlr_layer_shell_v1_interface.method_count == 2);
    assert(sb_zwlr_layer_shell_v1_interface.event_count == 0);
    check_msg(&sb_zwlr_layer_shell_v1_interface.methods[SB_WLR_LAYER_SHELL_GET_LAYER_SURFACE],
              "get_layer_surface", "no?ous");
    assert(sb_zwlr_layer_shell_v1_interface.methods[0].types[0] == &sb_zwlr_layer_surface_v1_interface);
    assert(sb_zwlr_layer_shell_v1_interface.methods[0].types[1] == &wl_surface_interface);
    assert(sb_zwlr_layer_shell_v1_interface.methods[0].types[2] == &wl_output_interface);
    check_msg(&sb_zwlr_layer_shell_v1_interface.methods[SB_WLR_LAYER_SHELL_DESTROY], "destroy", "3");

    assert(strcmp(sb_zwlr_layer_surface_v1_interface.name, "zwlr_layer_surface_v1") == 0);
    assert(sb_zwlr_layer_surface_v1_interface.version == 4);
    assert(sb_zwlr_layer_surface_v1_interface.method_count == 9);
    assert(sb_zwlr_layer_surface_v1_interface.event_count == 2);
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_SIZE], "set_size", "uu");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_ANCHOR], "set_anchor", "u");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_EXCL_ZONE], "set_exclusive_zone", "i");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_MARGIN], "set_margin", "iiii");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_KBD_INTERACT],
              "set_keyboard_interactivity", "u");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_GET_POPUP], "get_popup", "o");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_ACK_CONFIGURE], "ack_configure", "u");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_DESTROY], "destroy", "");
    check_msg(&sb_zwlr_layer_surface_v1_interface.methods[SB_WLR_LAYER_SURFACE_SET_LAYER], "set_layer", "2u");
    check_msg(&sb_zwlr_layer_surface_v1_interface.events[0], "configure", "uuu");
    check_msg(&sb_zwlr_layer_surface_v1_interface.events[1], "closed", "");

    assert(SB_WLR_LAYER_TOP == 2 && SB_WLR_LAYER_OVERLAY == 3);
    assert((SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_BOTTOM | SB_WLR_ANCHOR_LEFT | SB_WLR_ANCHOR_RIGHT) == 15);
    assert(SB_WLR_KBD_NONE == 0 && SB_WLR_KBD_EXCLUSIVE == 1 && SB_WLR_KBD_ON_DEMAND == 2);
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    size_t n = strlen(text);
    assert(fwrite(text, 1, n, f) == n);
    fclose(f);
}

static uint32_t sample_argb(cairo_surface_t *surf, int x, int y) {
    cairo_surface_flush(surf);
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint32_t px = 0;
    memcpy(&px, data + (size_t)y * (size_t)stride + (size_t)x * 4u, 4u);
    return px;
}

static void test_svg_rsvg_and_fallback(void) {
    assert(sb_icon_rsvg_enabled(NULL));
    assert(sb_icon_rsvg_enabled(""));
    assert(sb_icon_rsvg_enabled("1"));
    assert(!sb_icon_rsvg_enabled("0"));
    assert(!sb_icon_rsvg_enabled("false"));
    assert(!sb_icon_rsvg_enabled("no"));

    char dir[] = "/tmp/sb-svg-test-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char simple_svg[256], use_svg[256], bad_svg[256], missing_svg[256];
    snprintf(simple_svg, sizeof(simple_svg), "%s/simple.svg", dir);
    snprintf(use_svg, sizeof(use_svg), "%s/use.svg", dir);
    snprintf(bad_svg, sizeof(bad_svg), "%s/bad.svg", dir);
    snprintf(missing_svg, sizeof(missing_svg), "%s/missing.svg", dir);

    write_file(simple_svg,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"32\" height=\"32\" viewBox=\"0 0 32 32\">"
        "<rect x=\"0\" y=\"0\" width=\"32\" height=\"32\" fill=\"#ff0000\"/></svg>\n");
    write_file(use_svg,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
        "width=\"32\" height=\"32\" viewBox=\"0 0 32 32\">"
        "<defs><rect id=\"box\" x=\"0\" y=\"0\" width=\"32\" height=\"32\" fill=\"#0000ff\"/></defs>"
        "<use href=\"#box\" xlink:href=\"#box\"/></svg>\n");
    write_file(bad_svg, "<svg><not-valid-xml");

    // 1. Missing library fails cleanly without touching the target Cairo surface.
    SbRsvgApi missing_api;
    assert(!sb_icon_rsvg_load(&missing_api, "libnonexistent-rsvg-999.so"));
    assert(!missing_api.ready);
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    cairo_t *cr = cairo_create(surf);
    assert(!sb_icon_try_draw_svg_rsvg_api(&missing_api, cr, simple_svg, 32u, 32u));
    assert(sample_argb(surf, 16, 16) == 0u);

    // 2. nanosvg fallback rasterizes simple.svg to opaque red.
    uint8_t rgba[32 * 32 * 4];
    assert(gui2_linux_rasterize_svg_rgba(simple_svg, 32u, 32u, rgba));
    const uint8_t *mid = rgba + (16 * 32 + 16) * 4;
    assert(mid[0] > 240u && mid[1] < 15u && mid[2] < 15u && mid[3] > 240u);

    // 3. When librsvg-2.so.2 is installed, it renders <defs>/<use> SVGs and rejects invalid input cleanly.
    SbRsvgApi real_api;
    bool has_rsvg = sb_icon_rsvg_load(&real_api, "librsvg-2.so.2");
    if (has_rsvg) {
        assert(!sb_icon_try_draw_svg_rsvg_api(&real_api, cr, bad_svg, 32u, 32u));
        assert(!sb_icon_try_draw_svg_rsvg_api(&real_api, cr, missing_svg, 32u, 32u));
        assert(!sb_icon_try_draw_svg_rsvg_api(&real_api, cr, use_svg, 0u, 32u));
        assert(!sb_icon_try_draw_svg_rsvg_api(&real_api, cr, use_svg, SB_RSVG_MAX_DIM + 1u, 32u));
        assert(sample_argb(surf, 16, 16) == 0u);

        assert(sb_icon_try_draw_svg_rsvg_api(&real_api, cr, use_svg, 32u, 32u));
        uint32_t px = sample_argb(surf, 16, 16);
        uint32_t a = (px >> 24) & 0xFFu, r = (px >> 16) & 0xFFu, g = (px >> 8) & 0xFFu, b = px & 0xFFu;
        assert(a > 240u && r < 15u && g < 15u && b > 240u);
    }

    // 4. End-to-end sb_icon_try_draw_svg_or_png renders simple.svg (via librsvg or nanosvg)
    //    and use.svg when librsvg is enabled and installed.
    cairo_surface_t *s2 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
    cairo_t *cr2 = cairo_create(s2);
    assert(sb_icon_try_draw_svg_or_png(cr2, simple_svg, 32u, 32u));
    uint32_t px2 = sample_argb(s2, 16, 16);
    assert(((px2 >> 24) & 0xFFu) > 240u && ((px2 >> 16) & 0xFFu) > 240u && (px2 & 0xFFu) < 15u);
    cairo_destroy(cr2);
    cairo_surface_destroy(s2);

    if (has_rsvg && sb_icon_rsvg_enabled(getenv("SWITCHBLADE_LIBRSVG"))) {
        cairo_surface_t *s3 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 32, 32);
        cairo_t *cr3 = cairo_create(s3);
        assert(sb_icon_try_draw_svg_or_png(cr3, use_svg, 32u, 32u));
        uint32_t px3 = sample_argb(s3, 16, 16);
        assert(((px3 >> 24) & 0xFFu) > 240u && (px3 & 0xFFu) > 240u && ((px3 >> 16) & 0xFFu) < 15u);
        cairo_destroy(cr3);
        cairo_surface_destroy(s3);
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    unlink(simple_svg);
    unlink(use_svg);
    unlink(bad_svg);
    rmdir(dir);
    printf("wayland_svg_linux_test: svg ok (librsvg=%s, enabled=%s)\n",
           has_rsvg ? "present" : "absent",
           sb_icon_rsvg_enabled(getenv("SWITCHBLADE_LIBRSVG")) ? "yes" : "no");
}

static void test_focus_blur_debounce(void) {
    const uint64_t ms = 1000000uLL;
    const uint64_t shown = 1000uLL * ms;
    SbFocusBlur fb;
    sb_sh_focus_reset(&fb);

    // 1. Show (e.g. configure without ACTIVATED): stray leave before enter never blurs.
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    assert(!fb.blur_pending);
    assert(!sb_sh_focus_take_blur(&fb, shown + 2000uLL * ms, true, true));

    // 2. First wl-paste during post-summon refresh (inside 250 ms grace window) is ignored.
    sb_sh_focus_on_enter(&fb);
    assert(fb.has_focus);
    sb_sh_focus_on_leave(&fb, shown + 100uLL * ms, true, true, shown);
    assert(!fb.has_focus && !fb.blur_pending);
    assert(!sb_sh_focus_take_blur(&fb, shown + 500uLL * ms, true, true));
    // Clock edge case: now_ns <= shown_at_ns does not underflow.
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown, true, true, shown);
    assert(!fb.blur_pending);
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown - 10uLL * ms, true, true, shown);
    assert(!fb.blur_pending);
    // Exact grace boundary (250 ms) is still inside grace.
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown + SB_BLUR_SHOW_GRACE_NS, true, true, shown);
    assert(!fb.blur_pending);

    // 3. Same-batch leave->enter at ~800 ms (750 ms visible clipboard poll spawning wl-paste
    //    on GNOME/Mutter, including triple inspect/read/TOCTOU-inspect calls) cancels blur.
    sb_sh_focus_on_enter(&fb);
    for (int i = 0; i < 3; i++) {
        sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
        assert(fb.blur_pending);
        sb_sh_focus_on_enter(&fb);
        assert(!fb.blur_pending && fb.has_focus);
    }
    assert(!sb_sh_focus_take_blur(&fb, shown + 800uLL * ms, true, true));
    assert(!sb_sh_focus_take_blur(&fb, shown + 1200uLL * ms, true, true));

    // 4. Next-frame enter within debounce window cancels blur and clamp_wait_ms bounds poll.
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    assert(sb_sh_focus_clamp_wait_ms(&fb, shown + 800uLL * ms, 750) == 150);
    assert(sb_sh_focus_clamp_wait_ms(&fb, shown + 800uLL * ms, 8) == 8);
    assert(!sb_sh_focus_take_blur(&fb, shown + 830uLL * ms, true, true));
    sb_sh_focus_on_enter(&fb);
    assert(sb_sh_focus_clamp_wait_ms(&fb, shown + 830uLL * ms, 750) == 750);
    assert(!sb_sh_focus_take_blur(&fb, shown + 1000uLL * ms, true, true));

    // 5. Main-thread stall past deadline: enter drained before take_blur still cancels blur.
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    sb_sh_focus_on_enter(&fb);
    assert(!sb_sh_focus_take_blur(&fb, shown + 1050uLL * ms, true, true));

    // 6. Real focus loss fires once at the debounce deadline.
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    assert(!sb_sh_focus_take_blur(&fb, shown + 949uLL * ms, true, true));
    assert(sb_sh_focus_clamp_wait_ms(&fb, shown + 949uLL * ms, 750) == 1);
    assert(sb_sh_focus_clamp_wait_ms(&fb, shown + 960uLL * ms, 750) == 1);
    assert(sb_sh_focus_take_blur(&fb, shown + 950uLL * ms, true, true));
    assert(!sb_sh_focus_take_blur(&fb, shown + 951uLL * ms, true, true));

    // 7. Pending blur clears on hide, non-daemon mode, and reset (re-show).
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, false, true, shown);
    assert(!fb.blur_pending);
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    assert(!sb_sh_focus_take_blur(&fb, shown + 1000uLL * ms, true, false));
    assert(!fb.blur_pending);
    sb_sh_focus_on_enter(&fb);
    sb_sh_focus_on_leave(&fb, shown + 800uLL * ms, true, true, shown);
    sb_sh_focus_reset(&fb);
    assert(!fb.has_focus && !fb.blur_pending);
    assert(!sb_sh_focus_take_blur(&fb, shown + 1000uLL * ms, true, true));
}

int main(void) {
    test_focus_blur_debounce();
    test_layer_shell_gating();
    test_fractional_scale_pick();
    test_fractional_surface_dims();
    test_protocol_descriptors();
    test_svg_rsvg_and_fallback();
    printf("wayland_svg_linux_test: ok\n");
    return 0;
}
