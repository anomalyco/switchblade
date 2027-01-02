// Internal state, inline accessors, and cross-unit helpers for Switchblade's macOS desktop glue
// (desktop_mac.m, desktop_ax_mac.m, desktop_clip_mac.m, desktop_chrome_mac.m, desktop_dispatch_mac.m, desktop_slots_mac.m).
#pragma once
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#import <ApplicationServices/ApplicationServices.h>
#import <QuartzCore/QuartzCore.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
#include "switchblade_color.h"
#include "switchblade_internal.h"
#include "switchblade_mac_util.h"
#include "panel_placement_store_mac.h"
#include "desktop_sibling_core.h"

#define DESKTOP_INTERNAL __attribute__((visibility("hidden")))
#define SWITCHBLADE_AX_SEL_CAP 16384u
// A {cursor} placeholder moves the caret at most this many grapheme clusters left, and the arrow
// burst is posted this long after the paste so the receiving app has inserted the text first.
#define DESKTOP_CURSOR_BACK_MAX 1024uLL
#define DESKTOP_CURSOR_ARROW_DELAY_MS 50

typedef struct {
    uint64_t       seq;
    pid_t          pid;
    uint64_t       parent_seq; // palette refresh may inherit only this summon's constraints
    bool           command;
    bool           displaced;    // another external app or detached sibling took focus during this invocation
    bool           over_sibling; // summoned/captured while a detached standard sibling was key
    SbMacPendingSiblingYield pending_yield; // deferred orderOut sibling promotion awaiting yield confirmation
    uint8_t        status; // AxResult in ax_selection.h (0 = none)
    char           bundle[128];
    char           app[128];
    char           win_title[256];
    char           doc_path[512];
    CFTypeRef      selection; // retained SBAXSelection, protected by ax_mu
} SwitchbladeAxSnapshot;

typedef struct SwitchbladeDesktop {
    uint64_t           host;
    bool               headless;
    bool               headless_daemon;
    _Atomic bool       visible;
    _Atomic bool       file_drag_active;
    float              corner_radius;
    uint32_t           w_pt;
    uint32_t           h_pt;
    float              scale;
    NSRect             automatic_frame;
    SBPanelSavedPlacement saved_placement;
    bool               placement_loaded;
    char               placement_path[PATH_MAX];
    _Atomic uint64_t   last_show_ns;
    DesktopPermGuard   perm_guard;
    uint64_t           summon_gen;
    // Bumped by every show and hide, so a focus check queued for an earlier show never posts.
    uint64_t           focus_check_gen;
    // Detached standard sibling holding key when the panel was shown (0 if none), and whether
    // the panel itself has already become key during this show (main thread only).
    uintptr_t          show_sibling;
    bool               panel_saw_key;
    mach_timebase_info_data_t tb;

    const char        *headless_query;
    int                headless_down_steps;
    int                headless_up_steps;
    bool               headless_pin;
    bool               has_headless_ticks;
    int                headless_ticks;
    bool               headless_actions;
    const char        *headless_actions_query;
    int                script_step;

    void              *knobs_ctrl;
    bool               knobs_want_open;
    SwitchbladeGlassKnobs    knobs;
    uint8_t           *knobs_presets_tsv;
    size_t             knobs_presets_len;

    NSStatusItem      *status_item;
    id                 status_target;
    char               status_title[160];
    char               status_meeting[160];

    void              *camera_ctrl;
    _Atomic bool       camera_active;
    SwitchbladeThumbCache   *thumbs;

    NSInteger          pb_last_change_count;
    NSInteger          pb_watch_notified_cc;
    bool               pb_watch_notified_valid;
    bool               pb_watch_enabled;
    dispatch_source_t  pb_watch_timer;
    id                 pb_watch_activity;
    char               pb_src_bundle[128];
    char               pb_src_name[128];

    pthread_mutex_t    ax_mu;
    SwitchbladeAxSnapshot    ax;
    _Atomic int32_t    last_external_pid;

    id                 screen_obs;
    id                 key_obs;
    id                 sib_key_obs;
    id                 app_resign_obs;
    id                 ax_change_obs;
    id                 ax_active_obs;
    id                 ws_app_obs;
    id                 ws_wake_obs;
    id                 ws_session_resign_obs;
    id                 ws_session_active_obs;
    id                 appearance_obs;
} SwitchbladeDesktop;

extern DESKTOP_INTERNAL _Atomic(SwitchbladeDesktop *) g_desktop;
extern DESKTOP_INTERNAL _Atomic uint64_t g_active_host;
extern DESKTOP_INTERNAL _Atomic bool     g_ax_perm_prompt_active;
extern DESKTOP_INTERNAL _Atomic uint64_t g_ax_perm_prompt_gen;

static inline SwitchbladeDesktop *desktop_current(void) {
    return atomic_load(&g_desktop);
}

static inline bool desktop_is_headless(void) {
    SwitchbladeDesktop *d = atomic_load(&g_desktop);
    return d && d->headless;
}

static inline SwitchbladeDesktop *desktop_for(uint64_t host) {
    SwitchbladeDesktop *d = atomic_load(&g_desktop);
    if (!d) return NULL;
    if (host != 0 && d->host != host) return NULL;
    return d;
}

static inline bool desktop_post_synth_key(
    CGEventSourceRef src, CGKeyCode kc, CGEventFlags flags,
    const UniChar *uni, UniCharCount uni_len
) {
    // Prepare both events before posting either, so an allocation failure cannot leave a key down.
    CGEventRef down = CGEventCreateKeyboardEvent(src, kc, true);
    if (!down) return false;
    CGEventRef up = CGEventCreateKeyboardEvent(src, kc, false);
    if (!up) { CFRelease(down); return false; }
    for (int i = 0; i < 2; i++) {
        CGEventRef ev = i == 0 ? down : up;
        CGEventSetFlags(ev, flags);
        if (uni && uni_len > 0) CGEventKeyboardSetUnicodeString(ev, uni_len, uni);
        CGEventSetIntegerValueField(ev, kCGEventSourceUserData, (int64_t)SWITCHBLADE_SYNTH_EVENT_TAG);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    return true;
}

static inline SwitchbladeDesktop *desktop_from_oc_ctx(void *host_ctx) {
    if (!host_ctx) return NULL;
    SwitchbladeDesktop *d = atomic_load(&g_desktop);
    if (!d) return NULL;
    if ((void *)d == host_ctx) return d;
    if (d->host != 0 && d->host == (uint64_t)(uintptr_t)host_ctx) return d;
    return NULL;
}

static inline uint64_t desktop_now_ns(const SwitchbladeDesktop *d) {
    uint64_t t = mach_absolute_time();
    uint64_t numer = d->tb.numer ? (uint64_t)d->tb.numer : 1uLL;
    uint64_t denom = d->tb.denom ? (uint64_t)d->tb.denom : 1uLL;
    return (t * numer) / denom;
}

static inline NSWindow *desktop_window(const SwitchbladeDesktop *d) {
    if (!d || d->headless || d->host == 0) return nil;
    void *raw = blood_mac_nswindow(d->host);
    return raw ? (__bridge NSWindow *)raw : nil;
}

// Opaque token for the currently key detached Blood UI standard sibling window while NSApp is
// active (0 when none or off the main thread).
static inline uintptr_t desktop_key_sibling_window(const SwitchbladeDesktop *d) {
    if (!d || d->headless || ![NSThread isMainThread] || !NSApp || !NSApp.isActive) return 0u;
    NSWindow *kw = NSApp.keyWindow;
    if (!kw || !kw.isVisible || kw == desktop_window(d)) return 0u;
    void *raw = (__bridge void *)kw;
    return blood_mac_is_standard_window(raw) != 0u ? (uintptr_t)raw : 0u;
}

// True when a detached standard sibling currently holds key focus, or the visible panel was
// summoned over one. Callers must fail closed instead of targeting last_external_pid.
static inline bool desktop_targets_sibling(SwitchbladeDesktop *d) {
    if (!d || d->headless) return false;
    if (desktop_key_sibling_window(d) != 0u) return true;
    if (!atomic_load(&d->visible)) return false;
    pthread_mutex_lock(&d->ax_mu);
    bool over = d->ax.over_sibling;
    pthread_mutex_unlock(&d->ax_mu);
    return over;
}

_Static_assert((unsigned)UI_MAC_YIELD_NONE == (unsigned)SB_MAC_YIELD_NONE &&
               (unsigned)UI_MAC_YIELD_ORDER_OUT == (unsigned)SB_MAC_YIELD_ORDER_OUT &&
               (unsigned)UI_MAC_YIELD_DISPATCHING == (unsigned)SB_MAC_YIELD_DISPATCHING &&
               (unsigned)UI_MAC_YIELD_IN_FLIGHT == (unsigned)SB_MAC_YIELD_IN_FLIGHT,
               "UiMacYieldPhase must match SB_MAC_YIELD_*");

static inline SbMacYieldState desktop_read_yield_state(const SwitchbladeDesktop *d) {
    if (!d || d->host == 0uLL) return (SbMacYieldState){ 0 };
    UiMacPanelYield y = blood_mac_panel_yield_state(d->host);
    return (SbMacYieldState){ .token = y.token, .target_pid = y.target_pid, .phase = y.phase };
}

// Reconciles d->ax.pending_yield under d->ax_mu, latching d->ax.displaced on failure/expiry.
static inline SbMacYieldStatus desktop_sync_pending_yield_locked(SwitchbladeDesktop *d) {
    if (d->ax.pending_yield.token == 0uLL) return SB_MAC_YIELD_STATUS_CLEAR;
    SbMacYieldStatus st = sb_mac_sync_pending_yield(
        &d->ax.pending_yield, (int32_t)d->ax.pid, d->ax.displaced, d->ax.over_sibling,
        desktop_read_yield_state(d), desktop_now_ns(d));
    if (st == SB_MAC_YIELD_STATUS_DISPLACED) d->ax.displaced = true;
    return st;
}

static inline void desktop_reconcile_pending_yield(SwitchbladeDesktop *d) {
    if (!d || d->headless) return;
    pthread_mutex_lock(&d->ax_mu);
    (void)desktop_sync_pending_yield_locked(d);
    pthread_mutex_unlock(&d->ax_mu);
}

static inline bool desktop_ax_displaced_or_pending_locked(SwitchbladeDesktop *d) {
    SbMacYieldStatus st = desktop_sync_pending_yield_locked(d);
    return d->ax.displaced || st != SB_MAC_YIELD_STATUS_CLEAR;
}

static inline bool desktop_ax_blocked_locked(SwitchbladeDesktop *d) {
    return desktop_ax_displaced_or_pending_locked(d) || d->ax.over_sibling;
}

static inline bool desktop_ax_target_state(
    SwitchbladeDesktop *d, pid_t pid, uint64_t seq, bool *out_command, SbMacYieldStatus *out_yield
) {
    pthread_mutex_lock(&d->ax_mu);
    SbMacYieldStatus ys = desktop_sync_pending_yield_locked(d);
    bool current = d->ax.seq == seq && d->ax.pid == pid && !d->ax.displaced && !d->ax.over_sibling;
    if (out_command) *out_command = d->ax.command;
    if (out_yield) *out_yield = ys;
    pthread_mutex_unlock(&d->ax_mu);
    return current;
}

static inline bool desktop_paste_ctx_ok(
    SwitchbladeDesktop *d, uint64_t expected_seq, bool panel_visible, pid_t prev_pid
) {
    pthread_mutex_lock(&d->ax_mu);
    SbMacYieldStatus ys = desktop_sync_pending_yield_locked(d);
    bool ok = sb_mac_paste_ctx_ok(
        d->ax.seq, expected_seq, panel_visible, (int32_t)d->ax.pid, (int32_t)prev_pid,
        d->ax.displaced, d->ax.over_sibling, ys);
    pthread_mutex_unlock(&d->ax_mu);
    return ok;
}

// Marks an external-app AX snapshot displaced when a detached standard sibling becomes key,
// so A -> sibling -> A cannot silently reuse a prior pin, capture, or open-dialog snapshot.
// Only a synchronous promotion inside [panel orderOut:nil] while yielding to d->ax.pid is
// deferred; it remains blocked until the target app cleanly takes focus before the deadline,
// and latches displaced on any failed, cancelled, superseded, or expired yield.
static inline bool desktop_note_sibling_key(SwitchbladeDesktop *d, void *win_raw) {
    if (!d || d->headless || !win_raw) return false;
    if (blood_mac_is_standard_window(win_raw) == 0u) return false;
    if (win_raw == (__bridge void *)desktop_window(d)) return false;
    uint64_t arm_tok = 0uLL;
    uint64_t arm_seq = 0uLL;
    uint64_t host_id = d->host;
    pthread_mutex_lock(&d->ax_mu);
    uint64_t prev_tok = d->ax.pending_yield.token;
    SbMacSiblingKeyAction act = sb_mac_on_sibling_key(
        &d->ax.pending_yield, (int32_t)getpid(), (int32_t)d->ax.pid,
        d->ax.displaced, d->ax.over_sibling, (uintptr_t)win_raw,
        desktop_read_yield_state(d), desktop_now_ns(d));
    bool displaced = (act == SB_MAC_SIB_KEY_DISPLACE);
    if (displaced) {
        d->ax.displaced = true;
    } else if (act == SB_MAC_SIB_KEY_DEFER && prev_tok == 0uLL && d->ax.pending_yield.token != 0uLL) {
        arm_tok = d->ax.pending_yield.token;
        arm_seq = d->ax.seq;
    }
    pthread_mutex_unlock(&d->ax_mu);
    if (arm_tok != 0uLL && host_id != 0uLL) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)SB_MAC_YIELD_TIMEOUT_NS),
                       dispatch_get_main_queue(), ^{
            SwitchbladeDesktop *cur = desktop_for(host_id);
            if (!cur || cur->headless) return;
            pthread_mutex_lock(&cur->ax_mu);
            if (cur->ax.seq == arm_seq && cur->ax.pending_yield.token == arm_tok) {
                cur->ax.pending_yield = (SbMacPendingSiblingYield){ 0 };
                cur->ax.displaced = true;
            }
            pthread_mutex_unlock(&cur->ax_mu);
        });
    }
    return displaced;
}

static inline SbMacYieldStatus desktop_resolve_pending_yield_with(
    SwitchbladeDesktop *d, pid_t activated_pid, pid_t front_pid, bool app_active, bool sib_key
) {
    if (!d || d->headless) return SB_MAC_YIELD_STATUS_CLEAR;
    pthread_mutex_lock(&d->ax_mu);
    SbMacYieldStatus st = sb_mac_resolve_pending_yield(&d->ax.pending_yield, (SbMacYieldResolveInput){
        .self_pid = (int32_t)getpid(),
        .ax_pid = (int32_t)d->ax.pid,
        .ax_displaced = d->ax.displaced,
        .ax_over_sibling = d->ax.over_sibling,
        .activated_pid = (int32_t)activated_pid,
        .front_pid = (int32_t)front_pid,
        .app_active = app_active,
        .sibling_is_key = sib_key,
        .cur = desktop_read_yield_state(d),
        .now_ns = desktop_now_ns(d),
    });
    if (st == SB_MAC_YIELD_STATUS_DISPLACED) d->ax.displaced = true;
    pthread_mutex_unlock(&d->ax_mu);
    return st;
}

static inline void desktop_resolve_pending_yield(SwitchbladeDesktop *d, pid_t activated_pid) {
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    pid_t front_pid = (front && !front.terminated) ? front.processIdentifier : 0;
    bool app_active = NSApp != nil && NSApp.isActive;
    bool sib_key = desktop_key_sibling_window(d) != 0u;
    (void)desktop_resolve_pending_yield_with(d, activated_pid, front_pid, app_active, sib_key);
}

static inline void desktop_note_external_app_active(SwitchbladeDesktop *d, pid_t apid) {
    if (!d || apid <= 0) return;
    pthread_mutex_lock(&d->ax_mu);
    if ((d->ax.pid && d->ax.pid != apid) || d->ax.over_sibling) {
        d->ax.displaced = true;
        d->ax.pending_yield = (SbMacPendingSiblingYield){ 0 };
    }
    bool has_pending = d->ax.pending_yield.token != 0uLL;
    pthread_mutex_unlock(&d->ax_mu);
    if (has_pending) desktop_resolve_pending_yield(d, apid);
}

static inline void desktop_note_self_app_active(SwitchbladeDesktop *d) {
    if (!d || d->headless) return;
    uintptr_t sib = desktop_key_sibling_window(d);
    if (sib != 0u) (void)desktop_note_sibling_key(d, (void *)sib);
    pthread_mutex_lock(&d->ax_mu);
    bool has_pending = d->ax.pending_yield.token != 0uLL;
    pthread_mutex_unlock(&d->ax_mu);
    if (has_pending) desktop_resolve_pending_yield(d, getpid());
}

static inline void desktop_note_app_resigned(SwitchbladeDesktop *d) {
    if (!d || d->headless) return;
    pthread_mutex_lock(&d->ax_mu);
    bool has_pending = d->ax.pending_yield.token != 0uLL;
    pthread_mutex_unlock(&d->ax_mu);
    if (has_pending) desktop_resolve_pending_yield(d, 0);
}

static inline id desktop_observe_app_resign(SwitchbladeDesktop *d, NSNotificationCenter *nc) {
    return [nc addObserverForName:NSApplicationDidResignActiveNotification
                           object:NSApp
                            queue:[NSOperationQueue mainQueue]
                       usingBlock:^(NSNotification *note) {
        (void)note;
        if (desktop_current() == d && !d->headless) desktop_note_app_resigned(d);
    }];
}

static inline bool desktop_may_reassert_panel_key(SwitchbladeDesktop *d) {
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    pthread_mutex_lock(&d->ax_mu);
    pid_t ax_pid = d->ax.pid;
    bool displaced = desktop_ax_displaced_or_pending_locked(d);
    pthread_mutex_unlock(&d->ax_mu);
    return sb_mac_may_reassert_panel_key((SbMacReassertInput){
        .self_pid = (int32_t)getpid(),
        .ax_pid = (int32_t)ax_pid,
        .active_pid = front ? (int32_t)front.processIdentifier : 0,
        .app_active = NSApp != nil && NSApp.isActive,
        .ax_displaced = displaced,
        .show_sibling = d->show_sibling,
        .cur_sibling = desktop_key_sibling_window(d),
        .panel_saw_key = d->panel_saw_key,
    });
}

static inline pid_t desktop_resolve_paste_pid(SwitchbladeDesktop *d, bool panel_visible, uint64_t *out_seq) {
    pthread_mutex_lock(&d->ax_mu);
    pid_t ax_pid = d->ax.pid;
    bool over_sib = d->ax.over_sibling;
    uint64_t seq = d->ax.seq;
    if (out_seq) *out_seq = seq;
    pthread_mutex_unlock(&d->ax_mu);
    NSRunningApplication *front = panel_visible ? nil : NSWorkspace.sharedWorkspace.frontmostApplication;
    pid_t prev = (pid_t)sb_mac_resolve_paste_target_pid((SbMacPasteTargetInput){
        .panel_visible = panel_visible,
        .ax_over_sibling = over_sib,
        .sibling_is_key = desktop_key_sibling_window(d) != 0u,
        .self_pid = (int32_t)getpid(),
        .ax_pid = (int32_t)ax_pid,
        .front_pid = front ? (int32_t)front.processIdentifier : 0,
        .last_external_pid = atomic_load(&d->last_external_pid),
    });
    // Recheck after the AppKit lookups, before accepting a ticket or changing the pasteboard.
    // A stale target must take the caller's copy-only fallback even after a permission prompt.
    return prev > 0 && desktop_paste_ctx_ok(d, seq, panel_visible, prev) ? prev : 0;
}

static inline void desktop_post_menu(SwitchbladeDesktop *d, int32_t a, int32_t b) {
    if (!d || d->host == 0) return;
    (void)blood_ui_post_event(d->host, SWITCHBLADE_EV_MENU, 0u, a, b);
}

static inline NSRect launcher_card_screen_rect(const SwitchbladeDesktop *d) {
    NSWindow *win = desktop_window(d);
    if (!win) return NSMakeRect(200, 300, 750, 460);
    return win.frame;
}

static inline NSRect desktop_resolve_panel_frame(
    SwitchbladeDesktop *d, NSRect screen_frame, NSRect work, CGFloat scale, NSRect current
) {
    return panel_placement_store_apply(
        screen_frame, work, NSMakeSize(d->w_pt, d->h_pt), scale, current,
        &d->automatic_frame, &d->saved_placement, &d->placement_loaded, d->placement_path
    );
}

static inline void desktop_save_panel_placement(
    SwitchbladeDesktop *d, NSRect frame, NSRect work,
    bool snap_x, uint8_t snap_y, CGFloat anchor_h
) {
    if (!d) return;
    SBPanelSavedPlacement next = panel_placement_capture(frame, work, snap_x, snap_y, anchor_h);
    if (!next.valid) return;
    d->saved_placement = next;
    d->placement_loaded = true;
    if (d->placement_path[0] != '\0') {
        (void)panel_placement_store_save(d->placement_path, &next);
    }
}

static inline void desktop_reset_panel_placement(SwitchbladeDesktop *d) {
    if (!d) return;
    panel_placement_store_reset(
        &d->automatic_frame, &d->saved_placement, &d->placement_loaded, d->placement_path
    );
}

// ax_access_mac.m
DESKTOP_INTERNAL void ax_access_watch(SwitchbladeDesktop *d);
DESKTOP_INTERNAL void ax_access_unwatch(SwitchbladeDesktop *d);
DESKTOP_INTERNAL void ax_access_on_key(void);
DESKTOP_INTERNAL void ax_request_access(void);

// desktop_mac.m
DESKTOP_INTERNAL void     desktop_position_panel_on_active_screen(SwitchbladeDesktop *d);
DESKTOP_INTERNAL void     desktop_yield_window_for_system_ui(void);
DESKTOP_INTERNAL void     desktop_reassert_key(SwitchbladeDesktop *d, bool restore_status_level);
DESKTOP_INTERNAL void     on_async_data_ready(void *ctx, int32_t menu_a);
DESKTOP_INTERNAL void     pasteboard_restore_if_unchanged(SwitchbladeDesktop *d, NSInteger written_cc);
DESKTOP_INTERNAL bool     desktop_paste_verified_text(SwitchbladeDesktop *d, pid_t pid, uint64_t seq, NSString *answer);
typedef enum { PasteCancelled, PastePartial, PasteSent } PasteDispatch;
DESKTOP_INTERNAL PasteDispatch desktop_paste_verified(SwitchbladeDesktop *d, pid_t pid, uint64_t seq, NSString *answer);
DESKTOP_INTERNAL bool     desktop_prepare_paste_target(SwitchbladeDesktop *d, pid_t *out_prev_pid, uint64_t *out_expected_seq, bool *out_panel_visible);
DESKTOP_INTERNAL bool     desktop_paste_tx_write(SwitchbladeDesktop *d, bool restore_on_fail, NSInteger *out_written_cc, bool (^write_pb)(NSPasteboard *pb));
DESKTOP_INTERNAL int32_t desktop_paste_ticket(void);
DESKTOP_INTERNAL uint64_t desktop_run_paste_back_tx(uint64_t host, SwitchbladeDesktop *d, bool restore_on_fail, uint64_t cursor_back, bool (^write_pb)(NSPasteboard *pb));

// desktop_ax_mac.m
DESKTOP_INTERNAL void             ax_init_global_timeout(void);
DESKTOP_INTERNAL dispatch_queue_t ax_serial_queue(void);
DESKTOP_INTERNAL bool             ax_selection_matches(SwitchbladeDesktop *d, pid_t pid, uint64_t seq);
DESKTOP_INTERNAL uint64_t         ax_capture_metadata(SwitchbladeDesktop *d);
DESKTOP_INTERNAL void             ax_capture_after_show(SwitchbladeDesktop *d, uint64_t seq);
DESKTOP_INTERNAL CGKeyCode        layout_cmd_keycode_for_char(unichar target, CGKeyCode fallback);
DESKTOP_INTERNAL bool             desktop_target_still_focused(pid_t target_pid);
DESKTOP_INTERNAL bool             desktop_post_left_arrows(CGEventSourceRef src, pid_t target_pid, uint64_t cursor_back);

// desktop_clip_mac.m
DESKTOP_INTERNAL bool pasteboard_items_have_lazy_promises(NSArray<NSPasteboardItem *> *items);
DESKTOP_INTERNAL bool pasteboard_has_lazy_promises(NSPasteboard *pb);
DESKTOP_INTERNAL void switchblade_clip_mark_seen(SwitchbladeDesktop *d, NSInteger cc);
DESKTOP_INTERNAL void switchblade_clip_watch_shutdown(SwitchbladeDesktop *d);

// desktop_chrome_mac.m
DESKTOP_INTERNAL void     desktop_cancel_summon_motion(NSWindow *win, bool reset_alpha);
DESKTOP_INTERNAL void     desktop_begin_summon_lift(SwitchbladeDesktop *d, NSWindow *win);
DESKTOP_INTERNAL uint64_t desktop_open_pref_pane(NSString *spec);
DESKTOP_INTERNAL void     desktop_sync_keep_awake_status(bool active);
DESKTOP_INTERNAL void     desktop_drag_snap_cancel(void);

// system_mac.m
DESKTOP_INTERNAL bool     desktop_keep_awake_status(void);
DESKTOP_INTERNAL bool     desktop_keep_awake_disable(void);

// desktop_drag_mac.m
DESKTOP_INTERNAL void     desktop_drag_attach(uint64_t host);
DESKTOP_INTERNAL void     desktop_drag_detach(uint64_t host);

// desktop_dispatch_mac.m
DESKTOP_INTERNAL void     parse_headless_argv(SwitchbladeDesktop *d);
