// Standalone headless C23 unit tests for app_focus_win.h and windows_win.c's app-focus entry points.
// Zero visible windows, zero real input, zero clipboard, zero registry writes, zero network.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "app_focus_win.h"

// Stubs for symbols windows_win.c imports from shell_win.c, panel_win.c, and keys_win.c.
static int g_suppress_calls = 0;
static int g_clear_suppress_calls = 0;

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    return 1u;
}
void switchblade_win_suppress_focus_restore(void) { g_suppress_calls++; }
void switchblade_win_clear_focus_restore_suppression(void) { g_clear_suppress_calls++; }
uint64_t switchblade_win_keys_set_cmd_tab(uint64_t host, uint64_t enabled) {
    (void)host; (void)enabled;
    return 0u;
}

extern HWND switchblade_win_find_app_window(const SbFocusTarget *target);
extern int  switchblade_win_focus_app_window(const SbFocusTarget *target);

static SbFocusCandidate make_cand(uintptr_t handle, DWORD pid, const wchar_t *exe) {
    SbFocusCandidate c;
    memset(&c, 0, sizeof(c));
    c.handle = handle;
    c.pid = pid;
    c.visible = true;
    c.alt_tab_root = true;
    c.has_title = true;
    c.exe = exe;
    return c;
}

static void test_norm_exe_path(void) {
    wchar_t a[SB_FOCUS_WPATH], b[SB_FOCUS_WPATH];

    assert(sb_focus_norm_exe_path(L"C:\\Users\\Demo\\AppData\\Local\\imput\\Helium\\Application\\chrome.exe", a, SB_FOCUS_WPATH));
    assert(sb_focus_norm_exe_path(L"  c:/users/demo//AppData/Local/imput/Helium/Application/sub/../CHROME.EXE  ", b, SB_FOCUS_WPATH));
    assert(sb_focus_eq_i(a, b));

    // Extended-length \\?\ and \\?\UNC\ prefixes.
    assert(sb_focus_norm_exe_path(L"\\\\?\\C:\\Users\\Demo\\AppData\\Local\\imput\\Helium\\Application\\chrome.exe", b, SB_FOCUS_WPATH));
    assert(sb_focus_eq_i(a, b));
    assert(sb_focus_norm_exe_path(L"\\\\?\\UNC\\srv\\share\\dir\\..\\app.exe", a, SB_FOCUS_WPATH));
    assert(sb_focus_norm_exe_path(L"//srv/share/APP.EXE", b, SB_FOCUS_WPATH));
    assert(sb_focus_eq_i(a, b));
    assert(wcscmp(a, L"\\\\srv\\share\\app.exe") == 0);

    // Distinct chrome.exe paths (Helium vs Google Chrome) must never compare equal.
    assert(sb_focus_norm_exe_path(L"C:\\Users\\Demo\\AppData\\Local\\imput\\Helium\\Application\\chrome.exe", a, SB_FOCUS_WPATH));
    assert(sb_focus_norm_exe_path(L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", b, SB_FOCUS_WPATH));
    assert(!sb_focus_eq_i(a, b));

    // Reject bare basenames, relative paths, device namespace, ADS, URIs, dirs, and non-.exe.
    assert(!sb_focus_norm_exe_path(NULL, a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"   ", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"chrome.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"chrome", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"dir\\chrome.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L".\\chrome.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"\\Windows\\notepad.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:chrome.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"\\\\.\\C:\\Windows\\notepad.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"\\\\?\\UNC\\", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"\\\\srv\\share", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\foo.txt:evil.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\Program Files\\App\\", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\Windows\\System32\\services.msc", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\Windows\\System32\\appwiz.cpl", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\Apps\\game.url", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"C:\\Apps\\app.lnk", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"https://example.com/a.exe", a, SB_FOCUS_WPATH));
    assert(!sb_focus_norm_exe_path(L"shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", a, SB_FOCUS_WPATH));

    // Output buffer too small fails instead of truncating.
    wchar_t tiny[10];
    assert(!sb_focus_norm_exe_path(L"C:\\Windows\\notepad.exe", tiny, 10u));

    // Overlong input fails instead of truncating.
    wchar_t huge[SB_FOCUS_WPATH + 16u];
    wcscpy(huge, L"C:\\");
    for (size_t i = 3u; i < SB_FOCUS_WPATH + 4u; i++) huge[i] = L'a';
    wcscpy(huge + SB_FOCUS_WPATH + 4u, L".exe");
    assert(!sb_focus_norm_exe_path(huge, a, SB_FOCUS_WPATH));

    // 8.3 short-path expansion when the volume supports short names.
    wchar_t tmp_dir[MAX_PATH], long_dir[MAX_PATH], long_exe[MAX_PATH], short_exe[MAX_PATH];
    DWORD tn = GetTempPathW(MAX_PATH, tmp_dir);
    assert(tn > 0u && tn < MAX_PATH);
    swprintf(long_dir, MAX_PATH, L"%lssb-focus-long-folder-%lu", tmp_dir, (unsigned long)GetCurrentProcessId());
    if (CreateDirectoryW(long_dir, NULL)) {
        swprintf(long_exe, MAX_PATH, L"%ls\\chrome.exe", long_dir);
        HANDLE hf = CreateFileW(long_exe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hf != INVALID_HANDLE_VALUE) {
            CloseHandle(hf);
            DWORD sn = GetShortPathNameW(long_exe, short_exe, MAX_PATH);
            if (sn > 0u && sn < MAX_PATH && wcschr(short_exe, L'~') != NULL) {
                assert(sb_focus_norm_exe_path(short_exe, a, SB_FOCUS_WPATH));
                assert(sb_focus_norm_exe_path(long_exe, b, SB_FOCUS_WPATH));
                assert(sb_focus_eq_i(a, b));
            }
            DeleteFileW(long_exe);
        }
        RemoveDirectoryW(long_dir);
    }
}

static void test_args_and_link_classification(void) {
    // Benign shortcut-origin and prefetch switches only.
    assert(sb_focus_args_are_benign(NULL));
    assert(sb_focus_args_are_benign(L""));
    assert(sb_focus_args_are_benign(L"   \t "));
    assert(sb_focus_args_are_benign(L"--source-shortcut-location=start-menu"));
    assert(sb_focus_args_are_benign(L"--source-shortcut-location=desktop /prefetch:1"));
    assert(!sb_focus_args_are_benign(L"--source-shortcut-location="));
    assert(!sb_focus_args_are_benign(L"--source-shortcut-location=start-menu --app-id=abc"));
    assert(!sb_focus_args_are_benign(L"--source-shortcut-location=start-menu --profile-directory=\"Profile 1\""));
    assert(!sb_focus_args_are_benign(L"--app-id=agimnkijcaahngcdmfeangaknmldooml"));
    assert(!sb_focus_args_are_benign(L"--profile-directory=Default"));
    assert(!sb_focus_args_are_benign(L"--incognito"));
    assert(!sb_focus_args_are_benign(L"--new-window"));
    assert(!sb_focus_args_are_benign(L"/k \"C:\\env.bat\""));
    assert(!sb_focus_args_are_benign(L"/c echo hi"));
    assert(!sb_focus_args_are_benign(L"/res"));
    assert(!sb_focus_args_are_benign(L"-File C:\\run.ps1"));
    assert(!sb_focus_args_are_benign(L"\"C:\\Users\\Demo\\Documents\""));
    assert(!sb_focus_args_are_benign(L"/prefetch:abc"));
    assert(!sb_focus_args_are_benign(L"\"--source-shortcut-location=start-menu"));

    // Squirrel bare `--processStart[AndWait] <exe>`.
    assert(sb_focus_squirrel_args_bare(L"--processStart Discord.exe"));
    assert(sb_focus_squirrel_args_bare(L"  --processStart=\"My App.exe\"  "));
    assert(sb_focus_squirrel_args_bare(L"--processStartAndWait Slack.exe"));
    assert(!sb_focus_squirrel_args_bare(L"--processStart Discord.exe --process-start-args \"--foo\""));
    assert(!sb_focus_squirrel_args_bare(L"--processStart Discord.exe -a --bar"));
    assert(!sb_focus_squirrel_args_bare(L"--processStart="));
    assert(!sb_focus_squirrel_args_bare(L"--processStart \"unclosed.exe"));
    assert(!sb_focus_squirrel_args_bare(L""));

    SbFocusTarget t;
    // Standard Chromium Start Menu .lnk.
    assert(sb_focus_target_from_link(
        L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
        L"--source-shortcut-location=start-menu", L"Chrome", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(sb_focus_eq_i(t.exe, L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"));
    assert(t.aumid[0] == 0 && sb_focus_eq_i(t.win_aumid, L"Chrome") && !t.cabinet_only);

    // PWA and parameterized host shortcuts are rejected so they never focus a random window.
    assert(!sb_focus_target_from_link(
        L"C:\\Program Files\\Google\\Chrome\\Application\\chrome_proxy.exe",
        L"--profile-directory=Default --app-id=abc", L"Chrome._crx_abc", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
        L"--profile-directory=\"Profile 2\"", L"Chrome", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Windows\\System32\\cmd.exe", L"/c C:\\tool.bat", L"", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Windows\\System32\\rundll32.exe", L"shell32.dll,Control_RunDLL", L"", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Windows\\System32\\mshta.exe", L"C:\\app.hta", L"", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", L"-File C:\\x.ps1", L"", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Windows\\explorer.exe", L"\"C:\\Program Files\"", L"", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));

    // Squirrel Update.exe and renamed stub (e.g. Discord.exe --processStart Discord.exe).
    assert(sb_focus_target_from_link(
        L"C:\\Users\\Demo\\AppData\\Local\\Discord\\Discord.exe",
        L"--processStart Discord.exe", L"com.squirrel.Discord.Discord", false,
        L"C:\\Users\\Demo\\AppData\\Local\\Discord\\app-1.0.9\\Discord.exe", true,
        L"C:\\Windows\\explorer.exe", &t));
    assert(sb_focus_eq_i(t.exe, L"C:\\Users\\Demo\\AppData\\Local\\Discord\\app-1.0.9\\Discord.exe"));
    assert(sb_focus_eq_i(t.win_aumid, L"com.squirrel.Discord.Discord"));
    // Unresolved Update.exe or Squirrel with extra args (squirrel_exe empty) must not match stub.
    assert(!sb_focus_target_from_link(
        L"C:\\Users\\Demo\\AppData\\Local\\App\\Update.exe",
        L"", L"", false, L"", false, L"C:\\Windows\\explorer.exe", &t));
    assert(!sb_focus_target_from_link(
        L"C:\\Users\\Demo\\AppData\\Local\\Discord\\Discord.exe",
        L"--processStart Discord.exe --process-start-args \"--x\"", L"", false,
        L"", true, L"C:\\Windows\\explorer.exe", &t));

    // Packaged AUMID shortcut (empty args accepted; parameterized rejected).
    assert(sb_focus_target_from_link(
        L"", L"", L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", true,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(t.exe[0] == 0 && sb_focus_eq_i(t.aumid, L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"));
    assert(!sb_focus_target_from_link(
        L"", L"--extra", L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", true,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));

    // Virtual-PIDL File Explorer.lnk resolves to explorer.exe with cabinet_only.
    assert(sb_focus_target_from_link(
        L"", L"", L"Microsoft.Windows.Explorer", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
    assert(sb_focus_eq_i(t.exe, L"C:\\Windows\\explorer.exe") && t.cabinet_only);
    assert(sb_focus_eq_i(t.win_aumid, L"Microsoft.Windows.Explorer"));
    // Other empty-target non-packaged virtual-PIDL shortcuts (e.g. Control Panel) fall back.
    assert(!sb_focus_target_from_link(
        L"", L"", L"Microsoft.Windows.ControlPanel", false,
        NULL, false, L"C:\\Windows\\explorer.exe", &t));
}

static void test_matching_and_mru(void) {
    const wchar_t *helium = L"C:\\Users\\Demo\\AppData\\Local\\imput\\Helium\\Application\\chrome.exe";
    const wchar_t *gchrome = L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe";

    SbFocusTarget th;
    memset(&th, 0, sizeof(th));
    assert(sb_focus_norm_exe_path(helium, th.exe, SB_FOCUS_WPATH));
    wcscpy(th.win_aumid, L"Chrome"); // Even with identical AUMID, full exe path must isolate them.

    SbFocusCandidate c_gc = make_cand(1u, 100u, gchrome);
    c_gc.win_aumid = L"Chrome";
    assert(!sb_focus_matches(&th, &c_gc));

    SbFocusCandidate c_bare = make_cand(2u, 101u, L"chrome.exe");
    assert(!sb_focus_matches(&th, &c_bare));

    SbFocusCandidate c_he = make_cand(3u, 102u, L"\\\\?\\c:/users/demo/appdata/local/imput/helium/application/CHROME.EXE");
    c_he.win_aumid = L"Chrome";
    assert(sb_focus_matches(&th, &c_he));

    // Empty per-window AUMID (typical Win32/Electron) still matches by full exe path.
    c_he.win_aumid = L"";
    assert(sb_focus_matches(&th, &c_he));

    // PWA window owned by the same chrome.exe has a distinct per-window AUMID and is skipped.
    c_he.win_aumid = L"Chrome._crx_agimnkijcaahngcdmfeangaknmldooml";
    assert(!sb_focus_matches(&th, &c_he));

    // Packaged app matches proc_aumid (case-insensitive), never non-packaged win_aumid.
    SbFocusTarget tp;
    memset(&tp, 0, sizeof(tp));
    wcscpy(tp.aumid, L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
    SbFocusCandidate c_pkg = make_cand(4u, 200u, L"C:\\Program Files\\WindowsApps\\Calc\\CalculatorApp.exe");
    c_pkg.proc_aumid = L"microsoft.windowscalculator_8wekyb3d8bbwe!app";
    assert(sb_focus_matches(&tp, &c_pkg));
    c_pkg.proc_aumid = L"Microsoft.WindowsNotepad_8wekyb3d8bbwe!App";
    assert(!sb_focus_matches(&tp, &c_pkg));
    c_pkg.proc_aumid = L"";
    c_pkg.win_aumid = L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
    assert(!sb_focus_matches(&tp, &c_pkg));

    // File Explorer cabinet_only skips non-cabinet explorer.exe windows and Control Panel AUMID.
    SbFocusTarget te;
    memset(&te, 0, sizeof(te));
    assert(sb_focus_norm_exe_path(L"C:\\Windows\\explorer.exe", te.exe, SB_FOCUS_WPATH));
    wcscpy(te.win_aumid, L"Microsoft.Windows.Explorer");
    te.cabinet_only = true;
    SbFocusCandidate c_exp = make_cand(5u, 300u, L"C:\\Windows\\explorer.exe");
    c_exp.is_cabinet = false;
    assert(!sb_focus_matches(&te, &c_exp));
    c_exp.is_cabinet = true;
    c_exp.win_aumid = L"Microsoft.Windows.ControlPanel";
    assert(!sb_focus_matches(&te, &c_exp));
    c_exp.win_aumid = L"Microsoft.Windows.Explorer";
    assert(sb_focus_matches(&te, &c_exp));
    c_exp.win_aumid = L"";
    assert(sb_focus_matches(&te, &c_exp));

    // UAC consent.exe is always skipped.
    SbFocusTarget tc;
    memset(&tc, 0, sizeof(tc));
    assert(sb_focus_norm_exe_path(L"C:\\Windows\\System32\\consent.exe", tc.exe, SB_FOCUS_WPATH));
    SbFocusCandidate c_uac = make_cand(6u, 301u, L"C:\\Windows\\System32\\consent.exe");
    assert(!sb_focus_matches(&tc, &c_uac));

    // MRU selection: skip ineligible windows and other chrome.exe; prefer first non-minimized
    // even if a minimized matching window appeared earlier in Z-order.
    const DWORD self_pid = 999u;
    SbFocusPick pick = {0};
    SbFocusCandidate bad;

    bad = make_cand(0u, 102u, helium);                                    assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(10u, 0u, helium);                                     assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(11u, self_pid, helium);                               assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(12u, 102u, helium); bad.visible = false;              assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(13u, 102u, helium); bad.cloaked = true;               assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(14u, 102u, helium); bad.tool_window = true;           assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(15u, 102u, helium); bad.alt_tab_root = false;         assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(16u, 102u, helium); bad.has_title = false;            assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(17u, 102u, helium); bad.hung = true;                  assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));
    bad = make_cand(18u, 100u, gchrome);                                  assert(!sb_focus_pick_step(&pick, &th, self_pid, &bad));

    bool restore = true;
    assert(sb_focus_pick_result(&pick, &restore) == 0u && !restore);

    SbFocusCandidate min1 = make_cand(20u, 102u, helium); min1.minimized = true;
    SbFocusCandidate min2 = make_cand(21u, 102u, helium); min2.minimized = true;
    assert(!sb_focus_pick_step(&pick, &th, self_pid, &min1));
    assert(!sb_focus_pick_step(&pick, &th, self_pid, &min2));
    // All minimized so far -> first minimized wins and restore is requested.
    assert(sb_focus_pick_result(&pick, &restore) == 20u && restore);

    // A non-minimized matching window beats earlier minimized ones and stops enumeration.
    SbFocusCandidate norm1 = make_cand(30u, 102u, helium);
    SbFocusCandidate norm2 = make_cand(31u, 102u, helium);
    assert(sb_focus_pick_step(&pick, &th, self_pid, &norm1));
    assert(sb_focus_pick_step(&pick, &th, self_pid, &norm2));
    assert(sb_focus_pick_result(&pick, &restore) == 30u && !restore);
}

static void test_windows_win_no_match_entry_points(void) {
    g_suppress_calls = 0;
    g_clear_suppress_calls = 0;
    assert(switchblade_win_find_app_window(NULL) == NULL);
    assert(switchblade_win_focus_app_window(NULL) == 0);

    SbFocusTarget empty;
    memset(&empty, 0, sizeof(empty));
    assert(switchblade_win_find_app_window(&empty) == NULL);
    assert(switchblade_win_focus_app_window(&empty) == 0);

    // Bare basename is rejected even if a caller constructs SbFocusTarget directly.
    SbFocusTarget rel;
    memset(&rel, 0, sizeof(rel));
    wcscpy(rel.exe, L"explorer.exe");
    assert(switchblade_win_find_app_window(&rel) == NULL);
    assert(switchblade_win_focus_app_window(&rel) == 0);

    // Nonexistent exe and AUMID return 0 without touching focus-restore suppression.
    SbFocusTarget missing;
    memset(&missing, 0, sizeof(missing));
    wcscpy(missing.exe, L"C:\\SwitchbladeNonexistent_352_Test\\chrome.exe");
    assert(switchblade_win_find_app_window(&missing) == NULL);
    assert(switchblade_win_focus_app_window(&missing) == 0);

    memset(&missing, 0, sizeof(missing));
    wcscpy(missing.aumid, L"Switchblade.Nonexistent352_0000000000000!App");
    assert(switchblade_win_find_app_window(&missing) == NULL);
    assert(switchblade_win_focus_app_window(&missing) == 0);

    assert(g_suppress_calls == 0 && g_clear_suppress_calls == 0);
}

int main(void) {
    test_norm_exe_path();
    test_args_and_link_classification();
    test_matching_and_mru();
    test_windows_win_no_match_entry_points();
    printf("app_focus_win_test: all assertions passed\n");
    return 0;
}
