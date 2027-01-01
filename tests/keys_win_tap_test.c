// Compile with clang -std=c23 -Ilibs/switchblade_host/mac tests/keys_win_tap_test.c -luser32 -o .build/keys_win_tap_test.exe
// Solo Windows-key tap (#389) through the real hook glue. Hooks, input, clock and foreground are
// faked: no real hook is installed and no real input is read or sent.
#define WIN32_LEAN_AND_MEAN 1
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool fake_down[256];
static ULONGLONG fake_now = 10000u;
static bool fake_send_fail;
static bool fake_hook_fail;
static bool fake_mouse_fail;
static int sent_n;
static volatile LONG kbd_hooks, mouse_hooks;
static HWND panel = (HWND)(uintptr_t)0x1234u;
static HWND fg;

static SHORT fake_state(int vk) { return (vk >= 0 && vk < 256 && fake_down[vk]) ? (SHORT)0x8000 : 0; }
static ULONGLONG fake_tick(void) { return fake_now; }
static HWND fake_fg(void) { return fg; }
static LRESULT fake_next(HHOOK h, int code, WPARAM wp, LPARAM lp) {
    (void)h; (void)code; (void)wp; (void)lp;
    return 0;
}
static UINT fake_send(UINT count, INPUT *in, int size) {
    assert(count == 1 && size == sizeof(INPUT));
    assert(in->ki.wVk == 0xE8u || in->ki.wVk == VK_LCONTROL || in->ki.wVk == VK_LMENU || in->ki.wVk == VK_LWIN);
    if (fake_send_fail) return 0u;
    sent_n++;
    return 1u;
}
static HHOOK fake_hook(int id, HOOKPROC fn, HINSTANCE mod, DWORD tid) {
    (void)fn; (void)mod; (void)tid;
    if (fake_hook_fail || (fake_mouse_fail && id == WH_MOUSE_LL)) return NULL;
    InterlockedIncrement(id == WH_MOUSE_LL ? &mouse_hooks : &kbd_hooks);
    return (HHOOK)(uintptr_t)id;
}
static BOOL fake_unhook(HHOOK h) {
    assert(InterlockedDecrement((uintptr_t)h == WH_MOUSE_LL ? &mouse_hooks : &kbd_hooks) >= 0);
    return TRUE;
}
static HWINEVENTHOOK fake_ev_hook(DWORD a, DWORD b, HMODULE m, WINEVENTPROC fn, DWORD p, DWORD t, DWORD f) {
    (void)a; (void)b; (void)m; (void)fn; (void)p; (void)t; (void)f;
    return NULL;
}
#define GetAsyncKeyState fake_state
#define GetTickCount64 fake_tick
#define GetForegroundWindow fake_fg
#define CallNextHookEx fake_next
#define SendInput fake_send
#define SetWindowsHookExW fake_hook
#define UnhookWindowsHookEx fake_unhook
#define SetWinEventHook fake_ev_hook
#include "../libs/switchblade_host/win/keys_win.c"

static int post_n;
static int64_t post_last;
static int rec_keys;
static uint32_t rec_mods;
static uint32_t rec_win;
uint64_t blood_ui_post_event(uint64_t h, uint64_t k, uint64_t m, int64_t a, int64_t b) {
    (void)h; (void)m; (void)b;
    assert(k == SWITCHBLADE_EV_HOTKEY);
    post_n++;
    post_last = a;
    return 1u;
}
void *ui_win_hwnd_for_host(uint64_t h) { return h == 1u ? (void *)panel : NULL; }
uint64_t blood_win_set_recorder_active(uint64_t h, uint64_t on) { (void)h; (void)on; return 1u; }
uint64_t blood_win_post_recorder_win(uint64_t h, uint32_t held) { (void)h; rec_win = held; return 1u; }
uint64_t blood_win_post_recorder_key(uint64_t h, uint32_t vk, uint32_t scan, uint32_t ext,
                                     uint32_t mods, uint32_t down, uint32_t rep) {
    (void)h; (void)vk; (void)scan; (void)ext; (void)rep;
    if (down) { rec_keys++; rec_mods = mods; }
    return 1u;
}

static void drain(void) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, SB_HK_MSG_RESET_HYPER, SB_HK_MSG_RESET_WIN_TAP, PM_REMOVE)) {
        assert(hk_handle_msg(msg.message));
    }
}
static LRESULT key_ex(WORD vk, bool down, DWORD flags) {
    KBDLLHOOKSTRUCT k = { .vkCode = vk, .flags = flags };
    LRESULT r = hk_proc(HC_ACTION, down ? WM_KEYDOWN : WM_KEYUP, (LPARAM)&k);
    if (!r) fake_down[vk] = down;
    return r;
}
static LRESULT key(WORD vk, bool down) { return key_ex(vk, down, 0u); }
static void mouse(WPARAM wp, DWORD flags) {
    MSLLHOOKSTRUCT m = { .flags = flags };
    assert(hk_mouse_proc(HC_ACTION, wp, (LPARAM)&m) == 0);
}
static void tap(WORD vk) {
    (void)key(vk, true);
    fake_now += 80u;
    (void)key(vk, false);
}
static void fresh(void) {
    drain();
    hk_reset_win_tap();
    memset(fake_down, 0, sizeof(fake_down));
    post_n = 0;
    post_last = 0;
    sent_n = 0;
    rec_keys = 0;
    fake_now += 5000u;
}
static void assert_quiet(void) {
    drain();
    assert(post_n == 0 && sent_n == 0 && !sb_win_tap_armed(&h_win_tap) && mouse_hooks == 0);
}
static void assert_summoned(void) {
    drain();
    assert(post_n == 1 && post_last == SB_HK_HOTKEY_TOGGLE && sent_n == 2 && mouse_hooks == 0);
}

static void test_core(void) {
    assert(SB_WIN_SUMMON_KEY_TAP != SB_WIN_SUMMON_KEY_COPILOT && SB_WIN_SUMMON_KEY_TAP != SB_SUMMON_KEY_DOUBLE_TAP);
    assert(sb_win_summon_mode(SB_WIN_SUMMON_KEY_TAP, SB_WIN_MOD_CTRL) == SB_WIN_SUMMON_MODE_TAP);
    assert(sb_win_summon_mode(SB_WIN_SUMMON_KEY_TAP, 0u) == SB_WIN_SUMMON_MODE_NONE);
    assert(sb_win_summon_mode(SB_WIN_SUMMON_KEY_TAP, SB_WIN_MOD_SHIFT) == SB_WIN_SUMMON_MODE_NONE);
    assert(sb_win_summon_mode(SB_WIN_SUMMON_KEY_COPILOT, SB_WIN_MOD_CTRL | SB_WIN_MOD_SHIFT) == SB_WIN_SUMMON_MODE_COPILOT);
    assert(sb_win_summon_mode(0xFFFFu, 0u) == SB_WIN_SUMMON_MODE_NONE);
    assert(sb_win_summon_mode(49u, SB_WIN_MOD_ALT) == SB_WIN_SUMMON_MODE_NONE);
    SbWinTapState st = { 0 };
    SbWinTapEvent dn = { .vk = SB_WIN_VK_LWIN, .down = true, .now_ms = 100u };
    SbWinTapEvent up = { .vk = SB_WIN_VK_LWIN, .down = false, .now_ms = 150u };
    assert(sb_win_tap_step(&st, SB_WIN_TAP_SUMMON, dn) == SB_WIN_TAP_OFF && sb_win_mouse_hook_wanted(0u, &st));
    // Opening the recorder mid-press drops the tap.
    assert(sb_win_tap_step(&st, SB_WIN_TAP_RECORDER, up) == SB_WIN_TAP_OFF && !sb_win_mouse_hook_wanted(0u, &st));
    assert(sb_win_mouse_hook_wanted(SB_WIN_MOD_SHIFT, &st));
    // A clock that went backwards never fires.
    (void)sb_win_tap_step(&st, SB_WIN_TAP_SUMMON, dn);
    up.now_ms = 50u;
    assert(sb_win_tap_step(&st, SB_WIN_TAP_SUMMON, up) == SB_WIN_TAP_OFF);
}

static void test_summon(void) {
    const WORD wins[2] = { VK_LWIN, VK_RWIN };
    fresh();
    tap(VK_LWIN);
    assert_quiet();

    g_hk_win_tap_on = true;
    for (int i = 0; i < 2; i++) {
        fresh();
        assert(key(wins[i], true) == 0 && mouse_hooks == 1 && post_n == 0);
        fake_now += 100u;
        assert(key(wins[i], false) == 0);
        assert_summoned();
    }

    // Auto-repeat keeps the first timestamp; a hold of 1000 ms opens Start as usual.
    fresh();
    key(VK_LWIN, true);
    fake_now += 500u;
    key(VK_LWIN, true);
    fake_now += 499u;
    key(VK_LWIN, false);
    assert_summoned();
    fresh();
    key(VK_LWIN, true);
    fake_now += 1000u;
    key(VK_LWIN, true);
    assert(mouse_hooks == 0);
    key(VK_LWIN, false);
    assert_quiet();
    key(VK_RWIN, true);
    fake_now += 1000u;
    key(VK_RWIN, false);
    assert_quiet();

    // Chords pass through untouched, including a repeat after the chord key lifts.
    const WORD chords[] = { 'E', 'L', VK_TAB, VK_LSHIFT, VK_F24, VK_VOLUME_UP };
    for (size_t i = 0; i < sizeof(chords) / sizeof(chords[0]); i++) {
        fresh();
        assert(key(VK_LWIN, true) == 0 && key(chords[i], true) == 0 && mouse_hooks == 0);
        assert(key(chords[i], false) == 0);
        assert(key(VK_LWIN, true) == 0 && key(VK_LWIN, false) == 0);
        assert_quiet();
    }

    // Both Win keys, in either release order.
    for (int i = 0; i < 2; i++) {
        fresh();
        key(VK_LWIN, true);
        key(VK_RWIN, true);
        key(wins[i], false);
        key(wins[1 - i], false);
        assert_quiet();
    }

    // Anything already held blocks the tap.
    const WORD pre[] = { VK_LCONTROL, VK_LSHIFT, VK_LMENU, 'A', VK_LBUTTON };
    for (size_t i = 0; i < sizeof(pre) / sizeof(pre[0]); i++) {
        fresh();
        fake_down[pre[i]] = true;
        tap(VK_LWIN);
        assert_quiet();
    }
    fresh();
    key_ex(VK_LWIN, true, LLKHF_ALTDOWN);
    key(VK_LWIN, false);
    assert_quiet();
    key(VK_VOLUME_UP, true);
    tap(VK_LWIN);
    assert_quiet();
    fake_down[VK_VOLUME_UP] = false; // released unseen in an elevated window
    tap(VK_LWIN);
    assert_summoned();

    // Win held before the hook started, and a missed key-up.
    fresh();
    fake_down[VK_LWIN] = true;
    tap(VK_LWIN);
    assert_quiet();
    key(VK_LWIN, true);
    fake_down[VK_LWIN] = false;
    fake_now += 5000u;
    tap(VK_LWIN);
    assert_summoned();

    // Clicks and scrolling cancel; movement and injected clicks do not.
    const WPARAM clicks[] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN, WM_XBUTTONDOWN, WM_MOUSEWHEEL, WM_MOUSEHWHEEL };
    for (size_t i = 0; i < sizeof(clicks) / sizeof(clicks[0]); i++) {
        fresh();
        key(VK_LWIN, true);
        mouse(clicks[i], 0u);
        assert(mouse_hooks == 1); // removal is deferred out of the callback
        drain();
        assert(mouse_hooks == 0);
        key(VK_LWIN, false);
        assert_quiet();
    }
    fresh();
    key(VK_LWIN, true);
    mouse(WM_LBUTTONDOWN, 0u);
    key(VK_LWIN, false);
    key(VK_LWIN, true);
    drain(); // a stale sync keeps the newer tap's hook
    assert(mouse_hooks == 1);
    mouse(WM_MOUSEMOVE, 0u);
    mouse(WM_LBUTTONDOWN, LLMHF_INJECTED);
    key(VK_LWIN, false);
    assert_summoned();
    fresh();
    key(VK_LWIN, true);
    fake_now += 1000u;
    mouse(WM_MOUSEMOVE, 0u);
    key(VK_LWIN, false);
    assert_quiet();

    // Injected Win never arms; an injected chord key cancels; our mask key is ignored.
    fresh();
    key_ex(VK_LWIN, true, LLKHF_INJECTED);
    key_ex(VK_LWIN, false, LLKHF_INJECTED);
    assert_quiet();
    key(VK_LWIN, true);
    key_ex('E', true, LLKHF_INJECTED);
    key_ex('E', false, LLKHF_INJECTED);
    key(VK_LWIN, false);
    assert_quiet();
    key(VK_LWIN, true);
    key_ex(SB_HK_MASK_VK, true, LLKHF_INJECTED);
    key_ex(SB_HK_MASK_VK, false, LLKHF_INJECTED);
    key(VK_LWIN, false);
    assert_summoned();

    // A blocked mask key means Start opens, so do not summon.
    fresh();
    fake_send_fail = true;
    tap(VK_LWIN);
    fake_send_fail = false;
    assert_quiet();

    // If the mouse hook cannot be installed, the tap is dropped rather than risk missing a click.
    fresh();
    fake_mouse_fail = true;
    assert(key(VK_LWIN, true) == 0 && !sb_win_tap_armed(&h_win_tap));
    fake_mouse_fail = false;
    assert(key(VK_LWIN, true) == 0 && key(VK_LWIN, false) == 0); // a repeat does not re-arm
    assert_quiet();
    tap(VK_LWIN);
    assert_summoned();

    // Desktop switch and disabling mid-press.
    fresh();
    key(VK_LWIN, true);
    hk_win_event_proc(NULL, EVENT_SYSTEM_DESKTOPSWITCH, NULL, 0, 0, 0, 0);
    drain();
    key(VK_LWIN, false);
    assert_quiet();
    key(VK_LWIN, true);
    g_hk_win_tap_on = false;
    key(VK_LWIN, false);
    assert_quiet();
    g_hk_win_tap_on = true;
}

static void test_shared(void) {
    // Double-tap keeps the shared mouse hook after a Win tap ends.
    fresh();
    assert(sb_double_tap_map_bind(&g_hk_double_tap_map, 100u, SB_WIN_MOD_SHIFT));
    hk_sync_mouse_hook();
    tap(VK_LWIN);
    assert(post_n == 1 && mouse_hooks == 1);
    key(VK_LWIN, true);
    mouse(WM_LBUTTONDOWN, 0u);
    drain();
    key(VK_LWIN, false);
    assert(post_n == 1 && mouse_hooks == 1);
    fake_now += 1000u;
    tap(VK_LSHIFT);
    tap(VK_LSHIFT);
    assert(post_n == 2 && post_last == 100);
    // Unbinding double-tap mid-press keeps the hook for the armed Win tap.
    key(VK_LWIN, true);
    sb_double_tap_map_clear(&g_hk_double_tap_map);
    assert(hk_handle_msg(SB_HK_MSG_SYNC_MOUSE) && mouse_hooks == 1);
    key(VK_LWIN, false);
    assert(post_n == 3 && post_last == SB_HK_HOTKEY_TOGGLE && mouse_hooks == 0);

    // An override chord swallowed by the hook still cancels the tap.
    fresh();
    assert(sb_win_override_map_bind(&g_hk_overrides, 101u, 'V', SB_WIN_MOD_CTRL));
    key(VK_LWIN, true);
    assert(key('V', true) == 1);
    key('V', false);
    key(VK_LWIN, false);
    assert(post_n == 1 && post_last == 101 && sent_n == 2);
    sb_win_override_map_clear(&g_hk_overrides);

    // Hyperkey held before or pressed during a tap cancels it.
    fresh();
    g_hk_hyper_on = true;
    key(VK_CAPITAL, true);
    tap(VK_LWIN);
    key(VK_CAPITAL, false);
    key(VK_LWIN, true);
    key(VK_CAPITAL, true);
    key(VK_CAPITAL, false);
    key(VK_LWIN, false);
    g_hk_hyper_on = false;
    assert_quiet();
}

static void test_recorder(void) {
    for (int on = 0; on <= 1; on++) {
        fresh();
        g_hk_win_tap_on = on != 0;
        g_hk_recorder_on = true;
        g_hk_recorder_hwnd = panel;
        fg = panel;

        // A clean tap goes to the recorder without masking or summoning.
        assert(key(VK_LWIN, true) == 1 && rec_win == 1u);
        assert(key(VK_LWIN, true) == 1); // auto-repeat of the swallowed key
        fake_now += 80u;
        assert(key(VK_LWIN, false) == 1 && rec_win == 0u);
        assert(post_n == 1 && post_last == SB_WIN_TAP_RECORDER_ID && sent_n == 0 && mouse_hooks == 0);

        // Win chords still reach the recorder and are not taps.
        fresh();
        key(VK_LWIN, true);
        assert(key('K', true) == 1 && rec_keys == 1 && rec_mods == SB_WIN_MOD_CTRL);
        key('K', false);
        key(VK_LWIN, false);
        assert_quiet();
        // Unmapped keys, both Win keys, clicks and long holds are not taps either.
        key(VK_LWIN, true);
        key(VK_F23, true);
        key(VK_F23, false);
        key(VK_LWIN, false);
        key(VK_LWIN, true);
        key(VK_RWIN, true);
        key(VK_RWIN, false);
        key(VK_LWIN, false);
        key(VK_LWIN, true);
        mouse(WM_LBUTTONDOWN, 0u);
        key(VK_LWIN, false);
        key(VK_LWIN, true);
        fake_now += 1000u;
        key(VK_LWIN, false);
        assert_quiet();

        // A failed mouse hook drops the tap but keeps Win capture working.
        fake_mouse_fail = true;
        assert(key(VK_LWIN, true) == 1 && rec_win == 1u && !sb_win_tap_armed(&h_win_tap));
        fake_mouse_fail = false;
        assert(key(VK_LWIN, true) == 1 && key(VK_LWIN, false) == 1 && rec_win == 0u);
        assert_quiet();

        // Losing focus or closing the recorder mid-press drops the tap.
        key(VK_LWIN, true);
        fg = (HWND)(uintptr_t)0x5678u;
        key(VK_LWIN, false);
        assert_quiet();
        fg = panel;
        key(VK_LWIN, true);
        g_hk_recorder_on = false;
        assert(hk_handle_msg(SB_HK_MSG_DEACTIVATE_RECORDER));
        key(VK_LWIN, false);
        assert_quiet();
    }
    g_hk_recorder_hwnd = NULL;
    g_hk_win_tap_on = false;
}

static void test_lifecycle(void) {
    fresh();
    assert(switchblade_win_keys_set_summon(0u, SB_WIN_SUMMON_MODE_TAP, 0u) == 0u);
    assert(switchblade_win_keys_set_summon(2u, SB_WIN_SUMMON_MODE_TAP, 0u) == 0u);
    fake_hook_fail = true;
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_TAP, 0u) == 0u && !g_hk_win_tap_on);
    fake_hook_fail = false;

    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_TAP, 0u) == 1u);
    assert(g_hk_win_tap_on && kbd_hooks == 1 && mouse_hooks == 0);
    // Switching to Copilot, double-tap, or a normal chord disarms the tap.
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_COPILOT, 0u) == 1u);
    assert(g_hk_copilot_on && !g_hk_win_tap_on);
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_TAP, 0u) == 1u);
    assert(!g_hk_copilot_on && g_hk_win_tap_on);
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_NONE, SB_WIN_MOD_CMD) == 1u);
    assert(!g_hk_win_tap_on);
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_TAP, 0u) == 1u);
    assert(sb_double_tap_map_mask(&g_hk_double_tap_map) == 0u);
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_NONE, 0u) == 0u);
    assert(!g_hk_win_tap_on && kbd_hooks == 0 && mouse_hooks == 0 && g_hk_thread == NULL);

    // The recorder opens alongside an armed tap and leaves it armed afterwards.
    assert(switchblade_win_keys_set_summon(1u, SB_WIN_SUMMON_MODE_TAP, 0u) == 1u);
    assert(switchblade_mac_set_hotkey_recorder(1u, 1u) == 1u && g_hk_recorder_on);
    assert(switchblade_mac_set_hotkey_recorder(1u, 0u) == 1u);
    assert(!g_hk_recorder_on && g_hk_win_tap_on && kbd_hooks == 1);
    switchblade_win_keys_shutdown();
    assert(!g_hk_win_tap_on && kbd_hooks == 0 && mouse_hooks == 0);
}

int main(void) {
    MSG msg;
    (void)PeekMessageW(&msg, NULL, 0u, 0u, PM_NOREMOVE);
    g_hk_host = 1u;
    test_core();
    test_summon();
    test_shared();
    test_recorder();
    test_lifecycle();
    puts("keys_win_tap_test: ok");
    return 0;
}
