// Included at the end of keys_win.c: Win32 glue for the opt-in solo Windows-key tap (#389).
// Shares keys_win.c's WH_KEYBOARD_LL thread and its WH_MOUSE_LL hook, which is needed only while
// a tap is armed. The focused hotkey recorder reuses the same detector to capture a tap.

static void hk_reset_win_tap(void) {
    sb_win_tap_reset(&h_win_tap);
    sb_win_override_reset(&h_win_tap_keys);
    hk_sync_mouse_hook();
}

// Defer removal to the hook thread's loop so the callback never unhooks itself.
static void hk_win_tap_mouse(WPARAM wp, LPARAM lp) {
    if (!sb_win_tap_armed(&h_win_tap)) return;
    const MSLLHOOKSTRUCT *m = (const MSLLHOOKSTRUCT *)lp;
    bool injected = m && (m->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) != 0u;
    bool cancels = wp == WM_LBUTTONDOWN || wp == WM_LBUTTONUP || wp == WM_RBUTTONDOWN
        || wp == WM_RBUTTONUP || wp == WM_MBUTTONDOWN || wp == WM_MBUTTONUP
        || wp == WM_XBUTTONDOWN || wp == WM_XBUTTONUP || wp == WM_MOUSEWHEEL || wp == WM_MOUSEHWHEEL;
    if (sb_win_tap_mouse(&h_win_tap, cancels, injected, (uint64_t)GetTickCount64())) {
        (void)PostThreadMessageW(GetCurrentThreadId(), SB_HK_MSG_SYNC_MOUSE, 0u, 0u);
    }
}

static bool hk_win_tap_other_held(DWORD self_vk) {
    if (h_hyper_held || h_cmd_tab_active || h_tab_down
        || sb_win_override_has_pending(&h_override) || h_recorder.swallowed_vk != 0u
        || sb_win_recorder_win_held(&h_recorder)) {
        return true;
    }
    for (DWORD vk = 1u; vk < 256u; vk++) {
        if (vk == self_vk) continue;
        bool seen = sb_win_override_is_swallowed(&h_win_tap_keys, vk);
        if (!seen && !sb_win_tap_blocks_when_held(vk)) continue;
        if (hk_phys_down((WORD)vk)) return true;
        // Drop keys whose release happened in an elevated window.
        if (seen) sb_win_override_set_swallowed(&h_win_tap_keys, vk, false);
    }
    return false;
}

// Runs before every other consumer so keys they swallow still cancel an armed tap.
static void hk_step_win_tap(const HkConfig *c, const KBDLLHOOKSTRUCT *k, bool down, bool rec_focused) {
    SbWinTapTarget target = rec_focused ? SB_WIN_TAP_RECORDER
        : c->win_tap ? SB_WIN_TAP_SUMMON : SB_WIN_TAP_OFF;
    bool was_armed = sb_win_tap_armed(&h_win_tap);
    if (target == SB_WIN_TAP_OFF && !was_armed) return;
    DWORD vk = k->vkCode;
    if (ui_win_is_mask_vk(vk)) return;

    SbWinTapEvent ev = { .vk = vk, .down = down, .now_ms = (uint64_t)GetTickCount64() };
    if (!sb_win_tap_is_win(vk)) {
        sb_win_override_set_swallowed(&h_win_tap_keys, vk, down);
    } else if (down) {
        // The recorder swallows Win, so the OS never sees a Win key it holds.
        bool rec_held = vk == VK_LWIN ? h_recorder.lwin_down : h_recorder.rwin_down;
        ev.was_down = rec_held || hk_phys_down((WORD)vk);
        ev.other_held = !ev.was_down
            && ((k->flags & LLKHF_ALTDOWN) != 0u || hk_win_tap_other_held(vk));
    }
    SbWinTapTarget fired = sb_win_tap_step(&h_win_tap, target, ev);
    if (was_armed != sb_win_tap_armed(&h_win_tap)) hk_sync_mouse_hook();
    // Without the mouse hook a Win+click would look like a clean tap.
    if (!g_hk_mouse_hook) sb_win_tap_reset(&h_win_tap);
    if (fired == SB_WIN_TAP_OFF || c->host == 0u) return;
    if (fired == SB_WIN_TAP_RECORDER) {
        (void)blood_ui_post_event(c->host, SWITCHBLADE_EV_HOTKEY, 0u, SB_WIN_TAP_RECORDER_ID, 0);
    } else if (hk_send_mask()) {
        // The mask key lands before Win-up so Start stays closed. If it was blocked, Start will
        // open, so do not summon over it.
        (void)blood_ui_post_event(c->host, SWITCHBLADE_EV_HOTKEY, 0u, SB_HK_HOTKEY_TOGGLE, 0);
    }
}
