// Standalone Windows C23 test for atomic launcher placement persistence, path resolution,
// owner-only DACL creation, reset, and drag-cancellation/guide-cleanup lifecycle (#2216).
// Runs in a temporary directory and never displays a window.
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
static void *ui_win_hwnd_for_host(uint64_t host) { return host == 1u ? g_panel_hwnd : NULL; }
static float blood_ui_ui_scale(uint64_t host) { (void)host; return 1.0f; }
static uint64_t blood_ui_set_panel_origin(uint64_t host, float x, float y) {
    (void)host; (void)x; (void)y; return 0u;
}
static float panel_monitor_scale(HMONITOR mon, float fallback) {
    (void)mon; return fallback > 0.0f ? fallback : 1.0f;
}
static bool window_is_ours(HWND hwnd) { return hwnd != NULL && hwnd == g_panel_hwnd; }
static bool is_shell_desktop_window(HWND hwnd) { (void)hwnd; return false; }

#include "panel_win_placement.h"

typedef struct {
    bool    had;
    wchar_t val[SB_WIN_PANEL_PATH_CAP];
} SavedEnv;

static SavedEnv save_env(const wchar_t *name) {
    SavedEnv s = { 0 };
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

static void test_store_persistence_and_reset(void) {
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

    // Reset clears in-memory state and deletes the file so default survives relaunch.
    sb_win_placement_store_reset(&saved, &loaded, store);
    assert(!saved.valid && loaded);
    assert(GetFileAttributesW(store) == INVALID_FILE_ATTRIBUTES);
    assert(sb_win_placement_store_clear(store)); // idempotent when absent

    saved = (SbWinSavedPlacement){ 0 };
    loaded = false;
    assert(sb_win_placement_store_apply(sf, sf, 750, 56, 1.0, 1.0, 1.0,
                                        &saved, &loaded, store, &out));
    assert(!saved.valid && out.left == 345 && out.top == 176);

    // Corrupt and oversized files are rejected and fall back to default.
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
    SavedEnv old_sb = save_env(L"SWITCHBLADE_HOME");
    SavedEnv old_up = save_env(L"USERPROFILE");
    SavedEnv old_demo = save_env(L"SWITCHBLADE_DEMO");
    SavedEnv old_hl = save_env(L"SWITCHBLADE_HEADLESS");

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

    // Cancelled drag leaves previously saved placement untouched on disk and in memory.
    assert(SetEnvironmentVariableW(L"SWITCHBLADE_HOME", root));
    assert(sb_win_placement_store_save(store, &cap));
    panel_placement_init(false);
    panel_placement_ensure_loaded();
    assert(g_saved_placement.valid && g_saved_placement.snap_x);

    const UINT cancel_msgs[] = {
        WM_CANCELMODE, WM_KILLFOCUS, WM_SHOWWINDOW, WM_ACTIVATE, WM_ACTIVATEAPP, WM_CLOSE,
    };
    for (size_t i = 0u; i < sizeof(cancel_msgs) / sizeof(cancel_msgs[0]); i++) {
        g_drag = sb_win_drag_begin((SbWinRect){ 345, 422, 1095, 478 }, (SbWinPoint){ 500, 440 }, 1.0);
        (void)sb_win_drag_step(&g_drag, (SbWinPoint){ 250, 200 }, 750, 56, 1.0, sf, sf, 1.0, false);
        assert(g_drag.moved && !g_drag.cancelled);
        LRESULT lr = 0;
        (void)panel_placement_pre_wndproc(NULL, cancel_msgs[i], 0, 0, &lr);
        assert(g_drag.cancelled);
        assert(g_guide_x.hwnd == NULL && g_guide_y.hwnd == NULL);
        panel_drag_on_exit(NULL);
        assert(!g_drag.active);
        assert(sb_win_placement_store_load(store, &reloaded));
        assert(reloaded.valid && reloaded.snap_x && reloaded.snap_y == SB_WIN_SNAP_Y_HALF);
    }

    // Non-activating/hidden guide window cleanup check: if a guide HWND exists (created
    // hidden, never shown), cancel messages destroy it and clear both strip slots.
    if (panel_guide_ensure_class()) {
        for (size_t i = 0u; i < sizeof(cancel_msgs) / sizeof(cancel_msgs[0]); i++) {
            HWND gx = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                SB_WIN_GUIDE_CLASS, L"", WS_POPUP, 0, 0, 7, 100,
                NULL, NULL, GetModuleHandleW(NULL), NULL);
            assert(gx != NULL);
            g_guide_x = (SbWinGuideStrip){ .hwnd = gx, .visible = false };
            LRESULT lr = 0;
            (void)panel_placement_pre_wndproc(NULL, cancel_msgs[i], 0, 0, &lr);
            assert(g_guide_x.hwnd == NULL && !IsWindow(gx));
        }
    }

    // WH_MSGFILTER Escape callback cancels an active drag immediately.
    g_drag = sb_win_drag_begin((SbWinRect){ 345, 422, 1095, 478 }, (SbWinPoint){ 500, 440 }, 1.0);
    MSG esc = { 0 };
    esc.message = WM_KEYDOWN;
    esc.wParam = VK_ESCAPE;
    (void)panel_drag_msg_filter(MSGF_DIALOGBOX, 0, (LPARAM)&esc);
    assert(g_drag.cancelled);

    // Headless guide update never creates a guide HWND.
    panel_placement_init(true);
    SbWinDragResult snap_res = { .moved = true, .show_x = true, .show_y = true, .guide_x = 720.0, .guide_y = 450.0 };
    panel_guides_update(NULL, sf, (SbWinRect){ 345, 422, 1095, 478 }, &snap_res, 1.0);
    assert(g_guide_x.hwnd == NULL && g_guide_y.hwnd == NULL);

    // Unused-function guard for static entry points in panel_win_placement.h.
    assert(panel_start_native_drag(0u) == 0u);
    panel_position_on_active_monitor(0u, NULL, NULL);
    panel_placement_post_wndproc(NULL, WM_DISPLAYCHANGE, 0);
    panel_placement_reset();
    panel_placement_shutdown();

    restore_env(L"SWITCHBLADE_HOME", &old_sb);
    restore_env(L"USERPROFILE", &old_up);
    restore_env(L"SWITCHBLADE_DEMO", &old_demo);
    restore_env(L"SWITCHBLADE_HEADLESS", &old_hl);

    (void)DeleteFileW(store);
    (void)RemoveDirectoryW(share);
    (void)RemoveDirectoryW(root);
}

int main(void) {
    test_store_persistence_and_reset();
    printf("panel_placement_win_test: ok\n");
    return 0;
}
