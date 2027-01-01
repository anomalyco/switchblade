// Included by panel_win.c: Win32 glue for launcher placement, native WM_MOVING drag
// snapping, layered dashed alignment guides, and atomic placement persistence (#2216).
// Keeps panel_win.c under the 800-line cap while sharing its UI-thread subclass and DPI helpers.
#pragma once

#include "panel_placement_store_win.h"
#include "panel_win_core.h"

#define SB_WIN_MAX_MONITORS 32u

static SbWinSavedPlacement g_saved_placement = { 0 };
static bool                g_placement_loaded = false;
static bool                g_placement_headless = false;
static bool                g_placement_applying = false;
static uint32_t            g_panel_h_pt = 460u;
static wchar_t             g_placement_path[SB_WIN_PANEL_PATH_CAP] = { 0 };

static SbWinDragState      g_drag = { 0 };
static bool                g_drag_armed = false;
static bool                g_drag_from_pointer = false;
static HHOOK               g_drag_msg_hook = NULL;

static inline SbWinRect sb_win_rect_from_win(RECT r) {
    return (SbWinRect){ (int32_t)r.left, (int32_t)r.top, (int32_t)r.right, (int32_t)r.bottom };
}

static inline RECT sb_win_rect_to_win(SbWinRect r) {
    return (RECT){ (LONG)r.left, (LONG)r.top, (LONG)r.right, (LONG)r.bottom };
}

static float panel_window_scale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96u;
    return dpi >= 48u ? (float)dpi / 96.0f : 1.0f;
}

static double panel_ui_scale(uint64_t host) {
    if (host == 0u) return 1.0;
    float s = blood_ui_ui_scale(host);
    return sb_win_norm_scale((double)s, 1.0);
}

static bool panel_is_topmost(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

static bool panel_primary_button_down(void) {
    int vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return (((uint16_t)GetAsyncKeyState(vk) & 0x8000u) != 0u);
}

static bool panel_escape_down(void) {
    return (((uint16_t)GetAsyncKeyState(VK_ESCAPE) & 0x8000u) != 0u) ||
           (((uint16_t)GetKeyState(VK_ESCAPE) & 0x8000u) != 0u);
}

typedef struct {
    HMONITOR  handles[SB_WIN_MAX_MONITORS];
    SbWinRect rects[SB_WIN_MAX_MONITORS];
    SbWinRect works[SB_WIN_MAX_MONITORS];
    size_t    count;
} SbWinMonList;

static BOOL CALLBACK panel_enum_monitors_cb(HMONITOR mon, HDC hdc, LPRECT rc, LPARAM lp) {
    (void)hdc;
    (void)rc;
    SbWinMonList *list = (SbWinMonList *)lp;
    if (!list || list->count >= SB_WIN_MAX_MONITORS) return FALSE;
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        size_t i = list->count++;
        list->handles[i] = mon;
        list->rects[i] = sb_win_rect_from_win(mi.rcMonitor);
        list->works[i] = sb_win_rect_from_win(mi.rcWork);
    }
    return TRUE;
}

static bool panel_pick_drag_monitor(HWND hwnd, SbWinRect unsnapped, SbWinPoint mouse,
                                    HMONITOR *out_mon, SbWinRect *out_mon_rc,
                                    SbWinRect *out_work_rc) {
    SbWinMonList list;
    memset(&list, 0, sizeof(list));
    (void)EnumDisplayMonitors(NULL, NULL, panel_enum_monitors_cb, (LPARAM)&list);
    size_t idx = sb_win_drag_pick_monitor(list.rects, list.count, unsnapped, mouse);
    if (idx < list.count) {
        *out_mon = list.handles[idx];
        *out_mon_rc = list.rects[idx];
        *out_work_rc = list.works[idx];
        return true;
    }
    RECT ur = sb_win_rect_to_win(unsnapped);
    HMONITOR mon = MonitorFromRect(&ur, MONITOR_DEFAULTTONEAREST);
    if (!mon && hwnd) mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return false;
    *out_mon = mon;
    *out_mon_rc = sb_win_rect_from_win(mi.rcMonitor);
    *out_work_rc = sb_win_rect_from_win(mi.rcWork);
    return true;
}

#include "panel_win_guides.h"

// Move `hwnd` while suppressing re-entrant WM_DPICHANGED reclamping in
// panel_reclamp_for_display_change (e.g. when a clamp crosses a mixed-DPI seam).
static void panel_set_window_pos_guarded(HWND hwnd, int x, int y, int cx, int cy, UINT flags) {
    bool prev_applying = g_placement_applying;
    g_placement_applying = true;
    (void)SetWindowPos(hwnd, NULL, x, y, cx, cy, flags);
    g_placement_applying = prev_applying;
}

// --- Modal move-loop hook and drag lifecycle ---

static void panel_drag_unhook(void) {
    if (g_drag_msg_hook) {
        HHOOK h = g_drag_msg_hook;
        g_drag_msg_hook = NULL;
        (void)UnhookWindowsHookEx(h);
    }
}

static void panel_drag_cancel(void) {
    sb_win_drag_cancel(&g_drag);
    g_drag_armed = false;
    panel_drag_unhook();
    panel_guides_release();
}

// Cancel, unhook, and clear drag state on hide/destroy/detach so a stale hook or
// active drag can never outlive the panel's visible lifecycle. (If called from
// inside panel_drag_get_msg_hook, user32 defers freeing the hook until return.)
static void panel_drag_abort(void) {
    panel_drag_cancel();
    g_drag = (SbWinDragState){ 0 };
    g_drag_from_pointer = false;
}

// Thread-local WH_GETMESSAGE observes VK_ESCAPE as user32 removes it from the queue
// inside DefWindowProc's modal SC_MOVE loop (WH_MSGFILTER is not reliably invoked for
// SC_MOVE across Windows builds). Test (wp & PM_REMOVE) != 0 so peeks do not cancel
// prematurely while combined flags (e.g. PM_REMOVE | PM_NOYIELD) still match.
// Neutralize our own injected Start/Search dismiss Escape to WM_NULL (matching
// panel_wndproc) so the modal SC_MOVE loop does not consume it and abort the drag.
static LRESULT CALLBACK panel_drag_get_msg_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && (wp & (WPARAM)PM_REMOVE) != 0u && lp != 0 && g_drag.active) {
        MSG *m = (MSG *)lp;
        bool is_key_down = (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN);
        bool is_key_up = (m->message == WM_KEYUP || m->message == WM_SYSKEYUP);
        if ((is_key_down || is_key_up) && m->wParam == VK_ESCAPE) {
            if ((ULONG_PTR)GetMessageExtraInfo() == (ULONG_PTR)SB_PANEL_ESC_INJECT_TAG) {
                m->message = WM_NULL;
                m->wParam = 0;
                m->lParam = 0;
            } else if (is_key_down) {
                panel_drag_cancel();
            }
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static void panel_drag_install_hook(void) {
    if (g_drag_msg_hook) return;
    g_drag_msg_hook = SetWindowsHookExW(WH_GETMESSAGE, panel_drag_get_msg_hook,
                                        NULL, GetCurrentThreadId());
}

static void panel_placement_ensure_loaded(void) {
    if (g_placement_loaded) return;
    g_placement_loaded = true;
    if (!g_saved_placement.valid && g_placement_path[0] != L'\0') {
        (void)sb_win_placement_store_load(g_placement_path, &g_saved_placement);
    }
}

static void panel_placement_init(bool headless) {
    panel_drag_abort();
    g_saved_placement = (SbWinSavedPlacement){ 0 };
    g_placement_loaded = false;
    g_placement_headless = headless;
    g_placement_applying = false;
    g_panel_h_pt = 460u;
    (void)sb_win_placement_store_resolve_path(
        g_placement_path, sizeof(g_placement_path) / sizeof(g_placement_path[0]), headless);
}

static void panel_placement_shutdown(void) {
    panel_drag_abort();
    panel_guides_shutdown();
    g_saved_placement = (SbWinSavedPlacement){ 0 };
    g_placement_loaded = false;
    g_placement_headless = false;
    g_placement_applying = false;
    g_placement_path[0] = L'\0';
}

static void panel_placement_save(SbWinRect frame, SbWinRect work,
                                 double dpi_scale, bool snap_x, uint8_t snap_y) {
    double us = panel_ui_scale(g_active_host);
    double anchor_h = (g_panel_h_pt >= 16u)
        ? (double)g_panel_h_pt
        : (sb_win_rect_h(frame) / (sb_win_norm_scale(dpi_scale, 1.0) * us));
    SbWinSavedPlacement next = sb_win_placement_capture(
        frame, work, dpi_scale, snap_x, snap_y, anchor_h);
    if (!next.valid) return;
    g_saved_placement = next;
    g_placement_loaded = true;
    if (!g_placement_headless && g_placement_path[0] != L'\0') {
        (void)sb_win_placement_store_save(g_placement_path, &next);
    }
}

static bool panel_placement_reset(void) {
    panel_drag_cancel();
    return sb_win_placement_store_reset(&g_saved_placement, &g_placement_loaded, g_placement_path);
}

// Clear saved placement and re-center the active host's panel at its default optical anchor.
// Rejects 0 or non-active hosts so a secondary/stale host cannot wipe the launcher's store,
// and returns 0 when removing the persisted file fails.
static uint64_t panel_reset_position_for_host(uint64_t host);

static void panel_apply_rect_on_monitor(uint64_t host, HWND hwnd, HMONITOR mon) {
    if (!hwnd || !mon || !IsWindow(hwnd)) return;
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    float cur_scale = panel_window_scale(hwnd);
    float target_scale = panel_monitor_scale(mon, cur_scale);
    double us = panel_ui_scale(host);
    SbWinRect target = { 0 };
    if (!sb_win_placement_store_apply(
            sb_win_rect_from_win(mi.rcMonitor), sb_win_rect_from_win(mi.rcWork),
            (int32_t)(wr.right - wr.left), (int32_t)(wr.bottom - wr.top),
            (double)cur_scale, (double)target_scale, us,
            &g_saved_placement, &g_placement_loaded, g_placement_path, &target)) {
        return;
    }
    int x = target.left;
    int y = target.top;
    int tw = target.right - target.left;
    int th = target.bottom - target.top;
    bool dpi_diff = fabsf(target_scale - cur_scale) > 0.001f;
    // Skip no-op moves so display-change reclamping and repeated shows don't churn DWM.
    if (!dpi_diff && wr.left == x && wr.top == y &&
        (int)(wr.right - wr.left) == tw && (int)(wr.bottom - wr.top) == th) {
        return;
    }
    bool prev_applying = g_placement_applying;
    g_placement_applying = true;
    // Route through blood_ui_set_panel_origin so cross-DPI moves resize atomically with
    // WM_DPICHANGED's suggested rect suppressed (preventing double-scaling or drift).
    bool placed = false;
    if (host != 0u) {
        float lx = (float)mi.rcMonitor.left + (float)(x - (int)mi.rcMonitor.left) / target_scale;
        float ly = (float)mi.rcMonitor.top + (float)(y - (int)mi.rcMonitor.top) / target_scale;
        placed = (blood_ui_set_panel_origin(host, lx, ly) != 0u);
    }
    if (!placed) {
        UINT flags = (dpi_diff ? 0u : SWP_NOSIZE) | SWP_NOZORDER | SWP_NOACTIVATE;
        (void)SetWindowPos(hwnd, NULL, x, y, tw, th, flags);
    }
    g_placement_applying = prev_applying;
}

static void panel_position_on_active_monitor(uint64_t host, HWND hwnd, HWND ref_fg) {
    if (!hwnd) return;
    HMONITOR mon = NULL;
    POINT cur = { 0, 0 };
    if (ref_fg && IsWindow(ref_fg) && !window_is_ours(ref_fg) && !is_shell_desktop_window(ref_fg)) {
        mon = MonitorFromWindow(ref_fg, MONITOR_DEFAULTTONULL);
    }
    if (!mon && GetCursorPos(&cur)) mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
    if (!mon) mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    if (mon) panel_apply_rect_on_monitor(host, hwnd, mon);
}

// Re-resolve and clamp a visible panel after monitor removal/resize, taskbar (work-area)
// change, or an external DPI change outside an active drag.
static void panel_reclamp_for_display_change(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return;
    if (g_drag.active || g_placement_applying || g_placement_headless) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!mon) mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    if (!mon) return;
    panel_placement_ensure_loaded();
    if (panel_is_topmost(hwnd)) {
        panel_apply_rect_on_monitor(g_active_host, hwnd, mon);
        return;
    }
    // Non-topmost (transient onboarding / system-UI yield): preserve the user's temporary
    // position instead of snapping to any prior saved placement, keeping the drag band reachable.
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    RECT wr = { 0 };
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(hwnd, &wr)) return;
    SbWinRect cur = sb_win_rect_from_win(wr);
    SbWinRect clamped = sb_win_clamp_drag_handle(
        cur, sb_win_rect_from_win(mi.rcWork), (double)panel_window_scale(hwnd), true);
    if (!sb_win_rect_eq(cur, clamped)) {
        panel_set_window_pos_guarded(hwnd, clamped.left, clamped.top, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// Re-position a visible panel when a size-only SetWindowPos (such as
// blood_ui_set_ui_scale's SWP_NOMOVE resize) changes its width. Re-resolves both saved
// axes at the new UI scale (reserving scaled 460 pt) for topmost panels, preserves
// transient non-topmost onboarding placement, and otherwise re-centers in rcWork.
static void panel_recenter_on_width_change(HWND hwnd, WINDOWPOS *pos) {
    if (!hwnd || !pos || !IsWindowVisible(hwnd) || g_drag.active || g_placement_applying) return;
    if ((pos->flags & SWP_NOSIZE) != 0 || (pos->flags & SWP_NOMOVE) == 0) return;
    if (pos->cx <= 0) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    if (pos->cx == (int)(wr.right - wr.left)) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return;
    panel_placement_ensure_loaded();
    float sc = panel_monitor_scale(mon, panel_window_scale(hwnd));
    double us = panel_ui_scale(g_active_host);
    bool topmost = panel_is_topmost(hwnd);
    SbWinPoint pt = sb_win_placement_on_width_change(
        sb_win_rect_from_win(mi.rcMonitor), sb_win_rect_from_win(mi.rcWork),
        sb_win_rect_from_win(wr), (int32_t)pos->cx, (int32_t)pos->cy, (double)sc, us,
        topmost, g_saved_placement.valid ? &g_saved_placement : NULL);
    pos->x = pt.x;
    pos->y = pt.y;
    pos->flags &= ~SWP_NOMOVE;
}

static void panel_drag_on_enter(HWND hwnd) {
    if (g_placement_headless || !hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return;
    // Keep a cancelled pre-seeded drag cancelled until panel_start_native_drag exits;
    // only start a fresh drag when no drag is currently active (e.g. keyboard SC_MOVE).
    if (g_drag.active) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    POINT pt = { 0, 0 };
    bool have_pt = GetCursorPos(&pt) != FALSE;
    SbWinPoint mp = have_pt ? (SbWinPoint){ (int32_t)pt.x, (int32_t)pt.y }
                            : (SbWinPoint){ (int32_t)wr.left, (int32_t)wr.top };
    g_drag = sb_win_drag_begin(sb_win_rect_from_win(wr), mp, (double)panel_window_scale(hwnd));
    g_drag_from_pointer = g_drag_armed || (have_pt && panel_primary_button_down());
    g_drag_armed = false;
    panel_drag_install_hook();
}

static bool panel_drag_on_moving(HWND hwnd, RECT *prc) {
    if (!prc || g_placement_headless || !hwnd || !IsWindow(hwnd)) return false;
    if (!IsWindowVisible(hwnd)) {
        panel_drag_abort();
        return false;
    }
    // Track whether this call is inside a live WM_NCLBUTTONDOWN/SC_MOVE loop; if the
    // panel was hidden and re-shown while the modal loop was still unwinding, guard
    // against a stale exit committing by clearing g_drag in panel_drag_abort and only
    // starting drags from panel_start_native_drag or WM_ENTERSIZEMOVE.
    if (!g_drag.active || g_drag.cancelled) {
        panel_guides_release();
        return false;
    }
    if (panel_escape_down()) {
        panel_drag_cancel();
        return false;
    }
    int32_t pw = (int32_t)(prc->right - prc->left);
    int32_t ph = (int32_t)(prc->bottom - prc->top);
    if (pw <= 0 || ph <= 0) return false;

    double win_sc = (double)panel_window_scale(hwnd);
    POINT pt = { 0, 0 };
    bool have_pt = g_drag_from_pointer && (GetCursorPos(&pt) != FALSE);
    SbWinPoint mp = have_pt ? (SbWinPoint){ (int32_t)pt.x, (int32_t)pt.y }
                            : (SbWinPoint){ (int32_t)prc->left, (int32_t)prc->top };
    SbWinRect unsnapped = have_pt
        ? sb_win_drag_unsnapped_rect(&g_drag, mp, pw, ph, win_sc)
        : sb_win_drag_unsnapped_from_proposed(&g_drag, sb_win_rect_from_win(*prc));
    if (!have_pt) {
        mp = (SbWinPoint){ unsnapped.left, unsnapped.top };
    }

    HMONITOR mon = NULL;
    SbWinRect mon_rc = { 0 }, work_rc = { 0 };
    double mon_sc = win_sc;
    if (panel_pick_drag_monitor(hwnd, unsnapped, mp, &mon, &mon_rc, &work_rc)) {
        mon_sc = (double)panel_monitor_scale(mon, (float)win_sc);
    }

    // Do not clamp Y mid-drag so dragging between vertically stacked monitors stays
    // smooth; the drop handler (panel_drag_on_exit) clamps the drag handle into rcWork.
    SbWinDragResult res = sb_win_drag_step_rect(
        &g_drag, unsnapped, mp, mon_rc, work_rc, mon_sc, false);
    if (!res.moved) {
        // Hold *prc at the anchor rect so sub-deadzone jitter does not nudge the window.
        *prc = sb_win_rect_to_win(res.rect);
        panel_guides_update(hwnd, work_rc, res.rect, NULL, mon_sc);
        return true;
    }
    *prc = sb_win_rect_to_win(res.rect);
    panel_guides_update(hwnd, work_rc, res.rect, &res, mon_sc);
    return true;
}

static void panel_drag_on_exit(HWND hwnd) {
    panel_drag_unhook();
    panel_guides_release();
    g_drag_armed = false;
    if (!g_drag.active) return;

    SbWinDragState st = g_drag;
    g_drag = (SbWinDragState){ 0 };
    g_drag_from_pointer = false;

    if (g_placement_headless || !hwnd || !IsWindow(hwnd)) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    SbWinRect final_rc = sb_win_rect_from_win(wr);
    bool visible = IsWindowVisible(hwnd) != FALSE;
    bool topmost = panel_is_topmost(hwnd);
    bool esc_down = panel_escape_down();
    bool btn_down = panel_primary_button_down();
    SbWinDragEndInput end_in = {
        .panel_visible = visible,
        .is_topmost = topmost,
        .esc_down = esc_down,
        .lbutton_down = btn_down,
        .final_frame = final_rc,
    };
    bool commit = sb_win_drag_should_commit(&st, end_in);
    // Keep the top drag handle reachable on a completed non-topmost (onboarding) drop
    // too, without overwriting the launcher's saved placement (#2211).
    bool keep_reachable = commit ||
        (!topmost && sb_win_drag_should_commit(&st, (SbWinDragEndInput){
            .panel_visible = visible,
            .is_topmost = true,
            .esc_down = esc_down,
            .lbutton_down = btn_down,
            .final_frame = final_rc,
        }));
    if (!keep_reachable) return;

    HMONITOR mon = NULL;
    SbWinRect mon_rc = { 0 }, work_rc = { 0 };
    SbWinPoint mp = st.has_last_mouse ? st.last_mouse
                                      : (SbWinPoint){ final_rc.left, final_rc.top };
    if (!panel_pick_drag_monitor(hwnd, final_rc, mp, &mon, &mon_rc, &work_rc)) return;
    double mon_sc = (double)panel_monitor_scale(mon, panel_window_scale(hwnd));

    // Keep the top drag handle reachable inside the destination monitor's work area.
    // Guard SetWindowPos against re-entrant WM_DPICHANGED reclamping (which would snap
    // back to the previous saved placement before we save the new drop), then re-read
    // the actual window rect, monitor, and DPI in case WM_DPICHANGED resized it.
    SbWinRect clamped = sb_win_clamp_drag_handle(final_rc, work_rc, mon_sc, true);
    if (!sb_win_rect_eq(clamped, final_rc)) {
        panel_set_window_pos_guarded(hwnd, clamped.left, clamped.top, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) return;
        RECT after = { 0 };
        if (!GetWindowRect(hwnd, &after)) return;
        final_rc = sb_win_rect_from_win(after);
        if (!panel_pick_drag_monitor(hwnd, final_rc, mp, &mon, &mon_rc, &work_rc)) return;
        mon_sc = (double)panel_monitor_scale(mon, panel_window_scale(hwnd));
        // A cross-DPI resize inside SetWindowPos can change width; re-clamp once if needed.
        SbWinRect reclamped = sb_win_clamp_drag_handle(final_rc, work_rc, mon_sc, true);
        if (!sb_win_rect_eq(reclamped, final_rc)) {
            panel_set_window_pos_guarded(hwnd, reclamped.left, reclamped.top, 0, 0,
                                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) return;
            if (!GetWindowRect(hwnd, &after)) return;
            final_rc = sb_win_rect_from_win(after);
            if (!panel_pick_drag_monitor(hwnd, final_rc, mp, &mon, &mon_rc, &work_rc)) return;
            mon_sc = (double)panel_monitor_scale(mon, panel_window_scale(hwnd));
        }
    }
    if (!commit || !panel_is_topmost(hwnd)) return;

    bool snap_x = st.snapped_x;
    uint8_t snap_y = st.snapped_y;
    sb_win_drag_reconcile_snap(final_rc, mon_rc, work_rc, mon_sc, &snap_x, &snap_y);
    panel_placement_save(final_rc, work_rc, mon_sc, snap_x, snap_y);
}

static void panel_drag_reanchor_after_dpi(HWND hwnd) {
    if (!g_drag.active || g_drag.cancelled || !hwnd || !IsWindow(hwnd)) return;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return;
    POINT pt = { 0, 0 };
    bool have_pt = g_drag_from_pointer && (GetCursorPos(&pt) != FALSE);
    SbWinPoint mp = have_pt ? (SbWinPoint){ (int32_t)pt.x, (int32_t)pt.y }
                            : (SbWinPoint){ 0, 0 };
    sb_win_drag_reanchor(&g_drag, sb_win_rect_from_win(wr), mp, have_pt,
                         (double)panel_window_scale(hwnd));
}

// True when `hwnd` is the subclassed panel window currently owned by `g_active_host`.
// Guards against a detached window whose subclass stayed pinned beneath an outer
// subclass (g_active_host == 0 or reassigned to a newer host) and against a closing
// shell (where ui_win_hwnd_for_host returns NULL).
static bool panel_placement_is_active_hwnd(HWND hwnd) {
    return g_active_host != 0u && hwnd != NULL && hwnd == g_panel_hwnd &&
           (HWND)ui_win_hwnd_for_host(g_active_host) == hwnd;
}

// Handle drag/guide/placement messages before chaining to shell_win.c's WNDPROC.
// Returns true and sets *out_res when the message is completely handled.
// Active drag/reposition work is gated on the active host; teardown/cancel messages
// still clean up any drag belonging to g_panel_hwnd while a shell is closing.
static bool panel_placement_pre_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                        LRESULT *out_res) {
    if (!hwnd || hwnd != g_panel_hwnd) return false;
    switch (msg) {
        case WM_ENTERSIZEMOVE:
            if (!panel_placement_is_active_hwnd(hwnd)) return false;
            panel_drag_on_enter(hwnd);
            return false;
        case WM_MOVING:
            if (!panel_placement_is_active_hwnd(hwnd)) {
                panel_drag_abort();
                return false;
            }
            if (lp != 0 && panel_drag_on_moving(hwnd, (RECT *)lp)) {
                if (out_res) *out_res = TRUE;
                return true;
            }
            return false;
        case WM_EXITSIZEMOVE:
            if (!panel_placement_is_active_hwnd(hwnd)) {
                panel_drag_abort();
                return false;
            }
            panel_drag_on_exit(hwnd);
            return false;
        case WM_CAPTURECHANGED:
            // Normal drops release capture to NULL. Only cancel a transfer to another window.
            if (lp && (HWND)lp != hwnd) panel_drag_cancel();
            return false;
        case WM_CANCELMODE:
        case WM_CLOSE:
            panel_drag_cancel();
            return false;
        case WM_DESTROY:
        case WM_NCDESTROY:
            panel_drag_abort();
            return false;
        case WM_SHOWWINDOW:
            if (wp == FALSE) panel_drag_abort();
            return false;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) panel_drag_cancel();
            return false;
        case WM_ACTIVATEAPP:
            if (wp == FALSE) panel_drag_cancel();
            return false;
        case WM_KILLFOCUS:
            panel_drag_cancel();
            return false;
        case WM_WINDOWPOSCHANGING:
            if (lp != 0) {
                WINDOWPOS *pos = (WINDOWPOS *)lp;
                if ((pos->flags & SWP_HIDEWINDOW) != 0u) {
                    panel_drag_abort();
                } else if (panel_placement_is_active_hwnd(hwnd)) {
                    panel_recenter_on_width_change(hwnd, pos);
                }
            }
            return false;
        case WM_WINDOWPOSCHANGED:
            if (lp != 0 && (((const WINDOWPOS *)lp)->flags & SWP_HIDEWINDOW) != 0u) {
                panel_drag_abort();
            }
            return false;
        default:
            return false;
    }
}

// Handle display/work-area/DPI changes after shell_win.c finishes its own update.
static void panel_placement_post_wndproc(HWND hwnd, UINT msg, WPARAM wp) {
    if (msg != WM_DISPLAYCHANGE &&
        !(msg == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA) &&
        msg != WM_DPICHANGED) {
        return;
    }
    if (!panel_placement_is_active_hwnd(hwnd) || !IsWindow(hwnd)) return;
    if (g_drag.active) {
        panel_guides_release();
        if (msg == WM_DPICHANGED) panel_drag_reanchor_after_dpi(hwnd);
    } else {
        panel_reclamp_for_display_change(hwnd);
    }
}

static uint64_t panel_reset_position_for_host(uint64_t host) {
    if (host == 0u || host != g_active_host) return 0u;
    if (g_placement_headless) {
        return panel_placement_reset() ? 1u : 0u;
    }
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || !IsWindow(hwnd)) return 0u;
    bool cleared = panel_placement_reset();
    panel_position_on_active_monitor(host, hwnd, NULL);
    return cleared ? 1u : 0u;
}

// Hand the current left-button press to DefWindowProc's native caption move loop,
// preserving native movement, mixed-DPI WM_DPICHANGED handling, and Escape cancellation.
static uint64_t panel_start_native_drag(uint64_t host) {
    if (host == 0u || host != g_active_host || g_placement_headless) return 0u;
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return 0u;
    if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) return 0u;
    if (g_drag.active && g_drag.cancelled) {
        panel_drag_abort();
    }
    if (g_drag.active) return 0u;
    POINT pt;
    if (!GetCursorPos(&pt)) return 0u;
    RECT wr = { 0 };
    if (!GetWindowRect(hwnd, &wr)) return 0u;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) return 0u;
    if (hwnd != g_panel_hwnd) {
        (void)SendMessageW(hwnd, WM_NCLBUTTONDOWN, (WPARAM)HTCAPTION, MAKELPARAM(pt.x, pt.y));
        return 1u;
    }
    // Seed the drag state from the exact press point before DefWindowProc's drag
    // threshold consumes the first few pixels.
    g_drag = sb_win_drag_begin(
        sb_win_rect_from_win(wr),
        (SbWinPoint){ (int32_t)pt.x, (int32_t)pt.y },
        (double)panel_window_scale(hwnd));
    g_drag_armed = true;
    g_drag_from_pointer = true;
    panel_drag_install_hook();
    (void)SendMessageW(hwnd, WM_NCLBUTTONDOWN, (WPARAM)HTCAPTION, MAKELPARAM(pt.x, pt.y));
    // If the user clicked and released without crossing Windows' drag threshold,
    // WM_EXITSIZEMOVE never fires; always clean up state, hook, and guides here.
    if (panel_placement_is_active_hwnd(hwnd)) panel_drag_on_exit(hwnd);
    panel_drag_abort();
    return 1u;
}
