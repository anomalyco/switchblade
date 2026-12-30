// clang -std=c23 -O2 -Wall -Wextra -Werror tests/windows_win_core_test.c -o .build/windows_win_core_test
// Pure checks for clamping fixed-size Windows window origins inside the target monitor's work area.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../libs/switchblade_host/win/windows_win_core.h"

static void test_right_and_bottom_overflow(void) {
    // 1920x1040 work area, 1200x700 fixed-size window placed at Right Half (960, 0) -> (720, 0).
    int32_t x = 960, y = 0;
    wm_clamp_fixed_origin(&x, &y, 1200, 700, 0, 0, 1920, 1040);
    assert(x == 720 && y == 0);
    assert(x + 1200 == 1920 && y + 700 <= 1040);

    // Bottom Half (0, 520) with 1200x700 -> (0, 340).
    x = 0;
    y = 520;
    wm_clamp_fixed_origin(&x, &y, 1200, 700, 0, 0, 1920, 1040);
    assert(x == 0 && y == 340);

    // Bottom-Right Quarter (960, 520) with 1200x700 -> (720, 340).
    x = 960;
    y = 520;
    wm_clamp_fixed_origin(&x, &y, 1200, 700, 0, 0, 1920, 1040);
    assert(x == 720 && y == 340);

    // Bottom-Right Quarter (960, 520) with 960x800 fits horizontally but overflows vertically -> (960, 240).
    x = 960;
    y = 520;
    wm_clamp_fixed_origin(&x, &y, 960, 800, 0, 0, 1920, 1040);
    assert(x == 960 && y == 240);
    assert(x + 960 == 1920 && y + 800 == 1040);

    // A smaller fixed-size window that already fits at (960, 0) stays put.
    x = 960;
    y = 0;
    wm_clamp_fixed_origin(&x, &y, 500, 400, 0, 0, 1920, 1040);
    assert(x == 960 && y == 0);
}

static void test_negative_origin_and_oversized(void) {
    // Secondary monitor to the left: [-2560, 0) x [-1440, -40).
    int32_t x = -1280, y = -740;
    wm_clamp_fixed_origin(&x, &y, 1600, 900, -2560, -1440, 0, -40);
    assert(x == -1600 && y == -940);

    // Origin past the left/top edge clamps back to work_left/work_top (e.g. left/top taskbar).
    x = 10;
    y = 0;
    wm_clamp_fixed_origin(&x, &y, 400, 300, 48, 32, 1920, 1080);
    assert(x == 48 && y == 32);

    // Window larger than the work area anchors to the top-left edge so the title bar stays visible.
    x = 960;
    y = 520;
    wm_clamp_fixed_origin(&x, &y, 2400, 1200, 0, 0, 1920, 1040);
    assert(x == 0 && y == 0);

    // Degenerate bounds or sizes leave the origin unchanged.
    x = 100;
    y = 200;
    wm_clamp_fixed_origin(&x, &y, 0, 300, 0, 0, 1920, 0);
    assert(x == 100 && y == 200);
}

static void test_oversized_cross_monitor_anchor(void) {
    // Stacked displays: 1280x720 upper (work bottom -40) above 3840x2160 primary (work bottom 2120).
    // A 1000x1600 fixed-size window anchored at (0, -720) overlaps primary more than upper
    // (880,000 vs 720,000 px^2), yet must stay anchored on the upper display.
    WmWorkRect upper = { 0, -720, 1280, -40 };
    WmWorkRect primary = { 0, 0, 3840, 2120 };
    WmWorkRect empty = { 0, 0, 0, 0 };
    int32_t x = 0, y = -720;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, upper, primary);
    assert(x == 0 && y == -720);

    // Slightly inset (e.g. un-clamped gap or top taskbar) still anchors to the upper display.
    x = 0;
    y = -708;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, upper, primary);
    assert(x == 0 && y == -720);

    // Control: a 1000x600 window on the upper display stays entirely inside its work area
    // (same monitor for origin and rect, so origin_work is passed as empty).
    x = 0;
    y = -720;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 600, empty, upper);
    assert(x == 0 && y == -720 && y + 600 <= upper.bottom);

    // Restore back to primary (0, 0) stays on primary.
    x = 0;
    y = 0;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, empty, primary);
    assert(x == 0 && y == 0);

    // Side-by-side: a 3000x500 window anchored on a 1280x720 left display spills onto primary
    // (1720 vs 1280 px wide) and stays anchored at (-1280, 0).
    WmWorkRect left = { -1280, 0, 0, 680 };
    x = -1280;
    y = 0;
    wm_clamp_fixed_origin_best(&x, &y, 3000, 500, left, primary);
    assert(x == -1280 && y == 0);

    // A window that fits on both displays and only peeks 10 px across the seam stays with the
    // largest-overlap monitor instead of being yanked onto the left display.
    x = -10;
    y = 100;
    wm_clamp_fixed_origin_best(&x, &y, 800, 600, left, primary);
    assert(x == 0 && y == 100);

    // A tall window peeking 10 px into the upper monitor's bottom edge also stays on primary.
    x = 0;
    y = -10;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, upper, primary);
    assert(x == 0 && y == 0);

    // Degenerate rect_work falls back to origin_work; both degenerate leaves origin unchanged.
    x = 500;
    y = -720;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, upper, empty);
    assert(x == 280 && y == -720);
    x = 12;
    y = 34;
    wm_clamp_fixed_origin_best(&x, &y, 1000, 1600, empty, empty);
    assert(x == 12 && y == 34);
}

static void test_action_target_resolution(void) {
    const uint32_t pid = 4242u;
    const uint32_t other_pid = 9001u;
    const uint64_t win_a = 0x10010u;
    const uint64_t win_b = 0x10020u;

    assert(wm_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_FOCUS) == 1);
    assert(wm_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_CLOSE) == 0);
    assert(wm_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_MINIMIZE) == 0);
    assert(wm_action_allows_pid_fallback(SWITCHBLADE_WIN_OP_QUIT) == 0);
    assert(wm_action_allows_pid_fallback(0u) == 0);

    // Live matching window A is selected for every per-window op.
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_FOCUS, win_a, pid, 1, pid, win_b) == win_a);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_CLOSE, win_a, pid, 1, pid, win_b) == win_a);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_MINIMIZE, win_a, pid, 1, pid, win_b) == win_a);

    // Once A closes, Close and Minimize must never redirect to sibling window B in the same process.
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_CLOSE, win_a, pid, 0, 0u, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_MINIMIZE, win_a, pid, 0, 0u, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_FOCUS, win_a, pid, 0, 0u, win_b) == win_b);

    // A handle recycled by another process is also rejected for Close and Minimize.
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_CLOSE, win_a, pid, 1, other_pid, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_MINIMIZE, win_a, pid, 1, other_pid, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_FOCUS, win_a, pid, 1, other_pid, win_b) == win_b);

    // Missing wid or pid never targets a sibling for Close or Minimize.
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_CLOSE, 0u, pid, 0, 0u, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_MINIMIZE, 0u, pid, 0, 0u, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_FOCUS, 0u, pid, 0, 0u, win_b) == win_b);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_FOCUS, win_a, 0u, 1, 0u, win_b) == 0u);
    assert(wm_resolve_action_target(SWITCHBLADE_WIN_OP_CLOSE, win_a, 0u, 1, 0u, win_b) == 0u);
}

static void test_monitor_overlay_bounds(void) {
    int32_t ox = 0, oy = 0;
    uint32_t w = 0u, h = 0u;

    // A: 2560x1440 at 150%, right of 1920x1080 at 100% — origin stays physical (1920, 0).
    wm_monitor_overlay_bounds((WmWorkRect){ 1920, 0, 4480, 1440 }, 1.5f, &ox, &oy, &w, &h);
    assert(ox == 1920 && oy == 0 && w == 1707u && h == 960u);

    // B: 2560x1440 at 150%, left of primary — negative physical origin is not divided by scale.
    wm_monitor_overlay_bounds((WmWorkRect){ -2560, 0, 0, 1440 }, 1.5f, &ox, &oy, &w, &h);
    assert(ox == -2560 && oy == 0 && w == 1707u && h == 960u);

    // C: 3840x2160 at 200%, right of 2560x1440 at 100%.
    wm_monitor_overlay_bounds((WmWorkRect){ 2560, 0, 6400, 2160 }, 2.0f, &ox, &oy, &w, &h);
    assert(ox == 2560 && oy == 0 && w == 1920u && h == 1080u);

    // D: 3840x2160 at 200%, right of 3840x2160 at 200% (must not land in the [1920, 3840) gap).
    wm_monitor_overlay_bounds((WmWorkRect){ 3840, 0, 7680, 2160 }, 2.0f, &ox, &oy, &w, &h);
    assert(ox == 3840 && oy == 0 && w == 1920u && h == 1080u);

    // Vertically stacked scaled displays above and below primary keep physical top.
    wm_monitor_overlay_bounds((WmWorkRect){ 0, -1440, 2560, 0 }, 1.5f, &ox, &oy, &w, &h);
    assert(ox == 0 && oy == -1440 && w == 1707u && h == 960u);
    wm_monitor_overlay_bounds((WmWorkRect){ 0, 2160, 3840, 4320 }, 2.0f, &ox, &oy, &w, &h);
    assert(ox == 0 && oy == 2160 && w == 1920u && h == 1080u);

    // Controls: 100% secondary and 150% primary at (0, 0).
    wm_monitor_overlay_bounds((WmWorkRect){ 2560, 0, 4480, 1080 }, 1.0f, &ox, &oy, &w, &h);
    assert(ox == 2560 && oy == 0 && w == 1920u && h == 1080u);
    wm_monitor_overlay_bounds((WmWorkRect){ 0, 0, 2560, 1440 }, 1.5f, &ox, &oy, &w, &h);
    assert(ox == 0 && oy == 0 && w == 1707u && h == 960u);

    // Degenerate rects clamp to 16x16 pt; non-positive or NaN scale falls back to 1.0.
    wm_monitor_overlay_bounds((WmWorkRect){ 100, 200, 100, 150 }, 1.5f, &ox, &oy, &w, &h);
    assert(ox == 100 && oy == 200 && w == 16u && h == 16u);
    wm_monitor_overlay_bounds((WmWorkRect){ 100, 200, 900, 800 }, 0.0f, &ox, &oy, &w, &h);
    assert(ox == 100 && oy == 200 && w == 800u && h == 600u);
    wm_monitor_overlay_bounds((WmWorkRect){ 100, 200, 900, 800 }, 0.0f / 0.0f, &ox, &oy, &w, &h);
    assert(ox == 100 && oy == 200 && w == 800u && h == 600u);
}

int main(void) {
    test_right_and_bottom_overflow();
    test_negative_origin_and_oversized();
    test_oversized_cross_monitor_anchor();
    test_action_target_resolution();
    test_monitor_overlay_bounds();
    printf("windows_win_core_test: ok\n");
    return 0;
}
