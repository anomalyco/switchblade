// clang -std=c23 -O2 -Wall -Wextra -Werror tests/floating_note_win_core_test.c -o .build/floating_note_win_core_test -lm
// Pure C23 checks for opt-in Windows floating-note window state, F11 gating, restore-bounds
// decoding, and work-area fitting (libs/ui/win/floating_note_win_core.h).
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "../libs/ui/win/ui_win.h"
#include "../libs/ui/win/floating_note_win_core.h"

static bool near_f(float a, float b, float eps) {
    return isfinite(a) && isfinite(b) && fabsf(a - b) <= eps;
}

static void assert_state_only(const float out[6], UiWinNoteState state, float tail_guard) {
    assert(out[0] == 0.0f);
    assert(out[1] == 0.0f);
    assert(out[2] == 0.0f);
    assert(out[3] == 0.0f);
    assert(out[4] == (float)state);
    assert(out[5] == tail_guard);
}

static void test_pending_dpi_resize(void) {
    // A move from a smaller work area queues the previous fitted client (972x499).
    // Setting the requested 1000x600 on the destination fits without a further clamp.
    assert(ui_win_should_queue_resize(true, false, false, false));
    assert(!ui_win_should_queue_resize(true, true, false, false));
    assert(!ui_win_should_queue_resize(false, false, false, false));
    assert(ui_win_should_queue_resize(false, false, false, true));
    assert(ui_win_should_queue_resize(false, false, true, false));
}

static void test_opt_in_bit_and_f11_gating(void) {
    const uint64_t bit = UI_WIN_WINDOW_FLOATING_NOTE;
    assert(bit == (1uLL << 34));
    assert((bit & 0xFFFFFFFFuLL) == 0uLL);
    assert((bit & (uint64_t)UI_WINDOW_KIND_MASK) == 0uLL);
    assert((bit & (1uLL << 32)) == 0uLL);
    assert((bit & (1uLL << 33)) == 0uLL);
    assert((uint64_t)UI_WINDOW_STANDARD == UI_WIN_NOTE_KIND_STANDARD);

    // Enabled strictly for non-unified UI_WINDOW_STANDARD windows with bit 34 set.
    assert(ui_win_floating_note_enabled(UI_WINDOW_STANDARD | bit, UI_WINDOW_STANDARD, false, false, false));
    assert(ui_win_floating_note_enabled(
        UI_WINDOW_STANDARD | UI_WINDOW_START_HIDDEN | UI_WINDOW_LIGHT | UI_WINDOW_SCALE_1X | bit,
        UI_WINDOW_STANDARD, false, false, false
    ));
    assert(ui_win_floating_note_enabled(
        UI_WINDOW_STANDARD | UI_WINDOW_HEADLESS_DAEMON | UI_WINDOW_NO_KEY | bit,
        UI_WINDOW_STANDARD, false, false, false
    ));

    // Rejected without bit 34 (including all low 32-bit flags and macOS bits 32..33).
    assert(!ui_win_floating_note_enabled(UI_WINDOW_STANDARD, UI_WINDOW_STANDARD, false, false, false));
    assert(!ui_win_floating_note_enabled(0xFFFFFFFFuLL | (1uLL << 32) | (1uLL << 33),
                                         UI_WINDOW_STANDARD, false, false, false));

    // Rejected on unified toolbar, floating panel, overlay HUD, and unknown base kinds.
    assert(!ui_win_floating_note_enabled(
        UI_WINDOW_STANDARD | UI_WINDOW_UNIFIED_TOOLBAR | bit, UI_WINDOW_STANDARD, false, false, true
    ));
    assert(!ui_win_floating_note_enabled(
        UI_WINDOW_FLOATING_PANEL | bit, UI_WINDOW_FLOATING_PANEL, true, false, false
    ));
    assert(!ui_win_floating_note_enabled(
        UI_WINDOW_OVERLAY_HUD | bit, UI_WINDOW_OVERLAY_HUD, true, true, false
    ));
    assert(!ui_win_floating_note_enabled(bit, UI_WINDOW_STANDARD, true, false, false));
    assert(!ui_win_floating_note_enabled(bit, UI_WINDOW_STANDARD, false, true, false));
    assert(!ui_win_floating_note_enabled(3uLL | bit, 3uLL, false, false, false));
    assert(!ui_win_floating_note_enabled(0x7FuLL | bit, 0x7FuLL, false, false, false));

    // F11 fullscreen is disabled for floating-note windows only; other standard windows keep it.
    assert(ui_win_allows_f11_fullscreen(false, false, false, false, false, false, true));
    assert(ui_win_allows_f11_fullscreen(false, false, false, false, false, true, false));
    assert(!ui_win_allows_f11_fullscreen(false, false, false, false, false, false, false));
    assert(!ui_win_allows_f11_fullscreen(false, false, false, true, false, false, true));
    assert(!ui_win_allows_f11_fullscreen(false, false, false, true, false, true, false));
    assert(!ui_win_allows_f11_fullscreen(false, false, false, true, false, true, true));
    assert(!ui_win_allows_f11_fullscreen(true, false, false, false, false, false, true));
    assert(!ui_win_allows_f11_fullscreen(false, true, false, false, false, false, true));
    assert(!ui_win_allows_f11_fullscreen(false, false, true, false, false, false, true));
    assert(!ui_win_allows_f11_fullscreen(false, false, false, false, true, false, true));

    // Extended 5-slot blood_ui_panel_origin activates strictly when floating_note && xy_cap >= 5.
    const uint64_t caps[] = { 0uLL, 1uLL, 2uLL, 3uLL, 4uLL, 5uLL, 6uLL, 16uLL, UINT64_MAX };
    for (size_t i = 0u; i < sizeof(caps) / sizeof(caps[0]); i++) {
        assert(!ui_win_note_uses_extended_origin(false, caps[i]));
        assert(ui_win_note_uses_extended_origin(true, caps[i]) == (caps[i] >= 5uLL));
    }
}

static void test_state_guards_scale_and_show_cmd(void) {
    // Visible states.
    assert(ui_win_classify_note_state(false, false, false, true, 1u) == UI_WIN_NOTE_STATE_NORMAL);
    assert(ui_win_classify_note_state(false, true, false, true, 3u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(ui_win_classify_note_state(true, false, false, true, 2u) == UI_WIN_NOTE_STATE_MINIMIZED);

    // Hidden states: GetWindowPlacement may report SW_HIDE (0) or fail; IsIconic/IsZoomed win.
    assert(ui_win_classify_note_state(false, false, false, true, 0u) == UI_WIN_NOTE_STATE_NORMAL);
    assert(ui_win_classify_note_state(false, true, false, true, 0u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(ui_win_classify_note_state(false, true, false, false, 0u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(ui_win_classify_note_state(true, false, false, true, 0u) == UI_WIN_NOTE_STATE_MINIMIZED);
    assert(ui_win_classify_note_state(true, false, false, false, 0u) == UI_WIN_NOTE_STATE_MINIMIZED);
    // Minimized-from-maximized stays state 2 while iconic, even when latched for maximized restore.
    assert(ui_win_classify_note_state(true, false, true, true, 0u) == UI_WIN_NOTE_STATE_MINIMIZED);
    assert(ui_win_classify_note_state(true, true, true, true, 3u) == UI_WIN_NOTE_STATE_MINIMIZED);
    // Live IsZoomed beats a conflicting wp.showCmd; latched hidden maximize covers cleared style.
    assert(ui_win_classify_note_state(false, true, false, true, 2u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(ui_win_classify_note_state(false, false, true, true, 0u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    // wp.showCmd fallback is consulted only when have_wp is true.
    assert(ui_win_classify_note_state(false, false, false, true, 2u) == UI_WIN_NOTE_STATE_MINIMIZED);
    assert(ui_win_classify_note_state(false, false, false, true, 3u) == UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(ui_win_classify_note_state(false, false, false, false, 2u) == UI_WIN_NOTE_STATE_NORMAL);
    assert(ui_win_classify_note_state(false, false, false, false, 3u) == UI_WIN_NOTE_STATE_NORMAL);

    // Hide-time maximize latch.
    assert(!ui_win_note_should_latch_maximized(false, false, false));
    assert(!ui_win_note_should_latch_maximized(false, false, true));
    assert(ui_win_note_should_latch_maximized(false, true, false));
    assert(!ui_win_note_should_latch_maximized(true, false, false));
    assert(ui_win_note_should_latch_maximized(true, false, true));

    // Geometry-mutation guard applies only to floating-note windows in non-normal states.
    assert(!ui_win_note_blocks_geom_mutation(false, true, true, true));
    assert(!ui_win_note_blocks_geom_mutation(true, false, false, false));
    assert(ui_win_note_blocks_geom_mutation(true, true, false, false));
    assert(ui_win_note_blocks_geom_mutation(true, false, true, false));
    assert(ui_win_note_blocks_geom_mutation(true, false, false, true));

    // set_ui_scale routing: maximized remeasures client without resizing HWND; minimized keeps HWND.
    assert(ui_win_note_scale_action(false, true, false, false) == UI_WIN_NOTE_SCALE_RESIZE_HWND);
    assert(ui_win_note_scale_action(false, false, true, true) == UI_WIN_NOTE_SCALE_RESIZE_HWND);
    assert(ui_win_note_scale_action(true, false, false, false) == UI_WIN_NOTE_SCALE_RESIZE_HWND);
    assert(ui_win_note_scale_action(true, false, true, false) == UI_WIN_NOTE_SCALE_REMEASURE_MAXIMIZED);
    assert(ui_win_note_scale_action(true, false, true, true) == UI_WIN_NOTE_SCALE_REMEASURE_MAXIMIZED);
    assert(ui_win_note_scale_action(true, true, false, false) == UI_WIN_NOTE_SCALE_KEEP_HWND);
    assert(ui_win_note_scale_action(true, true, false, true) == UI_WIN_NOTE_SCALE_KEEP_HWND);
    assert(ui_win_note_scale_action(true, true, true, true) == UI_WIN_NOTE_SCALE_KEEP_HWND);
    assert(ui_win_note_scale_action(true, false, false, true) == UI_WIN_NOTE_SCALE_KEEP_HWND);

    // ShowWindow command preserves maximized across hide/show and minimize-while-maximized.
    assert(ui_win_floating_note_show_cmd(false, true, false, false, false) == UI_WIN_SW_SHOW);
    assert(ui_win_floating_note_show_cmd(false, false, false, false, false) == UI_WIN_SW_SHOW);
    assert(ui_win_floating_note_show_cmd(false, true, false, true, true) == UI_WIN_SW_SHOWMAXIMIZED);
    assert(ui_win_floating_note_show_cmd(false, true, false, true, false) == UI_WIN_SW_SHOWMAXIMIZED);
    assert(ui_win_floating_note_show_cmd(false, true, false, false, true) == UI_WIN_SW_SHOWMAXIMIZED);
    assert(ui_win_floating_note_show_cmd(false, false, false, true, false) == UI_WIN_SW_SHOW);
    assert(ui_win_floating_note_show_cmd(false, true, true, false, false) == UI_WIN_SW_RESTORE);
    assert(ui_win_floating_note_show_cmd(false, false, true, false, false) == UI_WIN_SW_RESTORE);
    assert(ui_win_floating_note_show_cmd(false, true, true, false, true) == UI_WIN_SW_SHOWMAXIMIZED);
    // Non-activating show uses SW_SHOWNA (not SW_SHOWNOACTIVATE) when maximized.
    assert(ui_win_floating_note_show_cmd(true, true, false, false, false) == UI_WIN_SW_SHOWNOACTIVATE);
    assert(ui_win_floating_note_show_cmd(true, true, false, true, false) == UI_WIN_SW_SHOWNA);
    assert(ui_win_floating_note_show_cmd(true, true, false, false, true) == UI_WIN_SW_SHOWNA);
    assert(ui_win_floating_note_show_cmd(true, true, true, false, false) == UI_WIN_SW_SHOWNOACTIVATE);
}

static void test_client_px_to_pt_and_scale(void) {
    assert(near_f(ui_win_note_effective_scale(1.5f, 1.25f), 1.875f, 1e-6f));
    assert(near_f(ui_win_note_effective_scale(0.5f, 0.75f), 0.5f, 1e-6f));
    assert(near_f(ui_win_note_effective_scale(0.0f, -1.0f), 1.0f, 1e-6f));
    assert(near_f(ui_win_note_effective_scale(NAN, INFINITY), 1.0f, 1e-6f));

    // Round-trip across fractional DPI and UI scales (mirrors resize_hwnd_for_shell and state 0).
    const float dpis[] = { 1.0f, 1.25f, 1.5f, 1.75f, 2.0f };
    const float uis[] = { 0.75f, 1.0f, 1.15f, 1.25f, 1.6f };
    for (size_t i = 0u; i < sizeof(dpis) / sizeof(dpis[0]); i++) {
        for (size_t j = 0u; j < sizeof(uis) / sizeof(uis[0]); j++) {
            float es = ui_win_note_effective_scale(dpis[i], uis[j]);
            int64_t pw = (int64_t)llround(420.0 * (double)es);
            int64_t ph = (int64_t)llround(360.0 * (double)es);
            uint32_t w = 0u, h = 0u;
            assert(ui_win_note_client_px_to_pt(pw, ph, es, &w, &h));
            if (es >= 1.0f) {
                assert(w == 420u && h == 360u);
            } else {
                // Sub-1x effective scales map adjacent logical points to the same pixel (<= 1 pt).
                assert((w >= 419u && w <= 421u) && (h >= 359u && h <= 361u));
                assert((int64_t)llround((double)w * (double)es) == pw);
                assert((int64_t)llround((double)h * (double)es) == ph);
            }
        }
    }

    // Maximized set_ui_scale remeasurement: 1920x1001 px at 1.0 -> 1.5 UI scale.
    uint32_t w = 0u, h = 0u;
    assert(ui_win_note_client_px_to_pt(1920, 1001, 1.5f, &w, &h));
    assert(w == 1280u && h == 667u);

    // Post-restore clamping and invalid inputs.
    assert(ui_win_note_client_px_to_pt(1, 1, 3.0f, &w, &h) && w == 1u && h == 1u);
    assert(ui_win_note_client_px_to_pt(100000, 100000, 1.0f, &w, &h) && w == 16384u && h == 16384u);
    assert(!ui_win_note_client_px_to_pt(0, 100, 1.0f, &w, &h));
    assert(!ui_win_note_client_px_to_pt(100, -5, 1.0f, &w, &h));
    assert(!ui_win_note_client_px_to_pt(100, 100, 0.0f, &w, &h));
    assert(!ui_win_note_client_px_to_pt(100, 100, NAN, &w, &h));
    assert(!ui_win_note_client_px_to_pt(100, 100, INFINITY, &w, &h));
    assert(!ui_win_note_client_px_to_pt(100, 100, 1.0f, NULL, &h));
    assert(!ui_win_note_client_px_to_pt(100, 100, 1.0f, &w, NULL));
}

static void test_decode_restore_bounds(void) {
    const float guard = -999.0f;
    float out[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, guard };

    // Bottom taskbar (no workspace offset), 100% DPI, 1.0 UI scale, 16x39 native chrome.
    UiWinRectI32 mon = { 0, 0, 1920, 1080 };
    UiWinRectI32 work_bot = { 0, 0, 1920, 1032 };
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 80, 100 + 420 + 16, 80 + 360 + 39 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(near_f(out[0], 100.0f, 1e-4f) && near_f(out[1], 80.0f, 1e-4f));
    assert(out[2] == 420.0f && out[3] == 360.0f && out[4] == 1.0f && out[5] == guard);

    // Combined left (60 px) + top (40 px) appbars: workspace (0, 0) maps to screen (60, 40).
    UiWinRectI32 work_lt = { 60, 40, 1920, 1080 };
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 0, 0, 436, 399 },
        mon, work_lt, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert(near_f(out[0], 60.0f, 1e-4f) && near_f(out[1], 40.0f, 1e-4f));
    assert(out[2] == 420.0f && out[3] == 360.0f && out[4] == 2.0f && out[5] == guard);

    // WS_EX_TOOLWINDOW rcNormalPosition is already in screen coordinates (no workspace offset).
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 120, 536, 519 },
        mon, work_lt, true, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(near_f(out[0], 100.0f, 1e-4f) && near_f(out[1], 120.0f, 1e-4f));
    assert(out[2] == 420.0f && out[3] == 360.0f && out[4] == 1.0f);

    // Secondary 150% monitor with 60 px top taskbar and 1.25 UI scale (es = 1.875), 24x58 chrome.
    // Logical origin (2020, 100) -> screen (2070, 150) -> workspace (2070, 90).
    // Logical client (420, 360) -> (788, 675) px -> outer (812, 733) px.
    UiWinRectI32 mon2 = { 1920, 0, 4800, 1620 };
    UiWinRectI32 work2 = { 1920, 60, 4800, 1620 };
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 2070, 90, 2070 + 812, 90 + 733 },
        mon2, work2, false, 24, 58, 1.5f, 1.25f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(near_f(out[0], 2020.0f, 1e-3f) && near_f(out[1], 100.0f, 1e-3f));
    assert(out[2] == 420.0f && out[3] == 360.0f && out[4] == 1.0f);

    // Negative-coordinate 200% secondary monitor with 80 px left taskbar and 0.75 UI scale (es = 1.5).
    // Screen (-3600, 200) -> logical (-3840 + 240/2, 0 + 200/2) = (-3720, 100).
    // Workspace = (-3680, 200). Client 500x400 pt -> 750x600 px + 32x78 chrome = 782x678 px.
    UiWinRectI32 mon_neg = { -3840, 0, 0, 2160 };
    UiWinRectI32 work_neg = { -3760, 0, 0, 2064 };
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ -3680, 200, -3680 + 782, 200 + 678 },
        mon_neg, work_neg, false, 32, 78, 2.0f, 0.75f, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert(near_f(out[0], -3720.0f, 1e-3f) && near_f(out[1], 100.0f, 1e-3f));
    assert(out[2] == 500.0f && out[3] == 400.0f && out[4] == 2.0f);

    // Deliberate partial placement at the exact 32x24 pt overlap threshold is accepted (2x -> 64x48 px).
    UiWinRectI32 mon_2x = { 0, 0, 3840, 2160 };
    UiWinRectI32 work_2x = { 0, 0, 3840, 2064 };
    assert(ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ -736, 2016, 64, 2616 },
        mon_2x, work_2x, false, 32, 78, 2.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(near_f(out[0], -368.0f, 1e-3f) && near_f(out[1], 1008.0f, 1e-3f));
    assert(out[2] == 384.0f && out[3] == 261.0f && out[4] == 1.0f);

    // One pixel below the 32x24 pt overlap threshold (e.g. unplugged-monitor border sliver) is rejected.
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ -737, 2016, 63, 2616 },
        mon_2x, work_2x, false, 32, 78, 2.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    out[0] = out[1] = out[2] = out[3] = 77.0f;
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 1913, 100, 2349, 499 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MINIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 1009, 536, 1408 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    // Shifted off the right edge of rcWork once the 60 px left-taskbar offset is added.
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 1880, 100, 2316, 499 },
        mon, work_lt, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    // Minimized (-32000, -32000) sentinel, empty/inverted rects, chrome >= outer, overflow, bad scales.
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ -32000, -32000, -31840, -31972 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MINIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 100, 400 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 116, 400 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 139 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MINIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, -1, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ INT32_MAX - 10, 0, INT32_MAX, 400 },
        mon, work_lt, false, 0, 0, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MAXIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, 16, 39, 0.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, 16, 39, NAN, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, 16, 39, 65.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, 16, 39, 1.0f, INFINITY, UI_WIN_NOTE_STATE_MINIMIZED, out
    ));
    assert_state_only(out, UI_WIN_NOTE_STATE_MINIMIZED, guard);

    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        (UiWinRectI32){ 0, 0, 0, 1080 }, work_bot, false, 16, 39, 1.0f, 1.0f,
        UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, (UiWinRectI32){ 0, 100, 1920, 50 }, false, 16, 39, 1.0f, 1.0f,
        UI_WIN_NOTE_STATE_MAXIMIZED, out
    ));

    // NULL safety.
    ui_win_write_note_state_only(NULL, UI_WIN_NOTE_STATE_MAXIMIZED);
    assert(!ui_win_decode_note_restore_bounds(
        (UiWinRectI32){ 100, 100, 500, 400 },
        mon, work_bot, false, 16, 39, 1.0f, 1.0f, UI_WIN_NOTE_STATE_MAXIMIZED, NULL
    ));
}

static void test_fit_floating_note_rect(void) {
    int32_t x, y, w, h;

    // Client sized to 1280x720 work area + 16x39 frame = 1296x759 shrinks to fit including frame.
    x = 100; y = 50; w = 1296; h = 759;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 0 && y == 0 && w == 1280 && h == 720);

    // Oversized height only: preserves deliberate partial left overhang.
    x = -150; y = 100; w = 436; h = 759;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == -150 && y == 0 && w == 436 && h == 720);

    // Oversized width only: anchors at work_l (never strands off-screen) and keeps partial y.
    x = -1500; y = 500; w = 2000; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 0 && y == 500 && w == 1280 && h == 399);

    // Non-oversized deliberate partial placements stay untouched (left, flush -8, right, bottom, exact).
    x = -150; y = 500; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == -150 && y == 500 && w == 436 && h == 399);

    x = -8; y = 0; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == -8 && y == 0 && w == 436 && h == 399);

    x = 1000; y = 120; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 1000 && y == 120 && w == 436 && h == 399);

    x = 100; y = 80; w = 1280; h = 720;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 100 && y == 80 && w == 1280 && h == 720);

    // Titlebar rescued from behind a top (40 px) or bottom taskbar while keeping partial x.
    x = 1000; y = 10; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 40, 1280, 720, 31, 296, 239, true));
    assert(x == 1000 && y == 40 && w == 436 && h == 399);

    x = -100; y = 700; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 40, 1280, 720, 31, 296, 239, true));
    assert(x == -100 && y == 689 && w == 436 && h == 399);

    // Completely off-screen non-oversized window is left untouched for Blood to center.
    x = 100; y = -1000; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 100 && y == -1000 && w == 436 && h == 399);

    x = 2500; y = -20; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, true));
    assert(x == 2500 && y == -20 && w == 436 && h == 399);

    // preserve_partial == false fully clamps both axes inside the work area.
    x = 1000; y = 500; w = 436; h = 399;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 296, 239, false));
    assert(x == 844 && y == 321 && w == 436 && h == 399);

    // Tiny work area smaller than outer min size honors min_w/min_h, anchors at top-left, idempotent.
    x = 50; y = 60; w = 600; h = 500;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 20, 30, 320, 280, 31, 464, 359, true));
    assert(x == 20 && y == 30 && w == 464 && h == 359);
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 20, 30, 320, 280, 31, 464, 359, true));
    assert(x == 20 && y == 30 && w == 464 && h == 359);

    x = 50; y = 60; w = 600; h = 500;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, 20, 30, 320, 280, 31, 464, 359, false));
    assert(x == 20 && y == 30 && w == 464 && h == 359);

    // Negative-coordinate secondary monitor with left/top appbar offsets.
    x = -1800; y = -50; w = 2200; h = 1200;
    assert(ui_win_fit_floating_note_rect(&x, &y, &w, &h, -1860, -60, 0, 940, 31, 0, 0, true));
    assert(x == -1860 && y == -60 && w == 1860 && h == 1000);

    // Invalid inputs fail without mutating outputs.
    x = 10; y = 20; w = 0; h = 100;
    assert(!ui_win_fit_floating_note_rect(&x, &y, &w, &h, 0, 0, 1280, 720, 31, 0, 0, true));
    assert(x == 10 && y == 20 && w == 0 && h == 100);
    w = 100;
    assert(!ui_win_fit_floating_note_rect(&x, &y, &w, &h, 100, 0, 100, 720, 31, 0, 0, true));
    assert(!ui_win_fit_floating_note_rect(NULL, &y, &w, &h, 0, 0, 1280, 720, 31, 0, 0, true));
}

int main(void) {
    test_opt_in_bit_and_f11_gating();
    test_pending_dpi_resize();
    test_state_guards_scale_and_show_cmd();
    test_client_px_to_pt_and_scale();
    test_decode_restore_bounds();
    test_fit_floating_note_rect();
    printf("floating_note_win_core_test: ok\n");
    return 0;
}
