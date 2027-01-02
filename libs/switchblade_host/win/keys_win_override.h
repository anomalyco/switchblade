// Included by keys_win.c: Win32 glue for user-confirmed hotkey overrides (#1619).
// Keeps keys_win.c under the 800-line cap while sharing its single WH_KEYBOARD_LL hook thread.

_Static_assert(SB_WIN_VK_TAB == VK_TAB && SB_WIN_VK_DELETE == VK_DELETE
               && SB_WIN_VK_B == 'B' && SB_WIN_VK_F1 == VK_F1
               && SB_WIN_VK_F12 == VK_F12 && SB_WIN_VK_F20 == VK_F20,
               "SB_WIN_VK_* override constants must match Win32 VK_*");

static bool h_hk_debug;

static void hk_prepare_thread(void) {
    // Only the hook pump is latency-sensitive while the panel is hidden. Stay below realtime.
    HANDLE thread = GetCurrentThread();
    (void)SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
#if defined(THREAD_POWER_THROTTLING_CURRENT_VERSION) && defined(THREAD_POWER_THROTTLING_EXECUTION_SPEED)
    THREAD_POWER_THROTTLING_STATE power = {
        .Version = THREAD_POWER_THROTTLING_CURRENT_VERSION,
        .ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED,
        .StateMask = 0u,
    };
    (void)SetThreadInformation(thread, ThreadPowerThrottling, &power, sizeof(power));
#endif
    char flag[2];
    h_hk_debug = GetEnvironmentVariableA("SWITCHBLADE_DEBUG", flag, sizeof(flag)) == 1 && flag[0] == '1';
}

static void hk_flush_override_mask(void) {
    if (sb_win_override_take_mask(&h_override)) hk_send_mask();
}

// Sent hook callbacks can overtake posted messages. Mask before passing Win/Alt up or
// releasing the modifiers injected for Hyperkey. Never swallow a modifier to delay it.
static void hk_override_before_release(const HkConfig *c, DWORD vk) {
    uint32_t bit = sb_win_vk_mod_bit(vk);
    if (bit == SB_WIN_MOD_CTRL || bit == SB_WIN_MOD_ALT || (h_hyper_held && vk == hk_hyper_vk(c->key))) {
        hk_flush_override_mask();
    }
}

static void hk_fire_override(const MSG *m) {
    hk_flush_override_mask();
    uint64_t ok = blood_ui_post_event((uint64_t)m->wParam, SWITCHBLADE_EV_HOTKEY, 0u, (int64_t)m->lParam, 0);
    if (h_hk_debug) {
        char line[96];
        snprintf(line, sizeof(line), "switchblade: override matched, posted=%d dispatch_ms=%lu\n",
                 ok != 0u, (unsigned long)((DWORD)GetTickCount64() - m->time));
        OutputDebugStringA(line);
    }
}

static bool hk_step_override(const HkConfig *c, const KBDLLHOOKSTRUCT *k, bool down) {
    if (c->overrides.count == 0u && !sb_win_override_has_pending(&h_override)) return false;
    uint32_t mods = 0u;
    if (down && !c->recorder) {
        if (!sb_win_override_map_has_vk(&c->overrides, k->vkCode)) {
            sb_win_override_set_swallowed(&h_override, k->vkCode, false);
            return false;
        }
        mods = hk_other_mods_down(0u);
        if ((k->flags & LLKHF_ALTDOWN) != 0u) mods |= SB_WIN_MOD_ALT;
    }
    SbWinOverrideEvent oev = {
        .vk = k->vkCode,
        .mods = mods,
        .down = down,
        .injected = false,
        .recorder_active = c->recorder,
        .headless = false,
        .hyper_held = h_hyper_held,
        .hyper_shift = c->shift != 0u,
        .is_hyper_key = c->on && k->vkCode == hk_hyper_vk(c->key),
    };
    SbWinOverrideAction act = sb_win_override_step(&h_override, &c->overrides, oev);
    // Mark Hyperkey chorded so releasing it quickly does not fire its bare-tap action (#1864).
    if (act.swallow && down && h_hyper_held) h_hyper_chorded = true;
    if (act.fire_id != 0u && c->host != 0u) {
        // Let Windows finish suppressing the key before SendInput or the UI event lock.
        if (act.send_mask) h_override.mask_pending = true;
        if (!PostThreadMessageW(GetCurrentThreadId(), SB_HK_MSG_FIRE_OVERRIDE, (WPARAM)c->host, (LPARAM)act.fire_id)) {
            // The queue is full. Preserve the already swallowed shortcut and mask ordering.
            hk_flush_override_mask();
            (void)blood_ui_post_event(c->host, SWITCHBLADE_EV_HOTKEY, 0u, (int64_t)act.fire_id, 0);
        }
    }
    return act.swallow;
}

// Optional desktop-host hook resolved by libs/ui/win/shell_win.c via /alternatename.
// Passing vk == 0 removes `id` and stops the hook thread when no other consumer remains.
uint64_t blood_win_set_override_hotkey(uint64_t host, uint32_t id, uint32_t vk, uint32_t mods);
uint64_t blood_win_set_override_hotkey(uint64_t host, uint32_t id, uint32_t vk, uint32_t mods) {
    if (vk == 0u) {
        AcquireSRWLockExclusive(&g_hk_lock);
        bool changed = sb_win_override_map_unbind(&g_hk_overrides, id);
        ReleaseSRWLockExclusive(&g_hk_lock);
        if (!changed) return 0u;
        (void)hk_refresh();
        return 1u;
    }
    if (host == 0u || ui_win_hwnd_for_host(host) == NULL) return 0u;
    AcquireSRWLockExclusive(&g_hk_lock);
    SbWinOverrideMap prev = g_hk_overrides;
    bool bound = sb_win_override_map_bind(&g_hk_overrides, id, vk, mods);
    if (bound) g_hk_host = host;
    ReleaseSRWLockExclusive(&g_hk_lock);
    if (!bound) return 0u;
    if (!hk_refresh()) {
        AcquireSRWLockExclusive(&g_hk_lock);
        g_hk_overrides = prev;
        ReleaseSRWLockExclusive(&g_hk_lock);
        return 0u;
    }
    return 1u;
}
