// X11 and Wayland interactive launcher drag, alignment-guide overlays, and placement
// helpers. Included exclusively by shell_linux_display.c (after shell_linux_wayland.h and
// xdg-shell-client-protocol.h) so build.sh, DT_NEEDED, and standalone tests that
// #include "shell_linux_display.c" stay self-contained.
#pragma once

#include "os_linux_wm_strut.h"
#include "panel_placement_store_linux.h"
#include "shell_linux_internal.h"
#include <sys/uio.h>
#include <xcb/xcbext.h>

#define SB_X11_SHAPE_QUERY_VERSION 0u
#define SB_X11_SHAPE_RECTANGLES    1u
#define SB_X11_SHAPE_SO_SET        0u
#define SB_X11_SHAPE_SK_BOUNDING   0u
#define SB_X11_SHAPE_SK_INPUT      2u
#define SB_X11_GUIDE_MAX_SPAN_PX   8192

static xcb_extension_t g_sb_xcb_shape_ext = { "SHAPE", 0 };

static inline int16_t sb_sh_clamp_i16(int32_t v) {
    return v < INT16_MIN ? INT16_MIN : (v > INT16_MAX ? INT16_MAX : (int16_t)v);
}

static inline uint32_t sb_sh_xcb_prop32(
    xcb_connection_t *c, xcb_window_t w, xcb_atom_t atom, uint32_t *out, uint32_t max_items
) {
    if (!c || w == XCB_NONE || atom == XCB_ATOM_NONE || !out || max_items == 0u) return 0u;
    xcb_get_property_reply_t *r = xcb_get_property_reply(
        c, xcb_get_property(c, 0, w, atom, XCB_GET_PROPERTY_TYPE_ANY, 0, max_items), NULL);
    if (!r) return 0u;
    uint32_t n = 0u;
    if (r->format == 32) {
        int len = xcb_get_property_value_length(r);
        if (len > 0) {
            n = (uint32_t)len / 4u;
            if (n > max_items) n = max_items;
            memcpy(out, xcb_get_property_value(r), (size_t)n * 4u);
        }
    }
    free(r);
    return n;
}

static inline bool sb_sh_xcb_has_atom(const uint32_t *list, uint32_t n, xcb_atom_t a) {
    if (a == XCB_ATOM_NONE) return false;
    for (uint32_t i = 0u; i < n; i++) if (list[i] == a) return true;
    return false;
}

// Query X11 monitors (RandR 1.5, falling back to the root rect) and per-monitor usable
// work areas (EWMH _NET_WM_STRUT_PARTIAL / _NET_WM_STRUT on multi-monitor, else
// _NET_WORKAREA intersected with the monitor) in physical root pixels.
static inline uint32_t sb_sh_xcb_query_screens_px(
    xcb_connection_t *c, xcb_window_t root, int32_t root_w, int32_t root_h,
    OsLinMonitor *mons, SbLinRect *screens_px, SbLinRect *works_px, uint32_t cap
) {
    if (!c || root == XCB_NONE || cap == 0u) return 0u;
    uint32_t nmon = os_lin_x11_monitors(c, root, mons, cap);
    if (root_w <= 0 || root_h <= 0) {
        xcb_get_geometry_reply_t *gr = xcb_get_geometry_reply(c, xcb_get_geometry(c, root), NULL);
        if (gr) { root_w = gr->width; root_h = gr->height; free(gr); }
    }
    if (nmon == 0u) {
        if (root_w <= 0 || root_h <= 0) return 0u;
        mons[0] = (OsLinMonitor){ .x = 0, .y = 0, .w = root_w, .h = root_h, .primary = true };
        nmon = 1u;
    }
    for (uint32_t i = 0u; i < nmon; i++) {
        int32_t rx = mons[i].x + mons[i].w, ry = mons[i].y + mons[i].h;
        if (rx > root_w) root_w = rx;
        if (ry > root_h) root_h = ry;
        screens_px[i] = (SbLinRect){ (double)mons[i].x, (double)mons[i].y, (double)mons[i].w, (double)mons[i].h };
        works_px[i] = screens_px[i];
    }

    uint32_t cur_desk = 0xFFFFFFFFu;
    bool has_desk = sb_sh_xcb_prop32(c, root, sb_sh_xcb_intern(c, "_NET_CURRENT_DESKTOP", true), &cur_desk, 1u) == 1u;
    OsLinX11Strut struts[32];
    uint32_t nstruts = 0u;
    if (nmon > 1u) {
        uint32_t clist[256];
        uint32_t ncl = sb_sh_xcb_prop32(c, root, sb_sh_xcb_intern(c, "_NET_CLIENT_LIST", true), clist, 256u);
        xcb_atom_t a_sp = sb_sh_xcb_intern(c, "_NET_WM_STRUT_PARTIAL", true);
        xcb_atom_t a_s = sb_sh_xcb_intern(c, "_NET_WM_STRUT", true);
        xcb_atom_t a_desk = sb_sh_xcb_intern(c, "_NET_WM_DESKTOP", true);
        xcb_atom_t a_state = sb_sh_xcb_intern(c, "_NET_WM_STATE", true);
        xcb_atom_t a_hidden = sb_sh_xcb_intern(c, "_NET_WM_STATE_HIDDEN", true);
        for (uint32_t i = 0u; i < ncl && nstruts < 32u && (a_sp != XCB_ATOM_NONE || a_s != XCB_ATOM_NONE); i++) {
            xcb_window_t w = clist[i];
            uint32_t wdesk = 0xFFFFFFFFu;
            if (has_desk && sb_sh_xcb_prop32(c, w, a_desk, &wdesk, 1u) == 1u &&
                wdesk != 0xFFFFFFFFu && wdesk != cur_desk) continue;
            OsLinX11Strut st = { 0 };
            uint32_t s4[4] = { 0 };
            bool got = (sb_sh_xcb_prop32(c, w, a_sp, st.v, 12u) == 12u) ? os_lin_x11_strut_nonzero(&st)
                     : (sb_sh_xcb_prop32(c, w, a_s, s4, 4u) == 4u && os_lin_x11_strut_from_legacy(s4, root_w, root_h, &st));
            if (!got) continue;
            uint32_t states[16];
            uint32_t ns = sb_sh_xcb_prop32(c, w, a_state, states, 16u);
            if (sb_sh_xcb_has_atom(states, ns, a_hidden)) continue;
            struts[nstruts++] = st;
        }
    }
    if (nstruts > 0u) {
        for (uint32_t i = 0u; i < nmon; i++) {
            int32_t m[4] = { mons[i].x, mons[i].y, mons[i].w, mons[i].h };
            int32_t v[4] = { 0 };
            os_lin_x11_apply_struts(m, root_w, root_h, struts, nstruts, v);
            works_px[i] = (SbLinRect){ (double)v[0], (double)v[1], (double)v[2], (double)v[3] };
        }
        return nmon;
    }
    uint32_t wa[4u * 32u];
    uint32_t nwa = sb_sh_xcb_prop32(c, root, sb_sh_xcb_intern(c, "_NET_WORKAREA", true), wa, 4u * 32u);
    uint32_t wa_ix = (has_desk && cur_desk < 32u) ? cur_desk : 0u;
    if (nwa >= (wa_ix + 1u) * 4u) {
        SbLinRect wr = {
            (double)(int32_t)wa[wa_ix * 4u],
            (double)(int32_t)wa[wa_ix * 4u + 1u],
            (double)wa[wa_ix * 4u + 2u],
            (double)wa[wa_ix * 4u + 3u],
        };
        for (uint32_t i = 0u; i < nmon; i++) {
            SbLinRect inter = sb_lin_rect_intersect(screens_px[i], wr);
            if (!sb_lin_rect_empty(inter)) works_px[i] = inter;
        }
    }
    return nmon;
}

static inline SbLinRect sb_sh_scale_rect(SbLinRect r, double inv_scale) {
    return (SbLinRect){ r.x * inv_scale, r.y * inv_scale, r.w * inv_scale, r.h * inv_scale };
}

static inline uint32_t sb_sh_xcb_pick_active_monitor(
    xcb_connection_t *c, xcb_window_t root, xcb_window_t self_win, xcb_atom_t net_active,
    const OsLinMonitor *mons, const SbLinRect *screens_px, uint32_t nmon
) {
    if (nmon <= 1u) return 0u;
    xcb_query_pointer_reply_t *pr = xcb_query_pointer_reply(c, xcb_query_pointer(c, root), NULL);
    if (pr && pr->same_screen) {
        SbLinPoint pt = { (double)pr->root_x, (double)pr->root_y };
        free(pr);
        for (uint32_t i = 0u; i < nmon; i++) {
            if (sb_lin_rect_contains(screens_px[i], pt)) return i;
        }
    } else {
        free(pr);
    }
    if (net_active != XCB_ATOM_NONE) {
        uint32_t aw = XCB_NONE;
        if (sb_sh_xcb_prop32(c, root, net_active, &aw, 1u) == 1u && aw != XCB_NONE && aw != self_win) {
            xcb_get_geometry_reply_t *ag = xcb_get_geometry_reply(c, xcb_get_geometry(c, aw), NULL);
            xcb_translate_coordinates_reply_t *tr = ag ? xcb_translate_coordinates_reply(
                c, xcb_translate_coordinates(c, aw, root, 0, 0), NULL) : NULL;
            if (ag && tr && tr->same_screen) {
                SbLinPoint act = {
                    (double)tr->dst_x + (double)ag->width * 0.5,
                    (double)tr->dst_y + (double)ag->height * 0.5,
                };
                free(tr); free(ag);
                for (uint32_t i = 0u; i < nmon; i++) {
                    if (sb_lin_rect_contains(screens_px[i], act)) return i;
                }
            } else {
                free(tr); free(ag);
            }
        }
    }
    for (uint32_t i = 0u; i < nmon; i++) if (mons[i].primary) return i;
    return 0u;
}

// Compute X11 panel position: uses saved placement when present, otherwise preserves
// the existing default (os_lin_x11_pick_panel_pos) untouched until the first drag.
static inline void sb_sh_xcb_resolve_panel_pos(
    LinuxShell *s, uint16_t pw, uint16_t ph, int32_t root_w, int32_t root_h,
    int16_t *out_x, int16_t *out_y
) {
    sb_lin_store_ensure_loaded(&s->saved_placement, &s->placement_loaded, s->placement_path);
    if (s->saved_placement.valid) {
        OsLinMonitor mons[16];
        SbLinRect scr_px[16], wrk_px[16];
        uint32_t nmon = sb_sh_xcb_query_screens_px(s->xcb_conn, s->xcb_root, root_w, root_h, mons, scr_px, wrk_px, 16u);
        if (nmon > 0u) {
            uint32_t idx = sb_sh_xcb_pick_active_monitor(
                s->xcb_conn, s->xcb_root, s->xcb_win, s->xcb_net_active, mons, scr_px, nmon);
            double base = s->base_scale > 0.0f ? (double)s->base_scale : 1.0;
            double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
            SbLinRect res = { 0 };
            if (sb_lin_placement_resolve_saved(
                    sb_sh_scale_rect(scr_px[idx], 1.0 / base),
                    sb_sh_scale_rect(wrk_px[idx], 1.0 / base),
                    (double)s->w_pt, (double)s->h_pt, ui_sc,
                    &s->saved_placement, &res)) {
                int32_t px = (int32_t)lround(res.x * base);
                int32_t py = (int32_t)lround(res.y * base);
                // Keep exact pixel clamping against the monitor work area for fractional scales.
                int32_t wx0 = (int32_t)lround(wrk_px[idx].x);
                int32_t wy0 = (int32_t)lround(wrk_px[idx].y);
                int32_t wx1 = wx0 + (int32_t)lround(wrk_px[idx].w) - (int32_t)pw;
                int32_t wy1 = wy0 + (int32_t)lround(wrk_px[idx].h) - (int32_t)ph;
                if (wx1 < wx0) wx1 = wx0;
                if (wy1 < wy0) wy1 = wy0;
                px = px < wx0 ? wx0 : (px > wx1 ? wx1 : px);
                py = py < wy0 ? wy0 : (py > wy1 ? wy1 : py);
                if (out_x) *out_x = sb_sh_clamp_i16(px);
                if (out_y) *out_y = sb_sh_clamp_i16(py);
                return;
            }
        }
    }
    sb_sh_xcb_compute_panel_pos(s->xcb_conn, s->xcb_root, s->xcb_win, s->xcb_net_active,
                                pw, ph, root_w, root_h, out_x, out_y);
}

// ---- X11 dashed alignment-guide overlay (two narrow override-redirect ARGB32 strips) ----

static inline bool sb_sh_xcb_has_compositor(xcb_connection_t *c, int scr_num) {
    char name[32];
    snprintf(name, sizeof(name), "_NET_WM_CM_S%d", scr_num < 0 ? 0 : scr_num);
    xcb_atom_t a = sb_sh_xcb_intern(c, name, true);
    if (a == XCB_ATOM_NONE) return false;
    xcb_get_selection_owner_reply_t *r = xcb_get_selection_owner_reply(
        c, xcb_get_selection_owner(c, a), NULL);
    bool ok = r && r->owner != XCB_NONE;
    free(r);
    return ok;
}

static inline void sb_sh_xcb_shape_set_rects(
    xcb_connection_t *c, xcb_window_t win, uint8_t kind,
    const xcb_rectangle_t *rects, uint32_t nrects
) {
    struct {
        uint8_t major, minor;
        uint16_t length;
        uint8_t op, dest_kind, ordering, pad0;
        uint32_t dest_win;
        int16_t x_off, y_off;
    } req;
    memset(&req, 0, sizeof(req));
    req.op = SB_X11_SHAPE_SO_SET;
    req.dest_kind = kind;
    req.ordering = 0u; // UnSorted
    req.dest_win = win;
    struct iovec parts[6] = {
        { 0 }, { 0 },
        { .iov_base = &req, .iov_len = sizeof(req) }, { 0 },
        { .iov_base = (void *)rects, .iov_len = (size_t)nrects * sizeof(xcb_rectangle_t) }, { 0 },
    };
    xcb_protocol_request_t pr = {
        .count = nrects > 0u ? 4u : 2u,
        .ext = &g_sb_xcb_shape_ext,
        .opcode = SB_X11_SHAPE_RECTANGLES,
        .isvoid = 1,
    };
    (void)xcb_send_request(c, 0, parts + 2, &pr);
}

static inline void sb_sh_xcb_shape_probe(LinuxShell *s) {
    if (s->xcb_shape_probed || !s->xcb_conn) return;
    s->xcb_shape_probed = true;
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(s->xcb_conn, &g_sb_xcb_shape_ext);
    if (!ext || !ext->present) return;
    struct { uint8_t major, minor; uint16_t length; } req = { 0 };
    struct iovec parts[4] = { { 0 }, { 0 }, { .iov_base = &req, .iov_len = sizeof(req) }, { 0 } };
    xcb_protocol_request_t pr = {
        .count = 2, .ext = &g_sb_xcb_shape_ext, .opcode = SB_X11_SHAPE_QUERY_VERSION, .isvoid = 0,
    };
    unsigned int seq = xcb_send_request(s->xcb_conn, XCB_REQUEST_CHECKED, parts + 2, &pr);
    xcb_generic_error_t *err = NULL;
    uint8_t *rep = (uint8_t *)xcb_wait_for_reply(s->xcb_conn, seq, &err);
    free(err);
    if (!rep) return;
    uint16_t maj = 0, min = 0;
    memcpy(&maj, rep + 8, 2);
    memcpy(&min, rep + 10, 2);
    free(rep);
    s->xcb_has_shape = (maj >= 1u);
    s->xcb_has_shape_input = (maj > 1u || (maj == 1u && min >= 1u));
}

// Find the direct child of root containing `win` (handles reparenting WMs) so guide
// strips can stack directly below the launcher's top-level frame.
static inline xcb_window_t sb_sh_xcb_top_frame(xcb_connection_t *c, xcb_window_t root, xcb_window_t win) {
    xcb_window_t cur = win;
    for (int depth = 0; depth < 8 && cur != XCB_NONE && cur != root; depth++) {
        xcb_query_tree_reply_t *qt = xcb_query_tree_reply(c, xcb_query_tree(c, cur), NULL);
        if (!qt) return XCB_NONE;
        xcb_window_t parent = qt->parent;
        free(qt);
        if (parent == root || parent == XCB_NONE) return cur;
        cur = parent;
    }
    return XCB_NONE;
}

static inline void sb_sh_xcb_guide_strip_destroy(xcb_connection_t *c, SbXcbGuideStrip *g) {
    if (c) {
        if (g->gc) xcb_free_gc(c, g->gc);
        if (g->pixmap) xcb_free_pixmap(c, g->pixmap);
        if (g->win) xcb_destroy_window(c, g->win);
    }
    memset(g, 0, sizeof(*g));
}

static inline void sb_sh_xcb_guides_destroy(LinuxShell *s) {
    if (!s) return;
    bool had = s->xcb_guide_x.win || s->xcb_guide_y.win;
    sb_sh_xcb_guide_strip_destroy(s->xcb_conn, &s->xcb_guide_x);
    sb_sh_xcb_guide_strip_destroy(s->xcb_conn, &s->xcb_guide_y);
    if (had && s->xcb_conn) xcb_flush(s->xcb_conn);
}

static inline void sb_sh_xcb_guide_strip_hide(xcb_connection_t *c, SbXcbGuideStrip *g) {
    if (g->mapped && g->win && c) {
        xcb_unmap_window(c, g->win);
        g->mapped = false;
    }
}

static inline void sb_sh_xcb_guide_strip_update(
    LinuxShell *s, SbXcbGuideStrip *g, bool show, bool vertical,
    int32_t x, int32_t y, int32_t span_px, int32_t thick_px,
    double scale, double band_lo_pt, double band_hi_pt, xcb_window_t sibling
) {
    xcb_connection_t *c = s->xcb_conn;
    if (!show || !c || span_px <= 0 || thick_px <= 0 || span_px > SB_X11_GUIDE_MAX_SPAN_PX) {
        sb_sh_xcb_guide_strip_hide(c, g);
        return;
    }
    bool use_argb = (s->xcb_argb_visual != 0 && s->xcb_cmap != 0 && s->drag_xcb_composited);
    if (!use_argb && !s->xcb_has_shape) {
        // Without a compositor or SHAPE, a strip would draw a solid opaque line; skip it.
        sb_sh_xcb_guide_strip_hide(c, g);
        return;
    }
    uint16_t w = (uint16_t)(vertical ? thick_px : span_px);
    uint16_t h = (uint16_t)(vertical ? span_px : thick_px);
    uint8_t depth = use_argb ? 32u : (s->xcb_root_depth ? s->xcb_root_depth : 24u);

    if (g->win && g->argb != use_argb) sb_sh_xcb_guide_strip_destroy(c, g);
    if (!g->win) {
        g->win = xcb_generate_id(c);
        g->argb = use_argb;
        if (use_argb) {
            uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_BORDER_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_COLORMAP;
            uint32_t vals[4] = { 0u, 0u, 1u, s->xcb_cmap };
            xcb_create_window(c, 32u, g->win, s->xcb_root, sb_sh_clamp_i16(x), sb_sh_clamp_i16(y),
                              w, h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, s->xcb_argb_visual, mask, vals);
        } else {
            uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT;
            uint32_t vals[2] = { 0x00D8D8D8u, 1u };
            xcb_create_window(c, XCB_COPY_FROM_PARENT, g->win, s->xcb_root, sb_sh_clamp_i16(x), sb_sh_clamp_i16(y),
                              w, h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, mask, vals);
        }
        if (s->xcb_has_shape_input) {
            sb_sh_xcb_shape_set_rects(c, g->win, SB_X11_SHAPE_SK_INPUT, NULL, 0u);
        }
        g->x = x; g->y = y; g->w = w; g->h = h;
        g->band_lo = -1e9; g->band_hi = -1e9;
    }

    bool size_changed = (g->w != w || g->h != h);
    bool pos_changed = (g->x != x || g->y != y);
    if (size_changed || pos_changed) {
        uint32_t vals[4] = { (uint32_t)x, (uint32_t)y, w, h };
        xcb_configure_window(c, g->win,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                             XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, vals);
        g->x = x; g->y = y; g->w = w; g->h = h;
    }

    bool band_changed = fabs(g->band_lo - band_lo_pt) > 0.5 || fabs(g->band_hi - band_hi_pt) > 0.5;
    if (use_argb && (size_changed || band_changed || !g->pixmap)) {
        if (g->pixmap && size_changed) { xcb_free_pixmap(c, g->pixmap); g->pixmap = 0; }
        if (!g->pixmap) {
            g->pixmap = xcb_generate_id(c);
            xcb_create_pixmap(c, depth, g->pixmap, g->win, w, h);
        }
        if (!g->gc) {
            g->gc = xcb_generate_id(c);
            xcb_create_gc(c, g->gc, g->pixmap, 0, NULL);
        }
        size_t nbytes = (size_t)w * (size_t)h * 4u;
        uint32_t *px = (uint32_t *)malloc(nbytes);
        if (px) {
            sb_lin_guide_render_strip_argb32(px, span_px, thick_px, vertical, scale, band_lo_pt, band_hi_pt);
            // Upload in row chunks well below X11's 256 KiB single-request limit.
            size_t row_bytes = (size_t)w * 4u;
            uint16_t max_rows = (row_bytes > 0u && row_bytes <= 65536u) ? (uint16_t)(65536u / row_bytes) : 1u;
            if (max_rows == 0u) max_rows = 1u;
            for (uint16_t ry = 0u; ry < h; ) {
                uint16_t rh = (uint16_t)((h - ry) < max_rows ? (h - ry) : max_rows);
                xcb_put_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, g->pixmap, g->gc,
                              w, rh, 0, (int16_t)ry, 0, depth,
                              (uint32_t)((size_t)rh * row_bytes),
                              (const uint8_t *)px + (size_t)ry * row_bytes);
                ry = (uint16_t)(ry + rh);
            }
            free(px);
            uint32_t pm = g->pixmap;
            xcb_change_window_attributes(c, g->win, XCB_CW_BACK_PIXMAP, &pm);
            xcb_clear_area(c, 0, g->win, 0, 0, w, h);
        }
        g->band_lo = band_lo_pt; g->band_hi = band_hi_pt;
    } else if (!use_argb && (size_changed || band_changed)) {
        // Non-composited X11 fallback: shape the bounding region into crisp dashes.
        double span_pt = (double)span_px / scale;
        double pitch = SB_LIN_DRAG_DASH_PITCH_PT;
        double anchor = fmin(fmax(0.5 * (band_lo_pt + band_hi_pt), 0.0), span_pt);
        double k0 = floor((0.0 - anchor) / pitch), k1 = ceil((span_pt - anchor) / pitch);
        xcb_rectangle_t rects[512];
        uint32_t nr = 0u;
        uint16_t core = (uint16_t)fmax(1.0, round(SB_LIN_DRAG_DASH_WIDTH_PT * scale));
        int16_t off = (int16_t)((thick_px - (int32_t)core) / 2);
        uint16_t dlen = (uint16_t)fmax(1.0, round(SB_LIN_DRAG_DASH_LEN_PT * scale));
        for (double k = k0; k <= k1 && nr < 512u; k += 1.0) {
            double cpt = anchor + k * pitch;
            if (sb_lin_guide_fade(cpt, span_pt, band_lo_pt, band_hi_pt) < 0.20) continue;
            int32_t s0 = (int32_t)lround(cpt * scale - (double)dlen * 0.5);
            if (s0 < 0 || s0 + (int32_t)dlen > span_px) continue;
            rects[nr++] = vertical
                ? (xcb_rectangle_t){ off, (int16_t)s0, core, dlen }
                : (xcb_rectangle_t){ (int16_t)s0, off, dlen, core };
        }
        sb_sh_xcb_shape_set_rects(c, g->win, SB_X11_SHAPE_SK_BOUNDING, rects, nr);
        g->band_lo = band_lo_pt; g->band_hi = band_hi_pt;
    }

    if (!g->mapped) {
        xcb_map_window(c, g->win);
        g->mapped = true;
    }
    if (sibling != XCB_NONE && sibling != g->win) {
        uint32_t sv[2] = { sibling, XCB_STACK_MODE_BELOW };
        xcb_configure_window(c, g->win, XCB_CONFIG_WINDOW_SIBLING | XCB_CONFIG_WINDOW_STACK_MODE, sv);
    }
}

static inline void sb_sh_xcb_guides_update(
    LinuxShell *s, SbLinRect work_pt, SbLinRect panel_pt, const SbLinDragSnapResult *res
) {
    if (!s || s->headless || !s->xcb_conn || !res || sb_lin_rect_empty(work_pt) ||
        (!res->show_x && !res->show_y)) {
        if (s && s->xcb_conn) {
            sb_sh_xcb_guide_strip_hide(s->xcb_conn, &s->xcb_guide_x);
            sb_sh_xcb_guide_strip_hide(s->xcb_conn, &s->xcb_guide_y);
        }
        return;
    }
    double base = s->base_scale >= 1.0f ? (double)s->base_scale : 1.0;
    int32_t thick = sb_lin_guide_strip_thickness_px(base);
    int32_t wx = (int32_t)lround(work_pt.x * base);
    int32_t wy = (int32_t)lround(work_pt.y * base);
    int32_t ww = (int32_t)lround(work_pt.w * base);
    int32_t wh = (int32_t)lround(work_pt.h * base);
    int32_t gx = (int32_t)lround(res->guide_x * base) - thick / 2;
    int32_t gy = (int32_t)lround(res->guide_y * base) - thick / 2;
    xcb_window_t sib = s->drag_xcb_frame;
    sb_sh_xcb_guide_strip_update(s, &s->xcb_guide_x, res->show_x, true,
                                 gx, wy, wh, thick, base,
                                 panel_pt.y - work_pt.y, panel_pt.y + panel_pt.h - work_pt.y, sib);
    sb_sh_xcb_guide_strip_update(s, &s->xcb_guide_y, res->show_y, false,
                                 wx, gy, ww, thick, base,
                                 panel_pt.x - work_pt.x, panel_pt.x + panel_pt.w - work_pt.x, sib);
}

// ---- Shared drag commit / cancel + X11 and Wayland backends ----

static inline void sb_sh_placement_save(
    LinuxShell *s, SbLinRect frame, SbLinRect work, bool snap_x, uint8_t snap_y
) {
    if (!s || s->headless || !sb_lin_drag_should_persist(s->window_level)) return;
    double anchor_h = s->h_pt >= 16u ? (double)s->h_pt : frame.h;
    SbLinSavedPlacement next = sb_lin_placement_capture(frame, work, snap_x, snap_y, anchor_h);
    if (!next.valid) return;
    s->saved_placement = next;
    s->placement_loaded = true;
    if (s->placement_path[0] != '\0') (void)sb_lin_store_save(s->placement_path, &next);
}

static inline void sb_sh_drag_teardown(LinuxShell *s) {
    s->drag_active = false;
    s->drag_xcb_frame = XCB_NONE;
    if (s->drag_xcb_grabbed && s->xcb_conn) {
        xcb_ungrab_pointer(s->xcb_conn, XCB_CURRENT_TIME);
        s->drag_xcb_grabbed = false;
    }
    sb_sh_xcb_guides_destroy(s);
    sb_sh_wl_drag_sync_clear(s);
    sb_sh_wl_guides_destroy(s);
}

static inline void sb_sh_drag_cancel(LinuxShell *s) {
    if (!s) return;
    bool was_active = s->drag_active, was_moved = s->drag_snap.moved;
    SbLinRect start_f = s->drag_snap.start_frame;
    bool restore_wl = was_active && was_moved && s->kind == GUI2_LINUX_SURFACE_WAYLAND &&
                      s->wl_layer_surf && s->wl_surf && s->visible;
    bool restore_x11 = was_active && was_moved && s->kind == GUI2_LINUX_SURFACE_XCB &&
                       s->xcb_conn && s->xcb_win && s->visible;
    sb_sh_drag_teardown(s);
    if (restore_x11) {
        double base = s->base_scale > 0.0f ? (double)s->base_scale : 1.0;
        int32_t rx = (int32_t)lround(start_f.x * base);
        int32_t ry = (int32_t)lround(start_f.y * base);
        uint32_t pos[2] = { (uint32_t)rx, (uint32_t)ry };
        xcb_configure_window(s->xcb_conn, s->xcb_win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, pos);
        s->xcb_win_x = rx; s->xcb_win_y = ry;
        xcb_flush(s->xcb_conn);
    } else if (restore_wl) {
        sb_sh_wl_layer_apply_saved(s, true);
    } else if (was_active && s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn) {
        xcb_flush(s->xcb_conn);
    }
}

static inline void sb_sh_xcb_drag_motion(LinuxShell *s, int32_t root_x, int32_t root_y);

static inline bool sb_sh_xcb_drag_start(LinuxShell *s) {
    if (!s->xcb_conn || !s->xcb_win || !s->xcb_root || !s->visible) return false;
    if (!s->xcb_ptr_down) return false;
    xcb_query_pointer_reply_t *pr = xcb_query_pointer_reply(
        s->xcb_conn, xcb_query_pointer(s->xcb_conn, s->xcb_root), NULL);
    bool held = pr && pr->same_screen && ((pr->mask & XCB_BUTTON_MASK_1) != 0u);
    int32_t cur_rx = pr ? pr->root_x : s->xcb_press_root_x;
    int32_t cur_ry = pr ? pr->root_y : s->xcb_press_root_y;
    free(pr);
    if (!held) {
        s->xcb_ptr_down = false;
        return false;
    }

    int32_t wx = s->xcb_win_x, wy = s->xcb_win_y;
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(
        s->xcb_conn, xcb_translate_coordinates(s->xcb_conn, s->xcb_win, s->xcb_root, 0, 0), NULL);
    if (tr && tr->same_screen) { wx = tr->dst_x; wy = tr->dst_y; }
    free(tr);
    s->xcb_win_x = wx; s->xcb_win_y = wy;

    OsLinMonitor mons[16];
    SbLinRect scr_px[16], wrk_px[16];
    uint32_t nmon = sb_sh_xcb_query_screens_px(s->xcb_conn, s->xcb_root, 0, 0, mons, scr_px, wrk_px, 16u);
    double base = s->base_scale > 0.0f ? (double)s->base_scale : 1.0;
    double inv = 1.0 / base;
    s->drag_nscreens = nmon;
    for (uint32_t i = 0u; i < nmon; i++) {
        s->drag_screens[i] = sb_sh_scale_rect(scr_px[i], inv);
        s->drag_works[i] = sb_sh_scale_rect(wrk_px[i], inv);
    }

    double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
    SbLinRect start_f = {
        (double)wx * inv, (double)wy * inv,
        round((double)s->w_pt * ui_sc), round((double)s->h_pt * ui_sc),
    };
    SbLinPoint start_m = { (double)s->xcb_press_root_x * inv, (double)s->xcb_press_root_y * inv };
    s->drag_snap = sb_lin_drag_begin(start_f, start_m);
    s->drag_cur_frame = start_f;
    s->drag_active = true;
    sb_sh_xcb_shape_probe(s);
    s->drag_xcb_composited = sb_sh_xcb_has_compositor(s->xcb_conn, s->xcb_scr_num);
    s->drag_xcb_frame = sb_sh_xcb_top_frame(s->xcb_conn, s->xcb_root, s->xcb_win);

    // Upgrade the implicit button grab to an explicit grab so motion/release stay ours.
    xcb_grab_pointer_reply_t *gr = xcb_grab_pointer_reply(
        s->xcb_conn,
        xcb_grab_pointer(s->xcb_conn, 0, s->xcb_win,
                         XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_MOTION |
                         XCB_EVENT_MASK_BUTTON_RELEASE,
                         XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
                         XCB_NONE, XCB_NONE, XCB_CURRENT_TIME),
        NULL);
    s->drag_xcb_grabbed = (gr && gr->status == XCB_GRAB_STATUS_SUCCESS);
    free(gr);
    // When the user moves the pointer before Blood dispatches start_drag, apply the delta now.
    if (cur_rx != s->xcb_press_root_x || cur_ry != s->xcb_press_root_y) {
        sb_sh_xcb_drag_motion(s, cur_rx, cur_ry);
    }
    return true;
}

static inline void sb_sh_xcb_drag_motion(LinuxShell *s, int32_t root_x, int32_t root_y) {
    if (!s->drag_active || !s->xcb_conn || !s->xcb_win) return;
    double base = s->base_scale > 0.0f ? (double)s->base_scale : 1.0;
    double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
    double pw = round((double)s->w_pt * ui_sc);
    double ph = round((double)s->h_pt * ui_sc);
    SbLinPoint mouse = { (double)root_x / base, (double)root_y / base };
    SbLinRect unsnapped = sb_lin_drag_unsnapped_rect(&s->drag_snap, mouse, pw, ph);
    SbLinRect sf = { 0 }, wf = { 0 };
    if (s->drag_nscreens > 0u) {
        int idx = sb_lin_pick_screen(s->drag_screens, s->drag_nscreens, unsnapped, mouse);
        if (idx < 0) idx = 0;
        sf = s->drag_screens[idx];
        wf = s->drag_works[idx];
    }
    SbLinDragSnapResult res = sb_lin_drag_step(&s->drag_snap, mouse, pw, ph, sf, wf);
    if (!res.moved) return;
    SbLinPoint origin = sb_lin_clamp_drag_origin(res.origin, pw, ph, wf, ui_sc);
    if (res.show_x && fabs(origin.x - res.origin.x) > 0.5) { res.show_x = false; s->drag_snap.snapped_x = false; }
    if (res.show_y && fabs(origin.y - res.origin.y) > 0.5) { res.show_y = false; s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE; }
    int32_t nx = (int32_t)lround(origin.x * base);
    int32_t ny = (int32_t)lround(origin.y * base);
    s->drag_cur_frame = (SbLinRect){ origin.x, origin.y, pw, ph };
    if (nx != s->xcb_win_x || ny != s->xcb_win_y) {
        uint32_t pos[2] = { (uint32_t)nx, (uint32_t)ny };
        xcb_configure_window(s->xcb_conn, s->xcb_win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, pos);
        s->xcb_win_x = nx; s->xcb_win_y = ny;
    }
    sb_sh_xcb_guides_update(s, wf, s->drag_cur_frame, &res);
    xcb_flush(s->xcb_conn);
}

static inline void sb_sh_xcb_drag_finish(LinuxShell *s) {
    if (!s->drag_active) return;
    bool moved = s->drag_snap.moved;
    bool snap_x = s->drag_snap.snapped_x;
    uint8_t snap_y = (uint8_t)s->drag_snap.snapped_y;
    SbLinRect frame = s->drag_cur_frame;
    SbLinRect work = !sb_lin_rect_empty(s->drag_snap.last_work)
        ? s->drag_snap.last_work
        : (s->drag_nscreens > 0u ? s->drag_works[0] : (SbLinRect){ 0 });
    sb_sh_drag_teardown(s);
    if (s->xcb_conn) xcb_flush(s->xcb_conn);
    if (moved && s->visible) sb_sh_placement_save(s, frame, work, snap_x, snap_y);
}

// Wayland drag start:
//   - layer-shell: client-driven anchor/margin drag with snapping and optional guide strips.
//     Requires a known logical output rect; returns false instead of silently doing nothing.
//   - xdg-toplevel: compositor-controlled interactive move using the button-press serial.
//     Does not persist placement because xdg-shell never exposes global window coordinates.
static inline bool sb_sh_wl_drag_start(LinuxShell *s) {
    if (!s->visible || !s->wl_surf || !s->wl_ptr_down) return false;
    if (s->wl_layer_surf) {
        SbLinRect out_r = sb_sh_wl_active_output_rect(s);
        if (sb_lin_rect_empty(out_r)) return false;
        uint32_t bs = sb_sh_wl_buffer_scale(s);
        int32_t lw = 0, lh = 0;
        sb_sh_wayland_surface_dims_ex(s->w_pt, s->h_pt, s->ui_scale, s->scale, bs,
                                      s->wl_viewport != NULL, &lw, &lh, NULL, NULL);
        SbLinPoint orig = sb_lin_layer_effective_origin(
            s->wl_layer_place.anchor, s->wl_layer_place.margin_top, s->wl_layer_place.margin_left,
            (double)lw, (double)lh, out_r);
        SbLinRect start_f = { orig.x, orig.y, (double)lw, (double)lh };
        // Surface-local pointer plus current surface origin gives output-local pointer coords.
        SbLinPoint start_m = { orig.x + s->wl_press_x, orig.y + s->wl_press_y };
        s->drag_snap = sb_lin_drag_begin(start_f, start_m);
        s->drag_cur_frame = start_f;
        s->drag_nscreens = 1u;
        s->drag_screens[0] = out_r;
        s->drag_works[0] = out_r;
        s->drag_active = true;
        s->wl_layer_place.origin_x = orig.x;
        s->wl_layer_place.origin_y = orig.y;
        s->wl_drag_ack_x = orig.x;
        s->wl_drag_ack_y = orig.y;
        return true;
    }
    if (s->xdg_top && s->wl_seat && s->wl_has_press_serial) {
        xdg_toplevel_move(s->xdg_top, s->wl_seat, s->wl_press_serial);
        // Compositor takes over the implicit pointer grab and may omit button release.
        s->wl_has_press_serial = false;
        s->wl_ptr_down = false;
        if (s->wl_dpy) wl_display_flush(s->wl_dpy);
        return true;
    }
    return false;
}

static inline void sb_sh_wl_drag_motion(LinuxShell *s, double surf_x, double surf_y) {
    if (!s->drag_active || !s->wl_layer_surf || !s->wl_surf) return;
    SbLinRect out_r = sb_sh_wl_active_output_rect(s);
    if (sb_lin_rect_empty(out_r)) { sb_sh_drag_cancel(s); return; }
    // Reconstruct output-local pointer from the last compositor-synced surface origin plus
    // surface-local coords. Using wl_display.sync (rather than waiting for configure, which
    // compositors may omit for margin-only commits) ensures queued pre-commit motion events
    // do not double-count an in-flight margin shift. Any motion arriving before sync.done
    // was produced in the pre-commit coordinate frame (wl_drag_ack_{x,y}), so store its
    // output-local position and skip committing until sync.done completes.
    if (s->wl_drag_sync) {
        s->wl_drag_has_queued = true;
        s->wl_drag_queued_x = s->wl_drag_ack_x + surf_x;
        s->wl_drag_queued_y = s->wl_drag_ack_y + surf_y;
        return;
    }
    if (s->wl_drag_has_queued && !s->wl_drag_sync) s->wl_drag_has_queued = false;
    SbLinPoint mouse = { s->wl_drag_ack_x + surf_x, s->wl_drag_ack_y + surf_y };
    uint32_t bs = sb_sh_wl_buffer_scale(s);
    int32_t lw = 0, lh = 0;
    sb_sh_wayland_surface_dims_ex(s->w_pt, s->h_pt, s->ui_scale, s->scale, bs,
                                  s->wl_viewport != NULL, &lw, &lh, NULL, NULL);
    double ui_sc = s->ui_scale > 0.0f ? (double)s->ui_scale : 1.0;
    SbLinDragSnapResult res = sb_lin_drag_step(&s->drag_snap, mouse, (double)lw, (double)lh, out_r, out_r);
    if (!res.moved) return;
    SbLinPoint origin = sb_lin_clamp_drag_origin(res.origin, (double)lw, (double)lh, out_r, ui_sc);
    if (origin.x < out_r.x) origin.x = out_r.x;
    if ((double)lw <= out_r.w && origin.x + (double)lw > out_r.x + out_r.w) {
        origin.x = out_r.x + out_r.w - (double)lw;
    }
    if (res.show_x && fabs(origin.x - res.origin.x) > 0.5) { res.show_x = false; s->drag_snap.snapped_x = false; }
    if (res.show_y && fabs(origin.y - res.origin.y) > 0.5) { res.show_y = false; s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE; }
    SbLinRect next_f = { origin.x, origin.y, (double)lw, (double)lh };
    s->drag_cur_frame = next_f;
    uint32_t anchor = 0u;
    int32_t mt = 0, ml = 0;
    sb_lin_layer_anchor_for_rect(next_f, out_r, res.show_x, &anchor, &mt, &ml);
    double prev_ox = s->wl_layer_place.origin_x, prev_oy = s->wl_layer_place.origin_y;
    sb_sh_wl_layer_set_place(s, true, anchor, mt, ml, (uint32_t)lw, (uint32_t)lh, out_r, true);
    if (s->wl_layer_place.origin_x != prev_ox || s->wl_layer_place.origin_y != prev_oy) {
        sb_sh_wl_drag_arm_sync(s);
    } else {
        s->wl_drag_ack_x = s->wl_layer_place.origin_x;
        s->wl_drag_ack_y = s->wl_layer_place.origin_y;
    }
    sb_sh_wl_guides_update(s, out_r, next_f, &res);
}

static inline void sb_sh_wl_drag_finish(LinuxShell *s) {
    if (!s->drag_active) return;
    if (s->wl_drag_has_queued) {
        double qx = s->wl_drag_queued_x, qy = s->wl_drag_queued_y;
        sb_sh_wl_drag_sync_clear(s);
        s->wl_drag_ack_x = s->wl_layer_place.origin_x;
        s->wl_drag_ack_y = s->wl_layer_place.origin_y;
        sb_sh_wl_drag_motion(s, qx - s->wl_drag_ack_x, qy - s->wl_drag_ack_y);
    }
    bool moved = s->drag_snap.moved;
    bool snap_x = s->drag_snap.snapped_x;
    uint8_t snap_y = (uint8_t)s->drag_snap.snapped_y;
    SbLinRect frame = s->drag_cur_frame;
    SbLinRect work = !sb_lin_rect_empty(s->drag_snap.last_work)
        ? s->drag_snap.last_work
        : sb_sh_wl_active_output_rect(s);
    sb_sh_drag_teardown(s);
    if (moved && s->visible && s->wl_layer_surf) sb_sh_placement_save(s, frame, work, snap_x, snap_y);
}

static inline bool sb_sh_key_is_escape(LinuxShell *s, uint32_t kc_xkb) {
    if (s && s->xkb_st) return xkb_state_key_get_one_sym(s->xkb_st, kc_xkb) == XKB_KEY_Escape;
    return kc_xkb == 9u; // evdev KEY_ESC (1) + 8
}

bool sb_sh_display_start_drag(LinuxShell *s) {
    if (!s || s->headless || !s->visible || s->drag_active) return false;
    if (s->kind == GUI2_LINUX_SURFACE_XCB) return sb_sh_xcb_drag_start(s);
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND) return sb_sh_wl_drag_start(s);
    return false;
}

void sb_sh_display_cancel_drag(LinuxShell *s) {
    sb_sh_drag_cancel(s);
}

bool sb_sh_display_reset_position(LinuxShell *s) {
    if (!s) return false;
    if (s->headless) {
        sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path);
        return true;
    }
    // Cancel any active drag without restoring its pre-drag position over the reset.
    sb_sh_drag_teardown(s);

    if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_win) {
        sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path);
        sb_sh_display_apply_size(s, true, false);
        return true;
    }
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND && (s->wl_layer_surf || (!s->visible && sb_sh_wl_wants_layer_shell(s)))) {
        sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path);
        if (s->wl_layer_surf) sb_sh_wl_layer_apply_saved(s, true);
        return true;
    }
    // xdg-toplevel placement is compositor-controlled; report failure honestly so the UI
    // shows "Couldn't reset window position" instead of claiming a no-op succeeded.
    return false;
}
