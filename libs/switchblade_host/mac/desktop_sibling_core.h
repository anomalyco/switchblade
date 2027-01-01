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
    SB_MAC_AX_PENDING  = 1u,
    SB_MAC_AX_READY    = 2u,
    SB_MAC_AX_SECURE   = 4u,
    SB_MAC_AX_NO_FOCUS = 7u,
    SB_MAC_AX_CHANGED  = 9u,
};

// Bounded window for an accepted panel hide-yield to move activation to its external target
// before a transient orderOut sibling promotion is treated as abandoned and latches displaced.
#define SB_MAC_YIELD_TIMEOUT_NS 500000000uLL

// Mirrors UiMacYieldPhase in libs/ui/mac/ui_abi.h (verified by _Static_assert in desktop_internal.h).
enum {
    SB_MAC_YIELD_NONE        = 0u,
    SB_MAC_YIELD_ORDER_OUT   = 1u,
    SB_MAC_YIELD_DISPATCHING = 2u,
    SB_MAC_YIELD_IN_FLIGHT   = 3u,
};

typedef struct {
    uint64_t token;
    int32_t  target_pid;
    uint32_t phase;
} SbMacYieldState;

typedef struct {
    uint64_t  token;       // 0 when no transient sibling promotion is pending.
    int32_t   target_pid;  // External PID being yielded to (equals ax_pid when armed).
    uintptr_t win;         // Promoted detached standard sibling window token.
    uint64_t  deadline_ns; // Monotonic deadline; at or after this, latch displaced.
} SbMacPendingSiblingYield;

typedef enum {
    SB_MAC_YIELD_STATUS_CLEAR     = 0, // No pending promotion (none armed, or cleanly confirmed).
    SB_MAC_YIELD_STATUS_PENDING   = 1, // Awaiting target activation (fail closed for pin/paste).
    SB_MAC_YIELD_STATUS_DISPLACED = 2, // Failed, cancelled, mismatched, or expired -> latch displaced.
} SbMacYieldStatus;

typedef enum {
    SB_MAC_SIB_KEY_IGNORE   = 0, // ax_pid <= 0 (empty or over_sibling snapshot); keep undisplaced.
    SB_MAC_SIB_KEY_DEFER    = 1, // Transient promotion inside orderOut of a yield to ax_pid.
    SB_MAC_SIB_KEY_DISPLACE = 2, // Genuine or unsafe sibling key transition; latch displaced.
} SbMacSiblingKeyAction;

// True when a detached standard sibling becoming key displaces the current AX snapshot.
// Latches for any external-app snapshot (so A -> sibling -> A stays displaced because returning
// to A never clears it). Leaves over_sibling snapshots (ax_pid == 0) undisplaced so a panel
// re-show cannot drop over_sibling and fall back to last_external_pid or a stale front app.
static inline bool sb_mac_sibling_key_displaces_ax(int32_t ax_pid) {
    return ax_pid > 0;
}

// Reconciles a deferred transient sibling promotion against the UI shell's live yield state and
// monotonic clock. Clears *pending and returns DISPLACED whenever the yield failed, was cancelled
// or superseded, changed target PID, or expired.
static inline SbMacYieldStatus sb_mac_sync_pending_yield(
    SbMacPendingSiblingYield *pending,
    int32_t ax_pid,
    bool ax_displaced,
    bool ax_over_sibling,
    SbMacYieldState cur,
    uint64_t now_ns
) {
    if (!pending || pending->token == 0uLL) {
        return SB_MAC_YIELD_STATUS_CLEAR;
    }
    if (ax_displaced || ax_over_sibling || ax_pid <= 0) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return (ax_displaced || (ax_over_sibling && ax_pid > 0))
            ? SB_MAC_YIELD_STATUS_DISPLACED
            : SB_MAC_YIELD_STATUS_CLEAR;
    }
    bool valid_phase = (cur.phase == SB_MAC_YIELD_ORDER_OUT ||
                        cur.phase == SB_MAC_YIELD_DISPATCHING ||
                        cur.phase == SB_MAC_YIELD_IN_FLIGHT);
    if (!valid_phase ||
        cur.token != pending->token ||
        cur.target_pid != pending->target_pid ||
        pending->target_pid != ax_pid ||
        now_ns >= pending->deadline_ns) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_YIELD_STATUS_DISPLACED;
    }
    return SB_MAC_YIELD_STATUS_PENDING;
}

// Handles a detached standard sibling becoming key. Defers displacement ONLY while synchronously
// inside [panel orderOut:nil] (SB_MAC_YIELD_ORDER_OUT) for a yield targeting this exact external
// ax_pid. Any other transition (including DISPATCHING, IN_FLIGHT, NONE, a different target PID,
// a second distinct sibling window, or a prior unresolved yield) immediately displaces.
static inline SbMacSiblingKeyAction sb_mac_on_sibling_key(
    SbMacPendingSiblingYield *pending,
    int32_t self_pid,
    int32_t ax_pid,
    bool ax_displaced,
    bool ax_over_sibling,
    uintptr_t win,
    SbMacYieldState cur,
    uint64_t now_ns
) {
    if (!sb_mac_sibling_key_displaces_ax(ax_pid)) {
        if (pending) *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_SIB_KEY_IGNORE;
    }
    if (ax_displaced || ax_over_sibling || win == 0u || !pending) {
        if (pending) *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_SIB_KEY_DISPLACE;
    }
    if (cur.phase != SB_MAC_YIELD_ORDER_OUT ||
        cur.token == 0uLL ||
        cur.target_pid <= 0 ||
        cur.target_pid == self_pid ||
        cur.target_pid != ax_pid) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_SIB_KEY_DISPLACE;
    }
    if (pending->token != 0uLL) {
        if (pending->token == cur.token &&
            pending->target_pid == cur.target_pid &&
            pending->win == win &&
            now_ns < pending->deadline_ns) {
            return SB_MAC_SIB_KEY_DEFER;
        }
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_SIB_KEY_DISPLACE;
    }
    uint64_t deadline = (now_ns > UINT64_MAX - SB_MAC_YIELD_TIMEOUT_NS)
        ? UINT64_MAX
        : (now_ns + SB_MAC_YIELD_TIMEOUT_NS);
    *pending = (SbMacPendingSiblingYield){
        .token = cur.token,
        .target_pid = cur.target_pid,
        .win = win,
        .deadline_ns = deadline,
    };
    return SB_MAC_SIB_KEY_DEFER;
}

typedef struct {
    int32_t  self_pid;
    int32_t  ax_pid;
    bool     ax_displaced;
    bool     ax_over_sibling;
    int32_t  activated_pid; // > 0 on NSWorkspaceDidActivateApplicationNotification, 0 on app resign.
    int32_t  front_pid;     // Current non-terminated frontmostApplication PID (0 if none).
    bool     app_active;    // True while NSApp is still active.
    bool     sibling_is_key;
    SbMacYieldState cur;
    uint64_t now_ns;
} SbMacYieldResolveInput;

// Resolves a deferred transient sibling promotion on app activation or NSApp resign-active.
// Confirms (clears *pending and returns CLEAR) only once the yield is IN_FLIGHT, NSApp is no
// longer active, no detached sibling is key, and the yielded target is frontmost before deadline.
static inline SbMacYieldStatus sb_mac_resolve_pending_yield(
    SbMacPendingSiblingYield *pending,
    SbMacYieldResolveInput in
) {
    SbMacYieldStatus st = sb_mac_sync_pending_yield(
        pending, in.ax_pid, in.ax_displaced, in.ax_over_sibling, in.cur, in.now_ns);
    if (st != SB_MAC_YIELD_STATUS_PENDING) return st;
    if (in.activated_pid > 0 && in.activated_pid != pending->target_pid) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_YIELD_STATUS_DISPLACED;
    }
    if (in.front_pid > 0 && in.front_pid != in.self_pid && in.front_pid != pending->target_pid) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_YIELD_STATUS_DISPLACED;
    }
    if (in.cur.phase == SB_MAC_YIELD_IN_FLIGHT &&
        !in.app_active &&
        !in.sibling_is_key &&
        in.front_pid == pending->target_pid) {
        *pending = (SbMacPendingSiblingYield){ 0 };
        return SB_MAC_YIELD_STATUS_CLEAR;
    }
    return SB_MAC_YIELD_STATUS_PENDING;
}

// Gates an AxReady front-state result on pending-yield resolution: keeps ax_wait_for_front
// polling (AxNoFocus) while awaiting confirmation, and fails closed (AxChanged) on displacement.
static inline uint8_t sb_mac_gate_ax_front_result(uint8_t front_status, SbMacYieldStatus yield_status) {
    if (front_status != SB_MAC_AX_READY) return front_status;
    if (yield_status == SB_MAC_YIELD_STATUS_PENDING) return SB_MAC_AX_NO_FOCUS;
    if (yield_status == SB_MAC_YIELD_STATUS_DISPLACED) return SB_MAC_AX_CHANGED;
    return front_status;
}

// Status reported (with empty target and payload) by switchblade_mac_ax_read_context while a
// detached sibling holds key. Preserves AxPending for an awaiting command capture during an
// active transient orderOut yield so a stale prior-summon wake does not abort the handoff.
static inline uint8_t sb_mac_sibling_key_read_status(
    bool ax_over_sibling, bool ax_command, uint8_t ax_status, SbMacYieldStatus yield_status
) {
    if (ax_over_sibling) return SB_MAC_AX_NO_FOCUS;
    if (yield_status == SB_MAC_YIELD_STATUS_PENDING && ax_command && ax_status == SB_MAC_AX_PENDING) {
        return SB_MAC_AX_PENDING;
    }
    return SB_MAC_AX_CHANGED;
}

// True when a deferred 70 ms paste-back may still post into prev_pid.
// Pastes that hid the panel (panel_visible) fail closed on over_sibling and, when targeting
// ax_pid, on displacement or any unresolved/failed yield. Hidden-panel pastes target the live
// frontmost app independently of an older summon's displaced flag, while still refusing to post
// during an unresolved transient yield.
static inline bool sb_mac_paste_ctx_ok(
    uint64_t cur_seq, uint64_t expected_seq, bool panel_visible,
    int32_t ax_pid, int32_t prev_pid, bool ax_displaced, bool ax_over_sibling,
    SbMacYieldStatus yield_status
) {
    if (cur_seq != expected_seq) return false;
    if (yield_status == SB_MAC_YIELD_STATUS_PENDING) return false;
    if (panel_visible) {
        if (ax_over_sibling) return false;
        if (ax_pid > 0 && ax_pid == prev_pid &&
            (ax_displaced || yield_status != SB_MAC_YIELD_STATUS_CLEAR)) {
            return false;
        }
    }
    return true;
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
