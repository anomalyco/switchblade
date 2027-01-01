// Included by panel_win_placement.h: thin, unowned, layered, click-through,
// non-activating dashed alignment guide strip windows for Windows launcher dragging (#2216).
#pragma once

#include "panel_guide_win_core.h"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011u
#endif

#define SB_WIN_GUIDE_CLASS L"SwitchbladeDragSnapGuide"
#define SB_WIN_GUIDE_MAX_SPAN 16384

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

static bool            g_guide_class_ready = false;
static SbWinGuideStrip g_guide_x = { 0 }; // vertical line for horizontal-center snap
static SbWinGuideStrip g_guide_y = { 0 }; // horizontal line for vertical snap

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

static void panel_guides_shutdown(void) {
    panel_guides_release();
    if (g_guide_class_ready &&
        UnregisterClassW(SB_WIN_GUIDE_CLASS, GetModuleHandleW(NULL))) {
        g_guide_class_ready = false;
    }
}

static void panel_guide_strip_update(SbWinGuideStrip *s, HWND panel, bool panel_topmost,
                                     bool show, bool vertical, double guide_coord,
                                     SbWinRect work, double band_lo, double band_hi,
                                     double dpi_scale) {
    if (!s) return;
    if (g_placement_headless || !panel || !IsWindow(panel) || !IsWindowVisible(panel)) {
        panel_guide_strip_destroy(s);
        return;
    }
    if (!show) {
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
    if (g_placement_headless || !panel || !IsWindow(panel) || !IsWindowVisible(panel)) {
        panel_guides_release();
        return;
    }
    if (!res || (!res->show_x && !res->show_y)) {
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
