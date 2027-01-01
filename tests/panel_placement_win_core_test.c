// clang -std=c23 -O2 -Wall -Wextra -Werror tests/panel_placement_win_core_test.c -lm -o .build/panel_placement_win_core_test
// Pure C23 tests for Windows launcher placement, drag snapping, alignment guide strip
// rasterization, cancellation/commit rules, and v1 TSV persistence codec (#2216).
#include <assert.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../libs/switchblade_host/win/panel_guide_win_core.h"
#include "../libs/switchblade_host/win/panel_placement_codec_win_core.h"
#include "../libs/switchblade_host/win/panel_placement_win_core.h"

static void assert_rect_eq(SbWinRect got, int32_t l, int32_t t, int32_t r, int32_t b) {
    if (got.left != l || got.top != t || got.right != r || got.bottom != b) {
        fprintf(stderr, "rect mismatch: got {%d,%d,%d,%d} want {%d,%d,%d,%d}\n",
                got.left, got.top, got.right, got.bottom, l, t, r, b);
        assert(false);
    }
}

static void test_default_placement(void) {
    SbWinRect out = { 0 };
    // Untouched default matches previous panel_compute_placement and macOS optical anchor.
    SbWinRect w1280 = { 0, 0, 1280, 800 };
    assert(sb_win_placement_default(w1280, 750, 460, 1.0, 1.0, 1.0, &out));
    assert_rect_eq(out, 265, 136, 1015, 596);
    assert(sb_win_placement_default(w1280, 750, 56, 1.0, 1.0, 1.0, &out));
    assert_rect_eq(out, 265, 136, 1015, 192); // same top edge as expanded

    // Large display caps top gap at 22% of work height.
    SbWinRect w1920 = { 20, 42, 1940, 1482 };
    assert(sb_win_placement_default(w1920, 750, 460, 1.0, 1.0, 1.0, &out));
    assert_rect_eq(out, 605, 359, 1355, 819); // 42 + round(1440 * 0.22) = 359

    // Cross-DPI default: 100% -> 150% on a 2880x1800 monitor with 72 px bottom taskbar.
    SbWinRect w150 = { 1920, 0, 4800, 1728 };
    assert(sb_win_placement_default(w150, 750, 56, 1.0, 1.5, 1.0, &out));
    // tw = 1125, th = 84, free_x = 1755 -> 878, free_y = 1728 - 690 = 1038,
    // min(415.2, 380.16) = 380.
    assert_rect_eq(out, 1920 + 878, 380, 1920 + 878 + 1125, 464);

    // NULL/invalid saved placement falls back to the exact default.
    SbWinRect resolved = { 0 };
    assert(sb_win_placement_resolve(w1280, w1280, 750, 56, 1.0, 1.0, 1.0, NULL, &resolved));
    assert_rect_eq(resolved, 265, 136, 1015, 192);
    SbWinSavedPlacement inv = { 0 };
    assert(sb_win_placement_resolve(w1280, w1280, 750, 56, 1.0, 1.0, 1.0, &inv, &resolved));
    assert_rect_eq(resolved, 265, 136, 1015, 192);

    // At 125% UI scale reserve 575 px, leaving a 90 px optical top gap in both modes.
    assert(sb_win_placement_resolve(w1280, w1280, 938, 70, 1.0, 1.0, 1.25, NULL, &resolved));
    assert_rect_eq(resolved, 171, 90, 1109, 160);
    assert(sb_win_placement_resolve(w1280, w1280, 938, 575, 1.0, 1.0, 1.25, NULL, &resolved));
    assert_rect_eq(resolved, 171, 90, 1109, 665);

    // Invalid inputs rejected.
    assert(!sb_win_placement_default((SbWinRect){ 0, 0, 0, 800 }, 750, 56, 1.0, 1.0, 1.0, &out));
    assert(!sb_win_placement_default(w1280, 0, 56, 1.0, 1.0, 1.0, &out));
    assert(!sb_win_placement_default(w1280, 750, 56, 1.0, 1.0, 1.0, NULL));
}

static void test_snap_thresholds_and_hysteresis(void) {
    // 1440x900 full display, 60 px left taskbar, 40 px top taskbar -> work {60, 40, 1440, 900}.
    // Full-display center: (720, 450). Work-area upper third: 40 + 860/3 = 326.667 -> 327.
    SbWinRect mon = { 0, 0, 1440, 900 };
    SbWinRect work = { 60, 40, 1440, 900 };
    // Start compact 750x56 bar at left=100, top=100 (center 475, 128), grabbed at (200, 120).
    SbWinRect start = { 100, 100, 850, 156 };
    SbWinPoint grab = { 200, 120 };
    SbWinDragState st = sb_win_drag_begin(start, grab, 1.0);

    // 2 pt start deadzone: (1, 1) has dist sqrt(2) < 2 -> not moved, no guides.
    SbWinDragResult r = sb_win_drag_step(&st, (SbWinPoint){ 201, 121 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(!r.moved && !st.moved && !r.show_x && !r.show_y);
    assert_rect_eq(r.rect, 100, 100, 850, 156);

    // Moving to center_x = 711 (9 px away from 720 > 8 pt enter) stays free.
    // left = 711 - 375 = 336 -> dx = 236 -> mouse.x = 436.
    r = sb_win_drag_step(&st, (SbWinPoint){ 436, 120 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(r.moved && !r.show_x && !r.show_y && !st.snapped_x);
    assert_rect_eq(r.rect, 336, 100, 1086, 156);

    // center_x = 712 (8 px away == 8 pt enter) engages full-display X snap (ignoring left taskbar).
    r = sb_win_drag_step(&st, (SbWinPoint){ 437, 120 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(r.show_x && !r.show_y && st.snapped_x);
    assert(r.guide_x == 720.0);
    assert_rect_eq(r.rect, 345, 100, 1095, 156);

    // Hysteresis: center_x = 732 (12 px past 720 == 12 pt release) stays latched.
    r = sb_win_drag_step(&st, (SbWinPoint){ 457, 120 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(r.show_x && st.snapped_x);
    assert_rect_eq(r.rect, 345, 100, 1095, 156);

    // center_x = 733 (13 px past 720 > 12 pt release) releases cleanly to unsnapped rect.
    r = sb_win_drag_step(&st, (SbWinPoint){ 458, 120 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(!r.show_x && !st.snapped_x);
    assert_rect_eq(r.rect, 358, 100, 1108, 156);

    // Vertical upper-third snap (independent of X): target = 326.667, top = round(326.667 - 28) = 299.
    // mid_y = 319 (7.667 away <= 8) -> top = 291 -> dy = 191 -> mouse.y = 311.
    r = sb_win_drag_step(&st, (SbWinPoint){ 250, 311 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(!r.show_x && r.show_y && r.y_kind == SB_WIN_SNAP_Y_THIRD);
    assert(r.guide_y == 327.0);
    assert_rect_eq(r.rect, 150, 299, 900, 355);

    // Hysteresis on upper-third: mid_y = 338 (11.333 away <= 12) stays latched.
    r = sb_win_drag_step(&st, (SbWinPoint){ 250, 330 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(r.show_y && r.y_kind == SB_WIN_SNAP_Y_THIRD && r.rect.top == 299);

    // mid_y = 339 (12.333 away > 12) releases.
    r = sb_win_drag_step(&st, (SbWinPoint){ 250, 331 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(!r.show_y && r.y_kind == SB_WIN_SNAP_Y_NONE && r.rect.top == 311);

    // Both axes simultaneously: full-display midpoint (720, 450), ignoring 40 px top taskbar.
    // top = 422 -> dy = 322 -> mouse.y = 442; mouse.x = 445 -> left = 345.
    r = sb_win_drag_step(&st, (SbWinPoint){ 445, 442 }, 750, 56, 1.0, mon, work, 1.0, false);
    assert(r.show_x && r.show_y && r.y_kind == SB_WIN_SNAP_Y_HALF);
    assert(r.guide_x == 720.0 && r.guide_y == 450.0);
    assert_rect_eq(r.rect, 345, 422, 1095, 478);

    // Tall panel must not snap its top drag bar behind a top taskbar.
    SbWinRect short_mon = { 0, 0, 1280, 600 };
    SbWinRect short_work = { 0, 80, 1280, 600 }; // third = 80 + 520/3 = 253.3; 253.3 - 230 = 23 < 80
    SbWinDragState tall_st = sb_win_drag_begin((SbWinRect){ 265, 100, 1015, 560 }, (SbWinPoint){ 400, 120 }, 1.0);
    r = sb_win_drag_step(&tall_st, (SbWinPoint){ 400, 43 }, 750, 460, 1.0, short_mon, short_work, 1.0, false);
    assert(!r.show_y && r.y_kind == SB_WIN_SNAP_Y_NONE);
    // Halfway = 300; 300 - 230 = 70 < 80, also rejected.
    r = sb_win_drag_step(&tall_st, (SbWinPoint){ 400, 90 }, 750, 460, 1.0, short_mon, short_work, 1.0, false);
    assert(!r.show_y && r.y_kind == SB_WIN_SNAP_Y_NONE);
}

static void test_mixed_dpi_drag_and_monitor_pick(void) {
    // Primary 1920x1080 @ 100% (1.0), secondary 3840x2160 @ 200% (2.0) to the right.
    SbWinRect m1 = { 0, 0, 1920, 1080 };
    SbWinRect w1 = { 0, 0, 1920, 1032 };
    SbWinRect m2 = { 1920, 0, 5760, 2160 };
    SbWinRect w2 = { 1920, 0, 5760, 2064 };
    SbWinRect mons[2] = { m1, m2 };

    // Monitor pick prefers unsnapped panel center, then pointer, else SIZE_MAX.
    assert(sb_win_drag_pick_monitor(mons, 2u, (SbWinRect){ 1600, 200, 2350, 256 }, (SbWinPoint){ 1800, 210 }) == 1u);
    assert(sb_win_drag_pick_monitor(mons, 2u, (SbWinRect){ 1000, -200, 1750, -144 }, (SbWinPoint){ 1200, 10 }) == 0u);
    assert(sb_win_drag_pick_monitor(mons, 2u, (SbWinRect){ -500, -500, -100, -400 }, (SbWinPoint){ -200, -200 }) == SIZE_MAX);

    // Begin on m1 (100%): 750x56 at (585, 200), grabbed at horizontal center (960, 220 -> frac 0.5, top 20 pt).
    SbWinDragState st = sb_win_drag_begin((SbWinRect){ 585, 200, 1335, 256 }, (SbWinPoint){ 960, 220 }, 1.0);
    SbWinDragResult r = sb_win_drag_step(&st, (SbWinPoint){ 965, 220 }, 750, 56, 1.0, m1, w1, 1.0, false);
    assert(r.show_x && st.snapped_x);

    // Cross onto m2 (200%): WM_DPICHANGED resizes window to 1500x112.
    // m2 center_x = 3840. At 200%, enter = 16 px, release = 24 px.
    // Pointer at 3822 (18 px left of 3840): latch resets on monitor change, 18 > 16 -> free!
    r = sb_win_drag_step(&st, (SbWinPoint){ 3822, 400 }, 1500, 112, 2.0, m2, w2, 2.0, false);
    assert(!r.show_x && !st.snapped_x);
    assert_rect_eq(r.rect, 3822 - 750, 400 - 40, 3822 + 750, 400 - 40 + 112);

    // Pointer at 3824 (16 px == 8 pt @ 200%) engages snap.
    r = sb_win_drag_step(&st, (SbWinPoint){ 3824, 400 }, 1500, 112, 2.0, m2, w2, 2.0, false);
    assert(r.show_x && st.snapped_x && r.rect.left == 3840 - 750);

    // Pointer at 3864 (24 px == 12 pt @ 200%) stays latched; 3865 releases.
    r = sb_win_drag_step(&st, (SbWinPoint){ 3864, 400 }, 1500, 112, 2.0, m2, w2, 2.0, false);
    assert(r.show_x && st.snapped_x);
    r = sb_win_drag_step(&st, (SbWinPoint){ 3865, 400 }, 1500, 112, 2.0, m2, w2, 2.0, false);
    assert(!r.show_x && !st.snapped_x && r.rect.left == 3865 - 750);

    // Re-anchor after WM_DPICHANGED: Windows' suggested rect may offset the window slightly
    // differently than naive proportional grab (e.g. to keep it across the DPI seam).
    // Subsequent moves track exact deltas from the new anchor, clear snap latches, and
    // preserve the original start_frame and last_applied_rect for native Escape-revert detection.
    SbWinDragState ra = sb_win_drag_begin((SbWinRect){ 585, 200, 1335, 256 }, (SbWinPoint){ 960, 220 }, 1.0);
    r = sb_win_drag_step(&ra, (SbWinPoint){ 965, 220 }, 750, 56, 1.0, m1, w1, 1.0, false);
    assert(r.show_x && ra.snapped_x && ra.moved);
    SbWinRect suggested = { 2100, 350, 3600, 462 }; // 1500x112 @ 200%
    sb_win_drag_reanchor(&ra, suggested, (SbWinPoint){ 2800, 395 }, true, 2.0);
    assert(!ra.snapped_x && ra.snapped_y == SB_WIN_SNAP_Y_NONE);
    assert_rect_eq(ra.start_frame, 585, 200, 1335, 256);
    assert_rect_eq(ra.anchor_frame, 2100, 350, 3600, 462);
    assert_rect_eq(ra.last_applied_rect, 585, 200, 1335, 256);
    // Moving +10, +6 px from (2800, 395) shifts suggested by exact (+10, +6).
    r = sb_win_drag_step(&ra, (SbWinPoint){ 2810, 401 }, 1500, 112, 2.0, m2, w2, 2.0, false);
    assert_rect_eq(r.rect, 2110, 356, 3610, 468);
    // Escape reverting to original start_frame is still recognized as cancelled.
    assert(!sb_win_drag_should_commit(&ra, (SbWinDragEndInput){
        .panel_visible = true, .is_topmost = true,
        .final_frame = { 585, 200, 1335, 256 },
    }));
    // Re-anchor without a mouse (keyboard SC_MOVE) updates anchor and proposed_base_rect
    // (even when the new frame has the same size as last_applied_rect) while keeping
    // last_applied_rect intact.
    sb_win_drag_reanchor(&ra, (SbWinRect){ 2200, 360, 3700, 472 }, (SbWinPoint){ 0, 0 }, false, 2.0);
    assert_rect_eq(ra.last_applied_rect, 2110, 356, 3610, 468);
    SbWinRect kb_after = sb_win_drag_unsnapped_from_proposed(&ra, (SbWinRect){ 2208, 360, 3708, 472 });
    assert_rect_eq(kb_after, 2208, 360, 3708, 472);
    // Regression: native SC_MOVE Escape revert crossing 200% -> 100% fires WM_DPICHANGED
    // with new_frame == start_frame before WM_EXITSIZEMOVE; last_applied_rect must stay
    // at the last moved WM_MOVING rect so the revert is still rejected.
    sb_win_drag_reanchor(&ra, (SbWinRect){ 585, 200, 1335, 256 }, (SbWinPoint){ 960, 220 }, true, 1.0);
    assert(ra.has_last_rect);
    assert_rect_eq(ra.last_applied_rect, 2110, 356, 3610, 468);
    assert(!sb_win_drag_should_commit(&ra, (SbWinDragEndInput){
        .panel_visible = true, .is_topmost = true,
        .final_frame = { 585, 200, 1335, 256 },
    }));
    // An actual subsequent WM_MOVING step back to start_frame does update last_applied_rect
    // and is allowed to commit.
    r = sb_win_drag_step(&ra, (SbWinPoint){ 960, 220 }, 750, 56, 1.0, m1, w1, 1.0, false);
    assert_rect_eq(r.rect, 585, 200, 1335, 256);
    assert(sb_win_drag_should_commit(&ra, (SbWinDragEndInput){
        .panel_visible = true, .is_topmost = true,
        .final_frame = { 585, 200, 1335, 256 },
    }));

    // Keyboard SC_MOVE must not get trapped in the 2 pt deadzone or 12 pt snap hysteresis
    // when user32 proposes small steps relative to the last applied (held/snapped) rect.
    SbWinDragState kb = sb_win_drag_begin((SbWinRect){ 345, 200, 1095, 256 }, (SbWinPoint){ 345, 200 }, 1.0);
    SbWinRect kb_mon = { 0, 0, 1440, 900 }; // center_x = 720 -> snapped left = 345
    SbWinRect applied = { 345, 200, 1095, 256 };
    // 1 px step stays pinned in deadzone (1 < 2 pt).
    SbWinRect prop = { applied.left + 1, 200, applied.right + 1, 256 };
    SbWinRect u = sb_win_drag_unsnapped_from_proposed(&kb, prop);
    r = sb_win_drag_step_rect(&kb, u, (SbWinPoint){ u.left, u.top }, kb_mon, kb_mon, 1.0, false);
    assert(!r.moved && r.rect.left == 345);
    applied = r.rect;
    // Second 1 px step accumulates to +2 px == 2 pt, exits deadzone, and snaps to 345.
    prop = (SbWinRect){ applied.left + 1, 200, applied.right + 1, 256 };
    u = sb_win_drag_unsnapped_from_proposed(&kb, prop);
    r = sb_win_drag_step_rect(&kb, u, (SbWinPoint){ u.left, u.top }, kb_mon, kb_mon, 1.0, false);
    assert(r.moved && r.show_x && r.rect.left == 345 && u.left == 347);
    applied = r.rect;
    // Repeated 4 px arrow steps (each < 12 pt release) accumulate and break free at +14 px.
    for (int step = 0; step < 3; step++) {
        prop = (SbWinRect){ applied.left + 4, 200, applied.right + 4, 256 };
        u = sb_win_drag_unsnapped_from_proposed(&kb, prop);
        r = sb_win_drag_step_rect(&kb, u, (SbWinPoint){ u.left, u.top }, kb_mon, kb_mon, 1.0, false);
        applied = r.rect;
        if (step < 2) {
            assert(r.show_x && applied.left == 345); // +6, +10 stay latched
        } else {
            assert(!r.show_x && applied.left == 359); // +14 > 12 releases cleanly
        }
    }

    // Capture a free placement on m2 @ 200% (offset 200 pt, top 150 pt) and resolve on m1 @ 100%
    // and on a 125% laptop display after m2 is unplugged.
    SbWinSavedPlacement saved = sb_win_placement_capture(
        (SbWinRect){ 1920 + 400, 300, 1920 + 1900, 412 }, w2, 2.0, false, SB_WIN_SNAP_Y_NONE, 56.0);
    assert(saved.valid && fabs(saved.offset_x_pt - 200.0) < 1e-9 && fabs(saved.top_inset_pt - 150.0) < 1e-9);

    SbWinRect out = { 0 };
    assert(sb_win_placement_resolve(m1, w1, 1500, 112, 2.0, 1.0, 1.0, &saved, &out));
    assert_rect_eq(out, 200, 150, 950, 206);

    SbWinRect m125 = { 0, 0, 1920, 1080 };
    SbWinRect w125 = { 0, 0, 1920, 1020 };
    assert(sb_win_placement_resolve(m125, w125, 750, 56, 1.0, 1.25, 1.0, &saved, &out));
    assert_rect_eq(out, 250, 188, 250 + 938, 188 + 70);
}

static void test_resolve_clamping_taskbar_and_unplug(void) {
    SbWinRect sf = { 0, 0, 1440, 900 };
    SbWinRect vf = sf;
    SbWinRect out = { 0 };

    // Compact 750x56 snapped to full center (720, 450) -> top = 422.
    SbWinSavedPlacement cap = sb_win_placement_capture(
        (SbWinRect){ 345, 422, 1095, 478 }, vf, 1.0, true, SB_WIN_SNAP_Y_HALF, 56.0);
    assert(cap.valid);

    // Initial launch at 750x460 keeps top pinned at 422 (422 + 460 = 882 <= 900).
    assert(sb_win_placement_resolve(sf, vf, 750, 460, 1.0, 1.0, 1.0, &cap, &out));
    assert_rect_eq(out, 345, 422, 1095, 882);

    // Compact summon keeps exact center (720, 450).
    assert(sb_win_placement_resolve(sf, vf, 750, 56, 1.0, 1.0, 1.0, &cap, &out));
    assert_rect_eq(out, 345, 422, 1095, 478);

    // Non-100% UI scale (1.25): exact center on 1920x1200, clamped for 575 pt expanded on 1440x900.
    SbWinRect tall = { 0, 0, 1920, 1200 };
    assert(sb_win_placement_resolve(tall, tall, 938, 70, 1.0, 1.0, 1.25, &cap, &out));
    assert_rect_eq(out, 491, 565, 1429, 635);
    assert(sb_win_placement_resolve(sf, vf, 938, 70, 1.0, 1.0, 1.25, &cap, &out));
    assert_rect_eq(out, 251, 325, 1189, 395); // 900 - 575 = 325

    // Taskbar added on left (60 px) and top (40 px): snapped center stays at (720, 450).
    SbWinRect inset = { 60, 40, 1440, 900 };
    assert(sb_win_placement_resolve(sf, inset, 750, 56, 1.0, 1.0, 1.0, &cap, &out));
    assert_rect_eq(out, 345, 422, 1095, 478);

    // Tall bottom taskbar (60 px -> work bottom 840): clamps top to 840 - 460 = 380.
    SbWinRect bottom_tb = { 0, 0, 1440, 840 };
    assert(sb_win_placement_resolve(sf, bottom_tb, 750, 56, 1.0, 1.0, 1.0, &cap, &out));
    assert_rect_eq(out, 345, 380, 1095, 436);

    // Upper-third snap + custom X on inset work area (40 + 860/3 = 326.667 -> top 299).
    SbWinSavedPlacement third = sb_win_placement_capture(
        (SbWinRect){ 180, 299, 930, 355 }, inset, 1.0, false, SB_WIN_SNAP_Y_THIRD, 56.0);
    assert(sb_win_placement_resolve(sf, inset, 750, 56, 1.0, 1.0, 1.0, &third, &out));
    assert_rect_eq(out, 180, 299, 930, 355);

    // Unplugged negative-origin external 1920x1080 -> smaller 1280x800 clamps cleanly.
    SbWinRect ext = { -1920, -180, 0, 900 };
    SbWinSavedPlacement ext_custom = sb_win_placement_capture(
        (SbWinRect){ -820, 320, -70, 376 }, ext, 1.0, false, SB_WIN_SNAP_Y_NONE, 56.0);
    assert(ext_custom.offset_x_pt == 1100.0 && ext_custom.top_inset_pt == 500.0);
    SbWinRect small = { 0, 0, 1280, 800 };
    assert(sb_win_placement_resolve(small, small, 750, 56, 1.0, 1.0, 1.0, &ext_custom, &out));
    assert_rect_eq(out, 530, 340, 1280, 396); // 1280-750=530, 800-460=340

    // Snapped center on unplugged external monitor re-centers on remaining 1440x900.
    SbWinSavedPlacement ext_center = sb_win_placement_capture(
        (SbWinRect){ -1335, 332, -585, 388 }, ext, 1.0, true, SB_WIN_SNAP_Y_HALF, 56.0);
    assert(sb_win_placement_resolve(sf, vf, 750, 56, 1.0, 1.0, 1.0, &ext_center, &out));
    assert_rect_eq(out, 345, 422, 1095, 478);

    // Oversized panel keeps top-left drag handle reachable at work origin.
    SbWinRect tiny = { 20, 42, 820, 542 };
    assert(sb_win_placement_resolve(tiny, tiny, 1125, 84, 1.0, 1.0, 1.5, &ext_custom, &out));
    assert_rect_eq(out, 20, 42, 1145, 126);

    // Negative offsets clamp to work top-left.
    SbWinSavedPlacement neg = {
        .valid = true, .snap_x = false, .snap_y = SB_WIN_SNAP_Y_NONE,
        .offset_x_pt = -200.0, .top_inset_pt = -50.0, .anchor_h_pt = 56.0,
    };
    assert(sb_win_placement_resolve(sf, inset, 750, 56, 1.0, 1.0, 1.0, &neg, &out));
    assert_rect_eq(out, 60, 40, 810, 96);

    // Interactive drop drag-handle clamping uses the real asymmetric header drag band
    // x = 56..580, y = 0..52 of 750 pt, derived from actual window width (w / 750).
    // At 1x (w=750): left edge must keep x + 580 >= work.left + 120 (not x + 750, which
    // would leave only the non-draggable 580..750 right-hand pills on screen!).
    SbWinRect dropped = sb_win_clamp_drag_handle((SbWinRect){ -700, 10, 50, 66 }, inset, 1.0, true);
    assert_rect_eq(dropped, 60 + 120 - 580, 40, 60 + 120 - 580 + 750, 96);
    // Right edge must keep x + 56 <= work.right - 120 (excluding the 0..56 back button).
    dropped = sb_win_clamp_drag_handle((SbWinRect){ 1400, 890, 2150, 946 }, inset, 1.0, true);
    assert_rect_eq(dropped, 1440 - 120 - 56, 900 - 40, 1440 - 120 - 56 + 750, 900 - 40 + 56);

    // At 1.5x UI scale on 100% DPI (w=1125, h=84): w_scale = 1.5 -> band [84, 870],
    // min_vis_w = 180, min_vis_h = 60 (<= band_h 78).
    dropped = sb_win_clamp_drag_handle((SbWinRect){ -1000, 890, 125, 974 }, inset, 1.0, true);
    assert_rect_eq(dropped, 60 + 180 - 870, 900 - 60, 60 + 180 - 870 + 1125, 900 - 60 + 84);
    dropped = sb_win_clamp_drag_handle((SbWinRect){ 1400, 10, 2525, 94 }, inset, 1.0, true);
    assert_rect_eq(dropped, 1440 - 180 - 84, 40, 1440 - 180 - 84 + 1125, 40 + 84);

    // Pre-WM_DPICHANGED mixed-DPI drop: 200% window (w=1500) evaluated against a 100% work area
    // still uses width-derived band [112, 1160] and min_vis_w = 240.
    dropped = sb_win_clamp_drag_handle((SbWinRect){ -1400, 200, 100, 312 }, inset, 1.0, true);
    assert_rect_eq(dropped, 60 + 240 - 1160, 200, 60 + 240 - 1160 + 1500, 312);

    // Sub-1x UI scale (0.75x -> w=563, h=42) on 100% DPI: band_h = round(563*52/750) = 39,
    // band_x0 = 42, band_x1 = 435; min_vis_w keeps 120 monitor DIPs, min_vis_h caps at band_h 39.
    dropped = sb_win_clamp_drag_handle((SbWinRect){ -500, 890, 63, 932 }, inset, 1.0, true);
    assert_rect_eq(dropped, 60 + 120 - 435, 900 - 39, 60 + 120 - 435 + 563, 900 - 39 + 42);

    // Extremely narrow work area (100 px wide) shifts an oversized resolved panel so the
    // draggable band [56, 580] fills the work area instead of hiding behind x=0..56.
    SbWinRect narrow = { 0, 0, 100, 600 };
    assert(sb_win_placement_resolve(narrow, narrow, 750, 56, 1.0, 1.0, 1.0, &cap, &out));
    assert(out.left + 56 <= narrow.left && out.left + 580 >= narrow.right);

    // Width-change repositioning (Windows boots visible at 1x, then applies UI scale):
    // 1. Topmost + saved snapped center: re-resolves BOTH X and Y, reserving 460 * ui_scale.
    //    On 1440x900 (inset bottom 900) at 1.25x (938x70): reserve = 575 -> y = 900 - 575 = 325.
    SbWinPoint pt = sb_win_placement_on_width_change(
        sf, inset, (SbWinRect){ 345, 422, 1095, 478 }, 938, 70, 1.0, 1.25, true, &cap);
    assert(pt.x == 251 && pt.y == 325);
    //    On 1920x1200 at 1.25x: exact vertical midpoint with scaled anchor_h (70) -> 600 - 35 = 565.
    pt = sb_win_placement_on_width_change(
        tall, tall, (SbWinRect){ 585, 572, 1335, 628 }, 938, 70, 1.0, 1.25, true, &cap);
    assert(pt.x == 491 && pt.y == 565);
    // 2. Topmost + saved upper-third + custom X at 1.25x: target_y = 40 + 860/3 = 326.667,
    //    ref_h = 70 -> y = round(326.667 - 35) = 292 (not stale 299).
    pt = sb_win_placement_on_width_change(
        sf, inset, (SbWinRect){ 180, 299, 930, 355 }, 938, 70, 1.0, 1.25, true, &third);
    assert(pt.x == 180 && pt.y == 292);
    // 3. Topmost + saved free placement clamped upward at 1.25x, then restored when returning to 1.0x.
    SbWinSavedPlacement low_free = sb_win_placement_capture(
        (SbWinRect){ 200, 420, 950, 476 }, vf, 1.0, false, SB_WIN_SNAP_Y_NONE, 56.0);
    pt = sb_win_placement_on_width_change(
        sf, vf, (SbWinRect){ 200, 420, 950, 476 }, 938, 70, 1.0, 1.25, true, &low_free);
    assert(pt.x == 200 && pt.y == 325);
    pt = sb_win_placement_on_width_change(
        sf, vf, (SbWinRect){ 200, 325, 1138, 395 }, 750, 56, 1.0, 1.0, true, &low_free);
    assert(pt.x == 200 && pt.y == 420);
    // 4. Topmost + no saved placement: keeps existing work-area horizontal center and top edge.
    pt = sb_win_placement_on_width_change(
        sf, inset, (SbWinRect){ 375, 200, 1125, 256 }, 900, 70, 1.0, 1.2, true, NULL);
    assert(pt.x == 60 + (1380 - 900) / 2 && pt.y == 200);
    // 5. Non-topmost (transient onboarding): ignores prior saved placement and keeps the
    //    user's dragged top-center anchored (mid_x = 575 -> 575 - 450 = 125).
    pt = sb_win_placement_on_width_change(
        sf, inset, (SbWinRect){ 200, 150, 950, 610 }, 900, 552, 1.0, 1.2, false, &cap);
    assert(pt.x == 125 && pt.y == 150);
    //    Partially off-screen onboarding drag stays aside while keeping the header band reachable.
    pt = sb_win_placement_on_width_change(
        sf, inset, (SbWinRect){ -400, 150, 350, 610 }, 900, 552, 1.0, 1.2, false, &cap);
    //    mid_x = -25 -> x = -475; band_x1 = round(900*580/750) = 696, min_vis_w = 144 -> lo_x = 60+144-696 = -492.
    assert(pt.x == -475 && pt.y == 150);
}

static void test_commit_cancellation_and_reconcile(void) {
    SbWinRect mon = { 0, 0, 1440, 900 };
    SbWinRect start = { 345, 176, 1095, 232 };
    SbWinDragState st = sb_win_drag_begin(start, (SbWinPoint){ 500, 200 }, 1.0);

    // Unmoved click does not commit.
    SbWinDragEndInput ok = {
        .panel_visible = true, .is_topmost = true,
        .esc_down = false, .lbutton_down = false,
        .final_frame = { 100, 300, 850, 356 },
    };
    assert(!sb_win_drag_should_commit(&st, ok));

    // Move to (100, 300).
    (void)sb_win_drag_step(&st, (SbWinPoint){ 255, 324 }, 750, 56, 1.0, mon, mon, 1.0, false);
    assert(sb_win_drag_should_commit(&st, ok));

    // Escape held, mouse still held, hidden, or non-topmost (onboarding #2211) all refuse commit.
    SbWinDragEndInput in = ok;
    in.esc_down = true;
    assert(!sb_win_drag_should_commit(&st, in));
    in = ok;
    in.lbutton_down = true;
    assert(!sb_win_drag_should_commit(&st, in));
    in = ok;
    in.panel_visible = false;
    assert(!sb_win_drag_should_commit(&st, in));
    in = ok;
    in.is_topmost = false;
    assert(!sb_win_drag_should_commit(&st, in));

    // Native SC_MOVE Escape revert: final_frame snapped back to start_frame while last_applied_rect differed.
    in = ok;
    in.final_frame = start;
    assert(!sb_win_drag_should_commit(&st, in));

    // Explicit cancel (e.g. WH_GETMESSAGE Escape, WM_CANCELMODE, WM_KILLFOCUS, hide, reset).
    sb_win_drag_cancel(&st);
    assert(st.cancelled && !sb_win_drag_should_commit(&st, ok));
    SbWinDragResult after = sb_win_drag_step(&st, (SbWinPoint){ 500, 446 }, 750, 56, 1.0, mon, mon, 1.0, false);
    assert(!after.moved && !after.show_x && !after.show_y);

    // Reconcile drops stale snap flags if final clamping shifted the window.
    bool sx = true;
    uint8_t sy = SB_WIN_SNAP_Y_HALF;
    sb_win_drag_reconcile_snap((SbWinRect){ 345, 422, 1095, 478 }, mon, mon, 1.0, &sx, &sy);
    assert(sx && sy == SB_WIN_SNAP_Y_HALF);
    sb_win_drag_reconcile_snap((SbWinRect){ 300, 400, 1050, 456 }, mon, mon, 1.0, &sx, &sy);
    assert(!sx && sy == SB_WIN_SNAP_Y_NONE);
}

static void test_guide_fade_and_rasterizer(void) {
    assert(sb_win_guide_fade(500.0, 1000.0, 400.0, 600.0) == 1.0);
    assert(sb_win_guide_fade(0.0, 1000.0, 400.0, 600.0) == 0.0);
    assert(sb_win_guide_fade(1000.0, 1000.0, 400.0, 600.0) == 0.0);
    double mid = sb_win_guide_fade(200.0, 1000.0, 400.0, 600.0);
    assert(fabs(mid - 0.5) < 1e-9);
    assert(sb_win_guide_fade(100.0, 1000.0, 400.0, 600.0) < mid);

    SbWinRect work = { 0, 40, 1000, 440 }; // height 400
    SbWinRect strip = { 0 };
    double center = 0.0;
    assert(sb_win_guide_strip_rect(true, 500.0, work, 1.0, &strip, &center));
    int32_t w = strip.right - strip.left;
    int32_t h = strip.bottom - strip.top;
    assert(w == 7 && h == 400 && strip.top == 40);
    assert(!sb_win_guide_strip_rect(true, -50.0, work, 1.0, &strip, &center));

    uint8_t *buf = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    assert(buf != NULL);
    sb_win_guide_render_strip(buf, w, h, true, center, 170.0, 230.0, 1.0);

    int32_t cx = (int32_t)floor(center);
    uint8_t max_near = 0u, max_edge = 0u;
    bool saw_gap = false, saw_halo = false;
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            const uint8_t *p = buf + (((size_t)y * (size_t)w + (size_t)x) * 4u);
            // Valid premultiplied grayscale BGRA.
            assert(p[0] == p[1] && p[1] == p[2] && p[0] <= p[3]);
            if (p[3] > 0u && p[0] == 0u) saw_halo = true;
        }
        uint8_t ca = buf[((size_t)y * (size_t)w + (size_t)cx) * 4u + 3u];
        if (y >= 170 && y <= 230) {
            if (ca > max_near) max_near = ca;
            if (ca == 0u) saw_gap = true;
        }
        if (y < 10 || y >= h - 10) {
            if (ca > max_edge) max_edge = ca;
        }
    }
    assert(max_near > 100u && max_near <= 165u); // 0.50 over 0.24 => 0.62 * 255 = 158
    assert(max_edge < 10u);
    assert(saw_gap);  // dashed, not solid
    assert(saw_halo); // dark flanking halo present for light wallpapers
    free(buf);

    // Horizontal strip at 200% DPI also stays strictly premultiplied and non-empty.
    assert(sb_win_guide_strip_rect(false, 240.0, work, 2.0, &strip, &center));
    w = strip.right - strip.left;
    h = strip.bottom - strip.top;
    assert(w == 1000 && h == 8);
    buf = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    assert(buf != NULL);
    sb_win_guide_render_strip(buf, w, h, false, center, 400.0, 600.0, 2.0);
    uint8_t peak = 0u;
    for (size_t i = 0u; i < (size_t)w * (size_t)h; i++) {
        const uint8_t *p = buf + i * 4u;
        assert(p[0] <= p[3]);
        if (p[3] > peak) peak = p[3];
    }
    assert(peak > 100u);
    free(buf);
}

static void test_tsv_codec_and_isolation_args(void) {
    SbWinSavedPlacement p = {
        .valid = true, .snap_x = true, .snap_y = SB_WIN_SNAP_Y_HALF,
        .offset_x_pt = -12.5, .top_inset_pt = -0.0, .anchor_h_pt = 56.0,
    };
    char buf[SB_WIN_PANEL_STORE_MAX_BYTES];
    assert(sb_win_placement_encode(&p, buf, sizeof(buf)));
    assert(strcmp(buf, "v1\t1\t2\t-12.50\t0.00\t56.00\n") == 0);

    // Round-trip including CRLF and optional missing trailing newline.
    SbWinSavedPlacement out = { 0 };
    assert(sb_win_placement_decode(buf, strlen(buf), &out));
    assert(out.valid && out.snap_x && out.snap_y == SB_WIN_SNAP_Y_HALF);
    assert(fabs(out.offset_x_pt - (-12.5)) < 1e-9);
    assert(out.top_inset_pt == 0.0 && !signbit(out.top_inset_pt));
    assert(fabs(out.anchor_h_pt - 56.0) < 1e-9);

    const char *crlf = "v1\t0\t1\t180.25\t299.75\t460.00\r\n";
    assert(sb_win_placement_decode(crlf, strlen(crlf), &out));
    assert(out.valid && !out.snap_x && out.snap_y == SB_WIN_SNAP_Y_THIRD);
    assert(fabs(out.offset_x_pt - 180.25) < 1e-9 && fabs(out.top_inset_pt - 299.75) < 1e-9);

    // Comma-decimal locale (if installed) must not affect encoding or decoding.
    const char *prev_loc = setlocale(LC_NUMERIC, NULL);
    char saved_loc[64] = { 0 };
    if (prev_loc && strlen(prev_loc) < sizeof(saved_loc)) strcpy(saved_loc, prev_loc);
    if (setlocale(LC_NUMERIC, "de_DE.UTF-8") || setlocale(LC_NUMERIC, "fr_FR.UTF-8")) {
        assert(sb_win_placement_encode(&p, buf, sizeof(buf)));
        assert(strcmp(buf, "v1\t1\t2\t-12.50\t0.00\t56.00\n") == 0);
        assert(sb_win_placement_decode(buf, strlen(buf), &out));
        assert(fabs(out.offset_x_pt - (-12.5)) < 1e-9);
    }
    if (saved_loc[0]) (void)setlocale(LC_NUMERIC, saved_loc);

    // Reject malformed, NaN, Inf, hex, exponent, whitespace, and out-of-range payloads.
    static const char *const bad[] = {
        "", "\n", "\r\n",
        "v2\t1\t2\t345\t422\t56\n",
        "v1\t1\t2\t345\t422\n",
        "v1\t1\t2\t345\t422\t56\textra\n",
        "v1\t1\t2\t345\t422\t56\n\n",
        "v1\t2\t2\t345\t422\t56\n",
        "v1\t-1\t0\t345\t422\t56\n",
        "v1\t1\t3\t345\t422\t56\n",
        "v1\t1\t2\tnan\t422\t56\n",
        "v1\t1\t2\t345\tNaN\t56\n",
        "v1\t1\t2\tinf\t422\t56\n",
        "v1\t1\t2\t345\t-inf\t56\n",
        "v1\t1\t2\t0x1p2\t422\t56\n",
        "v1\t1\t2\t1e2\t422\t56\n",
        "v1\t1\t2\t+345\t422\t56\n",
        "v1\t1\t2\t 345\t422\t56\n",
        "v1\t1\t2\t345\t422\t56 \n",
        "v1\t1\t2\t40000\t422\t56\n",
        "v1\t1\t2\t-40000\t422\t56\n",
        "v1\t1\t2\t345\t40000\t56\n",
        "v1\t1\t2\t345\t422\t0\n",
        "v1\t1\t2\t345\t422\t-56\n",
        "v1\t1\t2\t345\t422\t15\n",
        "v1\t1\t2\t345\t422\t5000\n",
        "v1\t1\t2\t.\t422\t56\n",
        "v1\t1\t2\t-\t422\t56\n",
        "v1\t1\t2\t1.2.3\t422\t56\n",
        "v1\t1\t2\t12,50\t422\t56\n",
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        out = p;
        assert(!sb_win_placement_decode(bad[i], strlen(bad[i]), &out));
        assert(!out.valid);
    }
    const char nul_payload[] = "v1\t1\t2\t345\0\t422\t56\n";
    out = p;
    assert(!sb_win_placement_decode(nul_payload, sizeof(nul_payload) - 1u, &out));
    assert(!out.valid);

    // Encode rejects NaN/Inf/invalid/small buffer.
    SbWinSavedPlacement bad_p = p;
    bad_p.offset_x_pt = NAN;
    assert(!sb_win_placement_encode(&bad_p, buf, sizeof(buf)) && buf[0] == '\0');
    bad_p = p;
    bad_p.top_inset_pt = INFINITY;
    assert(!sb_win_placement_encode(&bad_p, buf, sizeof(buf)));
    bad_p = p;
    bad_p.valid = false;
    assert(!sb_win_placement_encode(&bad_p, buf, sizeof(buf)));
    assert(!sb_win_placement_encode(&p, buf, 8u) && buf[0] == '\0');

    // Isolation CLI flags match macOS.
    assert(sb_win_placement_is_isolated_arg("--demo"));
    assert(sb_win_placement_is_isolated_arg("--headless"));
    assert(sb_win_placement_is_isolated_arg("--headless-daemon"));
    assert(sb_win_placement_is_isolated_arg("--headless-render"));
    assert(sb_win_placement_is_isolated_arg("--motion-trace"));
    assert(!sb_win_placement_is_isolated_arg("--start-hidden"));
    assert(!sb_win_placement_is_isolated_arg(NULL));
}

int main(void) {
    test_default_placement();
    test_snap_thresholds_and_hysteresis();
    test_mixed_dpi_drag_and_monitor_pick();
    test_resolve_clamping_taskbar_and_unplug();
    test_commit_cancellation_and_reconcile();
    test_guide_fade_and_rasterizer();
    test_tsv_codec_and_isolation_args();
    printf("panel_placement_win_core_test: ok\n");
    return 0;
}
