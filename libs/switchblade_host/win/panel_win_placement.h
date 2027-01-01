// Included by panel_win.c: Win32 glue for launcher placement, native WM_MOVING drag
// snapping, layered dashed alignment guides, and atomic placement persistence (#2216).
// Keeps panel_win.c under the 800-line cap while sharing its UI-thread subclass and DPI helpers.
#pragma once

#include "panel_guide_win_core.h"
#include "panel_placement_store_win.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011u
#endif

#define SB_WIN_GUIDE_CLASS L"SwitchbladeDragSnapGuide"
#define SB_WIN_GUIDE_MAX_SPAN 16384
#define SB_WIN_MAX_MONITORS 32u

typedef struct {
    HWND      hwnd;
    bool      visible;
    bool      topmost;
    SbWinRect last_rect;
    double    last_center;
    double    last_band_lo;
    double    last_band_hi;
    double    last_scale;
} SbWinGuideStrip;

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

static bool                g_guide_class_ready = false;
static SbWinGuideStrip     g_guide_x = { 0 }; // vertical line for horizontal-center snap
static SbWinGuideStrip     g_guide_y = { 0 }; // horizontal line for vertical snap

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

// --- Thin layered, click-through, non-activating dashed alignment guide strips ---

static LRESULT CALLBACK panel_guide_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool panel_guide_ensure_class(void) {
    if (g_guide_class_ready) return true;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = panel_guide_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = SB_WIN_GUIDE_CLASS;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    g_guide_class_ready = true;
    return true;
}

static void panel_guide_strip_hide(SbWinGuideStrip *s) {
    if (!s) return;
    if (s->hwnd && s->visible && IsWindow(s->hwnd)) {
        (void)ShowWindow(s->hwnd, SW_HIDE);
    }
    s->visible = false;
}

static void panel_guide_strip_destroy(SbWinGuideStrip *s) {
    if (!s) return;
    HWND h = s->hwnd;
    *s = (SbWinGuideStrip){ 0 };
    if (h && IsWindow(h)) (void)DestroyWindow(h);
}

static void panel_guides_release(void) {
    panel_guide_strip_destroy(&g_guide_x);
    panel_guide_strip_destroy(&g_guide_y);
}

static void panel_guide_strip_update(SbWinGuideStrip *s, HWND panel, bool panel_topmost,
                                     bool show, bool vertical, double guide_coord,
                                     SbWinRect work, double band_lo, double band_hi,
                                     double dpi_scale) {
    if (!s) return;
    if (!show || g_placement_headless || !panel || !IsWindow(panel) || !IsWindowVisible(panel)) {
        panel_guide_strip_hide(s);
        return;
    }
    SbWinRect rc = { 0 };
    double local_center = 0.0;
    if (!sb_win_guide_strip_rect(vertical, guide_coord, work, dpi_scale, &rc, &local_center)) {
        panel_guide_strip_hide(s);
        return;
    }
    int32_t w = rc.right - rc.left;
    int32_t h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || w > SB_WIN_GUIDE_MAX_SPAN || h > SB_WIN_GUIDE_MAX_SPAN) {
        panel_guide_strip_hide(s);
        return;
    }

    if (!s->hwnd || !IsWindow(s->hwnd)) {
        *s = (SbWinGuideStrip){ 0 };
        if (!panel_guide_ensure_class()) return;
        DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        if (panel_topmost) ex |= WS_EX_TOPMOST;
        // Unowned popup: an owned window is always stacked above its owner in Win32,
        // whereas alignment guides must sit directly behind the launcher panel.
        HWND hwin = CreateWindowExW(ex, SB_WIN_GUIDE_CLASS, L"", WS_POPUP,
                                    rc.left, rc.top, w, h,
                                    NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!hwin) return;
        (void)SetWindowDisplayAffinity(hwin, WDA_EXCLUDEFROMCAPTURE);
        s->hwnd = hwin;
        s->topmost = panel_topmost;
    }

    bool rect_changed = !sb_win_rect_eq(s->last_rect, rc);
    bool paint_dirty = !s->visible || rect_changed ||
                       fabs(s->last_center - local_center) > 0.01 ||
                       fabs(s->last_band_lo - band_lo) > 0.5 ||
                       fabs(s->last_band_hi - band_hi) > 0.5 ||
                       fabs(s->last_scale - dpi_scale) > 0.001;

    if (paint_dirty) {
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void *bits = NULL;
        HDC memdc = CreateCompatibleDC(NULL);
        HBITMAP bmp = memdc ? CreateDIBSection(memdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0u) : NULL;
        if (!memdc || !bmp || !bits) {
            if (bmp) DeleteObject(bmp);
            if (memdc) DeleteDC(memdc);
            panel_guide_strip_hide(s);
            return;
        }
        sb_win_guide_render_strip((uint8_t *)bits, w, h, vertical,
                                  local_center, band_lo, band_hi, dpi_scale);
        HGDIOBJ old_bmp = SelectObject(memdc, bmp);
        POINT dst_pt = { rc.left, rc.top };
        SIZE dst_sz = { w, h };
        POINT src_pt = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0u, 255u, AC_SRC_ALPHA };
        BOOL ok = UpdateLayeredWindow(s->hwnd, NULL, &dst_pt, &dst_sz, memdc, &src_pt,
                                      0, &bf, ULW_ALPHA);
        if (old_bmp) (void)SelectObject(memdc, old_bmp);
        DeleteObject(bmp);
        DeleteDC(memdc);
        if (!ok) {
            panel_guide_strip_hide(s);
            return;
        }
        s->last_rect = rc;
        s->last_center = local_center;
        s->last_band_lo = band_lo;
        s->last_band_hi = band_hi;
        s->last_scale = dpi_scale;
    }

    bool band_changed = (s->topmost != panel_topmost);
    if (band_changed) {
        (void)SetWindowPos(s->hwnd, panel_topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                           0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        s->topmost = panel_topmost;
    }
    if (!s->visible || band_changed || rect_changed) {
        // Place directly behind `panel` within the same topmost/normal z-order band.
        UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        if (!s->visible) flags |= SWP_SHOWWINDOW;
        (void)SetWindowPos(s->hwnd, panel, 0, 0, 0, 0, flags);
        s->visible = true;
    }
}

static void panel_guides_update(HWND panel, SbWinRect work, SbWinRect panel_rect,
                                const SbWinDragResult *res, double dpi_scale) {
    if (!res || g_placement_headless || !panel || (!res->show_x && !res->show_y)) {
        panel_guide_strip_hide(&g_guide_x);
        panel_guide_strip_hide(&g_guide_y);
        return;
    }
    bool topmost = panel_is_topmost(panel);
    double y_lo = (double)(panel_rect.top - work.top);
    double y_hi = (double)(panel_rect.bottom - work.top);
    double x_lo = (double)(panel_rect.left - work.left);
    double x_hi = (double)(panel_rect.right - work.left);
    panel_guide_strip_update(&g_guide_x, panel, topmost, res->show_x, true,
                             res->guide_x, work, y_lo, y_hi, dpi_scale);
    panel_guide_strip_update(&g_guide_y, panel, topmost, res->show_y, false,
                             res->guide_y, work, x_lo, x_hi, dpi_scale);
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
    panel_guides_release();
}

// Thread-local WH_MSGFILTER sees VK_ESCAPE inside DefWindowProc's modal SC_MOVE loop
// before user32 consumes it and restores the window to its starting position.
static LRESULT CALLBACK panel_drag_msg_filter(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && lp != 0 && g_drag.active) {
        const MSG *m = (const MSG *)lp;
        if ((m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) &&
            m->wParam == VK_ESCAPE) {
            panel_drag_cancel();
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static void panel_drag_install_hook(void) {
    if (g_drag_msg_hook) return;
    g_drag_msg_hook = SetWindowsHookExW(WH_MSGFILTER, panel_drag_msg_filter,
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
    panel_drag_cancel();
    panel_drag_unhook();
    g_drag = (SbWinDragState){ 0 };
    g_drag_from_pointer = false;
    g_saved_placement = (SbWinSavedPlacement){ 0 };
    g_placement_loaded = false;
    g_placement_headless = headless;
    g_placement_applying = false;
    g_panel_h_pt = 460u;
    (void)sb_win_placement_store_resolve_path(
        g_placement_path, sizeof(g_placement_path) / sizeof(g_placement_path[0]), headless);
}

static void panel_placement_shutdown(void) {
    panel_drag_cancel();
    panel_drag_unhook();
    g_drag = (SbWinDragState){ 0 };
    g_drag_from_pointer = false;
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

static void panel_placement_reset(void) {
    panel_drag_cancel();
    sb_win_placement_store_reset(&g_saved_placement, &g_placement_loaded, g_placement_path);
}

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
    if (g_saved_placement.valid || panel_is_topmost(hwnd)) {
        panel_apply_rect_on_monitor(g_active_host, hwnd, mon);
        return;
    }
    // Non-topmost (e.g. onboarding) without saved placement: only keep the drag handle reachable.
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    RECT wr = { 0 };
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(hwnd, &wr)) return;
    SbWinRect cur = sb_win_rect_from_win(wr);
    SbWinRect clamped = sb_win_clamp_drag_handle(
        cur, sb_win_rect_from_win(mi.rcWork), (double)panel_window_scale(hwnd), true);
    if (!sb_win_rect_eq(cur, clamped)) {
        (void)SetWindowPos(hwnd, NULL, clamped.left, clamped.top, 0, 0,
                           SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// Re-position a visible panel horizontally when a size-only SetWindowPos (such as
// blood_ui_set_ui_scale's SWP_NOMOVE resize) changes its width. Preserves saved
// placement (or re-centers in rcWork by default) without a one-frame jump.
static void panel_recenter_on_width_change(HWND hwnd, WINDOWPOS *pos) {
    if (!hwnd || !pos || !IsWindowVisible(hwnd) || g_drag.active) return;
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
    SbWinPoint pt = sb_win_placement_on_width_change(
        sb_win_rect_from_win(mi.rcMonitor), sb_win_rect_from_win(mi.rcWork),
        sb_win_rect_from_win(wr), (int32_t)pos->cx, (int32_t)pos->cy, (double)sc,
        g_saved_placement.valid ? &g_saved_placement : NULL);
    pos->x = pt.x;
    pos->y = pt.y;
    pos->flags &= ~SWP_NOMOVE;
}

static void panel_drag_on_enter(HWND hwnd) {
    if (g_placement_headless || !hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return;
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
    if (!g_drag.active) panel_drag_on_enter(hwnd);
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
        : sb_win_rect_from_win(*prc);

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
        panel_guides_update(hwnd, work_rc, res.rect, NULL, mon_sc);
        return false;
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
    SbWinRect clamped = sb_win_clamp_drag_handle(final_rc, work_rc, mon_sc, true);
    if (!sb_win_rect_eq(clamped, final_rc)) {
        (void)SetWindowPos(hwnd, NULL, clamped.left, clamped.top, 0, 0,
                           SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        final_rc = clamped;
    }
    if (!commit) return;

    bool snap_x = st.snapped_x;
    uint8_t snap_y = st.snapped_y;
    sb_win_drag_reconcile_snap(final_rc, mon_rc, work_rc, mon_sc, &snap_x, &snap_y);
    panel_placement_save(final_rc, work_rc, mon_sc, snap_x, snap_y);
}

// Handle drag/guide/placement messages before chaining to shell_win.c's WNDPROC.
// Returns true and sets *out_res when the message is completely handled.
static bool panel_placement_pre_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                        LRESULT *out_res) {
    switch (msg) {
        case WM_ENTERSIZEMOVE:
            panel_drag_on_enter(hwnd);
            return false;
        case WM_MOVING:
            if (lp != 0 && panel_drag_on_moving(hwnd, (RECT *)lp)) {
                if (out_res) *out_res = TRUE;
                return true;
            }
            return false;
        case WM_EXITSIZEMOVE:
            panel_drag_on_exit(hwnd);
            return false;
        case WM_CANCELMODE:
        case WM_CLOSE:
        case WM_DESTROY:
        case WM_NCDESTROY:
            panel_drag_cancel();
            if (msg == WM_NCDESTROY) panel_drag_unhook();
            return false;
        case WM_SHOWWINDOW:
            if (wp == FALSE) panel_drag_cancel();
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
            if (lp != 0) panel_recenter_on_width_change(hwnd, (WINDOWPOS *)lp);
            return false;
        default:
            return false;
    }
}

// Handle display/work-area/DPI changes after shell_win.c finishes its own update.
static void panel_placement_post_wndproc(HWND hwnd, UINT msg, WPARAM wp) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (msg == WM_DISPLAYCHANGE ||
        (msg == WM_SETTINGCHANGE && wp == SPI_SETWORKAREA) ||
        msg == WM_DPICHANGED) {
        if (g_drag.active) {
            panel_guides_release();
        } else {
            panel_reclamp_for_display_change(hwnd);
        }
    }
}

// Hand the current left-button press to DefWindowProc's native caption move loop,
// preserving native movement, mixed-DPI WM_DPICHANGED handling, and Escape cancellation.
static uint64_t panel_start_native_drag(uint64_t host) {
    if (host == 0u || g_placement_headless) return 0u;
    HWND hwnd = ui_win_hwnd_for_host(host);
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return 0u;
    if ((GetKeyState(VK_LBUTTON) & 0x8000) == 0) return 0u;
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
    panel_drag_on_exit(hwnd);
    return 1u;
}
