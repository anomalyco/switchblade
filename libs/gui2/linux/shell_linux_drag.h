// X11 and Wayland interactive launcher drag, alignment-guide overlays, and placement
// helpers. Included exclusively by shell_linux_display.c (after shell_linux_wayland.h and
// xdg-shell-client-protocol.h) so build.sh, DT_NEEDED, and standalone tests that
// #include "shell_linux_display.c" stay self-contained.
#pragma once

#include "shell_linux_x11_place.h"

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
    bool was_xcb_drag = (s->drag_active || s->drag_xcb_grabbed) && s->kind == GUI2_LINUX_SURFACE_XCB;
    s->drag_active = false;
    s->drag_xcb_frame = XCB_NONE;
    s->drag_xcb_ext_left = 0;
    s->drag_xcb_ext_top = 0;
    if (was_xcb_drag) {
        // Dropping the active pointer grab can swallow a release outside xcb_win, so
        // require a fresh ButtonPress after cancel, finish, or mid-drag reset.
        s->xcb_ptr_down = false;
        s->xcb_press_time = XCB_CURRENT_TIME;
    }
    bool ungrabbed = false;
    if (s->drag_xcb_grabbed && s->xcb_conn) {
        xcb_ungrab_pointer(s->xcb_conn, XCB_CURRENT_TIME);
        s->drag_xcb_grabbed = false;
        ungrabbed = true;
    }
    sb_sh_xcb_guides_destroy(s);
    if (ungrabbed && s->xcb_conn) xcb_flush(s->xcb_conn);
    sb_sh_wl_drag_sync_clear(s);
    sb_sh_wl_guides_destroy(s);
}

static inline void sb_sh_xcb_drag_cleanup(LinuxShell *s) {
    if (s->drag_xcb_grabbed && s->xcb_conn) {
        xcb_ungrab_pointer(s->xcb_conn, XCB_CURRENT_TIME);
        s->drag_xcb_grabbed = false;
    }
    s->drag_active = false;
    s->drag_xcb_frame = XCB_NONE;
    s->drag_xcb_ext_left = 0;
    s->drag_xcb_ext_top = 0;
    s->xcb_ext_left = 0;
    s->xcb_ext_top = 0;
    s->xcb_was_reparented = false;
    s->xcb_ptr_down = false;
    s->xcb_press_time = XCB_CURRENT_TIME;
    sb_sh_xcb_guides_destroy(s);
    memset(&s->xcb_place_atoms, 0, sizeof(s->xcb_place_atoms));
}

static inline void sb_sh_drag_cancel(LinuxShell *s) {
    if (!s) return;
    bool was_active = s->drag_active, was_moved = s->drag_snap.moved;
    SbLinRect start_f = s->drag_snap.start_frame;
    int32_t ext_left = s->drag_xcb_ext_left, ext_top = s->drag_xcb_ext_top;
    SbLinLayerPlace start_wl = s->wl_drag_start_place;
    bool restore_wl = was_active && s->kind == GUI2_LINUX_SURFACE_WAYLAND &&
                      s->wl_layer_surf && s->wl_surf && s->visible;
    bool restore_x11 = was_active && was_moved && s->kind == GUI2_LINUX_SURFACE_XCB &&
                       s->xcb_conn && s->xcb_win && s->visible;
    sb_sh_drag_teardown(s);
    if (restore_x11) {
        double base = s->base_scale > 0.0f ? (double)s->base_scale : 1.0;
        sb_sh_xcb_move_panel(s, sb_sh_round_px(start_f.x * base),
                             sb_sh_round_px(start_f.y * base), ext_left, ext_top);
        xcb_flush(s->xcb_conn);
    } else if (restore_wl) {
        sb_sh_wl_layer_restore_place(s, &start_wl, true);
    } else if (was_active && s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn) {
        xcb_flush(s->xcb_conn);
    }
}

static inline void sb_sh_xcb_drag_motion(LinuxShell *s, int32_t root_x, int32_t root_y);

static inline bool sb_sh_xcb_drag_start(LinuxShell *s) {
    if (!s->xcb_conn || !s->xcb_win || !s->xcb_root || !s->visible) return false;
    if (!s->xcb_ptr_down) return false;
    xcb_connection_t *c = s->xcb_conn;

    // Upgrade the implicit button grab first using the ButtonPress timestamp, and pipeline
    // QueryPointer strictly behind it: a release before the grab is caught and ungrabbed
    // immediately, while a release after the grab is guaranteed to arrive on xcb_win.
    xcb_grab_pointer_cookie_t gr_ck = xcb_grab_pointer(
        c, 0, s->xcb_win,
        XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_MOTION |
        XCB_EVENT_MASK_BUTTON_RELEASE,
        XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
        XCB_NONE, XCB_NONE, s->xcb_press_time);
    xcb_query_pointer_cookie_t pr_ck = xcb_query_pointer(c, s->xcb_root);
    xcb_grab_pointer_reply_t *gr = xcb_grab_pointer_reply(c, gr_ck, NULL);
    xcb_query_pointer_reply_t *pr = xcb_query_pointer_reply(c, pr_ck, NULL);
    bool grabbed = (gr && gr->status == XCB_GRAB_STATUS_SUCCESS);
    bool saw_ptr = (pr != NULL);
    bool held = (pr && pr->same_screen && ((pr->mask & XCB_BUTTON_MASK_1) != 0u));
    int32_t cur_rx = pr ? pr->root_x : s->xcb_press_root_x;
    int32_t cur_ry = pr ? pr->root_y : s->xcb_press_root_y;
    free(gr);
    free(pr);
    if (!grabbed) {
        if (saw_ptr && !held) {
            s->xcb_ptr_down = false;
            s->xcb_press_time = XCB_CURRENT_TIME;
        }
        return false;
    }
    if (!held) {
        xcb_ungrab_pointer(c, XCB_CURRENT_TIME);
        xcb_flush(c);
        s->xcb_ptr_down = false;
        s->xcb_press_time = XCB_CURRENT_TIME;
        return false;
    }

    sb_sh_xcb_ensure_place_atoms(s);
    const SbXcbPlaceAtoms *a = &s->xcb_place_atoms;
    // Pipeline client origin, _NET_FRAME_EXTENTS, compositor owner, and first QueryTree hop.
    xcb_translate_coordinates_cookie_t tr_ck = xcb_translate_coordinates(c, s->xcb_win, s->xcb_root, 0, 0);
    bool want_ext = (a->frame_extents != XCB_ATOM_NONE);
    bool want_cm = (a->cm_sel != XCB_ATOM_NONE);
    xcb_get_property_cookie_t ext_ck = { 0 };
    xcb_get_selection_owner_cookie_t cm_ck = { 0 };
    if (want_ext) ext_ck = xcb_get_property(c, 0, s->xcb_win, a->frame_extents, XCB_GET_PROPERTY_TYPE_ANY, 0, 4u);
    if (want_cm) cm_ck = xcb_get_selection_owner(c, a->cm_sel);
    xcb_query_tree_cookie_t qt_ck = xcb_query_tree(c, s->xcb_win);

    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(c, tr_ck, NULL);
    uint32_t ext[4] = { 0 };
    uint32_t next = want_ext ? sb_sh_xcb_prop32_reply(c, ext_ck, ext, 4u) : 0u;
    xcb_get_selection_owner_reply_t *cm = want_cm ? xcb_get_selection_owner_reply(c, cm_ck, NULL) : NULL;
    xcb_query_tree_reply_t *qt = xcb_query_tree_reply(c, qt_ck, NULL);

    int32_t wx = s->xcb_win_x, wy = s->xcb_win_y;
    if (tr && tr->same_screen) { wx = tr->dst_x; wy = tr->dst_y; }
    free(tr);
    bool composited = (cm && cm->owner != XCB_NONE);
    free(cm);
    xcb_window_t frame = XCB_NONE;
    if (qt) {
        xcb_window_t parent = qt->parent;
        free(qt);
        if (parent == s->xcb_root) frame = s->xcb_win;
        else if (parent != XCB_NONE) frame = sb_sh_xcb_top_frame(c, s->xcb_root, parent);
    }
    int32_t ext_left = 0, ext_top = 0;
    sb_sh_xcb_update_frame_extents(
        s, frame != XCB_NONE && frame != s->xcb_win, frame != XCB_NONE,
        ext, next, &ext_left, &ext_top);

    sb_sh_xcb_shape_probe(s);

    OsLinMonitor mons[16];
    SbLinRect scr_px[16], wrk_px[16];
    uint32_t nmon = sb_sh_xcb_query_screens_px(s, 0, 0, mons, scr_px, wrk_px, 16u, NULL, NULL);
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
    s->xcb_win_x = wx; s->xcb_win_y = wy;
    s->drag_snap = sb_lin_drag_begin(start_f, start_m);
    s->drag_cur_frame = start_f;
    s->drag_xcb_composited = composited;
    s->drag_xcb_frame = frame;
    s->drag_xcb_ext_left = ext_left;
    s->drag_xcb_ext_top = ext_top;
    s->drag_xcb_grabbed = true;
    s->drag_active = true;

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
        int idx = sb_sh_xcb_pick_drag_screen(
            s->drag_screens, s->drag_nscreens, unsnapped, mouse, s->drag_snap.last_screen);
        if (idx >= 0) {
            sf = s->drag_screens[idx];
            wf = s->drag_works[idx];
        }
    }
    SbLinDragSnapResult res = sb_lin_drag_step(&s->drag_snap, mouse, pw, ph, sf, wf);
    if (!res.moved) return;
    SbLinPoint origin = sb_lin_clamp_drag_origin(res.origin, pw, ph, wf, ui_sc);
    if (res.show_x && fabs(origin.x - res.origin.x) > 0.5) { res.show_x = false; s->drag_snap.snapped_x = false; }
    if (res.show_y && fabs(origin.y - res.origin.y) > 0.5) { res.show_y = false; s->drag_snap.snapped_y = SB_LIN_SNAP_Y_NONE; }
    s->drag_cur_frame = (SbLinRect){ origin.x, origin.y, pw, ph };
    sb_sh_xcb_move_panel(s, sb_sh_round_px(origin.x * base), sb_sh_round_px(origin.y * base),
                         s->drag_xcb_ext_left, s->drag_xcb_ext_top);
    sb_sh_xcb_guides_update(s, wf, s->drag_cur_frame, &res);
    xcb_flush(s->xcb_conn);
}

static inline void sb_sh_xcb_drag_finish(LinuxShell *s) {
    if (!s->drag_active) return;
    bool moved = s->drag_snap.moved;
    bool snap_x = s->drag_snap.snapped_x;
    uint8_t snap_y = (uint8_t)s->drag_snap.snapped_y;
    int32_t ext_left = s->drag_xcb_ext_left, ext_top = s->drag_xcb_ext_top;
    SbLinRect frame = s->drag_cur_frame;
    SbLinRect work = !sb_lin_rect_empty(s->drag_snap.last_work)
        ? s->drag_snap.last_work
        : (s->drag_nscreens > 0u ? s->drag_works[0] : (SbLinRect){ 0 });
    sb_sh_drag_teardown(s);
    if (moved && s->xcb_conn && s->xcb_win) {
        uint32_t pw = (uint32_t)lroundf((float)s->w_pt * s->scale);
        uint32_t ph = (uint32_t)lroundf((float)s->h_pt * s->scale);
        if (pw >= 16u && ph >= 16u) {
            sb_sh_xcb_set_normal_hints_ex(
                s->xcb_conn, s->xcb_win,
                sb_sh_clamp_i16(s->xcb_win_x - ext_left),
                sb_sh_clamp_i16(s->xcb_win_y - ext_top),
                pw, ph, true, true);
        }
    }
    if (s->xcb_conn) xcb_flush(s->xcb_conn);
    if (moved && s->visible) sb_sh_placement_save(s, frame, work, snap_x, snap_y);
}

static inline void sb_sh_xcb_push_up(LinuxShell *s, uint16_t state, int16_t ex, int16_t ey) {
    float sc = s->scale > 0.0f ? s->scale : 1.0f;
    sb_sh_push_ev(s, (HostEvent){
        .kind = GUI2_EV_UP,
        .mods = sb_sh_normalize_mods(sb_hk_xcb_state_to_mods(state)),
        .a = (int32_t)((float)ex / sc * 16.0f),
        .b = (int32_t)((float)ey / sc * 16.0f),
        .t_ns = sb_sh_mono_ns(),
    });
}

static inline bool sb_sh_xcb_drag_on_motion(LinuxShell *s, const xcb_motion_notify_event_t *mn) {
    if (!s->drag_active) return false;
    if ((mn->state & XCB_BUTTON_MASK_1) == 0u) {
        s->xcb_ptr_down = false;
        s->xcb_press_time = XCB_CURRENT_TIME;
        sb_sh_xcb_drag_finish(s);
        sb_sh_xcb_push_up(s, mn->state, mn->event_x, mn->event_y);
    } else {
        sb_sh_xcb_drag_motion(s, mn->root_x, mn->root_y);
    }
    return true;
}

static inline void sb_sh_xcb_drag_on_leave(LinuxShell *s, const xcb_leave_notify_event_t *ln) {
    if (!s->drag_active || !ln || ln->event != s->xcb_win) return;
    if (ln->mode == XCB_NOTIFY_MODE_UNGRAB && (ln->state & XCB_BUTTON_MASK_1) == 0u) {
        sb_sh_drag_cancel(s);
        sb_sh_xcb_push_up(s, ln->state, ln->event_x, ln->event_y);
    }
}

static inline void sb_sh_xcb_drag_on_unmap(LinuxShell *s, const xcb_unmap_notify_event_t *un) {
    if (!un || un->window != s->xcb_win) return;
    s->xcb_ptr_down = false;
    s->xcb_press_time = XCB_CURRENT_TIME;
    if (s->drag_active) sb_sh_drag_cancel(s);
}

// Wayland drag start:
//   - layer-shell: client-driven anchor/margin drag with snapping and optional guide strips
//     (live via zwp_relative_pointer_v1, or stable-surface deferred placement on release).
//     Requires a mapped surface and known logical output rect.
//   - xdg-toplevel: compositor-controlled interactive move using the button-press serial.
//     Does not persist placement because xdg-shell never exposes global window coordinates.
static inline bool sb_sh_wl_drag_start(LinuxShell *s) {
    if (!s->visible || !s->wl_surf || !s->wl_ptr_down || s->wl_ptr_surf != s->wl_surf) return false;
    if (s->wl_layer_surf) return sb_sh_wl_drag_start_layer(s);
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

static inline void sb_sh_wl_drag_finish(LinuxShell *s) {
    SbLinRect frame = { 0 }, work = { 0 };
    bool snap_x = false;
    uint8_t snap_y = 0u;
    if (!sb_sh_wl_drag_finish_layer(s, &frame, &work, &snap_x, &snap_y)) return;
    sb_sh_placement_save(s, frame, work, snap_x, snap_y);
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
        return sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path);
    }
    if (s->kind == GUI2_LINUX_SURFACE_XCB && s->xcb_conn && s->xcb_win) {
        if (!sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path)) {
            sb_sh_drag_cancel(s);
            return false;
        }
        // Cancel any active drag without restoring its pre-drag position over the reset.
        sb_sh_drag_teardown(s);
        sb_sh_display_apply_size(s, true, false);
        return true;
    }
    if (s->kind == GUI2_LINUX_SURFACE_WAYLAND && (s->wl_layer_surf || (!s->visible && sb_sh_wl_wants_layer_shell(s)))) {
        if (!sb_lin_store_reset(&s->saved_placement, &s->placement_loaded, s->placement_path)) {
            sb_sh_drag_cancel(s);
            return false;
        }
        // Cancel any active drag without restoring its pre-drag position over the reset.
        sb_sh_drag_teardown(s);
        if (s->wl_layer_surf) sb_sh_wl_layer_apply_saved(s, true);
        return true;
    }
    // xdg-toplevel placement is compositor-controlled; report failure honestly so the UI
    // shows "Couldn't reset window position" instead of claiming a no-op succeeded.
    sb_sh_drag_teardown(s);
    return false;
}
