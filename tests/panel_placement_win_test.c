// Standalone Windows C23 test for atomic launcher placement persistence, path resolution,
// owner-only DACL creation, reset retry/failure propagation, wrong-host rejection,
// WH_GETMESSAGE Escape handling, deadzone/reentrancy/re-read, and lifecycle cleanup (#2216).
// Runs in a temporary directory and never displays a window on screen.
//
// Compile & run (Windows):
//   clang -std=c23 -O2 -Wall -Wextra -Werror -D_CRT_SECURE_NO_WARNINGS -DWIN32_LEAN_AND_MEAN \
//     -DNOMINMAX -DUNICODE -D_UNICODE -Ilibs/switchblade_host/win -Ilibs/switchblade_host/mac \
//     tests/panel_placement_win_test.c -o .build/panel_placement_win_test.exe \
//     -luser32 -lgdi32 -lshell32 -ladvapi32
#include <windows.h>
#include <sddl.h>
#include <shellapi.h>
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

// Mirror os_win.c's switchblade_win_owner_sd so this test stays standalone while
// exercising the real owner-only protected DACL path (and can simulate failure).
static bool g_fail_owner_sd = false;

PSECURITY_DESCRIPTOR switchblade_win_owner_sd(bool dir) {
    if (g_fail_owner_sd) return NULL;
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return NULL;
    DWORD need = 0u;
    (void)GetTokenInformation(tok, TokenUser, NULL, 0u, &need);
    if (need == 0u) { CloseHandle(tok); return NULL; }
    TOKEN_USER *tu = (TOKEN_USER *)malloc(need);
    if (!tu) { CloseHandle(tok); return NULL; }
    bool ok = GetTokenInformation(tok, TokenUser, tu, need, &need) != FALSE;
    CloseHandle(tok);
    if (!ok) { free(tu); return NULL; }
    LPWSTR sidstr = NULL;
    if (!ConvertSidToStringSidW(tu->User.Sid, &sidstr)) { free(tu); return NULL; }
    wchar_t sddl[768];
    int n = swprintf(sddl, sizeof(sddl) / sizeof(sddl[0]),
                     dir ? L"D:P(A;OICI;FA;;;%ls)" : L"D:P(A;;FA;;;%ls)", sidstr);
    LocalFree(sidstr);
    free(tu);
    if (n <= 0 || (size_t)n >= sizeof(sddl) / sizeof(sddl[0])) return NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) {
        return NULL;
    }
    return sd;
}

// Minimal stubs satisfying panel_win_placement.h without pulling in the full panel host.
static uint64_t g_active_host = 1u;
static HWND g_panel_hwnd = NULL;
static HWND g_other_hwnd = NULL;
static float g_test_ui_scale = 1.0f;
static int g_set_origin_calls = 0;

static void *ui_win_hwnd_for_host(uint64_t host) {
    if (host == 1u) return g_panel_hwnd;
    if (host == 2u) return g_other_hwnd;
    return NULL;
}
static float blood_ui_ui_scale(uint64_t host) { (void)host; return g_test_ui_scale; }
static uint64_t blood_ui_set_panel_origin(uint64_t host, float x, float y) {
    (void)host; (void)x; (void)y;
    g_set_origin_calls++;
    return 0u;
}
static float panel_monitor_scale(HMONITOR mon, float fallback) {
    (void)mon; return fallback > 0.0f ? fallback : 1.0f;
}
static bool window_is_ours(HWND hwnd) { return hwnd != NULL && hwnd == g_panel_hwnd; }
static bool is_shell_desktop_window(HWND hwnd) { (void)hwnd; return false; }

// Intercept a few Win32 calls for panel_win_placement.h so tests stay headless (never
// calling ShowWindow(SW_SHOW) or sleeping) and can inject transient DeleteFileW errors
// and re-entrant WM_DPICHANGED during SetWindowPos.
static bool g_fake_panel_visible = false;
static int g_delete_fail_remaining = 0;
static DWORD g_delete_fail_err = ERROR_SHARING_VIOLATION;
static int g_delete_calls = 0;
static int g_sleep_calls = 0;
static int g_last_hook_id = 0;
static LPARAM g_fake_extra_info = 0;
static bool g_inject_dpi_reentry = false;
static bool g_saw_applying_in_swp = false;
static bool g_override_swp_rect = false;
static RECT g_override_rect = { 0 };
static int g_swp_panel_calls = 0;
static bool g_fake_key_state = true;
static bool g_fake_esc_down = false;
static bool g_fake_lbtn_down = false;

static void test_on_reentrant_dpi(HWND hwnd);

static BOOL test_IsWindowVisible(HWND hwnd) {
    if (hwnd != NULL && hwnd == g_panel_hwnd) return g_fake_panel_visible ? TRUE : FALSE;
    return IsWindowVisible(hwnd);
}
static BOOL test_DeleteFileW(LPCWSTR path) {
    g_delete_calls++;
    if (g_delete_fail_remaining > 0) {
        g_delete_fail_remaining--;
        SetLastError(g_delete_fail_err);
        return FALSE;
    }
    return DeleteFileW(path);
}
static void test_Sleep(DWORD ms) {
    (void)ms;
    g_sleep_calls++;
}
static HHOOK test_SetWindowsHookExW(int id, HOOKPROC fn, HINSTANCE mod, DWORD tid) {
    g_last_hook_id = id;
    return SetWindowsHookExW(id, fn, mod, tid);
}
static LPARAM test_GetMessageExtraInfo(void) {
    return g_fake_extra_info;
}
static SHORT test_GetAsyncKeyState(int vk) {
    if (!g_fake_key_state) return GetAsyncKeyState(vk);
    if (vk == VK_ESCAPE) return g_fake_esc_down ? (SHORT)0x8000 : 0;
    if (vk == VK_LBUTTON || vk == VK_RBUTTON) return g_fake_lbtn_down ? (SHORT)0x8000 : 0;
    return 0;
}
static SHORT test_GetKeyState(int vk) {
    if (!g_fake_key_state) return GetKeyState(vk);
    if (vk == VK_ESCAPE) return g_fake_esc_down ? (SHORT)0x8000 : 0;
    if (vk == VK_LBUTTON || vk == VK_RBUTTON) return g_fake_lbtn_down ? (SHORT)0x8000 : 0;
    return 0;
}
static BOOL test_SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags) {
    // Never reveal a window on screen during headless tests.
    UINT safe_flags = flags & ~(UINT)SWP_SHOWWINDOW;
    if (hwnd != NULL && hwnd == g_panel_hwnd) {
        g_swp_panel_calls++;
        BOOL ok = SetWindowPos(hwnd, after, x, y, cx, cy, safe_flags);
        if (g_override_swp_rect) {
            g_override_swp_rect = false;
            (void)SetWindowPos(hwnd, NULL, g_override_rect.left, g_override_rect.top,
                               g_override_rect.right - g_override_rect.left,
                               g_override_rect.bottom - g_override_rect.top,
                               SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (g_inject_dpi_reentry) {
            g_inject_dpi_reentry = false;
            test_on_reentrant_dpi(hwnd);
        }
        return ok;
    }
    return SetWindowPos(hwnd, after, x, y, cx, cy, safe_flags);
}

#define IsWindowVisible test_IsWindowVisible
#define DeleteFileW test_DeleteFileW
#define Sleep test_Sleep
#define SetWindowsHookExW test_SetWindowsHookExW
#define GetMessageExtraInfo test_GetMessageExtraInfo
#define GetAsyncKeyState test_GetAsyncKeyState
#define GetKeyState test_GetKeyState
#define SetWindowPos test_SetWindowPos
#include "panel_win_placement.h"
#undef IsWindowVisible
#undef DeleteFileW
#undef Sleep
#undef SetWindowsHookExW
#undef GetMessageExtraInfo
#undef GetAsyncKeyState
#undef GetKeyState
#undef SetWindowPos

static void test_on_reentrant_dpi(HWND hwnd) {
    g_saw_applying_in_swp = g_placement_applying;
    panel_placement_post_wndproc(hwnd, WM_DPICHANGED, 0);
}

typedef struct {
    bool    had;
    wchar_t val[SB_WIN_PANEL_PATH_CAP];
} SavedEnv;

static SavedEnv save_env(const wchar_t *name) {
    SavedEnv s = { 0 };
    SetLastError(ERROR_SUCCESS);
    DWORD n = GetEnvironmentVariableW(name, s.val, (DWORD)(sizeof(s.val) / sizeof(s.val[0])));
    if (n > 0u && n < (DWORD)(sizeof(s.val) / sizeof(s.val[0]))) {
        s.had = true;
    } else if (n == 0u && GetLastError() == ERROR_SUCCESS) {
        s.had = true;
        s.val[0] = L'\0';
    }
    return s;
}

static void restore_env(const wchar_t *name, const SavedEnv *s) {
    (void)SetEnvironmentVariableW(name, s->had ? s->val : NULL);
}

static void write_raw(const wchar_t *path, const void *data, DWORD len) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    assert(h != INVALID_HANDLE_VALUE);
    DWORD wrote = 0u;
    if (len > 0u) assert(WriteFile(h, data, len, &wrote, NULL) && wrote == len);
    assert(CloseHandle(h));
}

static HWND create_hidden_panel(bool topmost, int x, int y, int w, int h) {
    static bool registered = false;
    const wchar_t *cls = L"SbPanelPlacementTestWnd";
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = cls;
        assert(RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
        registered = true;
    }
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (topmost ? WS_EX_TOPMOST : 0u);
    HWND hwnd = CreateWindowExW(ex, cls, L"", WS_POPUP, x, y, w, h,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);
    assert(hwnd != NULL);
    return hwnd;
}

static void seed_hidden_guides(HWND *out_gx, HWND *out_gy) {
    assert(panel_guide_ensure_class());
    DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    HWND gx = CreateWindowExW(ex, SB_WIN_GUIDE_CLASS, L"", WS_POPUP, 0, 0, 7, 100,
                              NULL, NULL, GetModuleHandleW(NULL), NULL);
    HWND gy = CreateWindowExW(ex, SB_WIN_GUIDE_CLASS, L"", WS_POPUP, 0, 0, 100, 7,
                              NULL, NULL, GetModuleHandleW(NULL), NULL);
    assert(gx != NULL && gy != NULL);
    g_guide_x = (SbWinGuideStrip){ .hwnd = gx, .visible = false };
    g_guide_y = (SbWinGuideStrip){ .hwnd = gy, .visible = false };
    *out_gx = gx;
    *out_gy = gy;
}

static void assert_guides_destroyed(HWND gx, HWND gy) {
    assert(g_guide_x.hwnd == NULL && !g_guide_x.visible && !IsWindow(gx));
    assert(g_guide_y.hwnd == NULL && !g_guide_y.visible && !IsWindow(gy));
}

static void test_store_persistence_and_reset(const wchar_t *root, const wchar_t *store) {
    SbWinRect sf = { 0, 0, 1440, 900 };
    SbWinSavedPlacement cap = sb_win_placement_capture(
        (SbWinRect){ 345, 422, 1095, 478 }, sf, 1.0, true, SB_WIN_SNAP_Y_HALF, 56.0);
    assert(cap.valid);

    // Fail closed if an owner-only DACL cannot be constructed.
    g_fail_owner_sd = true;
    assert(!sb_win_placement_store_save(store, &cap));
    assert(GetFileAttributesW(store) == INVALID_FILE_ATTRIBUTES);
    g_fail_owner_sd = false;

    // Save creates parent directories atomically and round-trips across a simulated relaunch.
    assert(sb_win_placement_store_save(store, &cap));
    assert(GetFileAttributesW(store) != INVALID_FILE_ATTRIBUTES);

    SbWinSavedPlacement saved = { 0 };
    bool loaded = false;
    SbWinRect out = { 0 };
    assert(sb_win_placement_store_apply(sf, sf, 750, 460, 1.0, 1.0, 1.0,
                                        &saved, &loaded, store, &out));
    assert(loaded && saved.valid && saved.snap_x && saved.snap_y == SB_WIN_SNAP_Y_HALF);
    assert(out.left == 345 && out.top == 422 && out.right == 1095 && out.bottom == 882);

    // Overwrite with custom placement and verify reload.
    SbWinSavedPlacement custom = sb_win_placement_capture(
        (SbWinRect){ 100, 300, 850, 356 }, sf, 1.0, false, SB_WIN_SNAP_Y_NONE, 56.0);
    assert(sb_win_placement_store_save(store, &custom));
    SbWinSavedPlacement reloaded = { 0 };
    assert(sb_win_placement_store_load(store, &reloaded));
    assert(reloaded.valid && !reloaded.snap_x && reloaded.offset_x_pt == 100.0 &&
           reloaded.top_inset_pt == 300.0);

    // Transient DeleteFileW sharing violation retries and succeeds.
    g_delete_calls = 0;
    g_sleep_calls = 0;
    g_delete_fail_remaining = 2;
    g_delete_fail_err = ERROR_SHARING_VIOLATION;
    assert(sb_win_placement_store_reset(&saved, &loaded, store));
    assert(g_delete_calls == 3 && g_sleep_calls == 2);
    assert(!saved.valid && loaded);
    assert(GetFileAttributesW(store) == INVALID_FILE_ATTRIBUTES);
    assert(sb_win_placement_store_clear(store)); // idempotent when absent

    // Persistent transient error exhausts retries (1 + 4 attempts) and returns false.
    assert(sb_win_placement_store_save(store, &cap));
    saved = cap;
    g_delete_calls = 0;
    g_sleep_calls = 0;
    g_delete_fail_remaining = 10;
    g_delete_fail_err = ERROR_LOCK_VIOLATION;
    assert(!sb_win_placement_store_reset(&saved, &loaded, store));
    assert(g_delete_calls == 5 && g_sleep_calls == 4);
    assert(!saved.valid && loaded);
    assert(GetFileAttributesW(store) != INVALID_FILE_ATTRIBUTES);
    g_delete_fail_remaining = 0;

    // Non-transient error fails immediately without retrying.
    g_delete_calls = 0;
    g_sleep_calls = 0;
    g_delete_fail_remaining = 1;
    g_delete_fail_err = ERROR_WRITE_PROTECT;
    assert(!sb_win_placement_store_clear(store));
    assert(g_delete_calls == 1 && g_sleep_calls == 0);
    g_delete_fail_remaining = 0;

    // Real OS sharing lock (opened without FILE_SHARE_DELETE) also propagates failure.
    HANDLE lock = CreateFileW(store, GENERIC_READ, FILE_SHARE_READ, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(lock != INVALID_HANDLE_VALUE);
    assert(!sb_win_placement_store_clear(store));
    assert(CloseHandle(lock));
    assert(sb_win_placement_store_clear(store));

    // Directory at store path is refused cleanly.
    assert(CreateDirectoryW(store, NULL));
    assert(!sb_win_placement_store_clear(store));
    assert(RemoveDirectoryW(store));

    saved = (SbWinSavedPlacement){ 0 };
    loaded = false;
    assert(sb_win_placement_store_apply(sf, sf, 750, 56, 1.0, 1.0, 1.0,
                                        &saved, &loaded, store, &out));
    assert(!saved.valid && out.left == 345 && out.top == 176);

    // Corrupt and oversized files are rejected.
    const char *corrupt = "v1\t1\t2\tnan\t422\t56\n";
    write_raw(store, corrupt, (DWORD)strlen(corrupt));
    assert(!sb_win_placement_store_load(store, &reloaded) && !reloaded.valid);

    char huge[300];
    memset(huge, '0', sizeof(huge));
    write_raw(store, huge, (DWORD)sizeof(huge));
    assert(!sb_win_placement_store_load(store, &reloaded) && !reloaded.valid);

    // Empty path and invalid struct are rejected.
    assert(!sb_win_placement_store_save(L"", &cap));
    assert(!sb_win_placement_store_load(L"", &reloaded));
    assert(!sb_win_placement_store_clear(L""));
    SbWinSavedPlacement nan_p = cap;
    nan_p.offset_x_pt = NAN;
    assert(!sb_win_placement_store_save(store, &nan_p));

    // Path resolution: SWITCHBLADE_HOME, USERPROFILE fallback, and demo/headless guards.
    wchar_t resolved[SB_WIN_PANEL_PATH_CAP];
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HOME", root));
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_DEMO", NULL));
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", NULL));
    assert(sb_win_placement_store_resolve_path(resolved, SB_WIN_PANEL_PATH_CAP, false));
    assert(wcscmp(resolved, store) == 0);

    assert(!sb_win_placement_store_resolve_path(resolved, SB_WIN_PANEL_PATH_CAP, true));
    assert(resolved[0] == L'\0');

    assert(SetEnvironmentVariableW(L"SWITCHBLADE_DEMO", L"1"));
    assert(!sb_win_placement_store_resolve_path(resolved, SB_WIN_PANEL_PATH_CAP, false));
    assert(resolved[0] == L'\0');

    assert(SetEnvironmentVariableW(L"SWITCHBLADE_DEMO", L"0"));
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", L"1"));
    assert(!sb_win_placement_store_resolve_path(resolved, SB_WIN_PANEL_PATH_CAP, false));
    assert(resolved[0] == L'\0');

    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HEADLESS", L"0"));
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HOME", NULL));
    assert(SetEnvironmentVariableW(L"USERPROFILE", root));
    wchar_t want_up[SB_WIN_PANEL_PATH_CAP];
    assert(sb_win_store_join(want_up, SB_WIN_PANEL_PATH_CAP, root,
                             L".local\\share\\switchblade\\panel-placement.tsv"));
    assert(sb_win_placement_store_resolve_path(resolved, SB_WIN_PANEL_PATH_CAP, false));
    assert(wcscmp(resolved, want_up) == 0);
}

static void test_lifecycle_hooks_reset_and_reentrancy(const wchar_t *root, const wchar_t *store) {
    SbWinRect sf = { 0, 0, 1440, 900 };
    SbWinSavedPlacement cap = sb_win_placement_capture(
        (SbWinRect){ 345, 422, 1095, 478 }, sf, 1.0, true, SB_WIN_SNAP_Y_HALF, 56.0);
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HOME", root));
    assert(sb_win_placement_store_save(store, &cap));

    g_active_host = 1u;
    g_panel_hwnd = create_hidden_panel(true, 100, 200, 750, 56);
    g_other_hwnd = create_hidden_panel(true, 50, 50, 400, 200);
    g_fake_panel_visible = true;
    g_fake_esc_down = false;
    g_fake_lbtn_down = false;
    g_test_ui_scale = 1.0f;

    panel_placement_init(false);
    panel_placement_ensure_loaded();
    assert(g_saved_placement.valid && g_saved_placement.snap_x);

    // Wrong/zero host must not reset or drag the active panel or delete its saved file.
    assert(panel_reset_position_for_host(0u) == 0u);
    assert(panel_reset_position_for_host(2u) == 0u);
    assert(panel_start_native_drag(0u) == 0u);
    assert(panel_start_native_drag(2u) == 0u);
    assert(g_saved_placement.valid && GetFileAttributesW(store) != INVALID_FILE_ATTRIBUTES);

    // Reset on the active host propagates DeleteFileW failure (returns 0), then succeeds (returns 1).
    g_delete_fail_remaining = 10;
    g_delete_fail_err = ERROR_ACCESS_DENIED;
    assert(panel_reset_position_for_host(1u) == 0u);
    g_delete_fail_remaining = 0;
    assert(GetFileAttributesW(store) != INVALID_FILE_ATTRIBUTES);
    assert(panel_reset_position_for_host(1u) == 1u);
    assert(GetFileAttributesW(store) == INVALID_FILE_ATTRIBUTES);

    // Restore saved placement for cancellation and lifecycle tests with a real non-null HWND.
    assert(sb_win_placement_store_save(store, &cap));
    panel_placement_init(false);
    panel_placement_ensure_loaded();

    const UINT cancel_msgs[] = {
        WM_CANCELMODE, WM_KILLFOCUS, WM_ACTIVATE, WM_ACTIVATEAPP, WM_CLOSE,
    };
    for (size_t i = 0u; i < sizeof(cancel_msgs) / sizeof(cancel_msgs[0]); i++) {
        HWND gx = NULL, gy = NULL;
        seed_hidden_guides(&gx, &gy);
        g_drag = sb_win_drag_begin((SbWinRect){ 345, 422, 1095, 478 }, (SbWinPoint){ 500, 440 }, 1.0);
        panel_drag_install_hook();
        assert(g_last_hook_id == WH_GETMESSAGE && g_drag_msg_hook != NULL);
        (void)sb_win_drag_step(&g_drag, (SbWinPoint){ 250, 200 }, 750, 56, 1.0, sf, sf, 1.0, false);
        assert(g_drag.moved && !g_drag.cancelled);
        LRESULT lr = 0;
        (void)panel_placement_pre_wndproc(g_panel_hwnd, cancel_msgs[i], 0, 0, &lr);
        assert(g_drag.cancelled && g_drag_msg_hook == NULL);
        assert_guides_destroyed(gx, gy);
        panel_drag_on_exit(g_panel_hwnd);
        assert(!g_drag.active);
        SbWinSavedPlacement reloaded = { 0 };
        assert(sb_win_placement_store_load(store, &reloaded));
        assert(reloaded.valid && reloaded.snap_x && reloaded.snap_y == SB_WIN_SNAP_Y_HALF);
    }

    // Hide/destroy messages (including SWP_HIDEWINDOW) fully abort drag state, unhook, and
    // destroy BOTH guide strips without waiting for WM_EXITSIZEMOVE.
    const UINT abort_msgs[] = {
        WM_SHOWWINDOW, WM_DESTROY, WM_NCDESTROY, WM_WINDOWPOSCHANGING, WM_WINDOWPOSCHANGED,
    };
    for (size_t i = 0u; i < sizeof(abort_msgs) / sizeof(abort_msgs[0]); i++) {
        HWND gx = NULL, gy = NULL;
        seed_hidden_guides(&gx, &gy);
        g_drag = sb_win_drag_begin((SbWinRect){ 345, 422, 1095, 478 }, (SbWinPoint){ 500, 440 }, 1.0);
        g_drag_from_pointer = true;
        panel_drag_install_hook();
        assert(g_drag_msg_hook != NULL);
        WINDOWPOS hide_pos = { .hwnd = g_panel_hwnd, .flags = SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE };
        LPARAM lp = (abort_msgs[i] == WM_WINDOWPOSCHANGING || abort_msgs[i] == WM_WINDOWPOSCHANGED)
            ? (LPARAM)&hide_pos : 0;
        LRESULT lr = 0;
        (void)panel_placement_pre_wndproc(g_panel_hwnd, abort_msgs[i], 0, lp, &lr);
        assert(!g_drag.active && !g_drag_from_pointer && g_drag_msg_hook == NULL);
        assert_guides_destroyed(gx, gy);
        // A stray WM_MOVING after abort must not resurrect a drag or create guides.
        RECT mv = { 120, 220, 870, 276 };
        assert(!panel_drag_on_moving(g_panel_hwnd, &mv));
        assert(!g_drag.active && g_guide_x.hwnd == NULL && g_guide_y.hwnd == NULL);
    }

    // WH_GETMESSAGE hook: ignores non-HC_ACTION, PM_NOREMOVE peeks, non-Escape, and untagged
    // key-up; matches (wp & PM_REMOVE) != 0 (including PM_REMOVE | PM_NOYIELD); neutralizes
    // injected dismiss Escape (down/up, sys/non-sys) to WM_NULL without cancelling; and
    // cancels on real Escape key-down, unhooking and destroying both guides.
    {
        HWND gx = NULL, gy = NULL;
        seed_hidden_guides(&gx, &gy);
        g_drag = sb_win_drag_begin((SbWinRect){ 345, 422, 1095, 478 }, (SbWinPoint){ 500, 440 }, 1.0);
        panel_drag_install_hook();
        assert(g_last_hook_id == WH_GETMESSAGE && g_drag_msg_hook != NULL);

        MSG esc = { .hwnd = g_panel_hwnd, .message = WM_KEYDOWN, .wParam = VK_ESCAPE, .lParam = 1 };
        g_fake_extra_info = 0;
        (void)panel_drag_get_msg_hook(-1, PM_REMOVE | PM_NOYIELD, (LPARAM)&esc);
        assert(!g_drag.cancelled && esc.message == WM_KEYDOWN);
        (void)panel_drag_get_msg_hook(HC_ACTION, PM_NOREMOVE | PM_NOYIELD, (LPARAM)&esc);
        assert(!g_drag.cancelled && esc.message == WM_KEYDOWN);
        esc.wParam = 'A';
        (void)panel_drag_get_msg_hook(HC_ACTION, PM_REMOVE | PM_NOYIELD, (LPARAM)&esc);
        assert(!g_drag.cancelled && esc.message == WM_KEYDOWN);
        esc.message = WM_KEYUP;
        esc.wParam = VK_ESCAPE;
        (void)panel_drag_get_msg_hook(HC_ACTION, PM_REMOVE | PM_NOYIELD, (LPARAM)&esc);
        assert(!g_drag.cancelled && esc.message == WM_KEYUP);

        const UINT esc_msgs[] = { WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP };
        g_fake_extra_info = (LPARAM)SB_PANEL_ESC_INJECT_TAG;
        for (size_t i = 0u; i < sizeof(esc_msgs) / sizeof(esc_msgs[0]); i++) {
            MSG tagged = { .hwnd = g_panel_hwnd, .message = esc_msgs[i], .wParam = VK_ESCAPE, .lParam = 1 };
            (void)panel_drag_get_msg_hook(HC_ACTION, PM_REMOVE | PM_NOYIELD, (LPARAM)&tagged);
            assert(!g_drag.cancelled && g_drag_msg_hook != NULL);
            assert(tagged.message == WM_NULL && tagged.wParam == 0 && tagged.lParam == 0);
        }

        // Exercise the installed hook via PostMessageW/PeekMessageW:
        // tagged injected Escape stays intact on PM_NOREMOVE and becomes WM_NULL on removal.
        MSG got = { 0 };
        assert(PostMessageW(g_panel_hwnd, WM_KEYDOWN, VK_ESCAPE, 1));
        assert(PeekMessageW(&got, g_panel_hwnd, WM_KEYDOWN, WM_KEYDOWN, PM_NOREMOVE));
        assert(got.message == WM_KEYDOWN && got.wParam == VK_ESCAPE && !g_drag.cancelled);
        memset(&got, 0, sizeof(got));
        assert(PeekMessageW(&got, g_panel_hwnd, WM_KEYDOWN, WM_KEYDOWN, PM_REMOVE | PM_NOYIELD));
        assert(got.message == WM_NULL && got.wParam == 0 && got.lParam == 0);
        assert(!g_drag.cancelled && g_drag_msg_hook != NULL);

        // Real Escape is ignored on PM_NOREMOVE, then cancels on PM_REMOVE | PM_NOYIELD
        // while keeping WM_KEYDOWN intact for DefWindowProc's SC_MOVE loop.
        g_fake_extra_info = 0;
        assert(PostMessageW(g_panel_hwnd, WM_KEYDOWN, VK_ESCAPE, 1));
        memset(&got, 0, sizeof(got));
        assert(PeekMessageW(&got, g_panel_hwnd, WM_KEYDOWN, WM_KEYDOWN, PM_NOREMOVE));
        assert(got.message == WM_KEYDOWN && !g_drag.cancelled && g_drag_msg_hook != NULL);
        memset(&got, 0, sizeof(got));
        assert(PeekMessageW(&got, g_panel_hwnd, WM_KEYDOWN, WM_KEYDOWN, PM_REMOVE | PM_NOYIELD));
        assert(got.message == WM_KEYDOWN && got.wParam == VK_ESCAPE);
        assert(g_drag.cancelled && g_drag_msg_hook == NULL);
        assert_guides_destroyed(gx, gy);
        panel_drag_abort();
    }

    // WM_MOVING honors the 2 pt deadzone by holding *prc at anchor_frame and returning true.
    {
        (void)SetWindowPos(g_panel_hwnd, NULL, 100, 100, 750, 56, SWP_NOZORDER | SWP_NOACTIVATE);
        g_drag = sb_win_drag_begin((SbWinRect){ 100, 100, 850, 156 }, (SbWinPoint){ 100, 100 }, 1.0);
        g_drag_from_pointer = false;
        RECT mv = { 101, 100, 851, 156 };
        assert(panel_drag_on_moving(g_panel_hwnd, &mv));
        assert(!g_drag.moved && mv.left == 100 && mv.top == 100);
        panel_drag_abort();
    }

    // WM_DPICHANGED during an active drag releases both guides and re-anchors to the
    // new window rect without overwriting start_frame or last_applied_rect (so a native
    // revert back to start_frame across a DPI seam does not overwrite saved placement).
    {
        HWND gx = NULL, gy = NULL;
        seed_hidden_guides(&gx, &gy);
        (void)SetWindowPos(g_panel_hwnd, NULL, 120, 140, 900, 68, SWP_NOZORDER | SWP_NOACTIVATE);
        g_drag = sb_win_drag_begin((SbWinRect){ 100, 100, 850, 156 }, (SbWinPoint){ 200, 120 }, 1.0);
        g_drag.moved = true;
        g_drag.snapped_x = true;
        g_drag.has_last_rect = true;
        g_drag.last_applied_rect = (SbWinRect){ 300, 200, 1050, 256 };
        g_drag_from_pointer = false;
        panel_placement_post_wndproc(g_panel_hwnd, WM_DPICHANGED, 0);
        assert_guides_destroyed(gx, gy);
        assert(!g_drag.snapped_x);
        assert(g_drag.start_frame.left == 100 && g_drag.anchor_frame.left == 120 &&
               g_drag.anchor_frame.right == 1020 && g_drag.last_applied_rect.left == 300);
        (void)SetWindowPos(g_panel_hwnd, NULL, 100, 100, 750, 56, SWP_NOZORDER | SWP_NOACTIVATE);
        panel_placement_post_wndproc(g_panel_hwnd, WM_DPICHANGED, 0);
        assert(g_drag.last_applied_rect.left == 300);
        panel_drag_on_exit(g_panel_hwnd);
        SbWinSavedPlacement reloaded = { 0 };
        assert(sb_win_placement_store_load(store, &reloaded));
        assert(reloaded.valid && reloaded.snap_x && reloaded.snap_y == SB_WIN_SNAP_Y_HALF);
    }

    // Placement pre/post wndproc ignore detached (0) or mismatched (2) active hosts, and
    // ignore unrelated HWNDs, while still allowing teardown cleanup on g_panel_hwnd.
    {
        const uint64_t inactive_hosts[] = { 0u, 2u };
        for (size_t i = 0u; i < sizeof(inactive_hosts) / sizeof(inactive_hosts[0]); i++) {
            g_active_host = inactive_hosts[i];
            LRESULT lr = 0;
            assert(!panel_placement_pre_wndproc(g_panel_hwnd, WM_ENTERSIZEMOVE, 0, 0, &lr));
            assert(!g_drag.active && g_drag_msg_hook == NULL);
            WINDOWPOS wp_sz = { .hwnd = g_panel_hwnd, .x = 7, .y = 9, .cx = 900, .cy = 67,
                                .flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE };
            assert(!panel_placement_pre_wndproc(g_panel_hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&wp_sz, &lr));
            assert((wp_sz.flags & SWP_NOMOVE) != 0u && wp_sz.x == 7 && wp_sz.y == 9);
            g_set_origin_calls = 0;
            g_swp_panel_calls = 0;
            panel_placement_post_wndproc(g_panel_hwnd, WM_DISPLAYCHANGE, 0);
            assert(g_set_origin_calls == 0 && g_swp_panel_calls == 0);
            // Stale drag on WM_EXITSIZEMOVE aborts without saving; WM_DESTROY frees both guides.
            g_drag = sb_win_drag_begin((SbWinRect){ 10, 10, 760, 66 }, (SbWinPoint){ 20, 20 }, 1.0);
            g_drag.moved = true;
            assert(!panel_placement_pre_wndproc(g_panel_hwnd, WM_EXITSIZEMOVE, 0, 0, &lr));
            assert(!g_drag.active);
            HWND gx = NULL, gy = NULL;
            seed_hidden_guides(&gx, &gy);
            assert(!panel_placement_pre_wndproc(g_panel_hwnd, WM_DESTROY, 0, 0, &lr));
            assert_guides_destroyed(gx, gy);
            SbWinSavedPlacement reloaded = { 0 };
            assert(sb_win_placement_store_load(store, &reloaded));
            assert(reloaded.valid && reloaded.snap_x && reloaded.snap_y == SB_WIN_SNAP_Y_HALF);
        }
        g_active_host = 1u;
        g_drag = sb_win_drag_begin((SbWinRect){ 100, 100, 850, 156 }, (SbWinPoint){ 120, 120 }, 1.0);
        LRESULT lr = 0;
        assert(!panel_placement_pre_wndproc(g_other_hwnd, WM_CANCELMODE, 0, 0, &lr));
        assert(g_drag.active && !g_drag.cancelled);
        panel_drag_abort();
    }

    // Drop clamp guards SetWindowPos against re-entrant WM_DPICHANGED and re-reads the
    // actual post-SetWindowPos rect before saving.
    {
        HMONITOR mon = MonitorFromWindow(g_panel_hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        assert(mon != NULL && GetMonitorInfoW(mon, &mi));
        double sc = (double)panel_window_scale(g_panel_hwnd);
        int start_x = (int)mi.rcWork.left + 100;
        int start_y = (int)mi.rcWork.top + 100;
        // Place panel 20 px above rcWork.top so clamping triggers while the 56 px
        // window's midpoint stays inside `mi` (avoiding a monitor stacked above).
        int off_y = (int)mi.rcWork.top - 20;
        (void)SetWindowPos(g_panel_hwnd, NULL, start_x, off_y, 750, 56, SWP_NOZORDER | SWP_NOACTIVATE);
        g_drag = sb_win_drag_begin(
            (SbWinRect){ start_x, start_y, start_x + 750, start_y + 56 },
            (SbWinPoint){ start_x + 100, start_y + 20 }, sc);
        g_drag.moved = true;
        g_drag.has_last_rect = true;
        g_drag.last_applied_rect = (SbWinRect){ start_x, off_y, start_x + 750, off_y + 56 };
        g_panel_h_pt = 56u;

        // Simulate WM_DPICHANGED shifting the window to a distinct in-bounds rect during SetWindowPos.
        int actual_x = (int)mi.rcWork.left + 40;
        int actual_y = (int)mi.rcWork.top + 24;
        g_override_rect = (RECT){ actual_x, actual_y, actual_x + 750, actual_y + 56 };
        g_override_swp_rect = true;
        g_inject_dpi_reentry = true;
        g_saw_applying_in_swp = false;
        g_set_origin_calls = 0;
        g_swp_panel_calls = 0;

        panel_drag_on_exit(g_panel_hwnd);
        assert(g_saw_applying_in_swp && !g_placement_applying);
        assert(g_set_origin_calls == 0); // re-entrant WM_DPICHANGED did not reapply old placement
        assert(g_swp_panel_calls == 1);
        SbWinSavedPlacement saved_drop = { 0 };
        assert(sb_win_placement_store_load(store, &saved_drop));
        assert(fabs(saved_drop.offset_x_pt - 40.0 / sc) < 0.02);
        assert(fabs(saved_drop.top_inset_pt - 24.0 / sc) < 0.02);
    }

    // UI-scale width change via WM_WINDOWPOSCHANGING re-resolves both saved axes for
    // topmost panels (including reserving scaled 460 pt) and ignores saved placement
    // for non-topmost onboarding panels.
    {
        HMONITOR mon = MonitorFromWindow(g_panel_hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        assert(mon != NULL && GetMonitorInfoW(mon, &mi));
        SbWinRect mon_rc = sb_win_rect_from_win(mi.rcMonitor);
        SbWinRect work_rc = sb_win_rect_from_win(mi.rcWork);
        double sc = (double)panel_window_scale(g_panel_hwnd);
        int w1 = sb_win_round_i32(750.0 * sc);
        int h1 = sb_win_round_i32(56.0 * sc);
        int w2 = sb_win_round_i32(750.0 * 1.25 * sc);
        int h2 = sb_win_round_i32(56.0 * 1.25 * sc);
        (void)SetWindowPos(g_panel_hwnd, NULL, (int)mi.rcWork.left + 10, (int)mi.rcWork.top + 10,
                           w1, h1, SWP_NOZORDER | SWP_NOACTIVATE);
        g_saved_placement = cap;
        g_placement_loaded = true;
        g_test_ui_scale = 1.25f;
        WINDOWPOS wp_sz = {
            .hwnd = g_panel_hwnd, .x = 0, .y = 0, .cx = w2, .cy = h2,
            .flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
        };
        LRESULT lr = 0;
        (void)panel_placement_pre_wndproc(g_panel_hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&wp_sz, &lr);
        SbWinRect want = { 0 };
        assert(sb_win_placement_resolve(mon_rc, work_rc, w2, h2, sc, sc, 1.25, &cap, &want));
        assert((wp_sz.flags & SWP_NOMOVE) == 0u);
        assert(wp_sz.x == want.left && wp_sz.y == want.top);
        g_test_ui_scale = 1.0f;
    }

    // Non-topmost (onboarding) display-change reclamp guards SetWindowPos against
    // WM_DPICHANGED reentrancy and ignores prior saved placement.
    {
        DestroyWindow(g_panel_hwnd);
        g_panel_hwnd = create_hidden_panel(false, 0, 0, 750, 56);
        HMONITOR mon = MonitorFromWindow(g_panel_hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        assert(mon != NULL && GetMonitorInfoW(mon, &mi));
        (void)SetWindowPos(g_panel_hwnd, NULL, (int)mi.rcWork.left + 12, (int)mi.rcWork.top - 20,
                           750, 56, SWP_NOZORDER | SWP_NOACTIVATE);
        g_inject_dpi_reentry = true;
        g_saw_applying_in_swp = false;
        g_set_origin_calls = 0;
        g_swp_panel_calls = 0;
        panel_placement_post_wndproc(g_panel_hwnd, WM_DISPLAYCHANGE, 0);
        assert(g_saw_applying_in_swp && !g_placement_applying);
        assert(g_set_origin_calls == 0 && g_swp_panel_calls == 1);
        RECT after_onb = { 0 };
        assert(GetWindowRect(g_panel_hwnd, &after_onb));
        assert(after_onb.left == mi.rcWork.left + 12 && after_onb.top == mi.rcWork.top);

        // Width change on non-topmost onboarding preserves top-center instead of jumping to `cap`.
        g_saved_placement = cap;
        g_placement_loaded = true;
        g_test_ui_scale = 1.2f;
        int ox = (int)mi.rcWork.left + 12;
        int oy = (int)mi.rcWork.top + 10;
        (void)SetWindowPos(g_panel_hwnd, NULL, ox, oy, 750, 56, SWP_NOZORDER | SWP_NOACTIVATE);
        WINDOWPOS wp_onb = {
            .hwnd = g_panel_hwnd, .cx = 900, .cy = 67,
            .flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
        };
        LRESULT lr = 0;
        (void)panel_placement_pre_wndproc(g_panel_hwnd, WM_WINDOWPOSCHANGING, 0, (LPARAM)&wp_onb, &lr);
        SbWinPoint want_onb = sb_win_placement_on_width_change(
            sb_win_rect_from_win(mi.rcMonitor), sb_win_rect_from_win(mi.rcWork),
            (SbWinRect){ ox, oy, ox + 750, oy + 56 }, 900, 67,
            (double)panel_window_scale(g_panel_hwnd), 1.2, false, &cap);
        assert(wp_onb.x == want_onb.x && wp_onb.y == want_onb.y);
        g_test_ui_scale = 1.0f;
    }

    // Headless guide update with a non-null HWND never creates a guide window and
    // releases any existing guide windows.
    {
        HWND gx = NULL, gy = NULL;
        panel_placement_init(true);
        seed_hidden_guides(&gx, &gy);
        SbWinDragResult snap_res = { .moved = true, .show_x = true, .show_y = true, .guide_x = 720.0, .guide_y = 450.0 };
        panel_guides_update(g_panel_hwnd, sf, (SbWinRect){ 345, 422, 1095, 478 }, &snap_res, 1.0);
        assert_guides_destroyed(gx, gy);
    }

    panel_placement_shutdown();
    assert(!g_guide_class_ready);
    g_fake_panel_visible = false;
    DestroyWindow(g_panel_hwnd);
    DestroyWindow(g_other_hwnd);
    g_panel_hwnd = NULL;
    g_other_hwnd = NULL;
}

int main(void) {
    wchar_t tmp_base[MAX_PATH];
    DWORD tn = GetTempPathW(MAX_PATH, tmp_base);
    assert(tn > 0u && tn < MAX_PATH);
    sb_win_store_normalize_root(tmp_base);

    wchar_t root[SB_WIN_PANEL_PATH_CAP];
    wchar_t share[SB_WIN_PANEL_PATH_CAP];
    wchar_t store[SB_WIN_PANEL_PATH_CAP];
    assert(swprintf(root, SB_WIN_PANEL_PATH_CAP, L"%ls\\sb_panel_place_%lu",
                    tmp_base, (unsigned long)GetCurrentProcessId()) > 0);
    assert(sb_win_store_join(share, SB_WIN_PANEL_PATH_CAP, root, L"share"));
    assert(sb_win_store_join(store, SB_WIN_PANEL_PATH_CAP, share, L"panel-placement.tsv"));
    (void)DeleteFileW(store);
    (void)RemoveDirectoryW(share);
    (void)RemoveDirectoryW(root);

    SavedEnv old_sb = save_env(L"SWITCHBLADE_HOME");
    SavedEnv old_up = save_env(L"USERPROFILE");
    SavedEnv old_demo = save_env(L"SWITCHBLADE_DEMO");
    SavedEnv old_hl = save_env(L"SWITCHBLADE_HEADLESS");

    test_store_persistence_and_reset(root, store);
    test_lifecycle_hooks_reset_and_reentrancy(root, store);

    restore_env(L"SWITCHBLADE_HOME", &old_sb);
    restore_env(L"USERPROFILE", &old_up);
    restore_env(L"SWITCHBLADE_DEMO", &old_demo);
    restore_env(L"SWITCHBLADE_HEADLESS", &old_hl);

    (void)DeleteFileW(store);
    (void)RemoveDirectoryW(share);
    (void)RemoveDirectoryW(root);

    printf("panel_placement_win_test: ok\n");
    return 0;
}
