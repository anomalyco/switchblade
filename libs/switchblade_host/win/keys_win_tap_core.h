// Pure state machine for the opt-in solo Windows-key tap (#389). No Win32 headers so unit tests
// run on any host. Never swallows a key: Win+<key> chords keep working and Win cannot stick.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "keys_win_core.h"

// Sentinel keycode passed to switchblade_mac_set_summon_keys with mods == SB_WIN_MOD_CTRL (Win).
// Mirrors SUMMON_KEY_WIN_TAP in src/host/host_surface.blood.
#define SB_WIN_SUMMON_KEY_TAP 0xFFFCu

// SWITCHBLADE_EV_HOTKEY id reporting a clean tap to the focused hotkey recorder. Sits between
// HOTKEY_TOGGLE_ID (1) and HOTKEY_CUSTOM_BASE (100); mirrors HOTKEY_RECORDER_WIN_TAP_ID.
#define SB_WIN_TAP_RECORDER_ID 2

// Holding Win this long is not a tap, so releasing it opens Start as usual.
#define SB_WIN_TAP_MAX_MS 1000u

// Values for the `mode` argument of switchblade_win_keys_set_summon.
#define SB_WIN_SUMMON_MODE_NONE 0u
#define SB_WIN_SUMMON_MODE_COPILOT 1u
#define SB_WIN_SUMMON_MODE_TAP 2u

static inline bool sb_win_is_tap_summon(uint64_t key_code, uint64_t mods) {
    return key_code == (uint64_t)SB_WIN_SUMMON_KEY_TAP && mods == (uint64_t)SB_WIN_MOD_CTRL;
}

static inline uint64_t sb_win_summon_mode(uint64_t key_code, uint64_t mods) {
    if (sb_win_is_copilot_summon(key_code, mods)) return SB_WIN_SUMMON_MODE_COPILOT;
    if (sb_win_is_tap_summon(key_code, mods)) return SB_WIN_SUMMON_MODE_TAP;
    return SB_WIN_SUMMON_MODE_NONE;
}

static inline bool sb_win_tap_is_win(uint32_t vk) {
    return vk == SB_WIN_VK_LWIN || vk == SB_WIN_VK_RWIN;
}

// Who receives a clean tap.
typedef enum {
    SB_WIN_TAP_OFF = 0,
    SB_WIN_TAP_SUMMON = 1,
    SB_WIN_TAP_RECORDER = 2,
} SbWinTapTarget;

typedef struct {
    uint32_t vk; // VK_LWIN or VK_RWIN while a tap is armed, else 0
    SbWinTapTarget target;
    uint64_t down_ms;
} SbWinTapState;

typedef struct {
    uint32_t vk;
    bool down;
    bool injected;
    // True when `vk` was already held before this event (auto-repeat, or held since before arming).
    bool was_down;
    // True when any other key, modifier, Hyperkey, or mouse button is held. Read on Win down only.
    bool other_held;
    uint64_t now_ms;
} SbWinTapEvent;

static inline bool sb_win_tap_armed(const SbWinTapState *st) {
    return st->vk != 0u;
}

static inline void sb_win_tap_reset(SbWinTapState *st) {
    st->vk = 0u;
    st->target = SB_WIN_TAP_OFF;
    st->down_ms = 0u;
}

static inline bool sb_win_tap_expired(const SbWinTapState *st, uint64_t now_ms) {
    return now_ms < st->down_ms || now_ms - st->down_ms >= (uint64_t)SB_WIN_TAP_MAX_MS;
}

// Step one keyboard event. Returns the target of a completed tap, or SB_WIN_TAP_OFF.
// Any other key cancels; a tap whose target changed mid-press (recorder opened or closed) is dropped.
static inline SbWinTapTarget sb_win_tap_step(SbWinTapState *st, SbWinTapTarget target, SbWinTapEvent ev) {
    if (ev.vk == 0xE8u || ev.vk == 0xFCu) return SB_WIN_TAP_OFF;
    if (ev.injected) {
        sb_win_tap_reset(st);
        return SB_WIN_TAP_OFF;
    }
    if (target == SB_WIN_TAP_OFF || !sb_win_tap_is_win(ev.vk)
        || (sb_win_tap_armed(st) && st->target != target)) {
        sb_win_tap_reset(st);
        return SB_WIN_TAP_OFF;
    }
    if (ev.down) {
        if (ev.was_down) {
            if (sb_win_tap_armed(st) && sb_win_tap_expired(st, ev.now_ms)) sb_win_tap_reset(st);
            return SB_WIN_TAP_OFF;
        }
        bool other_armed = sb_win_tap_armed(st) && st->vk != ev.vk;
        sb_win_tap_reset(st);
        if (other_armed || ev.other_held) return SB_WIN_TAP_OFF;
        st->vk = ev.vk;
        st->target = target;
        st->down_ms = ev.now_ms;
        return SB_WIN_TAP_OFF;
    }
    bool fired = st->vk == ev.vk && !sb_win_tap_expired(st, ev.now_ms);
    sb_win_tap_reset(st);
    return fired ? target : SB_WIN_TAP_OFF;
}

// Step one mouse event while armed. Returns true when this event disarmed the tap.
static inline bool sb_win_tap_mouse(SbWinTapState *st, bool cancels, bool injected, uint64_t now_ms) {
    if (!sb_win_tap_armed(st)) return false;
    if (!(cancels && !injected) && !sb_win_tap_expired(st, now_ms)) return false;
    sb_win_tap_reset(st);
    return true;
}

// The shared WH_MOUSE_LL hook stays up while double-tap is bound or a Win tap is armed.
static inline bool sb_win_mouse_hook_wanted(uint32_t double_tap_mask, const SbWinTapState *st) {
    return double_tap_mask != 0u || sb_win_tap_armed(st);
}

// Physical keyboard and mouse VK ranges checked for pre-held keys. Skips IME, VK_PACKET and masks.
static inline bool sb_win_tap_blocks_when_held(uint32_t vk) {
    static const uint8_t ranges[][2] = {
        { 0x01, 0x06 }, { 0x08, 0x09 }, { 0x0D, 0x0D }, { 0x10, 0x14 }, { 0x1B, 0x1B },
        { 0x20, 0x39 }, { 0x41, 0x5A }, { 0x5B, 0x5D }, { 0x60, 0x87 }, { 0x90, 0x91 },
        { 0xA0, 0xA5 }, { 0xBA, 0xC0 }, { 0xDB, 0xDF }, { 0xE2, 0xE2 },
    };
    for (unsigned i = 0u; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
        if (vk >= ranges[i][0] && vk <= ranges[i][1]) return true;
    }
    return false;
}
