// Pure C11 launcher placement geometry, axis-independent drag snapping, and dashed-guide
// rasterization for Linux (X11 and Wayland layer-shell).
// All coordinates are top-left origin in logical display units (X11: px / base_scale;
// Wayland: compositor logical surface units, where ui_scale scales panel dimensions).
// Matches macOS thresholds and guide styling (#1698, #1974, #2026).
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SB_LIN_PANEL_OFFSET_MAX_PT   32768.0
#define SB_LIN_PANEL_ANCHOR_H_MIN_PT 16.0
#define SB_LIN_PANEL_ANCHOR_H_MAX_PT 4096.0
#define SB_LIN_PANEL_EXPANDED_H_PT   460.0
#define SB_LIN_PANEL_HANDLE_H_PT        56.0
#define SB_LIN_PANEL_HANDLE_MIN_W_PT    120.0
// Header drag band x-range in unscaled panel pt (src/input/input_pointer.blood: in_panel_drag_band).
#define SB_LIN_PANEL_DRAG_BAND_LEFT_PT  56.0
#define SB_LIN_PANEL_DRAG_BAND_RIGHT_PT 580.0

#define SB_LIN_DRAG_START_PT         2.0
#define SB_LIN_DRAG_ENTER_PT         8.0
#define SB_LIN_DRAG_RELEASE_PT       12.0
#define SB_LIN_DRAG_DASH_LEN_PT      4.0
#define SB_LIN_DRAG_DASH_PITCH_PT    10.0
#define SB_LIN_DRAG_DASH_WIDTH_PT    1.0
#define SB_LIN_DRAG_CORE_ALPHA       0.50
#define SB_LIN_DRAG_HALO_ALPHA       0.24

typedef enum {
    SB_LIN_SNAP_Y_NONE  = 0,
    SB_LIN_SNAP_Y_THIRD = 1,
    SB_LIN_SNAP_Y_HALF  = 2,
} SbLinSnapY;

typedef struct {
    double x, y, w, h;
} SbLinRect;

typedef struct {
    double x, y;
} SbLinPoint;

// Persisted placement relative to the active display's work area (matches macOS v1 TSV).
// Snapped axes re-resolve against the current display; free axes use work-area offsets.
typedef struct {
    bool    valid;
    bool    snap_x;
    uint8_t snap_y;    // SbLinSnapY
    double  offset_x;  // frame.x - work.x (logical units)
    double  top_inset; // frame.y - work.y (logical units)
    double  anchor_h;  // unscaled panel height in pt when saved (for snapped Y)
} SbLinSavedPlacement;

typedef struct {
    SbLinPoint start_mouse;
    SbLinRect  start_frame;
    bool       moved;
    bool       snapped_x;
    SbLinSnapY snapped_y;
    SbLinRect  last_screen;
    SbLinRect  last_work;
} SbLinDragSnapState;

typedef struct {
    SbLinPoint unsnapped_origin;
    SbLinPoint origin;
    bool       moved;
    bool       show_x;
    bool       show_y;
    SbLinSnapY y_kind;
    double     guide_x;
    double     guide_y;
} SbLinDragSnapResult;

// Tracks a pending Wayland layer-shell anchor/margin placement and verifies it on configure.
// Because zwlr_layer_surface_v1.configure reports (width, height) rather than global (x, y),
// verification checks that the compositor accepted a non-zero size matching our requested
// bounds and recomputes the effective clamped anchor/margin when the output or size changes.
typedef struct {
    bool     has_custom;
    bool     pending_cfg;
    bool     verified;
    uint32_t anchor;
    int32_t  margin_top;
    int32_t  margin_left;
    uint32_t req_w;
    uint32_t req_h;
    uint32_t cfg_w;
    uint32_t cfg_h;
    uint32_t cfg_serial;
    double   origin_x;
    double   origin_y;
} SbLinLayerPlace;

static inline bool sb_lin_rect_empty(SbLinRect r) {
    return !isfinite(r.x) || !isfinite(r.y) || !isfinite(r.w) || !isfinite(r.h) ||
           r.w <= 0.0 || r.h <= 0.0;
}

static inline bool sb_lin_rect_eq(SbLinRect a, SbLinRect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static inline bool sb_lin_rect_contains(SbLinRect r, SbLinPoint p) {
    if (sb_lin_rect_empty(r)) return false;
    return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h;
}

static inline SbLinRect sb_lin_rect_intersect(SbLinRect a, SbLinRect b) {
    if (sb_lin_rect_empty(a) || sb_lin_rect_empty(b)) return (SbLinRect){ 0, 0, 0, 0 };
    double x0 = fmax(a.x, b.x);
    double y0 = fmax(a.y, b.y);
    double x1 = fmin(a.x + a.w, b.x + b.w);
    double y1 = fmin(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return (SbLinRect){ 0, 0, 0, 0 };
    return (SbLinRect){ x0, y0, x1 - x0, y1 - y0 };
}

static inline bool sb_lin_saved_is_valid(const SbLinSavedPlacement *p) {
    if (!p || !p->valid) return false;
    if (p->snap_y > (uint8_t)SB_LIN_SNAP_Y_HALF) return false;
    if (!isfinite(p->offset_x) || fabs(p->offset_x) > SB_LIN_PANEL_OFFSET_MAX_PT) return false;
    if (!isfinite(p->top_inset) || fabs(p->top_inset) > SB_LIN_PANEL_OFFSET_MAX_PT) return false;
    if (!isfinite(p->anchor_h) ||
        p->anchor_h < SB_LIN_PANEL_ANCHOR_H_MIN_PT ||
        p->anchor_h > SB_LIN_PANEL_ANCHOR_H_MAX_PT) {
        return false;
    }
    return true;
}

// Onboarding sits at UI_WINDOW_LEVEL_NORMAL (0); moving the panel aside there must not
// overwrite the launcher's saved placement (matches macOS #2211 / #2215).
static inline bool sb_lin_drag_should_persist(uint32_t window_level) {
    return window_level != 0u;
}

// Upper-third stays relative to the work area (below top bars/panels); halfway uses the
// full display frame so the bar aligns with the physical screen midpoint (top-left origin).
static inline double sb_lin_snap_y_target(uint8_t kind, SbLinRect screen, SbLinRect work) {
    if (kind == (uint8_t)SB_LIN_SNAP_Y_THIRD) {
        return work.y + work.h / 3.0;
    }
    return screen.y + screen.h * 0.5;
}

// Never snap a tall panel so high that its top drag bar slides above the work area.
static inline bool sb_lin_snap_y_fits(double target_y, double panel_h, SbLinRect work) {
    double origin_y = round(target_y - panel_h * 0.5);
    return origin_y >= work.y;
}

// Clamp a live-dragged origin so the top header drag band (x in [56, 580] pt of the
// 750 pt panel) always keeps at least SB_LIN_PANEL_HANDLE_MIN_W_PT reachable inside `work`.
// Because the band excludes the left 56 pt and right 170 pt, minimum visible panel widths
// are asymmetric (at 750 pt, 1x: 290 pt on the left edge, 176 pt on the right edge).
static inline SbLinPoint sb_lin_clamp_drag_origin(
    SbLinPoint origin, double panel_w, double panel_h, SbLinRect work, double ui_scale
) {
    (void)panel_h;
    if (sb_lin_rect_empty(work) || panel_w <= 0.0) return origin;
    double sc = (isfinite(ui_scale) && ui_scale > 0.0) ? ui_scale : 1.0;
    double band_lo = round(SB_LIN_PANEL_DRAG_BAND_LEFT_PT * sc);
    double band_hi = fmin(panel_w, round(SB_LIN_PANEL_DRAG_BAND_RIGHT_PT * sc));
    if (band_hi <= band_lo) { band_lo = 0.0; band_hi = panel_w; }
    double grab_w = fmin(band_hi - band_lo, fmin(work.w, round(SB_LIN_PANEL_HANDLE_MIN_W_PT * sc)));
    double vis_left = (panel_w - band_hi) + grab_w;
    double vis_right = band_lo + grab_w;
    double min_x = work.x + vis_left - panel_w;
    double max_x = work.x + work.w - vis_right;
    if (min_x > max_x) { min_x = work.x; max_x = work.x; }
    double handle_h = fmin(work.h, round(SB_LIN_PANEL_HANDLE_H_PT * sc));
    double min_y = work.y;
    double max_y = fmax(work.y, work.y + work.h - handle_h);
    return (SbLinPoint){
        .x = fmin(fmax(origin.x, min_x), max_x),
        .y = fmin(fmax(origin.y, min_y), max_y),
    };
}

static inline SbLinDragSnapState sb_lin_drag_begin(SbLinRect start_frame, SbLinPoint start_mouse) {
    return (SbLinDragSnapState){
        .start_mouse = start_mouse,
        .start_frame = start_frame,
        .moved = false,
        .snapped_x = false,
        .snapped_y = SB_LIN_SNAP_Y_NONE,
    };
}

// Track the unsnapped rect from the drag-start delta (never from the already-snapped
// frame) so dragging past a guide always releases cleanly. Top-left origin naturally
// keeps the top search bar pinned under the pointer if height changes mid-drag.
static inline SbLinRect sb_lin_drag_unsnapped_rect(
    const SbLinDragSnapState *st, SbLinPoint mouse, double panel_w, double panel_h
) {
    double dx = mouse.x - st->start_mouse.x;
    double dy = mouse.y - st->start_mouse.y;
    return (SbLinRect){
        .x = st->start_frame.x + dx,
        .y = st->start_frame.y + dy,
        .w = panel_w,
        .h = panel_h,
    };
}

static inline SbLinDragSnapResult sb_lin_drag_step(
    SbLinDragSnapState *st, SbLinPoint mouse, double panel_w, double panel_h,
    SbLinRect screen, SbLinRect work
) {
    double dx = mouse.x - st->start_mouse.x;
    double dy = mouse.y - st->start_mouse.y;
    SbLinRect unsnapped = sb_lin_drag_unsnapped_rect(st, mouse, panel_w, panel_h);
    SbLinDragSnapResult out = {
        .unsnapped_origin = { unsnapped.x, unsnapped.y },
        .origin = { st->start_frame.x, st->start_frame.y },
        .moved = false,
        .show_x = false,
        .show_y = false,
        .y_kind = SB_LIN_SNAP_Y_NONE,
        .guide_x = 0.0,
        .guide_y = 0.0,
    };

    if (!st->moved) {
        if ((dx * dx + dy * dy) < (SB_LIN_DRAG_START_PT * SB_LIN_DRAG_START_PT)) {
            return out;
        }
        st->moved = true;
    }
    out.moved = true;

    if (sb_lin_rect_empty(screen) || sb_lin_rect_empty(work) ||
        panel_w <= 0.0 || panel_h <= 0.0) {
        st->snapped_x = false;
        st->snapped_y = SB_LIN_SNAP_Y_NONE;
        st->last_screen = (SbLinRect){ 0, 0, 0, 0 };
        st->last_work = (SbLinRect){ 0, 0, 0, 0 };
        out.origin = (SbLinPoint){ round(unsnapped.x), round(unsnapped.y) };
        return out;
    }

    if (!sb_lin_rect_eq(st->last_screen, screen) || !sb_lin_rect_eq(st->last_work, work)) {
        st->snapped_x = false;
        st->snapped_y = SB_LIN_SNAP_Y_NONE;
        st->last_screen = screen;
        st->last_work = work;
    }

    // Horizontal axis: panel center snaps to the full display center (ignoring side docks).
    double target_x = screen.x + screen.w * 0.5;
    double mid_x = unsnapped.x + panel_w * 0.5;
    double thresh_x = st->snapped_x ? SB_LIN_DRAG_RELEASE_PT : SB_LIN_DRAG_ENTER_PT;
    if (fabs(mid_x - target_x) <= thresh_x) {
        st->snapped_x = true;
        out.origin.x = round(target_x - panel_w * 0.5);
        out.show_x = true;
        out.guide_x = target_x;
    } else {
        st->snapped_x = false;
        out.origin.x = round(unsnapped.x);
    }

    // Vertical axis: panel center snaps independently to 1/3 down the work area or
    // 1/2 of the full display frame.
    double mid_y = unsnapped.y + panel_h * 0.5;
    if (st->snapped_y != SB_LIN_SNAP_Y_NONE) {
        double latched = sb_lin_snap_y_target((uint8_t)st->snapped_y, screen, work);
        if (!sb_lin_snap_y_fits(latched, panel_h, work) ||
            fabs(mid_y - latched) > SB_LIN_DRAG_RELEASE_PT) {
            st->snapped_y = SB_LIN_SNAP_Y_NONE;
        }
    }
    if (st->snapped_y == SB_LIN_SNAP_Y_NONE) {
        const SbLinSnapY kinds[2] = { SB_LIN_SNAP_Y_THIRD, SB_LIN_SNAP_Y_HALF };
        double best_dist = SB_LIN_DRAG_ENTER_PT + 1.0;
        SbLinSnapY best_kind = SB_LIN_SNAP_Y_NONE;
        for (int i = 0; i < 2; i++) {
            double ty = sb_lin_snap_y_target((uint8_t)kinds[i], screen, work);
            if (!sb_lin_snap_y_fits(ty, panel_h, work)) continue;
            double dist = fabs(mid_y - ty);
            if (dist <= SB_LIN_DRAG_ENTER_PT && dist < best_dist) {
                best_dist = dist;
                best_kind = kinds[i];
            }
        }
        st->snapped_y = best_kind;
    }
    if (st->snapped_y != SB_LIN_SNAP_Y_NONE) {
        double chosen = sb_lin_snap_y_target((uint8_t)st->snapped_y, screen, work);
        out.origin.y = round(chosen - panel_h * 0.5);
        out.show_y = true;
        out.y_kind = st->snapped_y;
        out.guide_y = round(chosen);
    } else {
        out.origin.y = round(unsnapped.y);
    }
    return out;
}

// Pick the display owning the unsnapped panel center, falling back to the display under
// the pointer when the center sits in a gap between monitors. Returns -1 when none match.
static inline int sb_lin_pick_screen(
    const SbLinRect *screens, size_t count, SbLinRect unsnapped, SbLinPoint mouse
) {
    if (!screens || count == 0u) return -1;
    SbLinPoint center = { unsnapped.x + unsnapped.w * 0.5, unsnapped.y + unsnapped.h * 0.5 };
    for (size_t i = 0u; i < count; i++) {
        if (sb_lin_rect_contains(screens[i], center)) return (int)i;
    }
    for (size_t i = 0u; i < count; i++) {
        if (sb_lin_rect_contains(screens[i], mouse)) return (int)i;
    }
    return -1;
}

static inline SbLinSavedPlacement sb_lin_placement_capture(
    SbLinRect frame, SbLinRect work, bool snap_x, uint8_t snap_y, double anchor_h
) {
    SbLinSavedPlacement empty = { 0 };
    if (sb_lin_rect_empty(frame) || sb_lin_rect_empty(work)) return empty;
    SbLinSavedPlacement out = {
        .valid = true,
        .snap_x = snap_x,
        .snap_y = snap_y,
        .offset_x = frame.x - work.x,
        .top_inset = frame.y - work.y,
        .anchor_h = anchor_h,
    };
    return sb_lin_saved_is_valid(&out) ? out : empty;
}

// Resolve a saved placement against the current display (logical units, top-left origin).
// Keeps the top edge anchored to the saved panel height and clamped to the work area so
// both the expanded panel (460 pt * ui_scale) and the top drag handle remain reachable.
static inline bool sb_lin_placement_resolve_saved(
    SbLinRect screen, SbLinRect work, double w_pt, double h_pt, double ui_scale,
    const SbLinSavedPlacement *saved, SbLinRect *out
) {
    if (!out || !sb_lin_saved_is_valid(saved) || sb_lin_rect_empty(work) ||
        !isfinite(ui_scale) || ui_scale <= 0.0 || w_pt <= 0.0 || h_pt <= 0.0) {
        return false;
    }
    double w = round(w_pt * ui_scale);
    double h = round(h_pt * ui_scale);
    double free_x = fmax(0.0, work.w - w);
    double free_y = fmax(0.0, work.h - round(SB_LIN_PANEL_EXPANDED_H_PT * ui_scale));
    SbLinRect sf = sb_lin_rect_empty(screen) ? work : screen;

    double x = saved->snap_x
        ? round((sf.x + sf.w * 0.5) - w * 0.5)
        : (work.x + saved->offset_x);
    double y = 0.0;
    if (saved->snap_y == (uint8_t)SB_LIN_SNAP_Y_THIRD ||
        saved->snap_y == (uint8_t)SB_LIN_SNAP_Y_HALF) {
        double ref_h = round(saved->anchor_h * ui_scale);
        double target_y = sb_lin_snap_y_target(saved->snap_y, sf, work);
        y = round(target_y - ref_h * 0.5);
    } else {
        y = work.y + saved->top_inset;
    }
    x = fmin(fmax(x, work.x), work.x + free_x);
    y = fmin(fmax(y, work.y), work.y + free_y);
    *out = (SbLinRect){ round(x), round(y), w, h };
    return true;
}

// Compute Wayland layer-shell (anchor, top, left) for a custom position in output-local
// logical coordinates. `anchor_top` and `anchor_left` are SB_WLR_ANCHOR_TOP (1) and
// SB_WLR_ANCHOR_LEFT (4). When horizontally snapped and the panel fits, anchoring only
// TOP lets the compositor center horizontally on the output even before exact width is
// known; otherwise TOP | LEFT positions the top-left corner via margins.
static inline void sb_lin_layer_anchor_for_rect(
    SbLinRect resolved, SbLinRect work, bool snap_x,
    uint32_t *out_anchor, int32_t *out_top, int32_t *out_left
) {
    int32_t top = (int32_t)lround(fmax(0.0, resolved.y - work.y));
    int32_t left = (int32_t)lround(fmax(0.0, resolved.x - work.x));
    uint32_t anchor = 1u; // SB_WLR_ANCHOR_TOP
    if (!snap_x) {
        anchor |= 4u; // SB_WLR_ANCHOR_LEFT
    } else {
        left = 0;
    }
    if (out_anchor) *out_anchor = anchor;
    if (out_top) *out_top = top;
    if (out_left) *out_left = left;
}

// Compute the effective output-local top-left of a layer-shell surface given its
// anchor/margins, configured (or requested) size, and output logical rect.
// Unanchored (anchor == 0) is the preserved default: centered by the compositor.
static inline SbLinPoint sb_lin_layer_effective_origin(
    uint32_t anchor, int32_t margin_top, int32_t margin_left,
    double panel_w, double panel_h, SbLinRect work
) {
    double x = (anchor & 4u)
        ? (work.x + (double)margin_left)
        : (work.x + round(fmax(0.0, work.w - panel_w) * 0.5));
    double y = (anchor & 1u)
        ? (work.y + (double)margin_top)
        : (work.y + round(fmax(0.0, work.h - panel_h) * 0.5));
    return (SbLinPoint){ x, y };
}

// Record a zwlr_layer_surface_v1.configure reply and verify the resulting position
// against the current output work area. Returns true if the margins needed reclamping
// (caller should re-send set_anchor/set_margin and commit).
static inline bool sb_lin_layer_verify_configure(
    SbLinLayerPlace *lp, uint32_t serial, uint32_t cfg_w, uint32_t cfg_h,
    SbLinRect work, double ui_scale
) {
    if (!lp) return false;
    lp->cfg_serial = serial;
    lp->cfg_w = cfg_w;
    lp->cfg_h = cfg_h;
    lp->pending_cfg = false;
    double eff_w = cfg_w > 0u ? (double)cfg_w : (double)lp->req_w;
    double eff_h = cfg_h > 0u ? (double)cfg_h : (double)lp->req_h;
    if (sb_lin_rect_empty(work) || eff_w <= 0.0 || eff_h <= 0.0) {
        lp->verified = (cfg_w > 0u && cfg_h > 0u) || (lp->req_w > 0u && lp->req_h > 0u);
        return false;
    }
    SbLinPoint pos = sb_lin_layer_effective_origin(
        lp->anchor, lp->margin_top, lp->margin_left, eff_w, eff_h, work);
    if (!lp->has_custom) {
        lp->origin_x = pos.x;
        lp->origin_y = pos.y;
        lp->verified = true;
        return false;
    }
    // Ensure the configured surface keeps its top drag handle inside the output work area.
    SbLinPoint clamped = sb_lin_clamp_drag_origin(pos, eff_w, eff_h, work, ui_scale);
    if (clamped.x < work.x) clamped.x = work.x;
    if (eff_w <= work.w && clamped.x + eff_w > work.x + work.w) {
        clamped.x = work.x + work.w - eff_w;
    }
    int32_t want_top = (int32_t)lround(fmax(0.0, clamped.y - work.y));
    int32_t want_left = (lp->anchor & 4u) ? (int32_t)lround(fmax(0.0, clamped.x - work.x)) : 0;
    bool changed = (want_top != lp->margin_top) || ((lp->anchor & 4u) && want_left != lp->margin_left);
    if (changed) {
        lp->margin_top = want_top;
        lp->margin_left = want_left;
        lp->pending_cfg = true;
        lp->verified = false;
        SbLinPoint fixed = sb_lin_layer_effective_origin(
            lp->anchor, lp->margin_top, lp->margin_left, eff_w, eff_h, work);
        lp->origin_x = fixed.x;
        lp->origin_y = fixed.y;
        return true;
    }
    lp->origin_x = pos.x;
    lp->origin_y = pos.y;
    lp->verified = true;
    return false;
}

// Compute logical output dimensions from wl_output mode/transform/scale (or fractional
// scale when known), returning an empty rect when the mode is unknown.
static inline SbLinRect sb_lin_wl_output_logical_rect(
    int32_t mode_w, int32_t mode_h, int32_t transform, int32_t int_scale, double frac_scale
) {
    if (mode_w <= 0 || mode_h <= 0) return (SbLinRect){ 0, 0, 0, 0 };
    // WL_OUTPUT_TRANSFORM_{90,270,FLIPPED_90,FLIPPED_270} are odd values (1, 3, 5, 7).
    int32_t pw = (transform & 1) ? mode_h : mode_w;
    int32_t ph = (transform & 1) ? mode_w : mode_h;
    double sc = (isfinite(frac_scale) && frac_scale >= 1.0 && frac_scale <= 4.0)
        ? frac_scale
        : (double)(int_scale >= 1 && int_scale <= 4 ? int_scale : 1);
    return (SbLinRect){ 0.0, 0.0, fmax(1.0, round((double)pw / sc)), fmax(1.0, round((double)ph / sc)) };
}

// ---- Dashed alignment guide math & pure-C11 premultiplied ARGB32 strip rasterizer ----

// Smooth attenuation in [0, 1] for a dash centered at `pos` along [0, span]:
// 1.0 along [band_lo, band_hi] (the launcher bar), easing smoothly to 0.0 at both edges.
static inline double sb_lin_guide_fade(double pos, double span, double band_lo, double band_hi) {
    if (span <= 0.0) return 0.0;
    double lo = fmin(fmax(band_lo, 0.0), span);
    double hi = fmin(fmax(band_hi, lo), span);
    if (pos >= lo && pos <= hi) return 1.0;
    double t = 0.0;
    if (pos < lo) {
        if (lo <= 0.0) return 0.0;
        t = (lo - pos) / lo;
    } else {
        double rem = span - hi;
        if (rem <= 0.0) return 0.0;
        t = (pos - hi) / rem;
    }
    if (t >= 1.0) return 0.0;
    if (t <= 0.0) return 1.0;
    return 1.0 - t * t * (3.0 - 2.0 * t);
}

// Strip thickness in physical pixels for a 1 pt core + 1 px dark halo on each side.
static inline int32_t sb_lin_guide_strip_thickness_px(double scale) {
    double sc = (isfinite(scale) && scale >= 1.0) ? fmin(scale, 4.0) : 1.0;
    int32_t core_px = (int32_t)fmax(1.0, round(SB_LIN_DRAG_DASH_WIDTH_PT * sc));
    return core_px + 2;
}

static inline double sb_lin_capsule_cov(double d_along, double d_across, double half_seg, double radius) {
    double qx = fmax(fabs(d_along) - half_seg, 0.0);
    double qy = fabs(d_across);
    double dist = sqrt(qx * qx + qy * qy);
    double cov = radius + 0.5 - dist;
    return cov <= 0.0 ? 0.0 : (cov >= 1.0 ? 1.0 : cov);
}

// Rasterize a single vertical (thick_px x span_px) or horizontal (span_px x thick_px)
// dashed guide strip into premultiplied ARGB8888 (0xAARRGGBB, matching X11 32-bit ARGB
// and WL_SHM_FORMAT_ARGB8888 on little-endian). Draws the dark halo under the white core
// with rounded caps (4 pt long, 1 pt thick, 10 pt pitch) and smooth edge fade.
static inline void sb_lin_guide_render_strip_argb32(
    uint32_t *dst, int32_t span_px, int32_t thick_px, bool vertical,
    double scale, double band_lo_pt, double band_hi_pt
) {
    if (!dst || span_px <= 0 || thick_px <= 0) return;
    size_t total = (size_t)span_px * (size_t)thick_px;
    memset(dst, 0, total * sizeof(uint32_t));
    double sc = (isfinite(scale) && scale >= 1.0) ? fmin(scale, 4.0) : 1.0;
    double span_pt = (double)span_px / sc;
    double pitch_pt = SB_LIN_DRAG_DASH_PITCH_PT;
    double half_seg_px = fmax(0.0, (SB_LIN_DRAG_DASH_LEN_PT - SB_LIN_DRAG_DASH_WIDTH_PT) * 0.5) * sc;
    double core_r_px = fmax(0.5, SB_LIN_DRAG_DASH_WIDTH_PT * 0.5 * sc);
    double halo_r_px = core_r_px + 1.0;
    double mid_across = (double)thick_px * 0.5;
    double anchor_pt = fmin(fmax(0.5 * (band_lo_pt + band_hi_pt), 0.0), span_pt);
    double first_k = floor((0.0 - anchor_pt) / pitch_pt);
    double last_k = ceil((span_pt - anchor_pt) / pitch_pt);
    int32_t stride = vertical ? thick_px : span_px;

    for (double k = first_k; k <= last_k; k += 1.0) {
        double c_pt = anchor_pt + k * pitch_pt;
        double fade = sb_lin_guide_fade(c_pt, span_pt, band_lo_pt, band_hi_pt);
        if (fade < 0.005) continue;
        double c_px = c_pt * sc;
        double reach = half_seg_px + halo_r_px + 1.0;
        int32_t s0 = (int32_t)floor(c_px - reach);
        int32_t s1 = (int32_t)ceil(c_px + reach);
        if (s0 < 0) s0 = 0;
        if (s1 > span_px) s1 = span_px;
        double halo_max = SB_LIN_DRAG_HALO_ALPHA * fade;
        double core_max = SB_LIN_DRAG_CORE_ALPHA * fade;
        for (int32_t s = s0; s < s1; s++) {
            double da = ((double)s + 0.5) - c_px;
            for (int32_t t = 0; t < thick_px; t++) {
                double dt = ((double)t + 0.5) - mid_across;
                double ha = halo_max * sb_lin_capsule_cov(da, dt, half_seg_px, halo_r_px);
                double ca = core_max * sb_lin_capsule_cov(da, dt, half_seg_px, core_r_px);
                if (ha <= 0.0 && ca <= 0.0) continue;
                // Porter-Duff source-over: white (ca) over black (ha).
                double out_a = ca + ha * (1.0 - ca);
                double out_rgb = ca;
                uint32_t a8 = (uint32_t)lround(fmin(fmax(out_a, 0.0), 1.0) * 255.0);
                uint32_t c8 = (uint32_t)lround(fmin(fmax(out_rgb, 0.0), 1.0) * 255.0);
                if (c8 > a8) c8 = a8;
                uint32_t px = (a8 << 24) | (c8 << 16) | (c8 << 8) | c8;
                size_t idx = vertical ? ((size_t)s * (size_t)stride + (size_t)t)
                                      : ((size_t)t * (size_t)stride + (size_t)s);
                dst[idx] = px;
            }
        }
    }
}
