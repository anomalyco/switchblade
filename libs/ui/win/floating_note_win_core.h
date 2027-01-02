// Pure C23 state, restore-bounds, and work-area fitting helpers for opt-in Windows floating-note
// standard windows (UI_WIN_WINDOW_FLOATING_NOTE). No Win32 headers so unit tests run on any host.
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

// Windows-only blood_ui_open `kind` extension bit for non-unified UI_WINDOW_STANDARD windows
// (bit 34, disjoint from upstream 32-bit UI_WINDOW_* flags and macOS extension bits 32..33).
// Ignored on floating panels, overlay HUDs, and UI_WINDOW_UNIFIED_TOOLBAR windows.
#ifndef UI_WIN_WINDOW_FLOATING_NOTE
#define UI_WIN_WINDOW_FLOATING_NOTE (1uLL << 34)
#endif

// Matches UI_WINDOW_STANDARD in libs/ui/ui_host_abi.h (verified with static_assert in shell_win.c).
#define UI_WIN_NOTE_KIND_STANDARD 0uLL

// Win32 ShowWindow / WINDOWPLACEMENT constants (verified with static_assert in shell_win.c).
#define UI_WIN_SW_SHOWMINIMIZED   2
#define UI_WIN_SW_SHOWMAXIMIZED   3
#define UI_WIN_SW_SHOWNOACTIVATE  4
#define UI_WIN_SW_SHOW            5
#define UI_WIN_SW_SHOWNA          8
#define UI_WIN_SW_RESTORE         9
#define UI_WIN_WPF_RESTORETOMAX   0x0002u

// Minimum meaningful overlap (in monitor-DPI-scaled logical points) with a monitor's work area
// before treating GetWindowPlacement::rcNormalPosition as accessible (rejects off-screen bounds
// and invisible resize-border slivers left behind by an unplugged adjacent monitor).
#define UI_WIN_NOTE_MIN_OVERLAP_W_PT 32.0
#define UI_WIN_NOTE_MIN_OVERLAP_H_PT 24.0

// Maximum logical dimension in points (matches shell_win.c's WM_SIZE / set_logical_size cap).
#define UI_WIN_NOTE_MAX_DIM_PT 16384u

// Window state written to xy_out[4] by 5-slot blood_ui_panel_origin when
// UI_WIN_WINDOW_FLOATING_NOTE is active and xy_cap >= 5.
typedef enum UiWinNoteState {
    UI_WIN_NOTE_STATE_NORMAL    = 0,
    UI_WIN_NOTE_STATE_MAXIMIZED = 1,
    UI_WIN_NOTE_STATE_MINIMIZED = 2,
} UiWinNoteState;

typedef struct UiWinRectI32 {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} UiWinRectI32;

// True only for non-unified UI_WINDOW_STANDARD windows with UI_WIN_WINDOW_FLOATING_NOTE set.
static inline bool ui_win_floating_note_enabled(
    uint64_t kind, uint64_t base_kind, bool is_panel, bool is_overlay, bool unified_toolbar
) {
    return base_kind == UI_WIN_NOTE_KIND_STANDARD
        && !is_panel && !is_overlay && !unified_toolbar
        && (kind & UI_WIN_WINDOW_FLOATING_NOTE) != 0uLL;
}

// True when bare VK_F11 may toggle borderless fullscreen on a window.
// Floating-note windows always return false (delivering bare VK_F11 as UI_KEY_F11 instead).
static inline bool ui_win_allows_f11_fullscreen(
    bool is_panel, bool is_overlay, bool no_key, bool floating_note,
    bool titlebar_no_f11, bool fullscreen, bool has_thickframe
) {
    if (is_panel || is_overlay || no_key || floating_note || titlebar_no_f11) return false;
    // Entering fullscreen strips WS_OVERLAPPEDWINDOW (including WS_THICKFRAME), so still allow exit.
    if (fullscreen) return true;
    return has_thickframe;
}

// A queued DPI resize can be stale even when the final requested size needed no clamping.
static inline bool ui_win_should_queue_resize(bool queued, bool matches, bool force, bool changed) {
    return queued ? !matches : (force || changed);
}

// True when blood_ui_panel_origin should use the extended 5-slot floating-note layout.
static inline bool ui_win_note_uses_extended_origin(bool floating_note, uint64_t xy_cap) {
    return floating_note && xy_cap >= 5uLL;
}

// Classifies a floating-note HWND as normal (0), maximized (1), or minimized (2).
// Live IsIconic/IsZoomed always take precedence (including while hidden, where GetWindowPlacement
// may report SW_HIDE), and minimized takes precedence over maximized.
static inline UiWinNoteState ui_win_classify_note_state(
    bool is_iconic, bool is_zoomed, bool hidden_restore_maximized,
    bool have_wp, uint32_t wp_show_cmd
) {
    if (is_iconic) return UI_WIN_NOTE_STATE_MINIMIZED;
    if (is_zoomed) return UI_WIN_NOTE_STATE_MAXIMIZED;
    if (have_wp && wp_show_cmd == (uint32_t)UI_WIN_SW_SHOWMINIMIZED) {
        return UI_WIN_NOTE_STATE_MINIMIZED;
    }
    if (hidden_restore_maximized ||
        (have_wp && wp_show_cmd == (uint32_t)UI_WIN_SW_SHOWMAXIMIZED)) {
        return UI_WIN_NOTE_STATE_MAXIMIZED;
    }
    return UI_WIN_NOTE_STATE_NORMAL;
}

// How blood_ui_set_ui_scale should handle a live HWND after updating ui_scale.
typedef enum UiWinNoteScaleAction {
    UI_WIN_NOTE_SCALE_RESIZE_HWND         = 0, // Normal (or non-floating-note): resize HWND.
    UI_WIN_NOTE_SCALE_REMEASURE_MAXIMIZED = 1, // Maximized: keep HWND, remeasure client, emit resize.
    UI_WIN_NOTE_SCALE_KEEP_HWND           = 2, // Minimized (or latched hidden max): keep HWND untouched.
} UiWinNoteScaleAction;

static inline UiWinNoteScaleAction ui_win_note_scale_action(
    bool floating_note, bool is_iconic, bool is_zoomed, bool hidden_restore_maximized
) {
    if (!floating_note) return UI_WIN_NOTE_SCALE_RESIZE_HWND;
    if (is_iconic) return UI_WIN_NOTE_SCALE_KEEP_HWND;
    if (is_zoomed) return UI_WIN_NOTE_SCALE_REMEASURE_MAXIMIZED;
    if (hidden_restore_maximized) return UI_WIN_NOTE_SCALE_KEEP_HWND;
    return UI_WIN_NOTE_SCALE_RESIZE_HWND;
}

// True when hiding a floating-note HWND should remember to restore it maximized on the next show.
static inline bool ui_win_note_should_latch_maximized(
    bool is_iconic, bool is_zoomed, bool wpf_restore_to_maximized
) {
    return is_zoomed || (is_iconic && wpf_restore_to_maximized);
}

// True when programmatic origin/size calls must not manipulate the live HWND.
// Non-floating-note windows always return false so other standard windows stay unchanged.
static inline bool ui_win_note_blocks_geom_mutation(
    bool floating_note, bool is_iconic, bool is_zoomed, bool hidden_restore_maximized
) {
    if (!floating_note) return false;
    return is_iconic || is_zoomed || hidden_restore_maximized;
}

// Chooses the Win32 ShowWindow command for showing a floating-note window while preserving
// maximized state across hide/show (and across minimize-while-maximized -> hide -> show).
static inline int ui_win_floating_note_show_cmd(
    bool non_activating, bool was_hidden, bool is_iconic, bool is_zoomed, bool restore_maximized
) {
    if (non_activating) {
        // SW_SHOWNOACTIVATE acts like SW_SHOWNORMAL and un-maximizes; SW_SHOWNA keeps WS_MAXIMIZE.
        if (!is_iconic && (is_zoomed || restore_maximized)) return UI_WIN_SW_SHOWNA;
        return UI_WIN_SW_SHOWNOACTIVATE;
    }
    if (is_iconic) {
        return restore_maximized ? UI_WIN_SW_SHOWMAXIMIZED : UI_WIN_SW_RESTORE;
    }
    if (restore_maximized || (was_hidden && is_zoomed)) {
        return UI_WIN_SW_SHOWMAXIMIZED;
    }
    return UI_WIN_SW_SHOW;
}

// Effective pixel-per-logical-point scale (matches shell_win.c's effective_scale).
static inline float ui_win_note_effective_scale(float dpi_scale, float ui_scale) {
    float bs = (isfinite(dpi_scale) && dpi_scale > 0.0f) ? dpi_scale : 1.0f;
    float us = (isfinite(ui_scale) && ui_scale > 0.0f) ? ui_scale : 1.0f;
    float es = bs * us;
    if (!isfinite(es) || es < 0.5f) return 0.5f;
    return es;
}

// Converts positive physical client dimensions to rounded logical points clamped to [1, 16384].
static inline bool ui_win_note_client_px_to_pt(
    int64_t client_w_px, int64_t client_h_px, float eff_scale,
    uint32_t *w_pt_out, uint32_t *h_pt_out
) {
    if (!w_pt_out || !h_pt_out) return false;
    if (client_w_px <= 0 || client_h_px <= 0) return false;
    if (!isfinite(eff_scale) || eff_scale <= 0.0f) return false;
    double dw = (double)client_w_px / (double)eff_scale;
    double dh = (double)client_h_px / (double)eff_scale;
    if (!isfinite(dw) || !isfinite(dh) || dw <= 0.0 || dh <= 0.0) return false;
    if (dw < 1.0) dw = 1.0;
    if (dh < 1.0) dh = 1.0;
    if (dw > (double)UI_WIN_NOTE_MAX_DIM_PT) dw = (double)UI_WIN_NOTE_MAX_DIM_PT;
    if (dh > (double)UI_WIN_NOTE_MAX_DIM_PT) dh = (double)UI_WIN_NOTE_MAX_DIM_PT;
    *w_pt_out = (uint32_t)llround(dw);
    *h_pt_out = (uint32_t)llround(dh);
    return true;
}

// Writes [0, 0, 0, 0, state] into `out[0..4]` when restore bounds are inaccessible so Blood
// retains its last normal geometry while still observing the current window state.
static inline void ui_win_write_note_state_only(float *out, UiWinNoteState state) {
    if (!out) return;
    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    out[3] = 0.0f;
    out[4] = (float)state;
}

// Converts GetWindowPlacement::rcNormalPosition (workspace coordinates unless `is_toolwindow`)
// for a maximized/minimized floating-note window into `out[0..4]`:
//   [normal_outer_x, normal_outer_y, normal_client_w_pt, normal_client_h_pt, state]
// Outer (x, y) uses shell_win.c's disjoint per-monitor logical space (anchored at physical
// rcMonitor.left/top, offset scaled by 1 / mon_scale). Client (w, h) subtracts native chrome
// (frame_w, frame_h) and divides by max(0.5, mon_scale * ui_scale).
// Returns true when restore bounds are accessible and valid; otherwise writes [0, 0, 0, 0, state]
// and returns false.
static inline bool ui_win_decode_note_restore_bounds(
    UiWinRectI32 rc_normal, UiWinRectI32 rc_mon, UiWinRectI32 rc_work,
    bool is_toolwindow, int64_t frame_w, int64_t frame_h,
    float mon_scale, float ui_scale, UiWinNoteState state, float *out
) {
    if (!out) return false;
    ui_win_write_note_state_only(out, state);

    if (!isfinite(mon_scale) || mon_scale <= 0.0f || mon_scale > 64.0f) return false;
    if (!isfinite(ui_scale) || ui_scale <= 0.0f || ui_scale > 64.0f) return false;
    if (rc_normal.right <= rc_normal.left || rc_normal.bottom <= rc_normal.top) return false;
    if (rc_mon.right <= rc_mon.left || rc_mon.bottom <= rc_mon.top) return false;
    if (rc_work.right <= rc_work.left || rc_work.bottom <= rc_work.top) return false;
    if (frame_w < 0 || frame_h < 0) return false;

    // Workspace -> virtual-screen coordinates (top/left taskbars and appbars shift rcWork).
    int64_t dx = is_toolwindow ? 0 : ((int64_t)rc_work.left - (int64_t)rc_mon.left);
    int64_t dy = is_toolwindow ? 0 : ((int64_t)rc_work.top - (int64_t)rc_mon.top);
    int64_t sl = (int64_t)rc_normal.left + dx;
    int64_t st = (int64_t)rc_normal.top + dy;
    int64_t sr = (int64_t)rc_normal.right + dx;
    int64_t sb = (int64_t)rc_normal.bottom + dy;
    if (sl < INT32_MIN || sl > INT32_MAX || st < INT32_MIN || st > INT32_MAX ||
        sr < INT32_MIN || sr > INT32_MAX || sb < INT32_MIN || sb > INT32_MAX) {
        return false;
    }

    int64_t outer_w = sr - sl;
    int64_t outer_h = sb - st;
    if (outer_w <= frame_w || outer_h <= frame_h) return false;

    int64_t work_w = (int64_t)rc_work.right - (int64_t)rc_work.left;
    int64_t work_h = (int64_t)rc_work.bottom - (int64_t)rc_work.top;
    int64_t ix0 = sl > (int64_t)rc_work.left ? sl : (int64_t)rc_work.left;
    int64_t iy0 = st > (int64_t)rc_work.top ? st : (int64_t)rc_work.top;
    int64_t ix1 = sr < (int64_t)rc_work.right ? sr : (int64_t)rc_work.right;
    int64_t iy1 = sb < (int64_t)rc_work.bottom ? sb : (int64_t)rc_work.bottom;
    if (ix1 <= ix0 || iy1 <= iy0) return false;

    int64_t need_w = (int64_t)llround(ceil(UI_WIN_NOTE_MIN_OVERLAP_W_PT * (double)mon_scale));
    int64_t need_h = (int64_t)llround(ceil(UI_WIN_NOTE_MIN_OVERLAP_H_PT * (double)mon_scale));
    if (need_w > outer_w) need_w = outer_w;
    if (need_w > work_w) need_w = work_w;
    if (need_h > outer_h) need_h = outer_h;
    if (need_h > work_h) need_h = work_h;
    if (need_w < 1) need_w = 1;
    if (need_h < 1) need_h = 1;
    if (ix1 - ix0 < need_w || iy1 - iy0 < need_h) return false;

    double lx = (double)rc_mon.left + (double)(sl - (int64_t)rc_mon.left) / (double)mon_scale;
    double ly = (double)rc_mon.top + (double)(st - (int64_t)rc_mon.top) / (double)mon_scale;
    float fx = (float)lx;
    float fy = (float)ly;
    if (!isfinite(fx) || !isfinite(fy)) return false;

    float es = ui_win_note_effective_scale(mon_scale, ui_scale);
    uint32_t cw_pt = 0u, ch_pt = 0u;
    if (!ui_win_note_client_px_to_pt(outer_w - frame_w, outer_h - frame_h, es, &cw_pt, &ch_pt)) {
        return false;
    }

    out[0] = fx;
    out[1] = fy;
    out[2] = (float)cw_pt;
    out[3] = (float)ch_pt;
    out[4] = (float)state;
    return true;
}

// Fits an outer floating-note rect (x, y, w, h) — including native frame chrome — to the monitor
// work area [work_l, work_r) x [work_t, work_b) using int64 arithmetic, honoring optional outer
// minimum dimensions (min_w, min_h; <= 0 disables) so callers stay aligned with WM_GETMINMAXINFO.
//
// When `preserve_partial` is true:
// - An axis whose outer extent exceeds the work area shrinks to max(work_extent, min_extent) and
//   anchors at work_l / work_t so the window fits (and shrinking cannot strand it off-screen).
// - A non-oversized horizontal axis leaves x untouched, preserving deliberate partial placement
//   and flush-left invisible resize borders (and leaving completely off-screen windows for Blood
//   to detect and center).
// - A non-oversized vertical axis leaves y untouched while the native titlebar (title_h px) stays
//   inside [work_t, work_b], and clamps y into [work_t, work_b - title_h] when the window overlaps
//   the work area so a top or bottom taskbar cannot bury the titlebar.
// When `preserve_partial` is false, both axes are clamped fully inside the work area.
static inline bool ui_win_fit_floating_note_rect(
    int32_t *x, int32_t *y, int32_t *w, int32_t *h,
    int32_t work_l, int32_t work_t, int32_t work_r, int32_t work_b,
    int32_t title_h, int32_t min_w, int32_t min_h, bool preserve_partial
) {
    if (!x || !y || !w || !h) return false;
    int64_t wl = work_l, wt = work_t, wr = work_r, wb = work_b;
    int64_t ww = wr - wl, wh = wb - wt;
    if (ww <= 0 || wh <= 0 || *w <= 0 || *h <= 0) return false;

    int64_t nx = *x, ny = *y, nw = *w, nh = *h;
    int64_t limit_w = (min_w > 0 && (int64_t)min_w > ww) ? (int64_t)min_w : ww;
    int64_t limit_h = (min_h > 0 && (int64_t)min_h > wh) ? (int64_t)min_h : wh;

    if (!preserve_partial) {
        if (nw > limit_w) nw = limit_w;
        if (nh > limit_h) nh = limit_h;
        if (nx + nw > wr) nx = wr - nw;
        if (ny + nh > wb) ny = wb - nh;
        if (nx < wl) nx = wl;
        if (ny < wt) ny = wt;
    } else {
        if (nw > ww) {
            if (nw > limit_w) nw = limit_w;
            nx = wl;
        }
        if (nh > wh) {
            if (nh > limit_h) nh = limit_h;
            ny = wt;
        } else {
            bool overlaps_x = (nx < wr) && (nx + nw > wl);
            bool overlaps_y = (ny < wb) && (ny + nh > wt);
            if (overlaps_x && overlaps_y) {
                int64_t tb = title_h > 0 ? (int64_t)title_h : 0;
                if (tb > nh) tb = nh;
                if (tb > wh) tb = wh;
                int64_t max_y = wb - tb;
                if (ny < wt) ny = wt;
                if (ny > max_y) ny = max_y;
            }
        }
    }

    if (nx < INT32_MIN || nx > INT32_MAX || ny < INT32_MIN || ny > INT32_MAX ||
        nw < 1 || nw > INT32_MAX || nh < 1 || nh > INT32_MAX) {
        return false;
    }
    *x = (int32_t)nx;
    *y = (int32_t)ny;
    *w = (int32_t)nw;
    *h = (int32_t)nh;
    return true;
}
