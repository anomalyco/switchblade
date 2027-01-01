// X11 (XCB) monitor/work-area queries, saved-placement resolution, and dashed
// alignment-guide strip overlays. Included exclusively by shell_linux_drag.h so
// build.sh, DT_NEEDED, and standalone tests stay self-contained and under 800 lines.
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
#define SB_X11_MAX_CLIENTS         256u
#define SB_X11_MAX_STRUTS          32u
#define SB_X11_MAX_FRAME_EXTENT_PX 512u

static xcb_extension_t g_sb_xcb_shape_ext = { "SHAPE", 0 };

static inline int16_t sb_sh_clamp_i16(int32_t v) {
    return v < INT16_MIN ? INT16_MIN : (v > INT16_MAX ? INT16_MAX : (int16_t)v);
}

static inline int32_t sb_sh_round_px(double v) {
    if (!isfinite(v)) return 0;
    if (v <= (double)(INT32_MIN / 2)) return INT32_MIN / 2;
    if (v >= (double)(INT32_MAX / 2)) return INT32_MAX / 2;
    return (int32_t)lround(v);
}

static inline uint32_t sb_sh_xcb_prop32_reply(
    xcb_connection_t *c, xcb_get_property_cookie_t ck, uint32_t *out, uint32_t max_items
) {
    xcb_get_property_reply_t *r = xcb_get_property_reply(c, ck, NULL);
    if (!r) return 0u;
    uint32_t n = 0u;
    if (r->format == 32 && out && max_items > 0u) {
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

// Intern all EWMH placement/compositor atoms once per connection in a single pipelined
// roundtrip (only_if_exists = 0 matches os_linux_wm.c so later-starting WMs/compositors
// and panels are still observed without re-interning).
static inline void sb_sh_xcb_ensure_place_atoms(LinuxShell *s) {
    if (!s || !s->xcb_conn || s->xcb_place_atoms.probed) return;
    xcb_connection_t *c = s->xcb_conn;
    SbXcbPlaceAtoms *a = &s->xcb_place_atoms;
    char cm_name[32];
    snprintf(cm_name, sizeof(cm_name), "_NET_WM_CM_S%d", s->xcb_scr_num < 0 ? 0 : s->xcb_scr_num);
    const char *names[11] = {
        "_NET_CURRENT_DESKTOP",
        "_NET_WORKAREA",
        "_NET_CLIENT_LIST",
        "_NET_CLIENT_LIST_STACKING",
        "_NET_WM_STRUT_PARTIAL",
        "_NET_WM_STRUT",
        "_NET_WM_DESKTOP",
        "_NET_WM_STATE",
        "_NET_WM_STATE_HIDDEN",
        "_NET_FRAME_EXTENTS",
        cm_name,
    };
    xcb_atom_t *dst[11] = {
        &a->cur_desktop,
        &a->workarea,
        &a->client_list,
        &a->client_list_stacking,
        &a->strut_partial,
        &a->strut,
        &a->wm_desktop,
        &a->wm_state,
        &a->wm_state_hidden,
        &a->frame_extents,
        &a->cm_sel,
    };
    xcb_intern_atom_cookie_t cks[11];
    for (size_t i = 0u; i < 11u; i++) {
        cks[i] = xcb_intern_atom(c, 0, (uint16_t)strlen(names[i]), names[i]);
    }
    for (size_t i = 0u; i < 11u; i++) {
        xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, cks[i], NULL);
        *dst[i] = r ? r->atom : XCB_ATOM_NONE;
        free(r);
    }
    a->probed = true;
}

// Collect active EWMH struts across `clients` in a single pipelined batch of GetProperty
// requests. Every issued cookie is always drained even after reaching SB_X11_MAX_STRUTS.
static inline uint32_t sb_sh_xcb_collect_struts(
    xcb_connection_t *c, const SbXcbPlaceAtoms *a,
    const uint32_t *clients, uint32_t ncl,
    bool has_desk, uint32_t cur_desk, int32_t root_w, int32_t root_h,
    OsLinX11Strut *struts, uint32_t max_struts
) {
    bool want_sp = (a->strut_partial != XCB_ATOM_NONE);
    bool want_s = (a->strut != XCB_ATOM_NONE);
    if (ncl == 0u || (!want_sp && !want_s)) return 0u;
    if (ncl > SB_X11_MAX_CLIENTS) ncl = SB_X11_MAX_CLIENTS;
    bool want_wd = (has_desk && a->wm_desktop != XCB_ATOM_NONE);
    bool want_st = (a->wm_state != XCB_ATOM_NONE && a->wm_state_hidden != XCB_ATOM_NONE);

    xcb_get_property_cookie_t sp_ck[SB_X11_MAX_CLIENTS];
    xcb_get_property_cookie_t s_ck[SB_X11_MAX_CLIENTS];
    xcb_get_property_cookie_t wd_ck[SB_X11_MAX_CLIENTS];
    xcb_get_property_cookie_t st_ck[SB_X11_MAX_CLIENTS];
    for (uint32_t i = 0u; i < ncl; i++) {
        xcb_window_t w = clients[i];
        if (w == XCB_NONE) continue;
        if (want_sp) sp_ck[i] = xcb_get_property(c, 0, w, a->strut_partial, XCB_GET_PROPERTY_TYPE_ANY, 0, 12u);
        if (want_s)  s_ck[i]  = xcb_get_property(c, 0, w, a->strut, XCB_GET_PROPERTY_TYPE_ANY, 0, 4u);
        if (want_wd) wd_ck[i] = xcb_get_property(c, 0, w, a->wm_desktop, XCB_GET_PROPERTY_TYPE_ANY, 0, 1u);
        if (want_st) st_ck[i] = xcb_get_property(c, 0, w, a->wm_state, XCB_GET_PROPERTY_TYPE_ANY, 0, 16u);
    }

    uint32_t nstruts = 0u;
    for (uint32_t i = 0u; i < ncl; i++) {
        if (clients[i] == XCB_NONE) continue;
        OsLinX11Strut st = { 0 };
        uint32_t s4[4] = { 0 };
        uint32_t wdesk = 0xFFFFFFFFu;
        uint32_t states[16];
        uint32_t nsp = want_sp ? sb_sh_xcb_prop32_reply(c, sp_ck[i], st.v, 12u) : 0u;
        uint32_t ns4 = want_s  ? sb_sh_xcb_prop32_reply(c, s_ck[i], s4, 4u) : 0u;
        uint32_t nwd = want_wd ? sb_sh_xcb_prop32_reply(c, wd_ck[i], &wdesk, 1u) : 0u;
        uint32_t nst = want_st ? sb_sh_xcb_prop32_reply(c, st_ck[i], states, 16u) : 0u;
        if (nstruts >= max_struts) continue;
        if (nwd == 1u && wdesk != 0xFFFFFFFFu && wdesk != cur_desk) continue;
        bool got = (nsp == 12u) ? os_lin_x11_strut_nonzero(&st)
                 : (ns4 == 4u && os_lin_x11_strut_from_legacy(s4, root_w, root_h, &st));
        if (!got) continue;
        if (sb_sh_xcb_has_atom(states, nst, a->wm_state_hidden)) continue;
        struts[nstruts++] = st;
    }
    return nstruts;
}

static inline bool sb_sh_xcb_parse_frame_extents(
    const uint32_t *ext, uint32_t next, int32_t *out_left, int32_t *out_top
) {
    if (next == 4u && ext &&
        ext[0] <= SB_X11_MAX_FRAME_EXTENT_PX && ext[2] <= SB_X11_MAX_FRAME_EXTENT_PX) {
        *out_left = (int32_t)ext[0];
        *out_top = (int32_t)ext[2];
        return true;
    }
    *out_left = 0;
    *out_top = 0;
    return false;
}

// Update cached reparented _NET_FRAME_EXTENTS and return the (left, top) offset to
// subtract from a desired client origin under ICCCM NorthWestGravity. While withdrawn
// (!mapped), reparenting WMs reparent the client back to root and may delete
// _NET_FRAME_EXTENTS before re-framing on MapRequest, so retain the last reparented
// extents unless the property is still set with valid values.
static inline void sb_sh_xcb_update_frame_extents(
    LinuxShell *s, bool reparented, bool mapped,
    const uint32_t *ext, uint32_t next,
    int32_t *out_left, int32_t *out_top
) {
    int32_t el = 0, et = 0;
    bool has_ext = sb_sh_xcb_parse_frame_extents(ext, next, &el, &et);
    if (reparented) {
        s->xcb_was_reparented = true;
        s->xcb_ext_left = el;
        s->xcb_ext_top = et;
    } else if (mapped) {
        s->xcb_was_reparented = false;
        s->xcb_ext_left = 0;
        s->xcb_ext_top = 0;
        el = 0;
        et = 0;
    } else if (s->xcb_was_reparented) {
        if (has_ext) {
            s->xcb_ext_left = el;
            s->xcb_ext_top = et;
        } else {
            el = s->xcb_ext_left;
            et = s->xcb_ext_top;
        }
    } else {
        el = 0;
        et = 0;
    }
    if (out_left) *out_left = el;
    if (out_top) *out_top = et;
}

static inline void sb_sh_xcb_query_frame_extents(
    LinuxShell *s, bool mapped, int32_t *out_left, int32_t *out_top
) {
    if (out_left) *out_left = 0;
    if (out_top) *out_top = 0;
    if (!s || !s->xcb_conn || s->xcb_root == XCB_NONE || s->xcb_win == XCB_NONE) return;
    sb_sh_xcb_ensure_place_atoms(s);
    xcb_atom_t fe = s->xcb_place_atoms.frame_extents;
    if (fe == XCB_ATOM_NONE) return;
    xcb_connection_t *c = s->xcb_conn;
    xcb_get_property_cookie_t ext_ck =
        xcb_get_property(c, 0, s->xcb_win, fe, XCB_GET_PROPERTY_TYPE_ANY, 0, 4u);
    xcb_query_tree_cookie_t qt_ck = xcb_query_tree(c, s->xcb_win);
    uint32_t ext[4] = { 0 };
    uint32_t next = sb_sh_xcb_prop32_reply(c, ext_ck, ext, 4u);
    xcb_query_tree_reply_t *qt = xcb_query_tree_reply(c, qt_ck, NULL);
    bool reparented = (qt && qt->root == s->xcb_root &&
                       qt->parent != XCB_NONE && qt->parent != s->xcb_root);
    bool know_mapped = mapped && (qt != NULL);
    free(qt);
    sb_sh_xcb_update_frame_extents(s, reparented, know_mapped, ext, next, out_left, out_top);
}

// Snapshot reparented _NET_FRAME_EXTENTS right before unmapping (without interning
// atoms if placement has never been probed) so re-show after a WM withdraws and
// un-reparents the window preserves the same client origin.
static inline void sb_sh_xcb_snapshot_frame_extents(LinuxShell *s) {
    if (!s || !s->xcb_place_atoms.probed || s->xcb_place_atoms.frame_extents == XCB_ATOM_NONE) return;
    sb_sh_xcb_query_frame_extents(s, false, NULL, NULL);
}

// Query X11 monitors (RandR 1.5, falling back to the root rect) and per-monitor usable
// work areas (EWMH _NET_WM_STRUT_PARTIAL / _NET_WM_STRUT on multi-monitor with
// _NET_CLIENT_LIST_STACKING fallback, else _NET_WORKAREA intersected with the monitor)
// in physical root pixels using cached atoms and pipelined XCB requests. When
// out_ext_left/out_ext_top are non-NULL, also pipelines _NET_FRAME_EXTENTS and
// QueryTree for s->xcb_win in the same root-property batch (zero extra roundtrips).
static inline uint32_t sb_sh_xcb_query_screens_px(
    LinuxShell *s, int32_t root_w, int32_t root_h,
    OsLinMonitor *mons, SbLinRect *screens_px, SbLinRect *works_px, uint32_t cap,
    int32_t *out_ext_left, int32_t *out_ext_top
) {
    if (out_ext_left) *out_ext_left = 0;
    if (out_ext_top) *out_ext_top = 0;
    if (!s || !s->xcb_conn || s->xcb_root == XCB_NONE || cap == 0u) return 0u;
    xcb_connection_t *c = s->xcb_conn;
    xcb_window_t root = s->xcb_root;
    sb_sh_xcb_ensure_place_atoms(s);
    const SbXcbPlaceAtoms *a = &s->xcb_place_atoms;

    uint32_t nmon = os_lin_x11_monitors(c, root, mons, cap);

    bool want_geom = (root_w <= 0 || root_h <= 0);
    bool want_desk = (a->cur_desktop != XCB_ATOM_NONE);
    bool want_wa = (a->workarea != XCB_ATOM_NONE);
    bool want_cl = (nmon > 1u && a->client_list != XCB_ATOM_NONE);
    bool want_cls = (nmon > 1u && a->client_list_stacking != XCB_ATOM_NONE);
    bool want_ext = ((out_ext_left || out_ext_top) && s->xcb_win != XCB_NONE && a->frame_extents != XCB_ATOM_NONE);
    xcb_get_geometry_cookie_t geom_ck = { 0 };
    xcb_get_property_cookie_t desk_ck = { 0 }, wa_ck = { 0 }, cl_ck = { 0 }, cls_ck = { 0 }, ext_ck = { 0 };
    xcb_query_tree_cookie_t qt_ck = { 0 };
    if (want_geom) geom_ck = xcb_get_geometry(c, root);
    if (want_desk) desk_ck = xcb_get_property(c, 0, root, a->cur_desktop, XCB_GET_PROPERTY_TYPE_ANY, 0, 1u);
    if (want_wa)   wa_ck   = xcb_get_property(c, 0, root, a->workarea, XCB_GET_PROPERTY_TYPE_ANY, 0, 4u * 32u);
    if (want_cl)   cl_ck   = xcb_get_property(c, 0, root, a->client_list, XCB_GET_PROPERTY_TYPE_ANY, 0, SB_X11_MAX_CLIENTS);
    if (want_cls)  cls_ck  = xcb_get_property(c, 0, root, a->client_list_stacking, XCB_GET_PROPERTY_TYPE_ANY, 0, SB_X11_MAX_CLIENTS);
    if (want_ext) {
        ext_ck = xcb_get_property(c, 0, s->xcb_win, a->frame_extents, XCB_GET_PROPERTY_TYPE_ANY, 0, 4u);
        qt_ck = xcb_query_tree(c, s->xcb_win);
    }

    // Drain every issued cookie before any early return so libxcb retains no replies.
    if (want_geom) {
        xcb_get_geometry_reply_t *gr = xcb_get_geometry_reply(c, geom_ck, NULL);
        if (gr) { root_w = gr->width; root_h = gr->height; free(gr); }
    }
    uint32_t cur_desk = 0xFFFFFFFFu;
    bool has_desk = want_desk && (sb_sh_xcb_prop32_reply(c, desk_ck, &cur_desk, 1u) == 1u);
    uint32_t wa[4u * 32u];
    uint32_t nwa = want_wa ? sb_sh_xcb_prop32_reply(c, wa_ck, wa, 4u * 32u) : 0u;
    uint32_t clist[SB_X11_MAX_CLIENTS], clist_stack[SB_X11_MAX_CLIENTS];
    uint32_t ncl = want_cl ? sb_sh_xcb_prop32_reply(c, cl_ck, clist, SB_X11_MAX_CLIENTS) : 0u;
    uint32_t ncls = want_cls ? sb_sh_xcb_prop32_reply(c, cls_ck, clist_stack, SB_X11_MAX_CLIENTS) : 0u;
    if (want_ext) {
        uint32_t ext[4] = { 0 };
        uint32_t next = sb_sh_xcb_prop32_reply(c, ext_ck, ext, 4u);
        xcb_query_tree_reply_t *qt = xcb_query_tree_reply(c, qt_ck, NULL);
        bool reparented = (qt && qt->root == root && qt->parent != XCB_NONE && qt->parent != root);
        bool know_mapped = s->visible && (qt != NULL);
        free(qt);
        sb_sh_xcb_update_frame_extents(s, reparented, know_mapped, ext, next, out_ext_left, out_ext_top);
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

    if (nmon > 1u) {
        const uint32_t *src = ncl > 0u ? clist : clist_stack;
        uint32_t nsrc = ncl > 0u ? ncl : ncls;
        OsLinX11Strut struts[SB_X11_MAX_STRUTS];
        uint32_t nstruts = sb_sh_xcb_collect_struts(
            c, a, src, nsrc, has_desk, cur_desk, root_w, root_h, struts, SB_X11_MAX_STRUTS);
        if (nstruts > 0u) {
            for (uint32_t i = 0u; i < nmon; i++) {
                int32_t m[4] = { mons[i].x, mons[i].y, mons[i].w, mons[i].h };
                int32_t v[4] = { 0 };
                os_lin_x11_apply_struts(m, root_w, root_h, struts, nstruts, v);
                works_px[i] = (SbLinRect){ (double)v[0], (double)v[1], (double)v[2], (double)v[3] };
            }
            return nmon;
        }
    }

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

// Pick the owning monitor during an X11 drag. When both the unsnapped panel center and
// pointer fall in a gap between monitors, stay on `last_screen` (or the monitor nearest
// the panel center on the first step) instead of teleporting back to monitor 0.
static inline int sb_sh_xcb_pick_drag_screen(
    const SbLinRect *screens, size_t count,
    SbLinRect unsnapped, SbLinPoint mouse, SbLinRect last_screen
) {
    if (!screens || count == 0u) return -1;
    int idx = sb_lin_pick_screen(screens, count, unsnapped, mouse);
    if (idx >= 0) return idx;
    if (!sb_lin_rect_empty(last_screen)) {
        for (size_t i = 0u; i < count; i++) {
            if (sb_lin_rect_eq(screens[i], last_screen)) return (int)i;
        }
    }
    SbLinPoint center = { unsnapped.x + unsnapped.w * 0.5, unsnapped.y + unsnapped.h * 0.5 };
    int best = 0;
    double best_d2 = INFINITY;
    for (size_t i = 0u; i < count; i++) {
        SbLinRect r = screens[i];
        if (sb_lin_rect_empty(r)) continue;
        double dx = fmax(0.0, fmax(r.x - center.x, center.x - (r.x + r.w)));
        double dy = fmax(0.0, fmax(r.y - center.y, center.y - (r.y + r.h)));
        double d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; best = (int)i; }
    }
    return best;
}

static inline uint32_t sb_sh_xcb_pick_active_monitor(
    xcb_connection_t *c, xcb_window_t root, xcb_window_t self_win, xcb_atom_t net_active,
    const OsLinMonitor *mons, const SbLinRect *screens_px, uint32_t nmon
) {
    if (nmon <= 1u) return 0u;
    xcb_query_pointer_cookie_t pr_ck = xcb_query_pointer(c, root);
    bool want_act = (net_active != XCB_ATOM_NONE);
    xcb_get_property_cookie_t act_ck = { 0 };
    if (want_act) {
        act_ck = xcb_get_property(c, 0, root, net_active, XCB_GET_PROPERTY_TYPE_ANY, 0, 1u);
    }
    xcb_query_pointer_reply_t *pr = xcb_query_pointer_reply(c, pr_ck, NULL);
    uint32_t aw = XCB_NONE;
    bool has_aw = want_act && (sb_sh_xcb_prop32_reply(c, act_ck, &aw, 1u) == 1u);

    if (pr && pr->same_screen) {
        SbLinPoint pt = { (double)pr->root_x, (double)pr->root_y };
        free(pr);
        for (uint32_t i = 0u; i < nmon; i++) {
            if (sb_lin_rect_contains(screens_px[i], pt)) return i;
        }
    } else {
        free(pr);
    }
    if (has_aw && aw != XCB_NONE && aw != self_win) {
        xcb_get_geometry_cookie_t ag_ck = xcb_get_geometry(c, aw);
        xcb_translate_coordinates_cookie_t tr_ck = xcb_translate_coordinates(c, aw, root, 0, 0);
        xcb_get_geometry_reply_t *ag = xcb_get_geometry_reply(c, ag_ck, NULL);
        xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(c, tr_ck, NULL);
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
    for (uint32_t i = 0u; i < nmon; i++) if (mons[i].primary) return i;
    return 0u;
}

// Compute X11 panel client position: uses saved placement when present (returns true so
// callers can set ICCCM USPosition), otherwise preserves the existing default untouched.
// Optionally returns reparented _NET_FRAME_EXTENTS (left, top) to subtract for
// NorthWestGravity ConfigureWindow / WM_NORMAL_HINTS.
static inline bool sb_sh_xcb_resolve_panel_pos(
    LinuxShell *s, uint16_t pw, uint16_t ph, int32_t root_w, int32_t root_h,
    int16_t *out_x, int16_t *out_y, int32_t *out_ext_left, int32_t *out_ext_top
) {
    if (out_ext_left) *out_ext_left = 0;
    if (out_ext_top) *out_ext_top = 0;
    bool queried_ext = false;
    sb_lin_store_ensure_loaded(&s->saved_placement, &s->placement_loaded, s->placement_path);
    if (s->saved_placement.valid) {
        OsLinMonitor mons[16];
        SbLinRect scr_px[16], wrk_px[16];
        uint32_t nmon = sb_sh_xcb_query_screens_px(
            s, root_w, root_h, mons, scr_px, wrk_px, 16u, out_ext_left, out_ext_top);
        queried_ext = true;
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
                int32_t px = sb_sh_round_px(res.x * base);
                int32_t py = sb_sh_round_px(res.y * base);
                // Keep exact pixel clamping against the monitor work area for fractional scales.
                int32_t wx0 = sb_sh_round_px(wrk_px[idx].x);
                int32_t wy0 = sb_sh_round_px(wrk_px[idx].y);
                int32_t wx1 = wx0 + sb_sh_round_px(wrk_px[idx].w) - (int32_t)pw;
                int32_t wy1 = wy0 + sb_sh_round_px(wrk_px[idx].h) - (int32_t)ph;
                if (wx1 < wx0) wx1 = wx0;
                if (wy1 < wy0) wy1 = wy0;
                px = px < wx0 ? wx0 : (px > wx1 ? wx1 : px);
                py = py < wy0 ? wy0 : (py > wy1 ? wy1 : py);
                if (out_x) *out_x = sb_sh_clamp_i16(px);
                if (out_y) *out_y = sb_sh_clamp_i16(py);
                return true;
            }
        }
    }
    if (!queried_ext && (out_ext_left || out_ext_top)) {
        sb_sh_xcb_query_frame_extents(s, s->visible, out_ext_left, out_ext_top);
    }
    sb_sh_xcb_compute_panel_pos(s->xcb_conn, s->xcb_root, s->xcb_win, s->xcb_net_active,
                                pw, ph, root_w, root_h, out_x, out_y);
    return false;
}

// Move the panel so its client top-left sits at (client_x, client_y). Under ICCCM
// NorthWestGravity, ConfigureWindow names the outer WM frame's top-left, so subtract
// reparented _NET_FRAME_EXTENTS and clamp to X11's INT16 wire range.
static inline void sb_sh_xcb_move_panel(
    LinuxShell *s, int32_t client_x, int32_t client_y, int32_t ext_left, int32_t ext_top
) {
    int16_t cx = sb_sh_clamp_i16(client_x - ext_left);
    int16_t cy = sb_sh_clamp_i16(client_y - ext_top);
    int32_t eff_x = (int32_t)cx + ext_left;
    int32_t eff_y = (int32_t)cy + ext_top;
    if (eff_x == s->xcb_win_x && eff_y == s->xcb_win_y) return;
    uint32_t pos[2] = { (uint32_t)(int32_t)cx, (uint32_t)(int32_t)cy };
    xcb_configure_window(s->xcb_conn, s->xcb_win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, pos);
    s->xcb_win_x = eff_x;
    s->xcb_win_y = eff_y;
}

// ---- X11 dashed alignment-guide overlay (two narrow override-redirect strips) ----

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
        if (parent == root) return cur;
        if (parent == XCB_NONE) return XCB_NONE;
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
    if (!s->xcb_has_shape_input || (!use_argb && !s->xcb_has_shape)) {
        // Require SHAPE 1.1 Input so override-redirect strips are always click-through,
        // and SHAPE Bounding when non-composited so a strip is never a solid opaque line.
        sb_sh_xcb_guide_strip_hide(c, g);
        return;
    }
    int16_t cx = sb_sh_clamp_i16(x);
    int16_t cy = sb_sh_clamp_i16(y);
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
            xcb_create_window(c, 32u, g->win, s->xcb_root, cx, cy,
                              w, h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, s->xcb_argb_visual, mask, vals);
        } else {
            uint32_t bg = (s->xcb_root_depth == 24u) ? 0x00D8D8D8u : s->xcb_white_pixel;
            uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT;
            uint32_t vals[2] = { bg, 1u };
            xcb_create_window(c, XCB_COPY_FROM_PARENT, g->win, s->xcb_root, cx, cy,
                              w, h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, mask, vals);
        }
        sb_sh_xcb_shape_set_rects(c, g->win, SB_X11_SHAPE_SK_INPUT, NULL, 0u);
        g->x = cx; g->y = cy; g->w = w; g->h = h;
        g->band_lo = -1e9; g->band_hi = -1e9;
    }

    bool size_changed = (g->w != w || g->h != h);
    bool pos_changed = (g->x != (int32_t)cx || g->y != (int32_t)cy);
    if (size_changed || pos_changed) {
        uint32_t vals[4] = { (uint32_t)(int32_t)cx, (uint32_t)(int32_t)cy, w, h };
        xcb_configure_window(c, g->win,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                             XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, vals);
        g->x = cx; g->y = cy; g->w = w; g->h = h;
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
        if (!px) {
            // Keep the band dirty so a subsequent motion retries instead of showing stale/empty pixels.
            if (size_changed) { g->band_lo = -1e9; g->band_hi = -1e9; }
            if (size_changed || !g->mapped) { sb_sh_xcb_guide_strip_hide(c, g); return; }
        } else {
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
            g->band_lo = band_lo_pt; g->band_hi = band_hi_pt;
        }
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

    // Restack below the launcher's top-level frame before mapping so a newly created
    // override-redirect window (which starts at stack top) never flashes above the bar.
    if (sibling != XCB_NONE && sibling != g->win) {
        uint32_t sv[2] = { sibling, XCB_STACK_MODE_BELOW };
        xcb_configure_window(c, g->win, XCB_CONFIG_WINDOW_SIBLING | XCB_CONFIG_WINDOW_STACK_MODE, sv);
    }
    if (!g->mapped) {
        xcb_map_window(c, g->win);
        g->mapped = true;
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
    int32_t wx = sb_sh_round_px(work_pt.x * base);
    int32_t wy = sb_sh_round_px(work_pt.y * base);
    int32_t ww = sb_sh_round_px(work_pt.w * base);
    int32_t wh = sb_sh_round_px(work_pt.h * base);
    int32_t gx = sb_sh_round_px(res->guide_x * base) - thick / 2;
    int32_t gy = sb_sh_round_px(res->guide_y * base) - thick / 2;
    xcb_window_t sib = s->drag_xcb_frame;
    sb_sh_xcb_guide_strip_update(s, &s->xcb_guide_x, res->show_x, true,
                                 gx, wy, wh, thick, base,
                                 panel_pt.y - work_pt.y, panel_pt.y + panel_pt.h - work_pt.y, sib);
    sb_sh_xcb_guide_strip_update(s, &s->xcb_guide_y, res->show_y, false,
                                 wx, gy, ww, thick, base,
                                 panel_pt.x - work_pt.x, panel_pt.x + panel_pt.w - work_pt.x, sib);
}
