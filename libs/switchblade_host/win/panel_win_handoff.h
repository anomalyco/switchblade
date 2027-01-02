// Included by panel_win.c: detached-sibling focus handoff tracking and pre-hide foreground
// snapshot, keeping panel_win.c under the 800-line budget.

static HWND g_pre_hide_fg = NULL;
static bool g_panel_hiding = false;
static bool g_panel_saw_fg = false;
static bool g_sibling_handoff = false;

static void panel_handoff_reset(void) {
    g_pre_hide_fg = NULL;
    g_panel_hiding = false;
    g_panel_saw_fg = false;
    g_sibling_handoff = false;
}

static void panel_handoff_on_show(HWND hwnd, bool was_hidden) {
    panel_handoff_reset();
    if (!was_hidden && hwnd && GetForegroundWindow() == hwnd) {
        g_panel_saw_fg = true;
    }
}

// Invoked by libs/ui/win/shell_win.c when an activating standard (non-panel, non-overlay) window
// is shown via blood_ui_set_visible(1). Must not re-enter shell_win.c (caller holds a borrow).
void blood_win_on_standard_window_shown(uint64_t host) {
    if (host == 0u || g_active_host == 0u || host == g_active_host) return;
    if (g_panel_hwnd && IsWindow(g_panel_hwnd) && IsWindowVisible(g_panel_hwnd)) {
        g_sibling_handoff = true;
    }
}

static void panel_handoff_on_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (hwnd != g_panel_hwnd) return;
    if (msg == WM_SHOWWINDOW && lp == 0) {
        if (wp == FALSE && !g_panel_hiding) {
            // Snapshot foreground before ShowWindow(SW_HIDE) can auto-activate a visible topmost
            // detached sibling sitting above the original summon target.
            g_pre_hide_fg = GetForegroundWindow();
            g_panel_hiding = true;
        } else if (wp != FALSE) {
            g_pre_hide_fg = NULL;
            g_panel_hiding = false;
        }
    } else if (msg == WM_ACTIVATE) {
        if (LOWORD(wp) != WA_INACTIVE) {
            if (GetForegroundWindow() == hwnd) {
                g_panel_saw_fg = true;
                g_sibling_handoff = false;
            }
        } else if (!g_panel_hiding && g_panel_saw_fg &&
                   window_is_detached_sibling((HWND)lp, hwnd)) {
            // The panel already held foreground and focus moved to a detached sibling; do not
            // steal focus back even if the panel was originally summoned over that sibling.
            g_sibling_handoff = true;
        }
    } else if (msg == WM_ACTIVATEAPP && wp != FALSE && GetForegroundWindow() == hwnd) {
        g_panel_saw_fg = true;
        g_sibling_handoff = false;
    }
}
