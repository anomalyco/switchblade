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

// Numeric AxResult codes mirrored from ax_selection.h (verified by _Static_assert in desktop_ax_mac.m).
enum {
    SB_MAC_AX_SECURE  = 4u,
    SB_MAC_AX_CHANGED = 9u,
};

// True when a detached standard sibling becoming key displaces the current AX snapshot.
// Latches for any external-app snapshot (so A -> sibling -> A stays displaced because returning
// to A never clears it). Leaves over_sibling snapshots (ax_pid == 0) undisplaced so a panel
// re-show cannot drop over_sibling and fall back to last_external_pid or a stale front app.
static inline bool sb_mac_sibling_key_displaces_ax(int32_t ax_pid) {
    return ax_pid > 0;
}

typedef struct {
    int32_t self_pid;
    int32_t ax_pid;
    uint8_t ax_status;
    bool ax_displaced;
    bool ax_over_sibling;
    bool targets_sibling;
} SbMacAiPinInput;

// True when switchblade_mac_ai_pin_target may pin the current AX snapshot before checking the
// password-manager bundle deny list.
static inline bool sb_mac_may_pin_ai_target(SbMacAiPinInput in) {
    if (in.targets_sibling || in.ax_over_sibling || in.ax_displaced) return false;
    if (in.ax_pid <= 0 || in.ax_pid == in.self_pid) return false;
    if (in.ax_status == SB_MAC_AX_SECURE) return false;
    return true;
}

typedef enum {
    SB_MAC_CMD_CAPTURE_RECAPTURE = 0, // Run ax_capture_metadata (hidden panel or sibling key).
    SB_MAC_CMD_CAPTURE_REUSE_PENDING, // Reuse visible panel's external target and mark AxPending.
    SB_MAC_CMD_CAPTURE_REUSE_KEEP,    // Reuse visible panel's snapshot and keep current status.
    SB_MAC_CMD_CAPTURE_FAIL_SIBLING,  // Fail closed (drop selection, AxNoFocus unless AxSecure).
    SB_MAC_CMD_CAPTURE_FAIL_CHANGED,  // Fail closed (drop selection, AxChanged unless AxSecure).
} SbMacCmdCaptureAction;

typedef struct {
    bool panel_visible;
    bool sibling_is_key;
    int32_t ax_pid;
    uint8_t ax_status;
    bool ax_displaced;
    bool ax_over_sibling;
} SbMacCmdCaptureInput;

// True when switchblade_mac_ai_capture_selection may reuse the visible panel's summon metadata.
// When a detached standard sibling is key, always recapture (even if a blur-exempt panel stays
// visible) so ax_capture_metadata fails closed with pid == 0, over_sibling == true, AxNoFocus.
static inline bool sb_mac_cmd_capture_reuses_palette(bool panel_visible, bool sibling_is_key) {
    return panel_visible && !sibling_is_key;
}

static inline SbMacCmdCaptureAction sb_mac_plan_cmd_capture(SbMacCmdCaptureInput in) {
    if (!sb_mac_cmd_capture_reuses_palette(in.panel_visible, in.sibling_is_key)) {
        return SB_MAC_CMD_CAPTURE_RECAPTURE;
    }
    if (in.ax_over_sibling) return SB_MAC_CMD_CAPTURE_FAIL_SIBLING;
    if (in.ax_displaced) return SB_MAC_CMD_CAPTURE_FAIL_CHANGED;
    if (in.ax_pid > 0 && in.ax_status != SB_MAC_AX_SECURE && in.ax_status != SB_MAC_AX_CHANGED) {
        return SB_MAC_CMD_CAPTURE_REUSE_PENDING;
    }
    return SB_MAC_CMD_CAPTURE_REUSE_KEEP;
}
