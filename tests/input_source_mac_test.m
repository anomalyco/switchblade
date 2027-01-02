// Standalone headless unit test for libs/switchblade_host/mac/input_source_mac.m (#430).
// Intercepts TIS, UCKeyTranslate, panel-key, inputContext, and desktop_for calls so the real
// desktop keyboard layout is never touched.
//
// Compile & run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework Carbon \
//     tests/input_source_mac_test.m -o /tmp/input_source_mac_test && /tmp/input_source_mac_test
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "desktop_internal.h"

static NSMutableArray<NSDictionary *> *g_fake_sources = nil;
static NSDictionary *g_fake_current = nil;
static NSDictionary *g_fake_ascii = nil;
static NSDictionary *g_fake_on_ic_switch = nil;
static NSDictionary *g_fake_fail_ref = nil;
static OSStatus g_fake_select_status = noErr;
static bool g_fake_secure_input = false;
static bool g_fake_panel_key = true;
static int32_t g_fake_front_pid = 100;
static bool g_fake_loginwindow = false;
static const int32_t kFakeSelfPid = 999;
static unsigned g_fake_select_calls = 0;
static unsigned g_fake_list_calls = 0;
static unsigned g_fake_list_unfiltered = 0;
static unsigned g_fake_ic_calls = 0;
static unsigned g_fake_invalidate_calls = 0;
static unsigned g_fake_pump_calls = 0;
static unsigned g_fake_uc_calls = 0;
static NSMutableArray<NSString *> *g_trace = nil;
static _Atomic unsigned g_desktop_for_calls = 0;
static _Atomic unsigned g_desktop_for_off_main = 0;

static NSData *fake_layout_blob(void) {
    static const uint8_t zeros[sizeof(UCKeyboardLayout) + 8u] = { 0 };
    return [NSData dataWithBytes:zeros length:sizeof(zeros)];
}

static NSDictionary *make_src(NSString *sid, NSString *name, bool enabled, bool selectable, bool ascii, bool is_layout) {
    NSMutableDictionary *d = [@{
        (__bridge NSString *)kTISPropertyInputSourceID: sid,
        (__bridge NSString *)kTISPropertyLocalizedName: name,
        (__bridge NSString *)kTISPropertyInputSourceIsEnabled: @(enabled),
        (__bridge NSString *)kTISPropertyInputSourceIsSelectCapable: @(selectable),
        (__bridge NSString *)kTISPropertyInputSourceIsASCIICapable: @(ascii),
        (__bridge NSString *)kTISPropertyInputSourceCategory: (__bridge NSString *)kTISCategoryKeyboardInputSource,
        (__bridge NSString *)kTISPropertyInputSourceType:
            (__bridge NSString *)(is_layout ? kTISTypeKeyboardLayout : kTISTypeKeyboardInputMode),
    } mutableCopy];
    if (is_layout) d[(__bridge NSString *)kTISPropertyUnicodeKeyLayoutData] = fake_layout_blob();
    return [d copy];
}

static SwitchbladeDesktop *fake_desktop_for(uint64_t host) {
    atomic_fetch_add(&g_desktop_for_calls, 1u);
    if (![NSThread isMainThread]) atomic_fetch_add(&g_desktop_for_off_main, 1u);
    return desktop_for(host);
}

static bool fake_panel_key(NSWindow *win) {
    (void)win;
    return g_fake_panel_key;
}

static void fake_activate_ic(NSWindow *win) {
    (void)win;
    g_fake_ic_calls++;
    [g_trace addObject:@"ic"];
    if (g_fake_on_ic_switch) g_fake_current = g_fake_on_ic_switch;
}

static int32_t g_resolved_pid = 0;
static pid_t fake_resolve_pid(NSRunningApplication *front, pid_t self) {
    (void)front;
    (void)self;
    return g_resolved_pid;
}

static int32_t is_front_identity(NSRunningApplication *front, int32_t raw);
static int32_t fake_front_pid(bool *out_loginwindow) {
    if (out_loginwindow) *out_loginwindow = g_fake_loginwindow;
    return g_fake_front_pid ? is_front_identity(nil, g_fake_front_pid) : 0;
}

static int32_t fake_self_pid(void) {
    return kFakeSelfPid;
}

static TISInputSourceRef fake_copy_current(void) {
    return g_fake_current ? (TISInputSourceRef)CFRetain((__bridge CFTypeRef)g_fake_current) : NULL;
}

static TISInputSourceRef fake_copy_ascii(void) {
    return g_fake_ascii ? (TISInputSourceRef)CFRetain((__bridge CFTypeRef)g_fake_ascii) : NULL;
}

static CFArrayRef fake_create_list(CFDictionaryRef filter, Boolean include_all) {
    assert(!include_all);
    g_fake_list_calls++;
    NSDictionary *f = (__bridge NSDictionary *)filter;
    NSString *want_id = f[(__bridge NSString *)kTISPropertyInputSourceID];
    NSNumber *want_ascii = f[(__bridge NSString *)kTISPropertyInputSourceIsASCIICapable];
    if (!want_id && !want_ascii) g_fake_list_unfiltered++;
    NSMutableArray *out = [NSMutableArray array];
    for (NSDictionary *d in g_fake_sources) {
        BOOL en = [d[(__bridge NSString *)kTISPropertyInputSourceIsEnabled] boolValue];
        BOOL sel = [d[(__bridge NSString *)kTISPropertyInputSourceIsSelectCapable] boolValue];
        if (!en || !sel) continue;
        if (want_id && ![d[(__bridge NSString *)kTISPropertyInputSourceID] isEqualToString:want_id]) continue;
        if (want_ascii.boolValue && ![d[(__bridge NSString *)kTISPropertyInputSourceIsASCIICapable] boolValue]) continue;
        [out addObject:d];
    }
    return (CFArrayRef)CFBridgingRetain(out);
}

static void *fake_get_prop(TISInputSourceRef src, CFStringRef key) {
    if (!src || !key) return NULL;
    NSDictionary *d = (__bridge NSDictionary *)src;
    return (__bridge void *)d[(__bridge NSString *)key];
}

static OSStatus fake_select(TISInputSourceRef src) {
    g_fake_select_calls++;
    NSDictionary *d = (__bridge NSDictionary *)src;
    if (g_fake_select_status != noErr) return g_fake_select_status;
    if (g_fake_fail_ref && d == g_fake_fail_ref) return paramErr;
    g_fake_current = d;
    [g_trace addObject:[NSString stringWithFormat:@"select:%@", d[(__bridge NSString *)kTISPropertyInputSourceID]]];
    return noErr;
}

static Boolean fake_secure_input(void) {
    return g_fake_secure_input ? true : false;
}

static UInt32 fake_kbd_type(void) { return 40u; }

static OSStatus fake_uc_translate(
    const UCKeyboardLayout *layout, UInt16 kc, UInt16 action, UInt32 mods, UInt32 kbd_type,
    OptionBits opts, UInt32 *dead, UniCharCount max_len, UniCharCount *actual_len, UniChar *out
) {
    (void)layout; (void)action; (void)kbd_type; (void)max_len;
    assert(opts == 0u);
    g_fake_uc_calls++;
    *actual_len = 0u;
    *dead = 0u;
    bool upper = (mods & (UInt32)(shiftKey >> 8)) != 0u || (mods & (UInt32)(alphaLock >> 8)) != 0u;
    if (kc == kVK_ANSI_T) { out[0] = upper ? 'T' : 't'; *actual_len = 1u; return noErr; }
    if (kc == kVK_ANSI_G) { out[0] = upper ? 'G' : 'g'; *actual_len = 1u; return noErr; }
    if (kc == kVK_ANSI_E) { out[0] = upper ? 'E' : 'e'; *actual_len = 1u; return noErr; }
    if (kc == kVK_ANSI_Grave) { *dead = 1u; return noErr; } // simulated dead key
    if (kc == kVK_Return) { out[0] = '\r'; *actual_len = 1u; return noErr; }
    return noErr;
}

#define SB_TIS_COPY_CURRENT fake_copy_current
#define SB_TIS_COPY_ASCII   fake_copy_ascii
#define SB_TIS_CREATE_LIST  fake_create_list
#define SB_TIS_GET_PROP     fake_get_prop
#define SB_TIS_SELECT       fake_select
#define SB_IS_SECURE_INPUT  fake_secure_input
#define SB_UC_KEY_TRANSLATE fake_uc_translate
#define SB_LM_GET_KBD_TYPE  fake_kbd_type
#define SB_IS_DESKTOP_FOR   fake_desktop_for
#define SB_IS_PANEL_KEY     fake_panel_key
#define SB_IS_ACTIVATE_IC   fake_activate_ic
#define SB_IS_FRONT_PID     fake_front_pid
#define SB_IS_RESOLVE_PID   fake_resolve_pid
#define SB_IS_SELF_PID      fake_self_pid

#include "input_source_mac.m"

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
void layout_keycode_cache_invalidate(void) {
    g_fake_invalidate_calls++;
    [g_trace addObject:@"invalidate"];
}
void switchblade_summon_keys_pump(void) {
    g_fake_pump_calls++;
    [g_trace addObject:@"pump"];
}

static uint64_t prep_str(uint64_t host, const char *pref) {
    return switchblade_mac_input_source_prepare(host, (const uint8_t *)pref, strlen(pref));
}

static NSEvent *make_key(NSEventType type, unsigned short kc, NSEventModifierFlags mods, NSString *ch) {
    return [NSEvent keyEventWithType:type location:NSZeroPoint modifierFlags:mods timestamp:0
                        windowNumber:0 context:nil characters:ch charactersIgnoringModifiers:ch
                           isARepeat:NO keyCode:kc];
}

static void reset_trace(void) {
    [g_trace removeAllObjects];
    g_fake_select_calls = 0;
    g_fake_list_calls = 0;
    g_fake_list_unfiltered = 0;
    g_fake_ic_calls = 0;
    g_fake_invalidate_calls = 0;
    g_fake_pump_calls = 0;
    g_fake_uc_calls = 0;
    g_fake_on_ic_switch = nil;
    g_fake_fail_ref = nil;
    g_fake_select_status = noErr;
    g_fake_secure_input = false;
    g_fake_panel_key = true;
    g_fake_front_pid = 100;
    g_fake_loginwindow = false;
}

int main(void) {
    @autoreleasepool {
        g_trace = [NSMutableArray array];
        NSDictionary *abc = make_src(@"com.apple.keylayout.ABC", @"ABC", true, true, true, true);
        NSDictionary *us = make_src(@"com.apple.keylayout.US", @"U.S.", true, true, true, true);
        NSDictionary *ru = make_src(@"com.apple.keylayout.Russian", @"Russian", true, true, false, true);
        NSDictionary *ru_fresh = make_src(@"com.apple.keylayout.Russian", @"Russian", true, true, false, true);
        NSDictionary *de = make_src(@"com.apple.keylayout.German", @"German", true, true, true, true);
        NSDictionary *ime = make_src(@"com.apple.inputmethod.Kotoeri.RomajiTyping.Roman", @"Romaji", true, true, true, false);
        NSDictionary *off = make_src(@"com.apple.keylayout.Dvorak", @"Dvorak", false, true, true, true);
        g_fake_sources = [@[ime, abc, us, ru, de, off] mutableCopy];
        g_fake_current = ru;
        g_fake_ascii = abc;

        SwitchbladeDesktop *d = (SwitchbladeDesktop *)calloc(1, sizeof(SwitchbladeDesktop));
        assert(d != NULL);
        d->host = 42u;
        d->headless = true;
        atomic_store(&d->visible, true);
        atomic_store(&g_desktop, d);

        // Null, wrong, and headless hosts are rejected without calling TIS.
        uint8_t buf[1024];
        assert(switchblade_mac_input_sources_list(0, buf, sizeof(buf)) == 0);
        assert(switchblade_mac_input_sources_list(42, buf, sizeof(buf)) == 0);
        assert(prep_str(42, "latin") == 0);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(switchblade_mac_input_source_cancel_pending(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(switchblade_mac_input_source_restore(42) == 0);
        assert(g_fake_select_calls == 0 && g_fake_list_calls == 0);

        d->headless = false;
        assert(switchblade_mac_input_sources_list(99, buf, sizeof(buf)) == 0);
        assert(prep_str(0, "latin") == 0 && prep_str(99, "latin") == 0);
        assert(switchblade_mac_input_source_commit(99) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(switchblade_mac_input_source_cancel_pending(0) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(switchblade_mac_input_source_cancel_pending(99) == SWITCHBLADE_INPUT_SOURCE_IDLE);

        // List returns enabled selectable sources only.
        uint64_t n = switchblade_mac_input_sources_list(42, buf, sizeof(buf));
        NSString *tsv = [[NSString alloc] initWithBytes:buf length:(NSUInteger)n encoding:NSUTF8StringEncoding];
        assert([tsv containsString:@"com.apple.keylayout.ABC\tABC\n"]);
        assert([tsv containsString:@"com.apple.keylayout.Russian\tRussian\n"]);
        assert(![tsv containsString:@"Dvorak"]);

        // Disabled/keep: replay is immediately ready and never calls UCKeyTranslate.
        reset_trace();
        assert(prep_str(42, "keep") == 0 && switchblade_input_source_ready_for_replay(nil));
        NSString *ch = @"е", *ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"] && g_fake_uc_calls == 0 && g_fake_select_calls == 0);

        // Ordering: prepare holds replay (no select yet); commit activates inputContext, selects,
        // invalidates keycode cache, then pumps replay. Zero TISCreateInputSourceList on latin hit.
        reset_trace();
        g_fake_current = ru;
        assert(prep_str(42, "latin") == 1);
        assert(g_fake_select_calls == 0 && g_fake_current == ru);
        assert(!switchblade_input_source_ready_for_replay(nil));
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        NSArray *want_order = @[@"ic", @"select:com.apple.keylayout.ABC", @"invalidate", @"pump"];
        assert([g_trace isEqualToArray:want_order]);
        assert(g_fake_list_calls == 0);
        assert(switchblade_input_source_ready_for_replay(nil));

        // Buffered replay translates printable keys (incl. Shift/CapsLock) into ABC, preserves
        // Cmd/Opt/Ctrl/Fn, dead key + follower, Return, multi-char injection, and keyUp.
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"t"] && [ign isEqualToString:@"t"]);
        ch = @"Е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, NSEventModifierFlagCapsLock, @"Е"), &ch, &ign);
        assert([ch isEqualToString:@"T"] && [ign isEqualToString:@"t"]);
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, NSEventModifierFlagOption, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"]);
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, NSEventModifierFlagCommand, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"]);
        ch = @"ё"; ign = @"ё";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_Grave, 0, @"ё"), &ch, &ign);
        assert([ch isEqualToString:@"ё"]);
        ch = @"у"; ign = @"у";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_E, 0, @"у"), &ch, &ign);
        assert([ch isEqualToString:@"у"]);
        ch = @"п"; ign = @"п";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_G, 0, @"п"), &ch, &ign);
        assert([ch isEqualToString:@"g"]);
        ch = @"ab"; ign = @"ab";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"ab"), &ch, &ign);
        assert([ch isEqualToString:@"ab"]);
        ch = @"\r"; ign = @"\r";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_Return, 0, @"\r"), &ch, &ign);
        assert([ch isEqualToString:@"\r"]);
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyUp, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"]);
        switchblade_input_source_finish_replay();
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"]);

        // Restore invalidates keycode cache and returns to Russian.
        unsigned inv_before = g_fake_invalidate_calls;
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);
        assert(g_fake_invalidate_calls == inv_before + 1u);
        assert(switchblade_mac_input_source_restore(42) == 0);

        // Delayed key focus: commit returns PENDING, then ready_for_replay commits (ic -> select ->
        // invalidate) before returning true; on_key is a no-op once active.
        reset_trace();
        g_fake_panel_key = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_PENDING);
        assert(g_fake_select_calls == 0 && !switchblade_input_source_ready_for_replay(nil));
        g_fake_panel_key = true;
        assert(switchblade_input_source_ready_for_replay(nil));
        assert(([g_trace isEqualToArray:@[@"ic", @"select:com.apple.keylayout.ABC", @"invalidate"]]));
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);

        // Hiding while PREPARED or AWAITING_KEY (even with d->visible still true) never pumps summon keys.
        reset_trace();
        atomic_store(&d->visible, true);
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_pump_calls == 0);
        g_fake_panel_key = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_PENDING);
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_pump_calls == 0);
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_PENDING);
        g_fake_panel_key = true;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_pump_calls == 0);
        assert(g_fake_select_calls == 0 && g_fake_current == ru);

        // cancel_pending cancels only pending sessions (pumping only when visible and key), and
        // preserves an already-ACTIVE switch (and its replay source) committed before Blood noticed.
        reset_trace();
        g_fake_panel_key = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_PENDING);
        assert(switchblade_mac_input_source_cancel_pending(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(g_fake_pump_calls == 0 && g_fake_select_calls == 0);
        g_fake_panel_key = true;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_cancel_pending(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(g_fake_pump_calls == 1u && g_fake_select_calls == 0);

        reset_trace();
        g_fake_panel_key = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_PENDING);
        g_fake_panel_key = true;
        assert(switchblade_input_source_ready_for_replay(nil));
        assert(g_fake_current == abc && g_fake_select_calls == 1u);
        assert(switchblade_mac_input_source_cancel_pending(99) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(switchblade_mac_input_source_cancel_pending(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(g_fake_current == abc && g_fake_select_calls == 1u && g_fake_pump_calls == 0);
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"t"]);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);

        // Click-away to app B (200) does not restore app A's (100) layout into app B, whether seen
        // via frontmostApplication or NSWorkspaceDidActivateApplicationNotification displacement.
        reset_trace();
        g_fake_front_pid = 100;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_front_pid = 200;
        inv_before = g_fake_invalidate_calls;
        assert(switchblade_mac_input_source_restore(42) == 0);
        assert(g_fake_current == abc && g_fake_select_calls == 1u && g_fake_invalidate_calls == inv_before);
        g_fake_current = ru;

        reset_trace();
        g_fake_front_pid = 100;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        switchblade_input_source_on_app_activated(100);
        switchblade_input_source_on_app_activated(kFakeSelfPid);
        switchblade_input_source_on_app_activated(200);
        // Even if frontmostApplication still lags at app A (100), displacement blocks restore.
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == abc && g_fake_select_calls == 1u);
        g_fake_current = ru;

        // A script-launched app can report -1 even when the observer resolved its PID.
        reset_trace();
        atomic_store(&d->last_external_pid, 200);
        g_fake_front_pid = -1;
        assert(prep_str(42, "latin") == 0);
        g_resolved_pid = 100;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        switchblade_input_source_on_app_activated(100);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);
        g_resolved_pid = 0;

        // Preparing while Switchblade is frontmost falls back to last_external_pid; self still restores,
        // app B and loginwindow and unreadable frontmost (0) do not.
        reset_trace();
        atomic_store(&d->last_external_pid, 100);
        g_fake_front_pid = kFakeSelfPid;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);

        reset_trace();
        g_fake_front_pid = kFakeSelfPid;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_front_pid = 200;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == abc);
        g_fake_current = ru;

        reset_trace();
        g_fake_loginwindow = true;
        assert(prep_str(42, "latin") == 0);
        g_fake_loginwindow = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_loginwindow = true;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == abc);
        g_fake_loginwindow = false;
        g_fake_current = ru;

        reset_trace();
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_front_pid = 0;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == abc);
        g_fake_current = ru;
        atomic_store(&d->last_external_pid, 0);

        // Per-document input source changes ru -> de during inputContext activation: we still
        // switch de -> abc and restore the pre-show ru.
        reset_trace();
        g_fake_on_ic_switch = de;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(g_fake_current == abc);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);

        // IME target does not rewrite buffered replay characters.
        reset_trace();
        assert(prep_str(42, "com.apple.inputmethod.Kotoeri.RomajiTyping.Roman") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(g_fake_list_unfiltered == 0); // filtered by ID
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"] && g_fake_uc_calls == 0);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);

        // ASCII fallback when current ASCII-capable source is disabled or NULL; prefers layout over IME.
        reset_trace();
        g_fake_ascii = off;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(g_fake_current == abc && g_fake_list_unfiltered == 0);
        assert(switchblade_mac_input_source_restore(42) == 1);

        reset_trace();
        g_fake_ascii = nil;
        g_fake_sources = [@[ime, ru, off] mutableCopy];
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        assert(g_fake_current == ime);
        assert(switchblade_mac_input_source_restore(42) == 1);

        // No enabled ASCII-capable source at all -> leaves Russian untouched.
        reset_trace();
        g_fake_sources = [@[ru, off] mutableCopy];
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(g_fake_current == ru && g_fake_select_calls == 0);
        g_fake_sources = [@[ime, abc, us, ru, de, off] mutableCopy];
        g_fake_ascii = abc;

        // Failed saved-ref restore retries by ID and succeeds with a fresh enabled ref.
        reset_trace();
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_fail_ref = ru;
        [g_fake_sources replaceObjectAtIndex:[g_fake_sources indexOfObject:ru] withObject:ru_fresh];
        inv_before = g_fake_invalidate_calls;
        assert(switchblade_mac_input_source_restore(42) == 1);
        assert(g_fake_current == ru_fresh && g_fake_select_calls == 3u);
        assert(g_fake_invalidate_calls == inv_before + 1u);
        [g_fake_sources replaceObjectAtIndex:[g_fake_sources indexOfObject:ru_fresh] withObject:ru];
        g_fake_current = ru;

        // Manual change to German is preserved on restore; failed select does not invalidate cache.
        reset_trace();
        assert(prep_str(42, "com.apple.keylayout.US") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE && g_fake_current == us);
        g_fake_current = de;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == de);

        reset_trace();
        g_fake_current = ru;
        g_fake_select_status = paramErr;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(g_fake_invalidate_calls == 0 && g_fake_current == ru);

        // Secure Event Input blocks prepare, commit, replay translation, and restore.
        reset_trace();
        g_fake_secure_input = true;
        assert(prep_str(42, "latin") == 0 && g_fake_select_calls == 0);
        g_fake_secure_input = false;
        assert(prep_str(42, "latin") == 1);
        g_fake_secure_input = true;
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_IDLE);
        assert(g_fake_select_calls == 0 && g_fake_pump_calls == 1u);
        g_fake_secure_input = false;
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        g_fake_secure_input = true;
        ch = @"е"; ign = @"е";
        switchblade_input_source_translate_replay(make_key(NSEventTypeKeyDown, kVK_ANSI_T, 0, @"е"), &ch, &ign);
        assert([ch isEqualToString:@"е"]);
        unsigned sel_before = g_fake_select_calls;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_select_calls == sel_before);
        g_fake_secure_input = false;
        g_fake_current = ru;

        // NSApplicationWillTerminateNotification restores an active switch.
        reset_trace();
        assert(prep_str(42, "latin") == 1);
        assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
        [[NSNotificationCenter defaultCenter] postNotificationName:NSApplicationWillTerminateNotification object:nil];
        assert(g_fake_current == ru);

        // Off-main API calls execute desktop_for() strictly on the main thread.
        reset_trace();
        atomic_store(&g_desktop_for_calls, 0u);
        atomic_store(&g_desktop_for_off_main, 0u);
        __block bool bg_done = false;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            uint8_t tmp[256];
            (void)switchblade_mac_input_sources_list(42, tmp, sizeof(tmp));
            assert(prep_str(42, "latin") == 1);
            assert(switchblade_mac_input_source_commit(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
            assert(switchblade_mac_input_source_cancel_pending(42) == SWITCHBLADE_INPUT_SOURCE_ACTIVE);
            assert(switchblade_mac_input_source_restore(42) == 1);
            dispatch_async(dispatch_get_main_queue(), ^{ bg_done = true; });
        });
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
        while (!bg_done && [deadline timeIntervalSinceNow] > 0.0) {
            [[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        assert(bg_done);
        assert(atomic_load(&g_desktop_for_calls) == 5u);
        assert(atomic_load(&g_desktop_for_off_main) == 0u);

        // Blur suppression distinguishes external/unfocused guards from 180 ms grace and still-key file drags.
        const uint64_t t0 = 1000000000uLL;
        assert(desktop_blur_suppress_reason(true, false, true, t0, t0) == SWITCHBLADE_BLUR_SUPPRESS_GUARD);
        assert(desktop_blur_suppress_reason(true, true, true, t0, t0) == SWITCHBLADE_BLUR_SUPPRESS_GUARD);
        assert(desktop_blur_suppress_reason(false, true, true, t0 + DESKTOP_SHOW_GRACE_NS, t0) == SWITCHBLADE_BLUR_SUPPRESS_GRACE);
        assert(desktop_blur_suppress_reason(false, true, false, t0, t0) == SWITCHBLADE_BLUR_SUPPRESS_GUARD);
        assert(desktop_blur_suppress_reason(false, false, false, t0, t0) == SWITCHBLADE_BLUR_SUPPRESS_GRACE);
        assert(desktop_blur_suppress_reason(false, false, false, t0 + DESKTOP_SHOW_GRACE_NS - 1uLL, t0) == SWITCHBLADE_BLUR_SUPPRESS_GRACE);
        assert(desktop_blur_suppress_reason(false, false, false, t0 + DESKTOP_SHOW_GRACE_NS, t0) == SWITCHBLADE_BLUR_ALLOW);
        assert(desktop_blur_suppress_reason(false, false, false, 100uLL, 0uLL) == SWITCHBLADE_BLUR_ALLOW);
        assert(desktop_blur_suppress_reason(false, false, false, t0 - 1uLL, t0) == SWITCHBLADE_BLUR_ALLOW);

        atomic_store(&g_desktop, NULL);
        free(d);
        printf("input_source_mac_test: ok\n");
    }
    return 0;
}
