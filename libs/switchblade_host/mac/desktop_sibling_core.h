// Pure C23 helpers for macOS detached-sibling AX/paste targeting and panel key-reassert decisions.
// Kept free of AppKit/Foundation headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t self_pid;
    int32_t front_pid;
    bool front_is_loginwindow;
    int32_t last_external_pid;
    bool last_external_valid;
    bool sibling_is_key;
    bool panel_already_key;
    bool prev_over_sibling;
    bool prev_displaced;
} SbMacCaptureInput;

typedef struct {
    int32_t target_pid;   // 0 when no external app may be targeted (fail closed).
    bool over_sibling;    // True when invoked over a detached standard sibling window.
    bool update_last_ext; // True when front_pid should refresh last_external_pid.
} SbMacCapturePlan;

// Resolve the external AX/paste target for a summon or hidden capture.
// When a detached standard sibling window holds key focus (or the panel is re-shown while
// already key after being summoned over one), fail closed with target_pid == 0 and never
// fall back to last_external_pid or a stale NSWorkspace frontmostApplication.
static inline SbMacCapturePlan sb_mac_plan_ax_capture(SbMacCaptureInput in) {
    bool over_sib = in.sibling_is_key ||
                    (in.panel_already_key && in.prev_over_sibling && !in.prev_displaced);
    if (over_sib) {
        return (SbMacCapturePlan){ .target_pid = 0, .over_sibling = true, .update_last_ext = false };
    }
    if (in.front_pid > 0 && in.front_pid != in.self_pid && !in.front_is_loginwindow) {
        return (SbMacCapturePlan){ .target_pid = in.front_pid, .over_sibling = false, .update_last_ext = true };
    }
    if (in.last_external_valid && in.last_external_pid > 0 && in.last_external_pid != in.self_pid) {
        return (SbMacCapturePlan){ .target_pid = in.last_external_pid, .over_sibling = false, .update_last_ext = false };
    }
    return (SbMacCapturePlan){ .target_pid = 0, .over_sibling = false, .update_last_ext = false };
}

typedef struct {
    bool panel_visible;
    bool ax_over_sibling;
    bool sibling_is_key;
    int32_t self_pid;
    int32_t ax_pid;
    int32_t front_pid;
    int32_t last_external_pid;
} SbMacPasteTargetInput;

// Resolve the external PID for paste-back, or 0 to refuse (caller falls back to copy-only).
// Never falls back to last_external_pid or front_pid when the panel was summoned over a
// detached sibling window or a detached sibling currently holds key focus.
static inline int32_t sb_mac_resolve_paste_target_pid(SbMacPasteTargetInput in) {
    if (in.sibling_is_key) return 0;
    if (in.panel_visible && in.ax_over_sibling) return 0;
    int32_t prev = in.ax_pid;
    if (!in.panel_visible) {
        if (in.front_pid > 0 && in.front_pid != in.self_pid) {
            prev = in.front_pid;
        } else if (in.ax_over_sibling) {
            return 0;
        }
    }
    if (prev <= 0 || prev == in.self_pid) {
        if (in.last_external_pid > 0 && in.last_external_pid != in.self_pid) {
            prev = in.last_external_pid;
        }
    }
    return (prev > 0 && prev != in.self_pid) ? prev : 0;
}

typedef struct {
    int32_t self_pid;
    int32_t ax_pid;
    int32_t active_pid;
    bool app_active;
    bool ax_displaced;
    uintptr_t show_sibling; // Detached sibling key when the panel was shown (0 if none).
    uintptr_t cur_sibling;  // Detached sibling currently key (0 if none).
    bool panel_saw_key;     // True once the panel actually became key during this show.
} SbMacReassertInput;

// True when switchblade_mac_reassert_panel_key may claim key focus for the shown panel.
// Allows retrying over the original summon target (including the exact detached sibling the
// panel was summoned over when the initial show never took key), while refusing to steal
// focus from a different external app, a newly focused detached sibling, or a sibling the
// user switched back to after the panel already gained key.
static inline bool sb_mac_may_reassert_panel_key(SbMacReassertInput in) {
    if (in.cur_sibling != 0u) {
        if (in.show_sibling == 0u || in.cur_sibling != in.show_sibling) return false;
        if (in.panel_saw_key) return false;
    }
    if (in.show_sibling != 0u) {
        if (in.ax_displaced) return false;
        if (!in.app_active && in.active_pid > 0 && in.active_pid != in.self_pid) return false;
    }
    if (in.ax_pid > 0 && in.active_pid > 0 &&
        in.active_pid != in.self_pid && in.active_pid != in.ax_pid) {
        return false;
    }
    return true;
}
