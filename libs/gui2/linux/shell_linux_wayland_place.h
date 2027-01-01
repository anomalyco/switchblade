// Wayland layer-shell placement, output geometry tracking, and feedback-free drag engine.
// Included by shell_linux_wayland.h (after shell_linux_wayland_proto.h) so both
// shell_linux_display.c and standalone shell_linux_wayland.h tests stay self-contained.
//
// Coordinate system: backdrop, panel, and guide strips all use exclusive_zone = -1 so
// anchors, margins, backdrop configure sizes, and wl_output mode/scale fallbacks share one
// consistent full-output logical coordinate space (0, 0, w, h). zwlr_layer_shell_v1 does
// not expose other clients' exclusive-zone insets or offsets.
//
// Drag tracking: wl_display.sync only guarantees request receipt, not that the compositor
// has already moved the surface in its pointer scene graph. To prevent surface-local
// feedback loops, live mid-drag movement is driven exclusively by zwp_relative_pointer_v1
// deltas (with wl_display.sync used solely to pace/coalesce commits). Without relative
// motion (missing global or absolute-only pointer), wl_surf stays stationary at its
// pre-drag origin as a stable coordinate frame while snap guides update live, and the
// final anchor/margin placement is applied once on button release.
#pragma once

#include "panel_placement_store_linux.h"
#include "shell_linux_internal.h"
#include "shell_linux_wayland_proto.h"
#include <math.h>
#include <string.h>

static inline const SbWlOutput *sb_sh_wl_find_output_by_name(const LinuxShell *s, uint32_t name) {
    if (!s || name == 0u) return NULL;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy && s->wl_outputs[i].name == name) return &s->wl_outputs[i];
    }
    return NULL;
}

static inline uint32_t sb_sh_wl_output_count(const LinuxShell *s, const SbWlOutput **out_only) {
    uint32_t n = 0u;
    const SbWlOutput *only = NULL;
    if (s) {
        for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
            if (s->wl_outputs[i].proxy) { n++; only = &s->wl_outputs[i]; }
        }
    }
    if (out_only) *out_only = (n == 1u) ? only : NULL;
    return n;
}

static inline uint32_t sb_sh_wl_pick_entered_output(const LinuxShell *s) {
    if (!s) return 0u;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if ((s->wl_entered_outputs_mask & (1u << i)) && s->wl_outputs[i].proxy) {
            return s->wl_outputs[i].name;
        }
    }
    return 0u;
}

static inline bool sb_sh_wl_output_is_entered(const LinuxShell *s, uint32_t name) {
    if (!s || name == 0u) return false;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if ((s->wl_entered_outputs_mask & (1u << i)) &&
            s->wl_outputs[i].proxy && s->wl_outputs[i].name == name) {
            return true;
        }
    }
    return false;
}

static inline bool sb_sh_wl_is_active_output(const LinuxShell *s, bool has_output, uint32_t name) {
    if (!s) return false;
    if (s->wl_active_output_name != 0u) {
        return has_output && name == s->wl_active_output_name;
    }
    const SbWlOutput *only = NULL;
    uint32_t n = sb_sh_wl_output_count(s, &only);
    if (n == 0u) return !has_output;
    if (n == 1u) return has_output && only && only->name == name;
    return false;
}

static inline struct wl_output *sb_sh_wl_active_output_proxy(const LinuxShell *s) {
    if (!s) return NULL;
    if (s->wl_active_output_name != 0u) {
        const SbWlOutput *o = sb_sh_wl_find_output_by_name(s, s->wl_active_output_name);
        return o ? o->proxy : NULL;
    }
    const SbWlOutput *only = NULL;
    (void)sb_sh_wl_output_count(s, &only);
    // On multi-output setups before wl_surface.enter, return NULL so the compositor picks.
    return only ? only->proxy : NULL;
}

static inline SbLinRect sb_sh_wl_output_rect_for(const LinuxShell *s, const SbWlOutput *o) {
    if (!s || !o || !o->proxy) return (SbLinRect){ 0, 0, 0, 0 };
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        const SbWlBackdrop *b = &s->wl_backdrops[i];
        if (b->configured && b->has_output && b->output_name == o->name &&
            b->cfg_w > 0u && b->cfg_h > 0u) {
            return (SbLinRect){ 0.0, 0.0, (double)b->cfg_w, (double)b->cfg_h };
        }
    }
    if (o->mode_w > 0 && o->mode_h > 0) {
        double frac = (s->wl_viewport && s->wl_frac_scale_120 > 0u)
            ? ((double)s->wl_frac_scale_120 / 120.0) : 0.0;
        return sb_lin_wl_output_logical_rect(o->mode_w, o->mode_h, o->transform, o->scale, frac);
    }
    return (SbLinRect){ 0, 0, 0, 0 };
}

// Full-output logical rect (0, 0, w, h) of the output hosting the layer-shell panel.
// Never falls through to an unrelated output when wl_active_output_name is set or when
// multiple outputs exist without a wl_surface.enter yet.
static inline SbLinRect sb_sh_wl_active_output_rect(const LinuxShell *s) {
    if (!s) return (SbLinRect){ 0, 0, 0, 0 };
    if (s->wl_active_output_name != 0u) {
        return sb_sh_wl_output_rect_for(s, sb_sh_wl_find_output_by_name(s, s->wl_active_output_name));
    }
    const SbWlOutput *only = NULL;
    uint32_t n = sb_sh_wl_output_count(s, &only);
    if (n == 1u) return sb_sh_wl_output_rect_for(s, only);
    if (n == 0u) {
        for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
            const SbWlBackdrop *b = &s->wl_backdrops[i];
            if (b->configured && !b->has_output && b->cfg_w > 0u && b->cfg_h > 0u) {
                return (SbLinRect){ 0.0, 0.0, (double)b->cfg_w, (double)b->cfg_h };
            }
        }
    }
    return (SbLinRect){ 0, 0, 0, 0 };
}

#include "shell_linux_wayland_guide.h"

// True only when a standalone wl_surface_commit on the panel surface is safe: after the
// initial configure and first presented buffer, and never while a deferred resize is
// waiting for the next swapchain present to commit size/viewport + buffer atomically.
static inline bool sb_sh_wl_can_commit(const LinuxShell *s) {
    return s && !s->closed && s->wl_surf && s->configured && s->wl_has_buffer && !s->wl_resize_deferred;
}

static inline void sb_sh_wl_initial_commit(LinuxShell *s) {
    if (!s || !s->wl_surf) return;
    wl_surface_commit(s->wl_surf);
    s->wl_place_uncommitted = false;
}

static inline void sb_sh_wl_layer_dims(
    const LinuxShell *s, int32_t *out_lw, int32_t *out_lh, double *out_eff_sc
) {
    uint32_t bs = 1u;
    if (!s->wl_viewport) {
        int sc_i = (int)roundf(s->base_scale > 0.0f ? s->base_scale : 1.0f);
        if (sc_i > 1 && s->wl_surf && wl_surface_get_version(s->wl_surf) >= 3u) bs = (uint32_t)sc_i;
    }
    int32_t lw = 0, lh = 0;
    sb_sh_wayland_surface_dims_ex(s->w_pt, s->h_pt, s->ui_scale, s->scale, bs,
                                  s->wl_viewport != NULL, &lw, &lh, NULL, NULL);
    double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
    double eff_sc = s->wl_viewport
        ? ui_sc
        : ((s->scale > 0.0f) ? ((double)s->scale / (double)bs) : ui_sc);
    if (out_lw) *out_lw = lw;
    if (out_lh) *out_lh = lh;
    if (out_eff_sc) *out_eff_sc = eff_sc;
}

static inline SbLinPoint sb_sh_wl_clamp_origin(
    SbLinPoint pos, double w, double h, SbLinRect out_r, double eff_sc
) {
    SbLinPoint cl = sb_lin_clamp_drag_origin(pos, w, h, out_r, eff_sc);
    if (cl.x < out_r.x) cl.x = out_r.x;
    if (w <= out_r.w && cl.x + w > out_r.x + out_r.w) cl.x = out_r.x + out_r.w - w;
    return cl;
}

// Stages anchor/margin on wl_layer_surf and commits when `commit` is true and
// sb_sh_wl_can_commit(s) holds. Returns true iff wl_surface_commit was issued.
static inline bool sb_sh_wl_layer_set_place(
    LinuxShell *s, bool has_custom, uint32_t anchor, int32_t top, int32_t left,
    uint32_t req_w, uint32_t req_h, SbLinRect out_r, bool commit
) {
    if (!s || !s->wl_layer_surf) return false;
    SbLinLayerPlace *lp = &s->wl_layer_place;
    bool initial = (lp->req_w == 0u && lp->req_h == 0u);
    bool changed = (lp->has_custom != has_custom) || (lp->anchor != anchor) ||
                   (lp->margin_top != top) || (lp->margin_left != left);
    lp->has_custom = has_custom;
    lp->anchor = anchor;
    lp->margin_top = top;
    lp->margin_left = left;
    lp->req_w = req_w;
    lp->req_h = req_h;
    if (!sb_lin_rect_empty(out_r) && req_w > 0u && req_h > 0u) {
        SbLinPoint pos = sb_lin_layer_effective_origin(anchor, top, left, (double)req_w, (double)req_h, out_r);
        lp->origin_x = pos.x;
        lp->origin_y = pos.y;
    }
    if (changed || initial) {
        lp->pending_cfg = true;
        lp->verified = false;
        sb_zwlr_layer_surface_v1_set_anchor(s->wl_layer_surf, anchor);
        sb_zwlr_layer_surface_v1_set_margin(s->wl_layer_surf, top, 0, 0, left);
        s->wl_place_uncommitted = true;
    }
    if (commit && s->wl_place_uncommitted && sb_sh_wl_can_commit(s)) {
        wl_surface_commit(s->wl_surf);
        s->wl_place_uncommitted = false;
        if (s->wl_dpy) wl_display_flush(s->wl_dpy);
        return true;
    }
    return false;
}

static inline void sb_sh_wl_layer_apply_saved_dims(LinuxShell *s, int32_t lw, int32_t lh, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    s->wl_place_ephemeral = false;
    sb_lin_store_ensure_loaded(&s->saved_placement, &s->placement_loaded, s->placement_path);
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    uint32_t rw = lw > 0 ? (uint32_t)lw : s->w_pt;
    uint32_t rh = lh > 0 ? (uint32_t)lh : s->h_pt;
    if (s->saved_placement.valid && !sb_lin_rect_empty(out_r)) {
        double eff_sc = 1.0;
        sb_sh_wl_layer_dims(s, NULL, NULL, &eff_sc);
        double w_pt = s->w_pt > 0u ? (double)s->w_pt : (double)rw;
        double h_pt = s->h_pt > 0u ? (double)s->h_pt : (double)rh;
        SbLinRect res = { 0 };
        if (sb_lin_placement_resolve_saved(out_r, out_r, w_pt, h_pt, eff_sc, &s->saved_placement, &res)) {
            uint32_t anchor = 0u;
            int32_t mt = 0, ml = 0;
            sb_lin_layer_anchor_for_rect(res, out_r, s->saved_placement.snap_x, &anchor, &mt, &ml);
            (void)sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, rw, rh, out_r, commit);
            return;
        }
    }
    // Preserve the unanchored centered default until the first committed drag (or until
    // wl_surface.enter identifies the hosting output on a multi-output setup).
    (void)sb_sh_wl_layer_set_place(s, false, 0u, 0, 0, rw, rh, out_r, commit);
}

static inline void sb_sh_wl_layer_apply_saved(LinuxShell *s, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    int32_t lw = 0, lh = 0;
    sb_sh_wl_layer_dims(s, &lw, &lh, NULL);
    sb_sh_wl_layer_apply_saved_dims(s, lw, lh, commit);
}

// Restore an exact prior layer-shell placement (e.g. pre-drag snapshot on Escape or an
// unsaved onboarding position), clamping only if the output/size changed so the drag
// handle would no longer be reachable.
static inline void sb_sh_wl_layer_restore_place(
    LinuxShell *s, const SbLinLayerPlace *target, bool commit
) {
    if (!s || !s->wl_layer_surf || !target) return;
    int32_t lw = 0, lh = 0;
    double eff_sc = 1.0;
    sb_sh_wl_layer_dims(s, &lw, &lh, &eff_sc);
    uint32_t rw = lw > 0 ? (uint32_t)lw : s->w_pt;
    uint32_t rh = lh > 0 ? (uint32_t)lh : s->h_pt;
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (!target->has_custom || sb_lin_rect_empty(out_r)) {
        (void)sb_sh_wl_layer_set_place(s, false, 0u, 0, 0, rw, rh, out_r, commit);
        return;
    }
    uint32_t anchor = target->anchor;
    int32_t mt = target->margin_top;
    int32_t ml = (anchor & SB_WLR_ANCHOR_LEFT) ? target->margin_left : 0;
    SbLinPoint pos = sb_lin_layer_effective_origin(anchor, mt, ml, (double)rw, (double)rh, out_r);
    SbLinPoint cl = sb_sh_wl_clamp_origin(pos, (double)rw, (double)rh, out_r, eff_sc);
    mt = (int32_t)lround(fmax(0.0, cl.y - out_r.y));
    if (anchor & SB_WLR_ANCHOR_LEFT) ml = (int32_t)lround(fmax(0.0, cl.x - out_r.x));
    (void)sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, rw, rh, out_r, commit);
}

static inline void sb_sh_wl_layer_reapply_or_clamp_dims(LinuxShell *s, int32_t lw, int32_t lh, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    sb_lin_store_ensure_loaded(&s->saved_placement, &s->placement_loaded, s->placement_path);
    if ((s->wl_place_ephemeral || !s->saved_placement.valid) && s->wl_layer_place.has_custom) {
        SbLinLayerPlace cur = s->wl_layer_place;
        sb_sh_wl_layer_restore_place(s, &cur, commit);
        return;
    }
    sb_sh_wl_layer_apply_saved_dims(s, lw, lh, commit);
}

static inline void sb_sh_wl_layer_reapply_or_clamp(LinuxShell *s, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    int32_t lw = 0, lh = 0;
    sb_sh_wl_layer_dims(s, &lw, &lh, NULL);
    sb_sh_wl_layer_reapply_or_clamp_dims(s, lw, lh, commit);
}

// ---- Wayland layer-shell drag state, sync pacing, and relative-pointer tracking ----

static inline void sb_sh_wl_drag_sync_clear(LinuxShell *s) {
    if (!s) return;
    if (s->wl_drag_sync) { wl_callback_destroy(s->wl_drag_sync); s->wl_drag_sync = NULL; }
    if (s->wl_rel_sync) { wl_callback_destroy(s->wl_rel_sync); s->wl_rel_sync = NULL; }
    if (s->wl_rel_ptr) { sb_zwp_relative_pointer_v1_destroy(s->wl_rel_ptr); s->wl_rel_ptr = NULL; }
    s->wl_drag_has_queued = false;
    s->wl_drag_rel_ready = false;
    s->wl_drag_use_rel = false;
}

static inline void sb_sh_wl_drag_teardown(LinuxShell *s) {
    if (!s) return;
    s->drag_active = false;
    sb_sh_wl_drag_sync_clear(s);
    sb_sh_wl_guides_destroy(s);
}

static inline void sb_sh_wl_drag_cancel_restore(LinuxShell *s, bool commit) {
    if (!s) return;
    bool was_active = s->drag_active;
    SbLinLayerPlace start = s->wl_drag_start_place;
    sb_sh_wl_drag_teardown(s);
    if (was_active && s->wl_layer_surf && s->wl_surf && s->visible) {
        sb_sh_wl_layer_restore_place(s, &start, commit);
    }
}

static inline void sb_sh_wl_drag_flush_queued(LinuxShell *s);

static inline void sb_sh_wl_drag_sync_done(void *d, struct wl_callback *cb, uint32_t serial) {
    (void)serial;
    LinuxShell *s = (LinuxShell *)d;
    if (!s || s->wl_drag_sync != cb) return;
    wl_callback_destroy(cb);
    s->wl_drag_sync = NULL;
    // Flush immediately so a sync.done dispatched inside prepare_read or drain_nonblock
    // never leaves queued motion stalled across poll().
    sb_sh_wl_drag_flush_queued(s);
}

static const struct wl_callback_listener sb_sh_wl_drag_sync_l = {
    .done = sb_sh_wl_drag_sync_done,
};

// Arms (or re-arms) the commit-pacing sync callback without disturbing wl_rel_ptr or
// any queued drag motion.
static inline void sb_sh_wl_drag_arm_sync(LinuxShell *s) {
    if (!s || !s->wl_dpy) return;
    if (s->wl_drag_sync) { wl_callback_destroy(s->wl_drag_sync); s->wl_drag_sync = NULL; }
    s->wl_drag_sync = wl_display_sync(s->wl_dpy);
    if (!s->wl_drag_sync) return;
    if (wl_callback_add_listener(s->wl_drag_sync, &sb_sh_wl_drag_sync_l, s) != 0) {
        wl_callback_destroy(s->wl_drag_sync);
        s->wl_drag_sync = NULL;
        return;
    }
    wl_display_flush(s->wl_dpy);
}

static inline void sb_sh_wl_drag_apply_mouse(
    LinuxShell *s, SbLinPoint mouse, bool live_move, bool update_guides, bool arm_sync
) {
    if (!s || s->closed || !s->drag_active || !s->wl_layer_surf || !s->wl_surf) return;
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (sb_lin_rect_empty(out_r)) {
        sb_sh_wl_drag_cancel_restore(s, true);
        return;
    }
    int32_t lw = 0, lh = 0;
    double eff_sc = 1.0;
    sb_sh_wl_layer_dims(s, &lw, &lh, &eff_sc);
    if (lw <= 0 || lh <= 0) return;

    if (live_move && arm_sync && (s->wl_drag_sync != NULL || !sb_sh_wl_can_commit(s))) {
        s->wl_drag_has_queued = true;
        s->wl_drag_queued_x = mouse.x;
        s->wl_drag_queued_y = mouse.y;
        return;
    }
    if (live_move) s->wl_drag_has_queued = false;

    SbLinDragSnapResult res = sb_lin_drag_step(&s->drag_snap, mouse, (double)lw, (double)lh, out_r, out_r);
    if (!res.moved) return;
    SbLinPoint origin = sb_sh_wl_clamp_origin(res.origin, (double)lw, (double)lh, out_r, eff_sc);
    if (res.show_x && fabs(origin.x - res.origin.x) > 0.5) { res.show_x = false; s->drag_snap.snapped_x = false; }
    if (res.show_y && fabs(origin.y - res.origin.y) > 0.5) { res.show_y = false; s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE; }
    SbLinRect next_f = { origin.x, origin.y, (double)lw, (double)lh };
    s->drag_cur_frame = next_f;

    if (live_move) {
        uint32_t anchor = 0u;
        int32_t mt = 0, ml = 0;
        sb_lin_layer_anchor_for_rect(next_f, out_r, res.show_x, &anchor, &mt, &ml);
        bool committed = sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, (uint32_t)lw, (uint32_t)lh, out_r, true);
        if (committed && arm_sync && s->drag_active) sb_sh_wl_drag_arm_sync(s);
    }
    if (update_guides && s->drag_active) {
        sb_sh_wl_guides_update(s, out_r, next_f, &res);
    }
}

static inline void sb_sh_wl_drag_flush_queued(LinuxShell *s) {
    if (!s || s->kind != GUI2_LINUX_SURFACE_WAYLAND) return;
    if (s->closed || !s->drag_active || !s->wl_drag_has_queued) return;
    if (s->wl_drag_sync || !sb_sh_wl_can_commit(s)) return;
    SbLinPoint q = { s->wl_drag_queued_x, s->wl_drag_queued_y };
    s->wl_drag_has_queued = false;
    sb_sh_wl_drag_apply_mouse(s, q, true, true, true);
}

static inline void sb_sh_wl_rel_sync_done(void *d, struct wl_callback *cb, uint32_t serial) {
    (void)serial;
    LinuxShell *s = (LinuxShell *)d;
    if (!s || s->wl_rel_sync != cb) return;
    wl_callback_destroy(cb);
    s->wl_rel_sync = NULL;
    s->wl_drag_rel_ready = true;
}

static const struct wl_callback_listener sb_sh_wl_rel_sync_l = {
    .done = sb_sh_wl_rel_sync_done,
};

static inline void sb_sh_wl_rel_motion(
    void *d, struct sb_zwp_relative_pointer_v1 *rp,
    uint32_t utime_hi, uint32_t utime_lo,
    wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel
) {
    (void)utime_hi; (void)utime_lo; (void)dx_unaccel; (void)dy_unaccel;
    LinuxShell *s = (LinuxShell *)d;
    if (!s || s->wl_rel_ptr != rp || s->closed || !s->drag_active) return;
    if (!s->wl_layer_surf || !s->wl_surf || s->wl_ptr_surf != s->wl_surf) return;
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (sb_lin_rect_empty(out_r)) { sb_sh_wl_drag_cancel_restore(s, true); return; }
    double ddx = wl_fixed_to_double(dx), ddy = wl_fixed_to_double(dy);
    if (!isfinite(ddx) || !isfinite(ddy)) return;
    s->wl_drag_rel_ready = true;
    s->wl_drag_use_rel = true;
    // Clamp accumulated pointer to the hosting output so pushing against an edge does not wind up.
    s->wl_drag_rel_x = fmin(fmax(s->wl_drag_rel_x + ddx, out_r.x), out_r.x + out_r.w);
    s->wl_drag_rel_y = fmin(fmax(s->wl_drag_rel_y + ddy, out_r.y), out_r.y + out_r.h);
    sb_sh_wl_drag_apply_mouse(s, (SbLinPoint){ s->wl_drag_rel_x, s->wl_drag_rel_y }, true, true, true);
}

static const struct sb_zwp_relative_pointer_v1_listener sb_sh_wl_rel_ptr_l = {
    .relative_motion = sb_sh_wl_rel_motion,
};

static inline void sb_sh_wl_drag_motion(LinuxShell *s, double surf_x, double surf_y) {
    if (!s || s->closed || !s->drag_active || !s->wl_layer_surf || !s->wl_surf) return;
    // Once relative_motion drives the drag, ignore surface-local wl_pointer.motion so
    // delayed or animated compositor placement cannot create a feedback loop.
    if (s->wl_drag_use_rel) return;
    if (!isfinite(surf_x) || !isfinite(surf_y)) return;
    // While !wl_drag_use_rel, wl_surf remains pinned at start_frame.
    SbLinPoint mouse = { s->drag_snap.start_frame.x + surf_x, s->drag_snap.start_frame.y + surf_y };
    if (!s->wl_drag_rel_ready) {
        s->wl_drag_rel_x = mouse.x;
        s->wl_drag_rel_y = mouse.y;
    }
    sb_sh_wl_drag_apply_mouse(s, mouse, false, true, false);
}

static inline bool sb_sh_wl_drag_start_layer(LinuxShell *s) {
    if (!s || !s->wl_layer_surf || !s->configured || !s->wl_has_buffer || s->wl_place_uncommitted) {
        return false;
    }
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (sb_lin_rect_empty(out_r)) return false;
    int32_t lw = 0, lh = 0;
    sb_sh_wl_layer_dims(s, &lw, &lh, NULL);
    if (lw <= 0 || lh <= 0) return false;

    sb_sh_wl_drag_sync_clear(s);
    SbLinPoint orig = sb_lin_layer_effective_origin(
        s->wl_layer_place.anchor, s->wl_layer_place.margin_top, s->wl_layer_place.margin_left,
        (double)lw, (double)lh, out_r);
    SbLinRect start_f = { orig.x, orig.y, (double)lw, (double)lh };
    SbLinPoint start_m = { orig.x + s->wl_press_x, orig.y + s->wl_press_y };
    SbLinPoint cur_m = { orig.x + s->ptr_x, orig.y + s->ptr_y };

    s->wl_layer_place.origin_x = orig.x;
    s->wl_layer_place.origin_y = orig.y;
    s->wl_drag_start_place = s->wl_layer_place;
    s->drag_snap = sb_lin_drag_begin(start_f, start_m);
    s->drag_cur_frame = start_f;
    s->drag_nscreens = 1u;
    s->drag_screens[0] = out_r;
    s->drag_works[0] = out_r;
    s->wl_drag_rel_x = cur_m.x;
    s->wl_drag_rel_y = cur_m.y;
    s->drag_active = true;

    if (s->wl_rel_ptr_mgr && s->wl_ptr) {
        s->wl_rel_ptr = sb_zwp_relative_pointer_manager_v1_get_relative_pointer(s->wl_rel_ptr_mgr, s->wl_ptr);
        if (s->wl_rel_ptr) {
            if (sb_zwp_relative_pointer_v1_add_listener(s->wl_rel_ptr, &sb_sh_wl_rel_ptr_l, s) != 0) {
                sb_zwp_relative_pointer_v1_destroy(s->wl_rel_ptr);
                s->wl_rel_ptr = NULL;
            } else if (s->wl_dpy) {
                // Barrier so wl_pointer.motion already on the wire before get_relative_pointer
                // updates wl_drag_rel_{x,y}, while post-barrier motion is not double-counted.
                s->wl_rel_sync = wl_display_sync(s->wl_dpy);
                if (!s->wl_rel_sync ||
                    wl_callback_add_listener(s->wl_rel_sync, &sb_sh_wl_rel_sync_l, s) != 0) {
                    if (s->wl_rel_sync) { wl_callback_destroy(s->wl_rel_sync); s->wl_rel_sync = NULL; }
                    s->wl_drag_rel_ready = true;
                }
                wl_display_flush(s->wl_dpy);
            } else {
                s->wl_drag_rel_ready = true;
            }
        }
    }

    // Apply any pointer motion delivered between BTN_LEFT press and Blood calling start_drag.
    // Keep wl_surf stationary until relative_motion (or release) so in-flight wl_pointer.motion
    // stays in start_frame's coordinate frame.
    if (s->drag_active && (s->ptr_x != s->wl_press_x || s->ptr_y != s->wl_press_y)) {
        sb_sh_wl_drag_apply_mouse(s, cur_m, false, true, false);
    }
    return s->drag_active;
}

// Finishes a layer-shell drag on button release. Returns true iff the drag completed with
// movement (not cancelled during flush/commit) and populates the placement to persist.
static inline bool sb_sh_wl_drag_finish_layer(
    LinuxShell *s, SbLinRect *out_frame, SbLinRect *out_work, bool *out_snap_x, uint8_t *out_snap_y
) {
    if (!s || !s->drag_active) return false;
    if (s->closed || !s->visible || !s->wl_layer_surf || !s->wl_surf) {
        sb_sh_wl_drag_teardown(s);
        return false;
    }
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (sb_lin_rect_empty(out_r)) {
        sb_sh_wl_drag_cancel_restore(s, true);
        return false;
    }
    if (s->wl_drag_has_queued) {
        SbLinPoint q = { s->wl_drag_queued_x, s->wl_drag_queued_y };
        s->wl_drag_has_queued = false;
        sb_sh_wl_drag_apply_mouse(s, q, true, false, false);
        if (!s->drag_active || s->closed || !s->visible || !s->wl_layer_surf || !s->wl_surf) {
            sb_sh_wl_drag_teardown(s);
            return false;
        }
        out_r = sb_sh_wl_active_output_rect(s);
        if (sb_lin_rect_empty(out_r)) {
            sb_sh_wl_drag_cancel_restore(s, true);
            return false;
        }
    } else if (!s->wl_drag_use_rel && s->drag_snap.moved) {
        // Stable-surface fallback: apply the deferred final placement once on release.
        int32_t lw = 0, lh = 0;
        double eff_sc = 1.0;
        sb_sh_wl_layer_dims(s, &lw, &lh, &eff_sc);
        if (lw > 0 && lh > 0) {
            SbLinPoint origin = sb_sh_wl_clamp_origin(
                (SbLinPoint){ s->drag_cur_frame.x, s->drag_cur_frame.y },
                (double)lw, (double)lh, out_r, eff_sc);
            if (s->drag_snap.snapped_x && fabs(origin.x - s->drag_cur_frame.x) > 0.5) {
                s->drag_snap.snapped_x = false;
            }
            if (s->drag_snap.snapped_y != SB_LIN_SNAP_Y_NONE && fabs(origin.y - s->drag_cur_frame.y) > 0.5) {
                s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE;
            }
            s->drag_cur_frame = (SbLinRect){ origin.x, origin.y, (double)lw, (double)lh };
            uint32_t anchor = 0u;
            int32_t mt = 0, ml = 0;
            sb_lin_layer_anchor_for_rect(s->drag_cur_frame, out_r, s->drag_snap.snapped_x, &anchor, &mt, &ml);
            (void)sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, (uint32_t)lw, (uint32_t)lh, out_r, true);
            if (!s->drag_active || s->closed || !s->visible || !s->wl_layer_surf || !s->wl_surf) {
                sb_sh_wl_drag_teardown(s);
                return false;
            }
        }
    }
    bool moved = s->drag_snap.moved;
    if (moved) {
        *out_frame = s->drag_cur_frame;
        *out_work = out_r;
        *out_snap_x = s->drag_snap.snapped_x;
        *out_snap_y = (uint8_t)s->drag_snap.snapped_y;
        s->wl_place_ephemeral = !sb_lin_drag_should_persist(s->window_level);
    }
    sb_sh_wl_drag_teardown(s);
    return moved;
}

// Marks the panel surface as holding a buffer and clears deferred resize/placement
// state only when the swapchain actually presented a frame (never on Outdated/Lost/
// Timeout/Error/Occluded or a failed wgpuSurfacePresent).
static inline void sb_sh_wl_on_present(LinuxShell *s, bool presented) {
    if (!s) return;
    if (presented && !s->closed && s->visible && s->wl_surf && s->configured) {
        bool had_uncommitted = s->wl_place_uncommitted;
        s->wl_has_buffer = true;
        s->wl_resize_deferred = false;
        s->wl_place_uncommitted = false;
        if (s->drag_active && had_uncommitted && s->wl_drag_use_rel && !s->wl_drag_sync) {
            sb_sh_wl_drag_arm_sync(s);
        }
        sb_sh_wl_drag_flush_queued(s);
    }
    if (s->wl_dpy) wl_display_flush(s->wl_dpy);
}

static inline void sb_sh_wl_on_output_changed(LinuxShell *s, bool commit) {
    if (!s) return;
    bool was_dragging = s->drag_active;
    if (was_dragging) {
        // Stage the pre-drag placement without committing so reapply_or_clamp resolves
        // saved placement (or clamps an ephemeral/default pre-drag position) in one commit.
        sb_sh_wl_drag_cancel_restore(s, false);
    }
    if (s->wl_layer_surf && (was_dragging || s->saved_placement.valid || s->wl_layer_place.has_custom)) {
        sb_sh_wl_layer_reapply_or_clamp(s, commit);
    }
}

static inline void sb_sh_wl_on_layer_cfg(
    LinuxShell *s, struct sb_zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h
) {
    sb_zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (!s || ls != s->wl_layer_surf) return;
    s->configured = true;
    bool was_uncommitted = s->wl_place_uncommitted;
    double prev_ox = s->wl_layer_place.origin_x;
    double prev_oy = s->wl_layer_place.origin_y;
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    double eff_sc = 1.0;
    sb_sh_wl_layer_dims(s, NULL, NULL, &eff_sc);
    bool reclamped = sb_lin_layer_verify_configure(&s->wl_layer_place, serial, w, h, out_r, eff_sc);
    if (sb_lin_rect_empty(out_r) && s->wl_layer_place.has_custom) {
        s->wl_layer_place.pending_cfg = true;
        s->wl_layer_place.verified = false;
    }
    if (reclamped) {
        sb_zwlr_layer_surface_v1_set_anchor(s->wl_layer_surf, s->wl_layer_place.anchor);
        sb_zwlr_layer_surface_v1_set_margin(
            s->wl_layer_surf, s->wl_layer_place.margin_top, 0, 0, s->wl_layer_place.margin_left);
        s->wl_place_uncommitted = true;
    } else if (was_uncommitted) {
        // This configure predates a staged, not-yet-committed anchor/margin update.
        s->wl_layer_place.pending_cfg = true;
        s->wl_layer_place.verified = false;
    }
    // Commit ack_configure (and any reclamped margins) only once a buffer is attached and
    // no deferred resize is pending; otherwise the next swapchain present commits them.
    bool committed = false;
    if (sb_sh_wl_can_commit(s)) {
        wl_surface_commit(s->wl_surf);
        s->wl_place_uncommitted = false;
        committed = true;
    }
    if (reclamped && s->drag_active) {
        if (!s->wl_drag_use_rel) {
            // Reclamping moves the surface underneath a stable-surface drag; abort without
            // reverting the reclamped margins or saving.
            sb_sh_wl_drag_teardown(s);
        } else {
            if (fabs(s->wl_layer_place.origin_x - prev_ox) > 0.5) {
                s->drag_snap.snapped_x = false;
                sb_sh_wl_guide_strip_destroy_flush(s, &s->wl_guide_x);
            }
            if (fabs(s->wl_layer_place.origin_y - prev_oy) > 0.5) {
                s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE;
                sb_sh_wl_guide_strip_destroy_flush(s, &s->wl_guide_y);
            }
            s->drag_cur_frame.x = s->wl_layer_place.origin_x;
            s->drag_cur_frame.y = s->wl_layer_place.origin_y;
            if (committed) sb_sh_wl_drag_arm_sync(s);
        }
    }
    if (committed && s->wl_dpy) wl_display_flush(s->wl_dpy);
}

static inline void sb_sh_wl_surf_enter(void *d, struct wl_surface *sf, struct wl_output *out) {
    LinuxShell *s = (LinuxShell *)d;
    if (!s || sf != s->wl_surf || !out) return;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy == out) {
            s->wl_entered_outputs_mask |= (1u << i);
            uint32_t prev = s->wl_active_output_name;
            // A layer surface stays anchored to its hosting output while overhanging a
            // neighbor (e.g. during or right after a drag); keep the active output while
            // it remains entered and let wl_surface.leave / output removal hand off.
            if (prev != 0u && prev != s->wl_outputs[i].name && sb_sh_wl_output_is_entered(s, prev)) {
                return;
            }
            bool same_only = (prev == 0u && sb_sh_wl_output_count(s, NULL) == 1u);
            s->wl_active_output_name = s->wl_outputs[i].name;
            if (prev != s->wl_active_output_name && !same_only) {
                sb_sh_wl_on_output_changed(s, true);
            }
            return;
        }
    }
}

static inline void sb_sh_wl_surf_leave(void *d, struct wl_surface *sf, struct wl_output *out) {
    LinuxShell *s = (LinuxShell *)d;
    if (!s || sf != s->wl_surf || !out) return;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy == out) {
            s->wl_entered_outputs_mask &= ~(1u << i);
            if (s->wl_active_output_name == s->wl_outputs[i].name) {
                s->wl_active_output_name = sb_sh_wl_pick_entered_output(s);
                sb_sh_wl_on_output_changed(s, true);
            }
            return;
        }
    }
}

static const struct wl_surface_listener sb_sh_wl_surf_l = {
    .enter = sb_sh_wl_surf_enter,
    .leave = sb_sh_wl_surf_leave,
};
