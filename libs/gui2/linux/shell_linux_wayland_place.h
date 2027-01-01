// Wayland layer-shell placement, output geometry tracking, and dashed alignment-guide
// strip overlays. Included by shell_linux_wayland.h (after shell_linux_wayland_proto.h)
// so both shell_linux_display.c and standalone shell_linux_wayland.h tests stay self-contained.
#pragma once

#include "panel_placement_store_linux.h"
#include "shell_linux_internal.h"
#include "shell_linux_wayland_proto.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define SB_WL_GUIDE_MAX_SPAN_PX 8192

static inline const SbWlOutput *sb_sh_wl_find_output_by_name(const LinuxShell *s, uint32_t name) {
    if (!s || name == 0u) return NULL;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy && s->wl_outputs[i].name == name) return &s->wl_outputs[i];
    }
    return NULL;
}

static inline struct wl_output *sb_sh_wl_active_output_proxy(const LinuxShell *s) {
    const SbWlOutput *o = sb_sh_wl_find_output_by_name(s, s->wl_active_output_name);
    if (o) return o->proxy;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy) return s->wl_outputs[i].proxy;
    }
    return NULL;
}

// Logical rect (0, 0, w, h) of the output hosting the layer-shell panel.
// Prefers the configured fullscreen backdrop size (already in compositor logical units,
// including fractional scale and output transform), falling back to wl_output mode/scale.
static inline SbLinRect sb_sh_wl_active_output_rect(const LinuxShell *s) {
    if (!s) return (SbLinRect){ 0, 0, 0, 0 };
    if (s->wl_active_output_name != 0u) {
        for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
            const SbWlBackdrop *b = &s->wl_backdrops[i];
            if (b->configured && b->has_output && b->output_name == s->wl_active_output_name &&
                b->cfg_w > 0u && b->cfg_h > 0u) {
                return (SbLinRect){ 0.0, 0.0, (double)b->cfg_w, (double)b->cfg_h };
            }
        }
        const SbWlOutput *o = sb_sh_wl_find_output_by_name(s, s->wl_active_output_name);
        if (o && o->mode_w > 0 && o->mode_h > 0) {
            double frac = (s->wl_viewport && s->wl_frac_scale_120 > 0u)
                ? ((double)s->wl_frac_scale_120 / 120.0) : 0.0;
            return sb_lin_wl_output_logical_rect(o->mode_w, o->mode_h, o->transform, o->scale, frac);
        }
    }
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        const SbWlBackdrop *b = &s->wl_backdrops[i];
        if (b->configured && b->cfg_w > 0u && b->cfg_h > 0u) {
            return (SbLinRect){ 0.0, 0.0, (double)b->cfg_w, (double)b->cfg_h };
        }
    }
    double frac = (s->wl_viewport && s->wl_frac_scale_120 > 0u)
        ? ((double)s->wl_frac_scale_120 / 120.0) : 0.0;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        const SbWlOutput *o = &s->wl_outputs[i];
        if (o->proxy && o->mode_w > 0 && o->mode_h > 0) {
            return sb_lin_wl_output_logical_rect(o->mode_w, o->mode_h, o->transform, o->scale, frac);
        }
    }
    return (SbLinRect){ 0, 0, 0, 0 };
}

static inline void sb_sh_wl_layer_set_place(
    LinuxShell *s, bool has_custom, uint32_t anchor, int32_t top, int32_t left,
    uint32_t req_w, uint32_t req_h, SbLinRect out_r, bool commit
) {
    if (!s || !s->wl_layer_surf) return;
    SbLinLayerPlace *lp = &s->wl_layer_place;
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
    if (!changed && commit) return;
    lp->pending_cfg = true;
    lp->verified = false;
    sb_zwlr_layer_surface_v1_set_anchor(s->wl_layer_surf, anchor);
    sb_zwlr_layer_surface_v1_set_margin(s->wl_layer_surf, top, 0, 0, left);
    if (commit && s->wl_surf) {
        wl_surface_commit(s->wl_surf);
        if (s->wl_dpy) wl_display_flush(s->wl_dpy);
    }
}

static inline void sb_sh_wl_layer_apply_saved_dims(LinuxShell *s, int32_t lw, int32_t lh, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    sb_lin_store_ensure_loaded(&s->saved_placement, &s->placement_loaded, s->placement_path);
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    uint32_t rw = lw > 0 ? (uint32_t)lw : s->w_pt;
    uint32_t rh = lh > 0 ? (uint32_t)lh : s->h_pt;
    if (s->saved_placement.valid && !sb_lin_rect_empty(out_r)) {
        double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
        double w_pt = s->w_pt > 0u ? (double)s->w_pt : (double)rw;
        double h_pt = s->h_pt > 0u ? (double)s->h_pt : (double)rh;
        SbLinRect res = { 0 };
        if (sb_lin_placement_resolve_saved(out_r, out_r, w_pt, h_pt, ui_sc, &s->saved_placement, &res)) {
            uint32_t anchor = 0u;
            int32_t mt = 0, ml = 0;
            sb_lin_layer_anchor_for_rect(res, out_r, s->saved_placement.snap_x, &anchor, &mt, &ml);
            sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, rw, rh, out_r, commit);
            return;
        }
    }
    // Preserve the existing unanchored centered default until the first committed drag.
    sb_sh_wl_layer_set_place(s, false, 0u, 0, 0, rw, rh, out_r, commit);
}

static inline void sb_sh_wl_layer_apply_saved(LinuxShell *s, bool commit) {
    if (!s || !s->wl_layer_surf) return;
    uint32_t bs = 1u;
    if (!s->wl_viewport) {
        int sc_i = (int)roundf(s->base_scale > 0.0f ? s->base_scale : 1.0f);
        if (sc_i > 1 && s->wl_surf && wl_surface_get_version(s->wl_surf) >= 3u) bs = (uint32_t)sc_i;
    }
    int32_t lw = 0, lh = 0;
    sb_sh_wayland_surface_dims_ex(s->w_pt, s->h_pt, s->ui_scale, s->scale, bs,
                                  s->wl_viewport != NULL, &lw, &lh, NULL, NULL);
    sb_sh_wl_layer_apply_saved_dims(s, lw, lh, commit);
}

// ---- Wayland layer-shell dashed alignment-guide strips (LAYER_TOP, click-through) ----

static inline void sb_sh_wl_guide_buf_destroy(SbWlGuideBuf *b) {
    if (!b) return;
    if (b->buf) { wl_buffer_destroy(b->buf); b->buf = NULL; }
    if (b->data && b->data_bytes > 0u) munmap(b->data, b->data_bytes);
    memset(b, 0, sizeof(*b));
}

static inline bool sb_sh_wl_guide_strip_has_proxies(const SbWlGuideStrip *g) {
    if (!g) return false;
    if (g->surf || g->layer || g->viewport) return true;
    for (uint32_t i = 0u; i < SB_WL_GUIDE_BUFS; i++) {
        if (g->bufs[i].buf) return true;
    }
    return false;
}

static inline void sb_sh_wl_guide_strip_destroy(SbWlGuideStrip *g) {
    if (!g) return;
    // Destroy viewport, role object, and surface strictly before their wl_buffers so no
    // buffer is destroyed while attached to a live surface. Each slot owns a dedicated
    // memfd whose fd is already closed and never reused or mutated after teardown, so
    // destroying the proxy (which suppresses in-flight wl_buffer.release events in
    // libwayland) and unmapping is safe even when release is still pending.
    if (g->viewport) { sb_wp_viewport_destroy(g->viewport); g->viewport = NULL; }
    if (g->layer) { sb_zwlr_layer_surface_v1_destroy(g->layer); g->layer = NULL; }
    if (g->surf) { wl_surface_destroy(g->surf); g->surf = NULL; }
    for (uint32_t i = 0u; i < SB_WL_GUIDE_BUFS; i++) {
        sb_sh_wl_guide_buf_destroy(&g->bufs[i]);
    }
    memset(g, 0, sizeof(*g));
}

static inline void sb_sh_wl_guide_strip_destroy_flush(LinuxShell *s, SbWlGuideStrip *g) {
    bool had = sb_sh_wl_guide_strip_has_proxies(g);
    sb_sh_wl_guide_strip_destroy(g);
    if (had && s && s->wl_dpy) wl_display_flush(s->wl_dpy);
}

static inline void sb_sh_wl_drag_sync_clear(LinuxShell *s) {
    if (!s) return;
    if (s->wl_drag_sync) { wl_callback_destroy(s->wl_drag_sync); s->wl_drag_sync = NULL; }
    s->wl_drag_has_queued = false;
}

static inline void sb_sh_wl_drag_sync_done(void *d, struct wl_callback *cb, uint32_t serial) {
    (void)serial;
    LinuxShell *s = (LinuxShell *)d;
    if (!s || s->wl_drag_sync != cb) return;
    wl_callback_destroy(cb);
    s->wl_drag_sync = NULL;
    s->wl_drag_ack_x = s->wl_layer_place.origin_x;
    s->wl_drag_ack_y = s->wl_layer_place.origin_y;
}

static const struct wl_callback_listener sb_sh_wl_drag_sync_l = {
    .done = sb_sh_wl_drag_sync_done,
};

static inline void sb_sh_wl_drag_arm_sync(LinuxShell *s) {
    if (!s) return;
    sb_sh_wl_drag_sync_clear(s);
    if (!s->wl_dpy) {
        s->wl_drag_ack_x = s->wl_layer_place.origin_x;
        s->wl_drag_ack_y = s->wl_layer_place.origin_y;
        return;
    }
    s->wl_drag_sync = wl_display_sync(s->wl_dpy);
    if (s->wl_drag_sync) {
        wl_callback_add_listener(s->wl_drag_sync, &sb_sh_wl_drag_sync_l, s);
        wl_display_flush(s->wl_dpy);
    } else {
        s->wl_drag_ack_x = s->wl_layer_place.origin_x;
        s->wl_drag_ack_y = s->wl_layer_place.origin_y;
    }
}

static inline void sb_sh_wl_guides_destroy(LinuxShell *s) {
    if (!s) return;
    bool had = sb_sh_wl_guide_strip_has_proxies(&s->wl_guide_x) ||
               sb_sh_wl_guide_strip_has_proxies(&s->wl_guide_y);
    sb_sh_wl_guide_strip_destroy(&s->wl_guide_x);
    sb_sh_wl_guide_strip_destroy(&s->wl_guide_y);
    if (had && s->wl_dpy) wl_display_flush(s->wl_dpy);
}

typedef enum {
    SB_WL_GUIDE_BUF_OK = 0,
    SB_WL_GUIDE_BUF_BUSY,
    SB_WL_GUIDE_BUF_ERR,
} SbWlGuideBufStatus;

static inline bool sb_sh_wl_guide_flush(LinuxShell *s, SbWlGuideStrip *g);

static inline void sb_sh_wl_guide_buf_release(void *d, struct wl_buffer *buf) {
    LinuxShell *s = (LinuxShell *)d;
    if (!s || !buf) return;
    SbWlGuideStrip *strips[2] = { &s->wl_guide_x, &s->wl_guide_y };
    for (uint32_t si = 0u; si < 2u; si++) {
        SbWlGuideStrip *g = strips[si];
        for (uint32_t i = 0u; i < SB_WL_GUIDE_BUFS; i++) {
            SbWlGuideBuf *b = &g->bufs[i];
            if (b->buf != buf) continue;
            b->busy = false;
            if (g->pending) {
                (void)sb_sh_wl_guide_flush(s, g);
            }
            if (b->buf && !b->busy && (b->px_w != g->px_w || b->px_h != g->px_h)) {
                sb_sh_wl_guide_buf_destroy(b);
                if (s->wl_dpy) wl_display_flush(s->wl_dpy);
            }
            return;
        }
    }
}

static const struct wl_buffer_listener sb_sh_wl_guide_buf_l = {
    .release = sb_sh_wl_guide_buf_release,
};

// Bounded double-buffered acquisition: never mutates or destroys a busy slot, and never
// allocates past SB_WL_GUIDE_BUFS. Prefers an idle matching slot, then replaces an idle
// stale-sized slot, then lazily allocates an empty slot.
static inline SbWlGuideBufStatus sb_sh_wl_guide_acquire_buf(
    LinuxShell *s, SbWlGuideStrip *g, int32_t px_w, int32_t px_h, SbWlGuideBuf **out
) {
    *out = NULL;
    if (!s || !s->wl_shm || !g || px_w <= 0 || px_h <= 0) return SB_WL_GUIDE_BUF_ERR;
    if ((size_t)px_w > ((size_t)INT32_MAX / 4u) / (size_t)px_h) return SB_WL_GUIDE_BUF_ERR;
    SbWlGuideBuf *stale = NULL;
    SbWlGuideBuf *empty = NULL;
    for (uint32_t i = 0u; i < SB_WL_GUIDE_BUFS; i++) {
        SbWlGuideBuf *b = &g->bufs[i];
        if (b->busy) continue;
        if (b->buf && b->data && b->px_w == px_w && b->px_h == px_h) {
            *out = b;
            return SB_WL_GUIDE_BUF_OK;
        }
        if (b->buf) {
            if (!stale) stale = b;
        } else if (!empty) {
            empty = b;
        }
    }
    SbWlGuideBuf *slot = stale ? stale : empty;
    if (!slot) return SB_WL_GUIDE_BUF_BUSY;

    sb_sh_wl_guide_buf_destroy(slot);
    size_t bytes = (size_t)px_w * (size_t)px_h * 4u;
    int fd = memfd_create("switchblade-guide", MFD_CLOEXEC);
    if (fd < 0) return SB_WL_GUIDE_BUF_ERR;
    if (ftruncate(fd, (off_t)bytes) != 0) { close(fd); return SB_WL_GUIDE_BUF_ERR; }
    void *mem = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) { close(fd); return SB_WL_GUIDE_BUF_ERR; }
    struct wl_shm_pool *pool = wl_shm_create_pool(s->wl_shm, fd, (int32_t)bytes);
    close(fd);
    if (!pool) { munmap(mem, bytes); return SB_WL_GUIDE_BUF_ERR; }
    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, px_w, px_h, px_w * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) { munmap(mem, bytes); return SB_WL_GUIDE_BUF_ERR; }
    if (wl_buffer_add_listener(buf, &sb_sh_wl_guide_buf_l, s) != 0) {
        wl_buffer_destroy(buf);
        munmap(mem, bytes);
        return SB_WL_GUIDE_BUF_ERR;
    }
    slot->buf = buf;
    slot->data = (uint32_t *)mem;
    slot->data_bytes = bytes;
    slot->px_w = px_w;
    slot->px_h = px_h;
    slot->busy = false;
    *out = slot;
    return SB_WL_GUIDE_BUF_OK;
}

static inline bool sb_sh_wl_guide_pixels_dirty(const SbWlGuideStrip *g) {
    return !g->has_committed_buf ||
           g->drawn_px_w != g->px_w || g->drawn_px_h != g->px_h ||
           fabs(g->drawn_scale - g->scale) > 0.001 ||
           fabs(g->drawn_band_lo - g->band_lo) > 0.5 ||
           fabs(g->drawn_band_hi - g->band_hi) > 0.5;
}

static inline bool sb_sh_wl_guide_flush(LinuxShell *s, SbWlGuideStrip *g) {
    if (!s || s->headless || !g || !g->pending || !g->configured || !g->surf || !g->layer) return false;
    if (g->px_w <= 0 || g->px_h <= 0 || g->log_w <= 0 || g->log_h <= 0) return false;

    bool size_changed = (g->sent_log_w != g->log_w || g->sent_log_h != g->log_h);
    bool margin_changed = (g->sent_margin_top != g->margin_top || g->sent_margin_left != g->margin_left);
    bool pixels_changed = sb_sh_wl_guide_pixels_dirty(g);

    if (!pixels_changed && !size_changed) {
        g->pending = false;
        if (!margin_changed) return false;
        sb_zwlr_layer_surface_v1_set_margin(g->layer, g->margin_top, 0, 0, g->margin_left);
        g->sent_margin_top = g->margin_top;
        g->sent_margin_left = g->margin_left;
        wl_surface_commit(g->surf);
        if (s->wl_dpy) wl_display_flush(s->wl_dpy);
        return true;
    }

    SbWlGuideBuf *slot = NULL;
    SbWlGuideBufStatus st = sb_sh_wl_guide_acquire_buf(s, g, g->px_w, g->px_h, &slot);
    if (st == SB_WL_GUIDE_BUF_BUSY) return false; // keep g->pending until wl_buffer.release
    if (st != SB_WL_GUIDE_BUF_OK || !slot) {
        sb_sh_wl_guide_strip_destroy_flush(s, g);
        return false;
    }

    int32_t span_px = g->vertical ? g->px_h : g->px_w;
    int32_t thick_px = g->vertical ? g->px_w : g->px_h;
    sb_lin_guide_render_strip_argb32(slot->data, span_px, thick_px, g->vertical,
                                     g->scale, g->band_lo, g->band_hi);

    if (size_changed) {
        sb_zwlr_layer_surface_v1_set_size(g->layer, (uint32_t)g->log_w, (uint32_t)g->log_h);
        g->sent_log_w = g->log_w;
        g->sent_log_h = g->log_h;
    }
    if (margin_changed) {
        sb_zwlr_layer_surface_v1_set_margin(g->layer, g->margin_top, 0, 0, g->margin_left);
        g->sent_margin_top = g->margin_top;
        g->sent_margin_left = g->margin_left;
    }
    if (g->viewport) sb_wp_viewport_set_destination(g->viewport, g->log_w, g->log_h);

    // Mark busy and clear pending before commit/flush so a synchronous release is not lost.
    slot->busy = true;
    g->has_committed_buf = true;
    g->pending = false;
    g->drawn_px_w = g->px_w;
    g->drawn_px_h = g->px_h;
    g->drawn_scale = g->scale;
    g->drawn_band_lo = g->band_lo;
    g->drawn_band_hi = g->band_hi;

    wl_surface_attach(g->surf, slot->buf, 0, 0);
    if (wl_surface_get_version(g->surf) >= 4u) {
        wl_surface_damage_buffer(g->surf, 0, 0, g->px_w, g->px_h);
    } else {
        wl_surface_damage(g->surf, 0, 0, g->log_w, g->log_h);
    }
    wl_surface_commit(g->surf);
    if (s->wl_dpy) wl_display_flush(s->wl_dpy);
    return true;
}

static inline void sb_sh_wl_guide_cfg(
    void *d, struct sb_zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h
) {
    (void)w; (void)h;
    LinuxShell *s = (LinuxShell *)d;
    sb_zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (!s) return;
    SbWlGuideStrip *g = (s->wl_guide_x.layer == ls) ? &s->wl_guide_x
                      : (s->wl_guide_y.layer == ls) ? &s->wl_guide_y : NULL;
    if (!g || !g->surf) return;
    g->configured = true;
    if (!g->pending) {
        if (g->has_committed_buf) {
            // Commit ack_configure without re-attaching or mutating an in-flight buffer.
            wl_surface_commit(g->surf);
            if (s->wl_dpy) wl_display_flush(s->wl_dpy);
        }
        return;
    }
    if (!sb_sh_wl_guide_flush(s, g) && g->surf && g->has_committed_buf) {
        // All buffers are busy; still commit ack_configure on the existing frame.
        wl_surface_commit(g->surf);
        if (s->wl_dpy) wl_display_flush(s->wl_dpy);
    }
}

static inline void sb_sh_wl_guide_closed(void *d, struct sb_zwlr_layer_surface_v1 *ls) {
    LinuxShell *s = (LinuxShell *)d;
    if (!s) return;
    if (s->wl_guide_x.layer == ls) sb_sh_wl_guide_strip_destroy_flush(s, &s->wl_guide_x);
    else if (s->wl_guide_y.layer == ls) sb_sh_wl_guide_strip_destroy_flush(s, &s->wl_guide_y);
}

static const struct sb_zwlr_layer_surface_v1_listener sb_sh_wl_guide_l = {
    .configure = sb_sh_wl_guide_cfg,
    .closed    = sb_sh_wl_guide_closed,
};

static inline void sb_sh_wl_guide_strip_update(
    LinuxShell *s, SbWlGuideStrip *g, bool show, bool vertical,
    int32_t margin_top, int32_t margin_left, int32_t span_pt,
    double scale, double band_lo_pt, double band_hi_pt
) {
    if (!show || !s->wl_comp || !s->wl_layer_shell || !s->wl_shm || span_pt <= 0) {
        sb_sh_wl_guide_strip_destroy_flush(s, g);
        return;
    }
    double sc = (s->wl_viewporter && scale >= 1.0) ? fmin(scale, 4.0) : 1.0;
    int32_t thick_px = sb_lin_guide_strip_thickness_px(sc);
    int32_t thick_pt = (int32_t)fmax(1.0, ceil((double)thick_px / sc));
    int32_t span_px = (int32_t)lround((double)span_pt * sc);
    if (span_px <= 0 || span_px > SB_WL_GUIDE_MAX_SPAN_PX) {
        sb_sh_wl_guide_strip_destroy_flush(s, g);
        return;
    }
    int32_t log_w = vertical ? thick_pt : span_pt;
    int32_t log_h = vertical ? span_pt : thick_pt;
    int32_t px_w = vertical ? thick_px : span_px;
    int32_t px_h = vertical ? span_px : thick_px;
    if (vertical) margin_left -= thick_pt / 2;
    else margin_top -= thick_pt / 2;
    if (margin_left < 0) margin_left = 0;
    if (margin_top < 0) margin_top = 0;

    if (!g->surf) {
        g->surf = wl_compositor_create_surface(s->wl_comp);
        if (!g->surf) return;
        // Empty input region so the guide never intercepts pointer or touch events.
        struct wl_region *empty = wl_compositor_create_region(s->wl_comp);
        if (empty) {
            wl_surface_set_input_region(g->surf, empty);
            wl_region_destroy(empty);
        }
        if (s->wl_viewporter) {
            g->viewport = sb_wp_viewporter_get_viewport(s->wl_viewporter, g->surf);
        }
        // LAYER_TOP sits strictly beneath the panel's LAYER_OVERLAY so guides never cover the bar.
        g->layer = sb_zwlr_layer_shell_v1_get_layer_surface(
            s->wl_layer_shell, g->surf, sb_sh_wl_active_output_proxy(s),
            SB_WLR_LAYER_TOP, "switchblade-guide");
        if (!g->layer) { sb_sh_wl_guide_strip_destroy_flush(s, g); return; }
        sb_zwlr_layer_surface_v1_add_listener(g->layer, &sb_sh_wl_guide_l, s);
        sb_zwlr_layer_surface_v1_set_anchor(g->layer, SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT);
        // Match the panel's exclusive_zone (0) so guide margins share the same usable-area origin.
        sb_zwlr_layer_surface_v1_set_exclusive_zone(g->layer, 0);
        sb_zwlr_layer_surface_v1_set_keyboard_interactivity(g->layer, SB_WLR_KBD_NONE);
        g->sent_log_w = 0; g->sent_log_h = 0;
        g->sent_margin_top = -1; g->sent_margin_left = -1;
        g->drawn_band_lo = -1e9; g->drawn_band_hi = -1e9;
    }

    g->vertical = vertical;
    g->log_w = log_w; g->log_h = log_h;
    g->px_w = px_w; g->px_h = px_h;
    g->margin_top = margin_top; g->margin_left = margin_left;
    g->scale = sc;
    g->band_lo = band_lo_pt; g->band_hi = band_hi_pt;

    bool geom_changed = (g->sent_log_w != log_w || g->sent_log_h != log_h ||
                         g->sent_margin_top != margin_top || g->sent_margin_left != margin_left);
    if (!g->configured) {
        // Defer buffer allocation/attach until initial configure; coalesce band-only edits.
        g->pending = true;
        if (geom_changed) {
            sb_zwlr_layer_surface_v1_set_size(g->layer, (uint32_t)log_w, (uint32_t)log_h);
            sb_zwlr_layer_surface_v1_set_margin(g->layer, margin_top, 0, 0, margin_left);
            g->sent_log_w = log_w; g->sent_log_h = log_h;
            g->sent_margin_top = margin_top; g->sent_margin_left = margin_left;
            wl_surface_commit(g->surf);
            if (s->wl_dpy) wl_display_flush(s->wl_dpy);
        }
        return;
    }

    if (geom_changed || sb_sh_wl_guide_pixels_dirty(g)) {
        g->pending = true;
        (void)sb_sh_wl_guide_flush(s, g);
    } else {
        // Latest request matches the already-committed state; drop any superseded update.
        g->pending = false;
    }
}

static inline void sb_sh_wl_guides_update(
    LinuxShell *s, SbLinRect out_r, SbLinRect panel_r, const SbLinDragSnapResult *res
) {
    if (!s || s->headless || !res || sb_lin_rect_empty(out_r) || (!res->show_x && !res->show_y)) {
        sb_sh_wl_guides_destroy(s);
        return;
    }
    double sc = s->base_scale >= 1.0f ? (double)s->base_scale : 1.0;
    sb_sh_wl_guide_strip_update(s, &s->wl_guide_x, res->show_x, true,
                                0, (int32_t)lround(res->guide_x - out_r.x), (int32_t)lround(out_r.h),
                                sc, panel_r.y - out_r.y, panel_r.y + panel_r.h - out_r.y);
    sb_sh_wl_guide_strip_update(s, &s->wl_guide_y, res->show_y, false,
                                (int32_t)lround(res->guide_y - out_r.y), 0, (int32_t)lround(out_r.w),
                                sc, panel_r.x - out_r.x, panel_r.x + panel_r.w - out_r.x);
}

static inline void sb_sh_wl_surf_enter(void *d, struct wl_surface *sf, struct wl_output *out) {
    LinuxShell *s = (LinuxShell *)d;
    if (!s || sf != s->wl_surf || !out) return;
    for (uint32_t i = 0u; i < SB_MAX_WL_OUTPUTS; i++) {
        if (s->wl_outputs[i].proxy == out) {
            uint32_t prev = s->wl_active_output_name;
            s->wl_active_output_name = s->wl_outputs[i].name;
            if (prev != s->wl_active_output_name && s->wl_layer_surf &&
                s->saved_placement.valid && !s->drag_active) {
                sb_sh_wl_layer_apply_saved(s, true);
            }
            return;
        }
    }
}

static inline void sb_sh_wl_surf_leave(void *d, struct wl_surface *sf, struct wl_output *out) {
    (void)d; (void)sf; (void)out;
}

static const struct wl_surface_listener sb_sh_wl_surf_l = {
    .enter = sb_sh_wl_surf_enter,
    .leave = sb_sh_wl_surf_leave,
};
