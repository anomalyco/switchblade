// macOS Text Input Sources (TIS) bridge for the opt-in preferred keyboard layout on summon (#430).
// Two-phase switch: prepare captures the pre-show source and holds buffered summon-key replay;
// commit runs only after the panel is key and its NSTextInputContext is active, then pumps replay.
// All desktop_for() checks and TIS calls execute on the main thread.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

#include "desktop_internal.h"
#include "input_source_core.h"
#include "running_app_pid_mac.h"
#include "../../ui/mac/shortcut_mac.h"

_Static_assert(sizeof(UniChar) == sizeof(uint16_t), "UniChar must be 16-bit UTF-16");

#ifndef SB_TIS_COPY_CURRENT
#define SB_TIS_COPY_CURRENT TISCopyCurrentKeyboardInputSource
#endif
#ifndef SB_TIS_COPY_ASCII
#define SB_TIS_COPY_ASCII TISCopyCurrentASCIICapableKeyboardInputSource
#endif
#ifndef SB_TIS_CREATE_LIST
#define SB_TIS_CREATE_LIST TISCreateInputSourceList
#endif
#ifndef SB_TIS_GET_PROP
#define SB_TIS_GET_PROP TISGetInputSourceProperty
#endif
#ifndef SB_TIS_SELECT
#define SB_TIS_SELECT TISSelectInputSource
#endif
#ifndef SB_IS_SECURE_INPUT
#define SB_IS_SECURE_INPUT IsSecureEventInputEnabled
#endif
#ifndef SB_UC_KEY_TRANSLATE
#define SB_UC_KEY_TRANSLATE UCKeyTranslate
#endif
#ifndef SB_LM_GET_KBD_TYPE
#define SB_LM_GET_KBD_TYPE LMGetKbdType
#endif
#ifndef SB_IS_DESKTOP_FOR
#define SB_IS_DESKTOP_FOR desktop_for
#endif
#ifndef SB_IS_PANEL_KEY
static bool is_panel_is_key(NSWindow *win) {
    return win && win.isVisible && win.isKeyWindow;
}
#define SB_IS_PANEL_KEY is_panel_is_key
#endif
#ifndef SB_IS_ACTIVATE_IC
static void is_activate_input_context(NSWindow *win) {
    if (!win) return;
    NSResponder *fr = win.firstResponder;
    if (![fr isKindOfClass:[NSView class]]) return;
    NSTextInputContext *ic = [(NSView *)fr inputContext];
    if (ic && [NSTextInputContext currentInputContext] != ic) {
        [ic activate];
    }
}
#define SB_IS_ACTIVATE_IC is_activate_input_context
#endif
#ifndef SB_IS_RESOLVE_PID
#define SB_IS_RESOLVE_PID sb_running_app_resolve_pid
#endif

// Keep self intact for activating panels. Use the activation observer's identity for
// script-launched apps reporting -1, and decline a switch if lookup fails.
static int32_t is_front_identity(NSRunningApplication *front, int32_t raw) {
    if (raw > 0) return raw;
    int32_t resolved = SB_IS_RESOLVE_PID(front, getpid());
    return resolved > 0 ? resolved : -1;
}

#ifndef SB_IS_FRONT_PID
static int32_t is_front_pid(bool *out_loginwindow) {
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    if (out_loginwindow) {
        *out_loginwindow = front && [front.bundleIdentifier isEqualToString:@"com.apple.loginwindow"];
    }
    return front ? is_front_identity(front, front.processIdentifier) : 0;
}
#define SB_IS_FRONT_PID is_front_pid
#endif
#ifndef SB_IS_SELF_PID
static int32_t is_self_pid(void) {
    return (int32_t)getpid();
}
#define SB_IS_SELF_PID is_self_pid
#endif

static SbInputSourceSession g_is_session;
static TISInputSourceRef    g_is_prev_ref = NULL;
static TISInputSourceRef    g_is_replay_ref = NULL;
static bool                 g_is_replay_dead = false;
static _Atomic bool         g_is_has_session = false;
static id                   g_is_term_obs = nil;

static void is_on_main(void (^block)(void)) {
    if ([NSThread isMainThread]) block();
    else dispatch_sync(dispatch_get_main_queue(), block);
}

static SwitchbladeDesktop *is_live_desktop_on_main(uint64_t host) {
    if (host == 0uLL) return NULL;
    SwitchbladeDesktop *d = SB_IS_DESKTOP_FOR(host);
    return (d && !d->headless) ? d : NULL;
}

static void is_sync_has_session(void) {
    bool has = g_is_session.phase != SB_IS_IDLE || g_is_prev_ref != NULL || g_is_replay_ref != NULL;
    atomic_store_explicit(&g_is_has_session, has, memory_order_release);
}

static void is_clear_prev_ref(void) {
    if (g_is_prev_ref) {
        CFRelease(g_is_prev_ref);
        g_is_prev_ref = NULL;
    }
}

static void is_clear_replay_ref(void) {
    if (g_is_replay_ref) {
        CFRelease(g_is_replay_ref);
        g_is_replay_ref = NULL;
    }
    g_is_replay_dead = false;
}

static void is_install_terminate_observer(void) {
    if (g_is_term_obs) return;
    g_is_term_obs = [[NSNotificationCenter defaultCenter]
        addObserverForName:NSApplicationWillTerminateNotification
                    object:nil
                     queue:nil
                usingBlock:^(NSNotification *note) {
        (void)note;
        switchblade_input_source_restore();
    }];
}

static bool is_prop_bool(TISInputSourceRef src, CFStringRef key) {
    if (!src) return false;
    CFTypeRef v = SB_TIS_GET_PROP(src, key);
    return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)v);
}

static bool is_source_usable(TISInputSourceRef src) {
    return src && is_prop_bool(src, kTISPropertyInputSourceIsEnabled) &&
           is_prop_bool(src, kTISPropertyInputSourceIsSelectCapable);
}

static bool is_source_is_layout(TISInputSourceRef src) {
    if (!src) return false;
    CFTypeRef t = SB_TIS_GET_PROP(src, kTISPropertyInputSourceType);
    return t && CFGetTypeID(t) == CFStringGetTypeID() &&
           CFStringCompare((CFStringRef)t, kTISTypeKeyboardLayout, 0) == kCFCompareEqualTo;
}

static const UCKeyboardLayout *is_layout_data(TISInputSourceRef src) {
    if (!is_source_is_layout(src)) return NULL;
    CFTypeRef v = SB_TIS_GET_PROP(src, kTISPropertyUnicodeKeyLayoutData);
    if (!v || CFGetTypeID(v) != CFDataGetTypeID()) return NULL;
    CFDataRef data = (CFDataRef)v;
    if (CFDataGetLength(data) < (CFIndex)sizeof(UCKeyboardLayout)) return NULL;
    return (const UCKeyboardLayout *)CFDataGetBytePtr(data);
}

static void is_set_replay_source(TISInputSourceRef src) {
    is_clear_replay_ref();
    if (src && is_layout_data(src) != NULL) {
        g_is_replay_ref = (TISInputSourceRef)CFRetain(src);
    }
}

static bool is_copy_prop_utf8(TISInputSourceRef src, CFStringRef key, char *dst, size_t cap) {
    if (!dst || cap == 0u) return false;
    dst[0] = '\0';
    if (!src) return false;
    CFTypeRef v = SB_TIS_GET_PROP(src, key);
    if (!v || CFGetTypeID(v) != CFStringGetTypeID()) return false;
    return CFStringGetCString((CFStringRef)v, dst, (CFIndex)cap, kCFStringEncodingUTF8) && dst[0] != '\0';
}

static bool is_select_source(TISInputSourceRef src) {
    if (!src || SB_TIS_SELECT(src) != noErr) return false;
    layout_keycode_cache_invalidate();
    return true;
}

// Enabled, user-selectable keyboard input sources (excludes non-selectable parent IME bundles,
// palettes, and disabled layouts), optionally narrowed by ID or ASCII capability.
// Caller releases the returned CFArrayRef.
static CFArrayRef is_copy_sources_filtered(const char *want_id, bool ascii_only) {
    const void *keys[4];
    const void *vals[4];
    CFIndex count = 0;
    keys[count] = kTISPropertyInputSourceCategory;
    vals[count++] = kTISCategoryKeyboardInputSource;
    keys[count] = kTISPropertyInputSourceIsSelectCapable;
    vals[count++] = kCFBooleanTrue;
    keys[count] = kTISPropertyInputSourceIsEnabled;
    vals[count++] = kCFBooleanTrue;
    CFStringRef id_cf = NULL;
    if (want_id) {
        id_cf = CFStringCreateWithCString(kCFAllocatorDefault, want_id, kCFStringEncodingUTF8);
        if (!id_cf) return NULL;
        keys[count] = kTISPropertyInputSourceID;
        vals[count++] = id_cf;
    } else if (ascii_only) {
        keys[count] = kTISPropertyInputSourceIsASCIICapable;
        vals[count++] = kCFBooleanTrue;
    }
    CFDictionaryRef filter = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, count,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    if (id_cf) CFRelease(id_cf);
    if (!filter) return NULL;
    CFArrayRef list = SB_TIS_CREATE_LIST(filter, false);
    CFRelease(filter);
    return list;
}

// Caller releases the returned TISInputSourceRef.
static TISInputSourceRef is_copy_enabled_by_id(const char *want_id) {
    if (!want_id || want_id[0] == '\0') return NULL;
    CFArrayRef list = is_copy_sources_filtered(want_id, false);
    if (!list) return NULL;
    TISInputSourceRef found = NULL;
    CFIndex n = CFArrayGetCount(list);
    char id_buf[SB_INPUT_SOURCE_ID_MAX];
    for (CFIndex i = 0; i < n; i++) {
        TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
        if (!is_source_usable(src)) continue;
        if (is_copy_prop_utf8(src, kTISPropertyInputSourceID, id_buf, sizeof(id_buf)) &&
            strcmp(id_buf, want_id) == 0) {
            found = (TISInputSourceRef)CFRetain(src);
            break;
        }
    }
    CFRelease(list);
    return found;
}

// Fallback when TISCopyCurrentASCIICapableKeyboardInputSource() is NULL or unusable: pick an
// enabled, selectable, ASCII-capable source, preferring a plain keyboard layout over an IME mode.
// Caller releases the returned TISInputSourceRef.
static TISInputSourceRef is_copy_first_enabled_ascii(void) {
    CFArrayRef list = is_copy_sources_filtered(NULL, true);
    if (!list) return NULL;
    TISInputSourceRef found = NULL;
    TISInputSourceRef other = NULL;
    CFIndex n = CFArrayGetCount(list);
    for (CFIndex i = 0; i < n; i++) {
        TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
        if (!is_source_usable(src) || !is_prop_bool(src, kTISPropertyInputSourceIsASCIICapable)) continue;
        if (is_source_is_layout(src)) {
            found = (TISInputSourceRef)CFRetain(src);
            break;
        }
        if (!other) other = (TISInputSourceRef)CFRetain(src);
    }
    CFRelease(list);
    if (found) {
        if (other) CFRelease(other);
        return found;
    }
    return other;
}

// Caller releases the returned TISInputSourceRef.
static TISInputSourceRef is_copy_target(const char *pref) {
    if (sb_input_source_pref_is_keep(pref)) return NULL;
    if (sb_input_source_pref_is_latin(pref)) {
        TISInputSourceRef ascii = SB_TIS_COPY_ASCII();
        if (is_source_usable(ascii) && is_prop_bool(ascii, kTISPropertyInputSourceIsASCIICapable)) {
            return ascii;
        }
        if (ascii) CFRelease(ascii);
        return is_copy_first_enabled_ascii();
    }
    return is_copy_enabled_by_id(pref);
}

static uint64_t is_phase_result(void) {
    if (g_is_session.phase == SB_IS_ACTIVE) return SWITCHBLADE_INPUT_SOURCE_ACTIVE;
    if (sb_input_source_is_pending(&g_is_session)) return SWITCHBLADE_INPUT_SOURCE_PENDING;
    return SWITCHBLADE_INPUT_SOURCE_IDLE;
}

static uint64_t is_list_on_main(uint8_t *buf, uint64_t cap) {
    if (!buf || cap == 0uLL) return 0uLL;
    CFArrayRef list = is_copy_sources_filtered(NULL, false);
    if (!list) return 0uLL;
    size_t pos = 0u;
    size_t max_cap = (size_t)cap;
    CFIndex n = CFArrayGetCount(list);
    char id_buf[SB_INPUT_SOURCE_ID_MAX];
    char name_buf[512];
    for (CFIndex i = 0; i < n; i++) {
        TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
        if (!is_source_usable(src)) continue;
        if (!is_copy_prop_utf8(src, kTISPropertyInputSourceID, id_buf, sizeof(id_buf))) continue;
        if (!is_copy_prop_utf8(src, kTISPropertyLocalizedName, name_buf, sizeof(name_buf))) {
            memcpy(name_buf, id_buf, strlen(id_buf) + 1u);
        }
        pos = sb_input_source_append_tsv(buf, max_cap, pos, id_buf, name_buf);
    }
    CFRelease(list);
    return (uint64_t)pos;
}

static int32_t is_origin_pid_on_main(SwitchbladeDesktop *d) {
    bool loginwindow = false;
    int32_t front = SB_IS_FRONT_PID(&loginwindow);
    if (loginwindow || front < 0) return -1;
    int32_t self_pid = SB_IS_SELF_PID();
    if (front > 0 && front != self_pid) return front;
    if (d) {
        int32_t last = atomic_load(&d->last_external_pid);
        if (last > 0 && last != self_pid) return last;
    }
    return 0;
}

static uint64_t is_prepare_on_main(SwitchbladeDesktop *d, const char *pref) {
    if (sb_input_source_pref_is_keep(pref) || g_is_session.phase != SB_IS_IDLE) return 0uLL;
    if (SB_IS_SECURE_INPUT()) return 0uLL;
    int32_t origin_pid = is_origin_pid_on_main(d);
    if (origin_pid < 0) return 0uLL;
    is_clear_replay_ref();
    TISInputSourceRef cur = SB_TIS_COPY_CURRENT();
    if (!cur) {
        is_sync_has_session();
        return 0uLL;
    }
    char cur_id[SB_INPUT_SOURCE_ID_MAX];
    if (!is_copy_prop_utf8(cur, kTISPropertyInputSourceID, cur_id, sizeof(cur_id)) ||
        !sb_input_source_prepare(&g_is_session, pref, cur_id, origin_pid)) {
        CFRelease(cur);
        is_sync_has_session();
        return 0uLL;
    }
    is_clear_prev_ref();
    g_is_prev_ref = cur;
    is_install_terminate_observer();
    is_sync_has_session();
    return 1uLL;
}

static uint64_t is_abort_pending_on_main(bool pump) {
    sb_input_source_reset(&g_is_session);
    is_clear_prev_ref();
    is_clear_replay_ref();
    is_sync_has_session();
    if (pump) switchblade_summon_keys_pump();
    return SWITCHBLADE_INPUT_SOURCE_IDLE;
}

static uint64_t is_commit_on_main(NSWindow *win, bool from_show_return, bool pump) {
    if (!sb_input_source_is_pending(&g_is_session)) return is_phase_result();
    char pref[SB_INPUT_SOURCE_ID_MAX];
    SbInputSourceCommitStep step = sb_input_source_begin_commit(
        &g_is_session, from_show_return, SB_IS_PANEL_KEY(win), pref
    );
    if (step != SB_IS_STEP_RUN) {
        is_sync_has_session();
        return is_phase_result();
    }
    if (SB_IS_SECURE_INPUT()) return is_abort_pending_on_main(pump);
    // Ensure the panel's own NSTextInputContext is active before querying or switching TIS so
    // per-document input sources bind to Switchblade instead of the app we came from.
    SB_IS_ACTIVATE_IC(win);
    if (SB_IS_SECURE_INPUT()) return is_abort_pending_on_main(pump);

    TISInputSourceRef cur = SB_TIS_COPY_CURRENT();
    char cur_id[SB_INPUT_SOURCE_ID_MAX];
    bool has_cur = is_copy_prop_utf8(cur, kTISPropertyInputSourceID, cur_id, sizeof(cur_id));

    TISInputSourceRef target = is_copy_target(pref);
    char target_id[SB_INPUT_SOURCE_ID_MAX];
    bool has_target = is_copy_prop_utf8(target, kTISPropertyInputSourceID, target_id, sizeof(target_id));

    bool did_select = false;
    bool select_ok = false;
    if (has_cur && has_target && sb_input_source_should_switch(&g_is_session, cur_id, target_id)) {
        did_select = true;
        select_ok = is_select_source(target);
    }
    bool want_replay = false;
    bool active = sb_input_source_finish_commit(
        &g_is_session, has_cur ? cur_id : NULL, has_target ? target_id : NULL,
        did_select, select_ok, &want_replay
    );
    if (!active) is_clear_prev_ref();
    if (want_replay && target) is_set_replay_source(target);
    else is_clear_replay_ref();
    if (target) CFRelease(target);
    if (cur) CFRelease(cur);
    is_sync_has_session();
    if (pump) switchblade_summon_keys_pump();
    return active ? SWITCHBLADE_INPUT_SOURCE_ACTIVE : SWITCHBLADE_INPUT_SOURCE_IDLE;
}

static uint64_t is_cancel_pending_on_main(SwitchbladeDesktop *d) {
    bool still_active = false;
    bool cancelled = sb_input_source_cancel_pending(&g_is_session, &still_active);
    if (still_active) return SWITCHBLADE_INPUT_SOURCE_ACTIVE;
    if (cancelled) {
        is_clear_prev_ref();
        is_clear_replay_ref();
        is_sync_has_session();
        // Only unblock summon-key replay when the panel is still visible and key; an awaiting-key
        // panel was not held by ready_for_replay and drains on its own key/click/timeout path.
        if (d && !d->headless && atomic_load(&d->visible) && SB_IS_PANEL_KEY(desktop_window(d))) {
            switchblade_summon_keys_pump();
        }
    }
    return SWITCHBLADE_INPUT_SOURCE_IDLE;
}

static uint64_t is_restore_on_main(void) {
    is_clear_replay_ref();
    if (g_is_session.phase != SB_IS_ACTIVE) {
        // Never pump summon keys here: restore runs on hide (before on_set_visible(0) clears
        // d->visible and drops held keys), blur, modal entry, and shutdown.
        sb_input_source_reset(&g_is_session);
        is_clear_prev_ref();
        is_sync_has_session();
        return 0uLL;
    }
    bool loginwindow = false;
    int32_t front_pid = SB_IS_FRONT_PID(&loginwindow);
    if (loginwindow) front_pid = -1;
    int32_t self_pid = SB_IS_SELF_PID();
    if (SB_IS_SECURE_INPUT() || !sb_input_source_can_restore_to(&g_is_session, front_pid, self_pid)) {
        sb_input_source_reset(&g_is_session);
        is_clear_prev_ref();
        is_sync_has_session();
        return 0uLL;
    }
    TISInputSourceRef cur = SB_TIS_COPY_CURRENT();
    char cur_id[SB_INPUT_SOURCE_ID_MAX];
    bool has_cur = is_copy_prop_utf8(cur, kTISPropertyInputSourceID, cur_id, sizeof(cur_id));
    if (cur) CFRelease(cur);

    char prev_id[SB_INPUT_SOURCE_ID_MAX];
    bool want = sb_input_source_take_restore(
        &g_is_session, has_cur ? cur_id : NULL, front_pid, self_pid, prev_id
    );
    TISInputSourceRef saved = g_is_prev_ref;
    g_is_prev_ref = NULL;
    is_sync_has_session();
    if (!want) {
        if (saved) CFRelease(saved);
        return 0uLL;
    }
    bool ok = false;
    if (is_source_usable(saved)) {
        ok = is_select_source(saved);
    }
    if (!ok) {
        TISInputSourceRef fallback = is_copy_enabled_by_id(prev_id);
        if (fallback) {
            ok = is_select_source(fallback);
            CFRelease(fallback);
        }
    }
    if (saved) CFRelease(saved);
    return ok ? 1uLL : 0uLL;
}

bool switchblade_input_source_ready_for_replay(NSWindow *win) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return true;
    if (![NSThread isMainThread] || !sb_input_source_is_pending(&g_is_session)) return true;
    if (g_is_session.phase == SB_IS_PREPARED) return false;
    SwitchbladeDesktop *d = desktop_current();
    if (!d || d->headless) {
        (void)is_restore_on_main();
        return true;
    }
    (void)is_commit_on_main(win, false, false);
    return !sb_input_source_is_pending(&g_is_session);
}

void switchblade_input_source_on_key(void) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return;
    @autoreleasepool {
        is_on_main(^{
            if (g_is_session.phase != SB_IS_AWAITING_KEY) return;
            SwitchbladeDesktop *d = desktop_current();
            if (!d || d->headless || !atomic_load(&d->visible)) return;
            (void)is_commit_on_main(desktop_window(d), false, true);
        });
    }
}

void switchblade_input_source_on_app_activated(int32_t pid) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return;
    is_on_main(^{
        sb_input_source_on_external_app(&g_is_session, pid, SB_IS_SELF_PID());
    });
}

void switchblade_input_source_translate_replay(NSEvent *raw, NSString *__autoreleasing *chars, NSString *__autoreleasing *ign) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return;
    if (![NSThread isMainThread] || !g_is_replay_ref || !raw || !chars || !ign) return;
    if (raw.type != NSEventTypeKeyDown || SB_IS_SECURE_INPUT()) return;
    const UCKeyboardLayout *layout = is_layout_data(g_is_replay_ref);
    bool is_layout = layout != NULL;

    NSString *raw_chars = *chars ?: @"";
    NSUInteger rlen = raw_chars.length;
    uint16_t raw_units[2] = { 0u, 0u };
    if (rlen > 0u && rlen <= 2u) {
        unichar tmp[2] = { 0u, 0u };
        [raw_chars getCharacters:tmp range:NSMakeRange(0u, rlen)];
        raw_units[0] = (uint16_t)tmp[0];
        raw_units[1] = (uint16_t)tmp[1];
    }
    NSEventModifierFlags indep = raw.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    const NSEventModifierFlags allowed =
        NSEventModifierFlagShift | NSEventModifierFlagCapsLock | NSEventModifierFlagNumericPad;
    unsigned short kc = raw.keyCode;

    SbReplayKeyCheck chk = {
        .is_key_down = true,
        .is_layout = is_layout,
        .mods_safe = (indep & ~allowed) == 0u,
        .is_input_source_key = ui_is_input_source_key(kc),
        .raw_ok = sb_input_source_raw_ok(raw_units, (size_t)rlen),
        .keycode = (uint16_t)kc,
        .dead_state = 0u,
        .units = NULL,
        .unit_len = 0u,
    };

    UniChar out_units[SB_INPUT_SOURCE_REPLAY_MAX_UNITS + 1u] = { 0 };
    UniCharCount actual_len = 0u;
    UInt32 mod_state = 0u;
    UInt32 ign_mod_state = 0u;
    UInt32 kbd_type = 0u;
    if (chk.is_layout && chk.mods_safe && !chk.is_input_source_key && chk.keycode < 128u && chk.raw_ok) {
        if (indep & NSEventModifierFlagShift) {
            mod_state |= (UInt32)(shiftKey >> 8);
            ign_mod_state |= (UInt32)(shiftKey >> 8);
        }
        if (indep & NSEventModifierFlagCapsLock) mod_state |= (UInt32)(alphaLock >> 8);
        kbd_type = SB_LM_GET_KBD_TYPE();
        UInt32 dead = 0u;
        OSStatus st = SB_UC_KEY_TRANSLATE(
            layout, (UInt16)kc, kUCKeyActionDown, mod_state, kbd_type, 0u,
            &dead, SB_INPUT_SOURCE_REPLAY_MAX_UNITS + 1u, &actual_len, out_units
        );
        if (st != noErr) return;
        chk.dead_state = (uint32_t)dead;
        chk.units = (const uint16_t *)out_units;
        chk.unit_len = (size_t)actual_len;
    }
    if (!sb_input_source_replay_accept(&chk, &g_is_replay_dead)) return;

    NSString *translated = [NSString stringWithCharacters:out_units length:(NSUInteger)actual_len];
    NSString *translated_ign = translated;
    if (ign_mod_state != mod_state) {
        UniChar ign_units[SB_INPUT_SOURCE_REPLAY_MAX_UNITS + 1u] = { 0 };
        UniCharCount ign_len = 0u;
        UInt32 ign_dead = 0u;
        OSStatus ist = SB_UC_KEY_TRANSLATE(
            layout, (UInt16)kc, kUCKeyActionDown, ign_mod_state, kbd_type, 0u,
            &ign_dead, SB_INPUT_SOURCE_REPLAY_MAX_UNITS + 1u, &ign_len, ign_units
        );
        if (ist != noErr || ign_dead != 0u) return;
        if (sb_input_source_utf16_printable((const uint16_t *)ign_units, (size_t)ign_len)) {
            translated_ign = [NSString stringWithCharacters:ign_units length:(NSUInteger)ign_len];
        }
    }
    *chars = translated;
    *ign = translated_ign;
}

void switchblade_input_source_finish_replay(void) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return;
    if (![NSThread isMainThread] || !g_is_replay_ref) return;
    is_clear_replay_ref();
    is_sync_has_session();
}

void switchblade_input_source_restore(void) {
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return;
    if ([NSThread isMainThread]) {
        @autoreleasepool { (void)is_restore_on_main(); }
        return;
    }
    // Bounded wait so an off-main updater relaunch restores cleanly without hanging on a busy main.
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool { (void)is_restore_on_main(); }
        dispatch_semaphore_signal(done);
    });
    (void)dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)NSEC_PER_SEC));
}

uint64_t switchblade_mac_input_sources_list(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (host == 0uLL || !buf || cap == 0uLL) return 0uLL;
    __block uint64_t written = 0uLL;
    @autoreleasepool {
        is_on_main(^{
            if (!is_live_desktop_on_main(host)) return;
            written = is_list_on_main(buf, cap);
        });
    }
    return written;
}

uint64_t switchblade_mac_input_source_prepare(uint64_t host, const uint8_t *pref, uint64_t pref_len) {
    if (host == 0uLL || !pref || pref_len == 0uLL) return 0uLL;
    if (!sb_input_source_id_valid(pref, (size_t)pref_len)) return 0uLL;
    char pref_buf[SB_INPUT_SOURCE_ID_MAX];
    if (!g2_copy_nul_bytes(pref_buf, sizeof(pref_buf), pref, pref_len)) return 0uLL;
    if (sb_input_source_pref_is_keep(pref_buf)) return 0uLL;
    const char *pref_ptr = pref_buf;
    __block uint64_t armed = 0uLL;
    @autoreleasepool {
        is_on_main(^{
            SwitchbladeDesktop *d = is_live_desktop_on_main(host);
            if (!d) return;
            armed = is_prepare_on_main(d, pref_ptr);
        });
    }
    return armed;
}

uint64_t switchblade_mac_input_source_commit(uint64_t host) {
    if (host == 0uLL) return SWITCHBLADE_INPUT_SOURCE_IDLE;
    __block uint64_t res = SWITCHBLADE_INPUT_SOURCE_IDLE;
    @autoreleasepool {
        is_on_main(^{
            SwitchbladeDesktop *d = is_live_desktop_on_main(host);
            if (!d) return;
            res = is_commit_on_main(desktop_window(d), true, true);
        });
    }
    return res;
}

uint64_t switchblade_mac_input_source_cancel_pending(uint64_t host) {
    if (host == 0uLL) return SWITCHBLADE_INPUT_SOURCE_IDLE;
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return SWITCHBLADE_INPUT_SOURCE_IDLE;
    __block uint64_t res = SWITCHBLADE_INPUT_SOURCE_IDLE;
    @autoreleasepool {
        is_on_main(^{
            SwitchbladeDesktop *d = is_live_desktop_on_main(host);
            if (!d) return;
            res = is_cancel_pending_on_main(d);
        });
    }
    return res;
}

uint64_t switchblade_mac_input_source_restore(uint64_t host) {
    if (host == 0uLL) return 0uLL;
    if (!atomic_load_explicit(&g_is_has_session, memory_order_acquire)) return 0uLL;
    __block uint64_t restored = 0uLL;
    @autoreleasepool {
        is_on_main(^{
            if (!is_live_desktop_on_main(host)) return;
            restored = is_restore_on_main();
        });
    }
    return restored;
}
