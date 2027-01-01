// Pure C23 geometry and drag-snap state machine for Windows launcher placement (#2216).
// Kept free of Windows headers so unit tests run on any host.
// Coordinates are top-left-origin physical pixels unless suffixed with _pt.
#pragma once

#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SB_WIN_PANEL_W_PT               750.0
#define SB_WIN_PANEL_EXPANDED_H_PT      460.0
#define SB_WIN_PANEL_OFFSET_MAX_PT      32768.0
#define SB_WIN_PANEL_ANCHOR_H_MIN_PT    16.0
#define SB_WIN_PANEL_ANCHOR_H_MAX_PT    4096.0
#define SB_WIN_PANEL_STORE_MAX_BYTES    256u
// Matches src/input/input_pointer.blood in_panel_drag_band's header region:
// py in [0, 52), px in [56, 580] of the 750 pt panel (excluding the left back
// button and right-hand pills).
#define SB_WIN_PANEL_DRAG_BAND_X0_PT    56.0
#define SB_WIN_PANEL_DRAG_BAND_X1_PT    580.0
#define SB_WIN_PANEL_DRAG_BAND_H_PT     52.0
#define SB_WIN_PANEL_DRAG_HANDLE_H_PT   40.0
#define SB_WIN_PANEL_DRAG_HANDLE_W_PT   120.0

// Matches libs/switchblade_host/mac/drag_snap_mac.h (#1698, #1974).
#define SB_WIN_DRAG_SNAP_START_PT       2.0
#define SB_WIN_DRAG_SNAP_ENTER_PT       8.0
#define SB_WIN_DRAG_SNAP_RELEASE_PT     12.0

typedef enum {
    SB_WIN_SNAP_Y_NONE = 0,
    SB_WIN_SNAP_Y_THIRD = 1,
    SB_WIN_SNAP_Y_HALF = 2,
} SbWinSnapY;

typedef struct {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} SbWinRect;

typedef struct {
    int32_t x;
    int32_t y;
} SbWinPoint;

// Persisted launcher placement relative to the active monitor's work area, stored in
// logical points (DIPs, independent of monitor DPI) using the same v1 TSV schema as
// libs/switchblade_host/mac/panel_placement_store_mac.h.
typedef struct {
    bool    valid;
    bool    snap_x;
    uint8_t snap_y;        // SbWinSnapY
    double  offset_x_pt;   // (frame.left - work.left) / dpi_scale
    double  top_inset_pt;  // (frame.top - work.top) / dpi_scale
    double  anchor_h_pt;   // unscaled logical panel height when saved (for snapped Y)
} SbWinSavedPlacement;

static inline bool sb_win_rect_empty(SbWinRect r) {
    return r.right <= r.left || r.bottom <= r.top;
}

static inline bool sb_win_rect_eq(SbWinRect a, SbWinRect b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

static inline bool sb_win_rect_contains(SbWinRect r, SbWinPoint p) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

static inline double sb_win_rect_w(SbWinRect r) {
    return (double)r.right - (double)r.left;
}

static inline double sb_win_rect_h(SbWinRect r) {
    return (double)r.bottom - (double)r.top;
}

static inline double sb_win_rect_mid_x(SbWinRect r) {
    return (double)r.left + sb_win_rect_w(r) * 0.5;
}

static inline double sb_win_rect_mid_y(SbWinRect r) {
    return (double)r.top + sb_win_rect_h(r) * 0.5;
}

static inline double sb_win_norm_scale(double s, double fallback) {
    if (isfinite(s) && s >= 0.25 && s <= 16.0) return s;
    if (isfinite(fallback) && fallback >= 0.25 && fallback <= 16.0) return fallback;
    return 1.0;
}

static inline int32_t sb_win_round_i32(double v) {
    if (!isfinite(v)) return 0;
    double r = round(v);
    if (r <= (double)INT32_MIN) return INT32_MIN;
    if (r >= (double)INT32_MAX) return INT32_MAX;
    return (int32_t)r;
}

static inline int32_t sb_win_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (hi < lo) return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline bool sb_win_placement_is_valid(const SbWinSavedPlacement *p) {
    if (!p || !p->valid) return false;
    if (p->snap_y > (uint8_t)SB_WIN_SNAP_Y_HALF) return false;
    if (!isfinite(p->offset_x_pt) || fabs(p->offset_x_pt) > SB_WIN_PANEL_OFFSET_MAX_PT) {
        return false;
    }
    if (!isfinite(p->top_inset_pt) || fabs(p->top_inset_pt) > SB_WIN_PANEL_OFFSET_MAX_PT) {
        return false;
    }
    if (!isfinite(p->anchor_h_pt) ||
        p->anchor_h_pt < SB_WIN_PANEL_ANCHOR_H_MIN_PT ||
        p->anchor_h_pt > SB_WIN_PANEL_ANCHOR_H_MAX_PT) {
        return false;
    }
    return true;
}

// Upper-third stays relative to the work area (excluding a top/bottom taskbar); halfway
// uses the full monitor frame so the bar aligns with the physical display midpoint.
static inline double sb_win_snap_y_target(uint8_t kind, SbWinRect monitor, SbWinRect work) {
    if (kind == (uint8_t)SB_WIN_SNAP_Y_THIRD) {
        return (double)work.top + sb_win_rect_h(work) / 3.0;
    }
    return sb_win_rect_mid_y(monitor);
}

// Never snap a tall panel so high that its top drag bar slides behind a top taskbar
// (or so low that the top drag handle leaves the work area).
static inline bool sb_win_snap_y_fits(double target_y, int32_t panel_h,
                                      SbWinRect work, double dpi_scale) {
    if (panel_h <= 0 || sb_win_rect_empty(work)) return false;
    double sc = sb_win_norm_scale(dpi_scale, 1.0);
    int32_t top = sb_win_round_i32(target_y - (double)panel_h * 0.5);
    int32_t handle_h = sb_win_round_i32(SB_WIN_PANEL_DRAG_HANDLE_H_PT * sc);
    if (handle_h > panel_h) handle_h = panel_h;
    int32_t wh = (int32_t)(work.bottom - work.top);
    if (handle_h > wh) handle_h = wh;
    return top >= work.top && top <= work.bottom - handle_h;
}

// Default optical anchor on `work` at `target_dpi_scale`, preserving the existing
// Windows default (reserving 460 pt * target_dpi_scale even for a compact one-line bar).
static inline bool sb_win_placement_default(SbWinRect work, int32_t cur_w, int32_t cur_h,
                                            double cur_dpi_scale, double target_dpi_scale,
                                            SbWinRect *out) {
    if (!out || sb_win_rect_empty(work) || cur_w <= 0 || cur_h <= 0) return false;
    double mw = sb_win_rect_w(work);
    double mh = sb_win_rect_h(work);
    double cs = sb_win_norm_scale(cur_dpi_scale, 1.0);
    double ts = sb_win_norm_scale(target_dpi_scale, cs);
    double ratio = ts / cs;
    int32_t tw = sb_win_round_i32((double)cur_w * ratio);
    int32_t th = sb_win_round_i32((double)cur_h * ratio);
    if (tw <= 0 || th <= 0) return false;
    double free_x = fmax(0.0, mw - (double)tw);
    double free_y = fmax(0.0, mh - round(SB_WIN_PANEL_EXPANDED_H_PT * ts));
    double top_gap = round(fmin(free_y * 0.40, mh * 0.22));
    int32_t x = work.left + sb_win_round_i32(free_x / 2.0);
    int32_t y = work.top + sb_win_round_i32(top_gap);
    if ((int64_t)y + th > work.bottom) y = work.bottom - th;
    if (y < work.top) y = work.top;
    if ((int64_t)x + tw > work.right) x = work.right - tw;
    if (x < work.left) x = work.left;
    *out = (SbWinRect){ x, y, x + tw, y + th };
    return true;
}

// Clamp a panel origin during/after an interactive drag so the real asymmetric header
// drag band (x = 56..580, y = 0..52 of 750 pt) stays reachable inside `work`. Derives
// the band's pixel span from the window's actual width (w / 750) so both monitor DPI
// and UI scale (and pre-WM_DPICHANGED mixed-DPI drops) match rendered hit-testing.
static inline SbWinRect sb_win_clamp_drag_handle(SbWinRect frame, SbWinRect work,
                                                 double dpi_scale, bool clamp_x) {
    if (sb_win_rect_empty(frame) || sb_win_rect_empty(work)) return frame;
    int32_t w = frame.right - frame.left;
    int32_t h = frame.bottom - frame.top;
    int32_t ww = work.right - work.left;
    int32_t wh = work.bottom - work.top;
    double w_scale = (double)w / SB_WIN_PANEL_W_PT;
    // Keep at least 120x40 of the panel's own scaled header (w / 750), and never below
    // 120x40 monitor DIPs at sub-1x UI scale (clamped to band_w / band_h below).
    double handle_sc = fmax(sb_win_norm_scale(dpi_scale, 1.0), w_scale);
    int32_t x = frame.left;
    int32_t y = frame.top;

    int32_t band_h = sb_win_round_i32((double)w * SB_WIN_PANEL_DRAG_BAND_H_PT / SB_WIN_PANEL_W_PT);
    if (band_h < 1) band_h = 1;
    if (band_h > h) band_h = h;
    int32_t min_vis_h = sb_win_round_i32(SB_WIN_PANEL_DRAG_HANDLE_H_PT * handle_sc);
    if (min_vis_h > band_h) min_vis_h = band_h;
    if (min_vis_h > wh) min_vis_h = wh;
    if (min_vis_h < 1) min_vis_h = 1;
    y = sb_win_clamp_i32(y, work.top, work.bottom - min_vis_h);

    if (clamp_x) {
        int32_t band_x0 = sb_win_round_i32(
            (double)w * SB_WIN_PANEL_DRAG_BAND_X0_PT / SB_WIN_PANEL_W_PT);
        int32_t band_x1 = sb_win_round_i32(
            (double)w * SB_WIN_PANEL_DRAG_BAND_X1_PT / SB_WIN_PANEL_W_PT);
        band_x0 = sb_win_clamp_i32(band_x0, 0, w);
        band_x1 = sb_win_clamp_i32(band_x1, band_x0, w);
        int32_t band_w = band_x1 - band_x0;
        if (band_w < 1) {
            band_x0 = 0;
            band_x1 = w;
            band_w = w;
        }
        int32_t min_vis_w = sb_win_round_i32(SB_WIN_PANEL_DRAG_HANDLE_W_PT * handle_sc);
        if (min_vis_w > band_w) min_vis_w = band_w;
        if (min_vis_w > ww) min_vis_w = ww;
        if (min_vis_w < 1) min_vis_w = 1;
        int64_t lo_x = (int64_t)work.left + (int64_t)min_vis_w - (int64_t)band_x1;
        int64_t hi_x = (int64_t)work.right - (int64_t)min_vis_w - (int64_t)band_x0;
        int64_t cx = (int64_t)x;
        if (hi_x < lo_x || cx < lo_x) cx = lo_x;
        else if (cx > hi_x) cx = hi_x;
        if (cx < (int64_t)INT32_MIN) cx = (int64_t)INT32_MIN;
        if (cx > (int64_t)INT32_MAX - (int64_t)w) cx = (int64_t)INT32_MAX - (int64_t)w;
        x = (int32_t)cx;
    }
    return (SbWinRect){ x, y, x + w, y + h };
}

static inline SbWinSavedPlacement sb_win_placement_capture(
    SbWinRect frame, SbWinRect work, double dpi_scale,
    bool snap_x, uint8_t snap_y, double anchor_h_pt
) {
    SbWinSavedPlacement empty = { 0 };
    if (sb_win_rect_empty(frame) || sb_win_rect_empty(work)) return empty;
    double sc = sb_win_norm_scale(dpi_scale, 1.0);
    SbWinSavedPlacement out = {
        .valid = true,
        .snap_x = snap_x,
        .snap_y = snap_y,
        .offset_x_pt = ((double)frame.left - (double)work.left) / sc,
        .top_inset_pt = ((double)frame.top - (double)work.top) / sc,
        .anchor_h_pt = anchor_h_pt,
    };
    return sb_win_placement_is_valid(&out) ? out : empty;
}

// Resolve a saved placement onto `monitor`/`work` at `target_dpi_scale` and `ui_scale`.
// Snapped axes re-resolve against the current display (full-monitor midpoint for X and
// half-Y, work-area upper third for third-Y); unsnapped axes convert saved DIP offsets.
// Clamps to `work` while reserving the expanded panel height (460 * ui_scale * dpi_scale)
// so expanding results keeps the search bar's top edge pinned and reachable, matching
// macOS panel_placement_resolve_saved. Falls back to sb_win_placement_default when unset.
static inline bool sb_win_placement_resolve(
    SbWinRect monitor, SbWinRect work,
    int32_t cur_w, int32_t cur_h,
    double cur_dpi_scale, double target_dpi_scale, double ui_scale,
    const SbWinSavedPlacement *saved,
    SbWinRect *out
) {
    if (!sb_win_placement_is_valid(saved)) {
        return sb_win_placement_default(work, cur_w, cur_h, cur_dpi_scale, target_dpi_scale, out);
    }
    if (!out || sb_win_rect_empty(work) || cur_w <= 0 || cur_h <= 0) return false;
    double cs = sb_win_norm_scale(cur_dpi_scale, 1.0);
    double ts = sb_win_norm_scale(target_dpi_scale, cs);
    double us = sb_win_norm_scale(ui_scale, 1.0);
    double ratio = ts / cs;
    int32_t tw = sb_win_round_i32((double)cur_w * ratio);
    int32_t th = sb_win_round_i32((double)cur_h * ratio);
    if (tw <= 0 || th <= 0) return false;

    SbWinRect mon = sb_win_rect_empty(monitor) ? work : monitor;
    double mw = sb_win_rect_w(work);
    double mh = sb_win_rect_h(work);
    int32_t free_x = sb_win_round_i32(fmax(0.0, mw - (double)tw));
    double reserve_h = fmax((double)th, round(SB_WIN_PANEL_EXPANDED_H_PT * us * ts));
    int32_t free_y = sb_win_round_i32(fmax(0.0, mh - reserve_h));

    int32_t x = saved->snap_x
        ? sb_win_round_i32(sb_win_rect_mid_x(mon) - (double)tw * 0.5)
        : (work.left + sb_win_round_i32(saved->offset_x_pt * ts));

    int32_t y = 0;
    if (saved->snap_y == (uint8_t)SB_WIN_SNAP_Y_THIRD ||
        saved->snap_y == (uint8_t)SB_WIN_SNAP_Y_HALF) {
        double ref_h = round(saved->anchor_h_pt * us * ts);
        double target_y = sb_win_snap_y_target(saved->snap_y, mon, work);
        y = sb_win_round_i32(target_y - ref_h * 0.5);
    } else {
        y = work.top + sb_win_round_i32(saved->top_inset_pt * ts);
    }

    x = sb_win_clamp_i32(x, work.left, work.left + free_x);
    y = sb_win_clamp_i32(y, work.top, work.top + free_y);
    SbWinRect res = { x, y, x + tw, y + th };
    if ((double)tw > mw) {
        res = sb_win_clamp_drag_handle(res, work, ts, true);
    }
    *out = res;
    return true;
}

// Compute the new (x, y) when a visible panel undergoes a size-only width change (e.g.
// blood_ui_set_ui_scale's SWP_NOMOVE resize; Windows boots visible at 1x and then applies
// the configured UI scale).
// - Non-topmost (transient onboarding): ignores saved placement and keeps the current
//   top-center anchored while keeping the draggable header reachable.
// - Topmost with valid saved placement: re-resolves BOTH saved axes at the new UI scale,
//   reserving the scaled 460 pt expanded height.
// - Topmost without saved placement: keeps the existing work-area horizontal re-centering
//   and top-edge anchor.
static inline SbWinPoint sb_win_placement_on_width_change(
    SbWinRect monitor, SbWinRect work, SbWinRect cur,
    int32_t new_w, int32_t new_h, double dpi_scale, double ui_scale,
    bool is_topmost, const SbWinSavedPlacement *saved
) {
    if (sb_win_rect_empty(work) || new_w <= 0) {
        return (SbWinPoint){ cur.left, cur.top };
    }
    int32_t cur_h = (cur.bottom > cur.top) ? (cur.bottom - cur.top) : 1;
    int32_t eff_h = (new_h > 0) ? new_h : cur_h;
    double ts = sb_win_norm_scale(dpi_scale, 1.0);

    if (!is_topmost) {
        bool has_cur = !sb_win_rect_empty(cur);
        int32_t x = has_cur
            ? sb_win_round_i32(sb_win_rect_mid_x(cur) - (double)new_w * 0.5)
            : cur.left;
        int32_t y = cur.top;
        if (has_cur && cur.left >= work.left && cur.right <= work.right) {
            if ((int64_t)x + new_w > work.right) x = work.right - new_w;
            if (x < work.left) x = work.left;
        }
        if (has_cur && cur.top >= work.top && cur.bottom <= work.bottom) {
            if ((int64_t)y + eff_h > work.bottom) y = work.bottom - eff_h;
            if (y < work.top) y = work.top;
        }
        SbWinRect clamped = sb_win_clamp_drag_handle(
            (SbWinRect){ x, y, x + new_w, y + eff_h }, work, ts, true);
        return (SbWinPoint){ clamped.left, clamped.top };
    }

    if (sb_win_placement_is_valid(saved)) {
        SbWinRect resolved = { 0 };
        if (sb_win_placement_resolve(monitor, work, new_w, eff_h, ts, ts, ui_scale,
                                     saved, &resolved)) {
            return (SbWinPoint){ resolved.left, resolved.top };
        }
    }

    int32_t mw = work.right - work.left;
    int32_t x = work.left + (mw > new_w ? sb_win_round_i32((double)(mw - new_w) / 2.0) : 0);
    if ((int64_t)x + new_w > work.right) x = work.right - new_w;
    if (x < work.left) x = work.left;

    int32_t y = cur.top;
    if (new_h > 0 && (int64_t)y + new_h > work.bottom) y = work.bottom - new_h;
    if (y < work.top) y = work.top;
    return (SbWinPoint){ x, y };
}

// --- Interactive drag snapping (native WM_MOVING / WM_ENTERSIZEMOVE / WM_EXITSIZEMOVE) ---

typedef struct {
    bool       active;
    bool       moved;
    bool       cancelled;
    bool       snapped_x;
    uint8_t    snapped_y;        // SbWinSnapY
    bool       has_last_rect;
    bool       has_proposed_base;
    bool       has_last_mouse;
    SbWinRect  start_frame;      // immutable pre-drag rect (for native Escape revert check)
    SbWinPoint start_mouse;
    double     start_dpi_scale;
    SbWinRect  anchor_frame;     // current tracking anchor (refreshed on WM_DPICHANGED)
    SbWinPoint anchor_mouse;
    double     anchor_dpi_scale;
    // Pointer grab offset in normalized [0..1] width and logical DIPs from top edge, used
    // as a fallback if window size/DPI changes before sb_win_drag_reanchor runs.
    double     grab_frac_x;
    double     grab_top_pt;
    SbWinRect  last_monitor;
    SbWinRect  last_work;
    double     last_dpi_scale;
    SbWinRect  last_unsnapped_rect;
    SbWinRect  proposed_base_rect; // last rect returned to user32 (or DPI-reanchored frame)
    SbWinRect  last_applied_rect;  // last moved WM_MOVING rect (preserved across DPI reanchor)
    SbWinPoint last_mouse;
} SbWinDragState;

typedef struct {
    SbWinRect unsnapped;
    SbWinRect rect;
    bool      moved;
    bool      show_x;
    bool      show_y;
    uint8_t   y_kind;
    double    guide_x;
    double    guide_y;
} SbWinDragResult;

static inline SbWinDragState sb_win_drag_begin(
    SbWinRect start_frame, SbWinPoint start_mouse, double start_dpi_scale
) {
    double sc = sb_win_norm_scale(start_dpi_scale, 1.0);
    double w = sb_win_rect_w(start_frame);
    double frac_x = (w > 0.0) ? ((double)start_mouse.x - (double)start_frame.left) / w : 0.5;
    if (frac_x < 0.0) frac_x = 0.0;
    if (frac_x > 1.0) frac_x = 1.0;
    double top_pt = ((double)start_mouse.y - (double)start_frame.top) / sc;
    return (SbWinDragState){
        .active = true,
        .moved = false,
        .cancelled = false,
        .snapped_x = false,
        .snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE,
        .has_last_rect = false,
        .has_proposed_base = false,
        .has_last_mouse = true,
        .start_frame = start_frame,
        .start_mouse = start_mouse,
        .start_dpi_scale = sc,
        .anchor_frame = start_frame,
        .anchor_mouse = start_mouse,
        .anchor_dpi_scale = sc,
        .grab_frac_x = frac_x,
        .grab_top_pt = top_pt,
        .last_monitor = { 0 },
        .last_work = { 0 },
        .last_dpi_scale = sc,
        .last_unsnapped_rect = start_frame,
        .proposed_base_rect = start_frame,
        .last_applied_rect = start_frame,
        .last_mouse = start_mouse,
    };
}

// Re-anchor an active drag after WM_DPICHANGED applies Windows' suggested rect so the
// next WM_MOVING tracks smoothly from the new physical frame instead of fighting user32's
// boundary adjustment or oscillating across mixed-DPI monitors. Preserves start_frame
// and last_applied_rect so a native Escape revert crossing a DPI seam (which fires
// WM_DPICHANGED with new_frame == start_frame before WM_EXITSIZEMOVE) is still detected.
static inline void sb_win_drag_reanchor(
    SbWinDragState *st, SbWinRect new_frame,
    SbWinPoint mouse, bool has_mouse, double new_dpi_scale
) {
    if (!st || !st->active || st->cancelled || sb_win_rect_empty(new_frame)) return;
    double sc = sb_win_norm_scale(new_dpi_scale, st->anchor_dpi_scale);
    double w = sb_win_rect_w(new_frame);
    st->anchor_frame = new_frame;
    st->anchor_dpi_scale = sc;
    if (has_mouse) {
        st->anchor_mouse = mouse;
        double frac_x = (w > 0.0) ? ((double)mouse.x - (double)new_frame.left) / w : 0.5;
        if (frac_x < 0.0) frac_x = 0.0;
        if (frac_x > 1.0) frac_x = 1.0;
        st->grab_frac_x = frac_x;
        st->grab_top_pt = ((double)mouse.y - (double)new_frame.top) / sc;
        st->last_mouse = mouse;
        st->has_last_mouse = true;
    } else {
        st->anchor_mouse = (SbWinPoint){
            sb_win_round_i32((double)new_frame.left + st->grab_frac_x * w),
            sb_win_round_i32((double)new_frame.top + st->grab_top_pt * sc),
        };
    }
    st->snapped_x = false;
    st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
    st->last_monitor = (SbWinRect){ 0 };
    st->last_work = (SbWinRect){ 0 };
    st->last_dpi_scale = sc;
    // Reset only the non-pointer (keyboard SC_MOVE) delta base; keep last_applied_rect
    // and has_last_rect reflecting the last moved WM_MOVING step for revert detection.
    st->last_unsnapped_rect = new_frame;
    st->proposed_base_rect = new_frame;
    st->has_proposed_base = true;
}

// Compute the unsnapped candidate rect from the live pointer and current anchor.
// When the window's physical width and DPI match anchor_frame, this is exact
// anchor_frame + (mouse - anchor_mouse); otherwise falls back to the proportional
// grab anchor until sb_win_drag_reanchor updates it.
static inline SbWinRect sb_win_drag_unsnapped_rect(
    const SbWinDragState *st, SbWinPoint mouse,
    int32_t panel_w, int32_t panel_h, double panel_dpi_scale
) {
    if (!st || panel_w <= 0 || panel_h <= 0) {
        return (SbWinRect){ 0, 0, 0, 0 };
    }
    int32_t aw = st->anchor_frame.right - st->anchor_frame.left;
    double sc = sb_win_norm_scale(panel_dpi_scale, st->anchor_dpi_scale);
    int32_t x = 0;
    int32_t y = 0;
    if (panel_w == aw && fabs(sc - st->anchor_dpi_scale) < 0.001) {
        x = st->anchor_frame.left + (mouse.x - st->anchor_mouse.x);
        y = st->anchor_frame.top + (mouse.y - st->anchor_mouse.y);
    } else {
        x = sb_win_round_i32((double)mouse.x - st->grab_frac_x * (double)panel_w);
        y = sb_win_round_i32((double)mouse.y - st->grab_top_pt * sc);
    }
    return (SbWinRect){ x, y, x + panel_w, y + panel_h };
}

// Pick the monitor index owning the unsnapped panel center, falling back to the monitor
// containing the pointer (matching macOS sb_drag_snap_pick_screen). Returns SIZE_MAX if none.
static inline size_t sb_win_drag_pick_monitor(
    const SbWinRect *monitors, size_t count, SbWinRect unsnapped, SbWinPoint mouse
) {
    if (!monitors || count == 0u) return SIZE_MAX;
    SbWinPoint center = {
        sb_win_round_i32(sb_win_rect_mid_x(unsnapped)),
        sb_win_round_i32(sb_win_rect_mid_y(unsnapped)),
    };
    for (size_t i = 0u; i < count; i++) {
        if (!sb_win_rect_empty(monitors[i]) && sb_win_rect_contains(monitors[i], center)) {
            return i;
        }
    }
    for (size_t i = 0u; i < count; i++) {
        if (!sb_win_rect_empty(monitors[i]) && sb_win_rect_contains(monitors[i], mouse)) {
            return i;
        }
    }
    return SIZE_MAX;
}

// Compute the unsnapped rect for a non-pointer (e.g. keyboard SC_MOVE) WM_MOVING step.
// user32 bases each arrow-key proposal on the window's previously applied (possibly
// snapped or deadzone-held) rect, so feeding `proposed` straight back into the snap
// test would trap steps smaller than the 12 pt release threshold (or 2 pt deadzone).
// Accumulate the delta against proposed_base_rect onto last_unsnapped_rect instead.
static inline SbWinRect sb_win_drag_unsnapped_from_proposed(
    const SbWinDragState *st, SbWinRect proposed
) {
    if (!st || sb_win_rect_empty(proposed) || !st->has_proposed_base) return proposed;
    int32_t pw = proposed.right - proposed.left;
    int32_t ph = proposed.bottom - proposed.top;
    int32_t bw = st->proposed_base_rect.right - st->proposed_base_rect.left;
    int32_t bh = st->proposed_base_rect.bottom - st->proposed_base_rect.top;
    if (pw != bw || ph != bh) return proposed;
    int64_t dx = (int64_t)proposed.left - (int64_t)st->proposed_base_rect.left;
    int64_t dy = (int64_t)proposed.top - (int64_t)st->proposed_base_rect.top;
    int64_t ux = (int64_t)st->last_unsnapped_rect.left + dx;
    int64_t uy = (int64_t)st->last_unsnapped_rect.top + dy;
    if (ux < INT32_MIN || ux > (int64_t)INT32_MAX - pw ||
        uy < INT32_MIN || uy > (int64_t)INT32_MAX - ph) {
        return proposed;
    }
    return (SbWinRect){ (int32_t)ux, (int32_t)uy, (int32_t)ux + pw, (int32_t)uy + ph };
}

// Step axis-independent snapping from the unsnapped rect. Thresholds are 2 pt start
// deadzone, 8 pt enter, 12 pt release scaled by the target monitor's DPI scale.
// While inside the deadzone, returns moved=false and rect pinned to anchor_frame so
// callers can write it back to WM_MOVING without drifting.
static inline SbWinDragResult sb_win_drag_step_rect(
    SbWinDragState *st, SbWinRect unsnapped, SbWinPoint mouse,
    SbWinRect monitor, SbWinRect work, double dpi_scale, bool clamp_handle_y
) {
    SbWinDragResult out = { 0 };
    if (!st || !st->active || st->cancelled || sb_win_rect_empty(unsnapped)) return out;

    int32_t pw = unsnapped.right - unsnapped.left;
    int32_t ph = unsnapped.bottom - unsnapped.top;
    double sc = sb_win_norm_scale(dpi_scale, st->anchor_dpi_scale);
    out.unsnapped = unsnapped;
    out.rect = (SbWinRect){
        st->anchor_frame.left, st->anchor_frame.top,
        st->anchor_frame.left + pw, st->anchor_frame.top + ph,
    };
    st->last_mouse = mouse;
    st->has_last_mouse = true;

    if (!st->moved) {
        double dx = (double)(unsnapped.left - st->anchor_frame.left) / st->anchor_dpi_scale;
        double dy = (double)(unsnapped.top - st->anchor_frame.top) / st->anchor_dpi_scale;
        if ((dx * dx + dy * dy) < (SB_WIN_DRAG_SNAP_START_PT * SB_WIN_DRAG_SNAP_START_PT)) {
            st->last_unsnapped_rect = unsnapped;
            st->proposed_base_rect = out.rect;
            st->has_proposed_base = true;
            return out;
        }
        st->moved = true;
    }
    out.moved = true;

    if (sb_win_rect_empty(monitor) || sb_win_rect_empty(work)) {
        st->snapped_x = false;
        st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
        st->last_monitor = (SbWinRect){ 0 };
        st->last_work = (SbWinRect){ 0 };
        out.rect = unsnapped;
        st->last_unsnapped_rect = unsnapped;
        st->proposed_base_rect = out.rect;
        st->has_proposed_base = true;
        st->last_applied_rect = out.rect;
        st->has_last_rect = true;
        return out;
    }

    if (!sb_win_rect_eq(st->last_monitor, monitor) ||
        !sb_win_rect_eq(st->last_work, work) ||
        fabs(st->last_dpi_scale - sc) > 0.001) {
        st->snapped_x = false;
        st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
        st->last_monitor = monitor;
        st->last_work = work;
        st->last_dpi_scale = sc;
    }

    double enter_px = SB_WIN_DRAG_SNAP_ENTER_PT * sc;
    double release_px = SB_WIN_DRAG_SNAP_RELEASE_PT * sc;

    // Horizontal axis: panel center snaps to the full display midpoint (ignoring side taskbars).
    double target_x = sb_win_rect_mid_x(monitor);
    double mid_x = sb_win_rect_mid_x(unsnapped);
    double thresh_x = st->snapped_x ? release_px : enter_px;
    int32_t x = unsnapped.left;
    if (fabs(mid_x - target_x) <= thresh_x) {
        st->snapped_x = true;
        x = sb_win_round_i32(target_x - (double)pw * 0.5);
        out.show_x = true;
        out.guide_x = target_x;
    } else {
        st->snapped_x = false;
    }

    // Vertical axis: panel center snaps to 1/3 down the work area or 1/2 of the full monitor.
    double mid_y = sb_win_rect_mid_y(unsnapped);
    if (st->snapped_y != (uint8_t)SB_WIN_SNAP_Y_NONE) {
        double latched = sb_win_snap_y_target(st->snapped_y, monitor, work);
        if (!sb_win_snap_y_fits(latched, ph, work, sc) ||
            fabs(mid_y - latched) > release_px) {
            st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
        }
    }
    if (st->snapped_y == (uint8_t)SB_WIN_SNAP_Y_NONE) {
        static const uint8_t kinds[2] = {
            (uint8_t)SB_WIN_SNAP_Y_THIRD,
            (uint8_t)SB_WIN_SNAP_Y_HALF,
        };
        double best_dist = enter_px + 1.0;
        uint8_t best_kind = (uint8_t)SB_WIN_SNAP_Y_NONE;
        for (int i = 0; i < 2; i++) {
            double ty = sb_win_snap_y_target(kinds[i], monitor, work);
            if (!sb_win_snap_y_fits(ty, ph, work, sc)) continue;
            double dist = fabs(mid_y - ty);
            if (dist <= enter_px && dist < best_dist) {
                best_dist = dist;
                best_kind = kinds[i];
            }
        }
        st->snapped_y = best_kind;
    }

    int32_t y = unsnapped.top;
    if (st->snapped_y != (uint8_t)SB_WIN_SNAP_Y_NONE) {
        double chosen = sb_win_snap_y_target(st->snapped_y, monitor, work);
        y = sb_win_round_i32(chosen - (double)ph * 0.5);
        out.show_y = true;
        out.y_kind = st->snapped_y;
        out.guide_y = round(chosen);
    }

    SbWinRect snapped = { x, y, x + pw, y + ph };
    if (clamp_handle_y) {
        SbWinRect clamped = sb_win_clamp_drag_handle(snapped, work, sc, false);
        if (clamped.top != snapped.top) {
            st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
            out.show_y = false;
            out.y_kind = (uint8_t)SB_WIN_SNAP_Y_NONE;
        }
        snapped = clamped;
    }
    out.rect = snapped;
    st->last_unsnapped_rect = unsnapped;
    st->proposed_base_rect = snapped;
    st->has_proposed_base = true;
    st->last_applied_rect = snapped;
    st->has_last_rect = true;
    return out;
}

static inline SbWinDragResult sb_win_drag_step(
    SbWinDragState *st, SbWinPoint mouse, int32_t panel_w, int32_t panel_h,
    double panel_dpi_scale, SbWinRect monitor, SbWinRect work, double monitor_dpi_scale,
    bool clamp_handle_y
) {
    SbWinRect unsnapped = sb_win_drag_unsnapped_rect(st, mouse, panel_w, panel_h, panel_dpi_scale);
    return sb_win_drag_step_rect(st, unsnapped, mouse, monitor, work, monitor_dpi_scale,
                                 clamp_handle_y);
}

static inline void sb_win_drag_cancel(SbWinDragState *st) {
    if (!st) return;
    if (st->active) st->cancelled = true;
    st->snapped_x = false;
    st->snapped_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
}

// Onboarding (and temporary system-UI yields) sit at UI_WINDOW_LEVEL_NORMAL (non-topmost);
// moving the panel aside there must not overwrite the launcher's saved placement (#2211).
static inline bool sb_win_drag_should_persist(bool is_topmost) {
    return is_topmost;
}

typedef struct {
    bool      panel_visible;
    bool      is_topmost;
    bool      esc_down;
    bool      lbutton_down;
    SbWinRect final_frame;
} SbWinDragEndInput;

// Decide whether a finishing native move loop committed a new placement.
// DefWindowProc's SC_MOVE loop cancels on Escape by restoring the window to start_frame
// (without a separate cancel message) while the mouse button is typically still held; we
// also reject explicit cancellations (WH_GETMESSAGE Escape, WM_CANCELMODE, focus loss, hide,
// reset, destroy), non-topmost onboarding drags, and drags that snapped back to start_frame
// after a different last_applied_rect (native revert).
static inline bool sb_win_drag_should_commit(const SbWinDragState *st, SbWinDragEndInput in) {
    if (!st || !st->active || !st->moved || st->cancelled) return false;
    if (!in.panel_visible || !sb_win_drag_should_persist(in.is_topmost)) return false;
    if (in.esc_down || in.lbutton_down) return false;
    if (sb_win_rect_empty(in.final_frame)) return false;
    if (st->has_last_rect &&
        sb_win_rect_eq(in.final_frame, st->start_frame) &&
        !sb_win_rect_eq(st->last_applied_rect, st->start_frame)) {
        return false;
    }
    return true;
}

// True when a candidate window rect matches the exact snap target on the final monitor,
// used to clear a stale snap flag if a post-move clamp shifted the dropped window away.
static inline void sb_win_drag_reconcile_snap(
    SbWinRect final_frame, SbWinRect monitor, SbWinRect work, double dpi_scale,
    bool *snap_x, uint8_t *snap_y
) {
    if (!snap_x || !snap_y || sb_win_rect_empty(final_frame) ||
        sb_win_rect_empty(monitor) || sb_win_rect_empty(work)) {
        if (snap_x) *snap_x = false;
        if (snap_y) *snap_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
        return;
    }
    int32_t w = final_frame.right - final_frame.left;
    int32_t h = final_frame.bottom - final_frame.top;
    if (*snap_x) {
        int32_t want_x = sb_win_round_i32(sb_win_rect_mid_x(monitor) - (double)w * 0.5);
        int64_t dx = (int64_t)final_frame.left - (int64_t)want_x;
        if (dx < -1 || dx > 1) *snap_x = false;
    }
    if (*snap_y != (uint8_t)SB_WIN_SNAP_Y_NONE) {
        double ty = sb_win_snap_y_target(*snap_y, monitor, work);
        int32_t want_y = sb_win_round_i32(ty - (double)h * 0.5);
        int64_t dy = (int64_t)final_frame.top - (int64_t)want_y;
        if (!sb_win_snap_y_fits(ty, h, work, dpi_scale) || dy < -1 || dy > 1) {
            *snap_y = (uint8_t)SB_WIN_SNAP_Y_NONE;
        }
    }
}
