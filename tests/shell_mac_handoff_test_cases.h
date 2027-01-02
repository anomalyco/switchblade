// Panel orderOut:nil sibling-yield handoff and IME inactive preedit cleanup regression tests.
// Included by tests/shell_mac_test.m (after shell_mac_trim_test_cases.h) to stay under 800 lines.
#import <objc/runtime.h>

@interface HandoffSpyPanel : NSPanel
@property (nonatomic, assign) BOOL fakeKey;
@property (nonatomic, assign) int orderOutCount;
@property (nonatomic, copy) void (^onOrderOut)(void);
@end
@implementation HandoffSpyPanel
- (void)orderFrontRegardless {}
- (void)makeKeyAndOrderFront:(id)sender { (void)sender; }
- (BOOL)isKeyWindow { return self.fakeKey; }
- (void)orderOut:(id)sender {
    (void)sender;
    self.orderOutCount++;
    self.fakeKey = NO;
    if (self.onOrderOut) self.onOrderOut();
}
@end

@interface HandoffSpyWindow : NSWindow
@end
@implementation HandoffSpyWindow
- (void)orderFrontRegardless {}
- (void)makeKeyAndOrderFront:(id)sender { (void)sender; }
- (void)orderOut:(id)sender { (void)sender; }
@end

@interface HandoffFakeRunningApp : NSObject
@property (nonatomic, assign) pid_t processIdentifier;
@property (nonatomic, assign, getter=isTerminated) BOOL terminated;
@property (nonatomic, assign, getter=isActive) BOOL active;
@property (nonatomic, assign) BOOL activateResult;
@property (nonatomic, assign) int activateCount;
@property (nonatomic, copy) void (^onActivate)(void);
- (BOOL)activateWithOptions:(NSApplicationActivationOptions)options;
@end
@implementation HandoffFakeRunningApp
- (BOOL)activateWithOptions:(NSApplicationActivationOptions)options {
    (void)options;
    self.activateCount++;
    if (self.onActivate) self.onActivate();
    return self.activateResult;
}
@end

static int g_ht_active_override = -1;
static int g_ht_yield_calls = 0;
static pid_t g_ht_last_yield_pid = 0;
static int g_ht_hide_calls = 0;
static HandoffFakeRunningApp *g_ht_fake_target = nil;

@interface NSApplication (SBHandoffTestHooks)
- (BOOL)sb_ht_isActive;
- (void)sb_ht_yieldActivationToApplication:(NSRunningApplication *)app;
- (void)sb_ht_hide:(id)sender;
@end
@implementation NSApplication (SBHandoffTestHooks)
- (BOOL)sb_ht_isActive {
    if (g_ht_active_override >= 0) return g_ht_active_override != 0;
    return [self sb_ht_isActive];
}
- (void)sb_ht_yieldActivationToApplication:(NSRunningApplication *)app {
    g_ht_yield_calls++;
    g_ht_last_yield_pid = app ? app.processIdentifier : 0;
}
- (void)sb_ht_hide:(id)sender {
    (void)sender;
    g_ht_hide_calls++;
}
@end

@interface NSRunningApplication (SBHandoffTestHooks)
+ (NSRunningApplication *)sb_ht_runningApplicationWithProcessIdentifier:(pid_t)pid;
@end
@implementation NSRunningApplication (SBHandoffTestHooks)
+ (NSRunningApplication *)sb_ht_runningApplicationWithProcessIdentifier:(pid_t)pid {
    if (g_ht_fake_target && g_ht_fake_target.processIdentifier == pid) {
        return (NSRunningApplication *)g_ht_fake_target;
    }
    return nil;
}
@end

static void ht_swap_inst(Class cls, SEL a, SEL b) {
    Method ma = class_getInstanceMethod(cls, a);
    Method mb = class_getInstanceMethod(cls, b);
    assert(ma != NULL && mb != NULL);
    method_exchangeImplementations(ma, mb);
}

static void ht_swap_cls(Class cls, SEL a, SEL b) {
    Method ma = class_getClassMethod(cls, a);
    Method mb = class_getClassMethod(cls, b);
    assert(ma != NULL && mb != NULL);
    method_exchangeImplementations(ma, mb);
}

static void ht_toggle_swizzles(void) {
    ht_swap_inst([NSApplication class], @selector(isActive), @selector(sb_ht_isActive));
    ht_swap_inst([NSApplication class], @selector(hide:), @selector(sb_ht_hide:));
    if (@available(macOS 14.0, *)) {
        ht_swap_inst([NSApplication class], @selector(yieldActivationToApplication:),
                     @selector(sb_ht_yieldActivationToApplication:));
    }
    ht_swap_cls([NSRunningApplication class],
                @selector(runningApplicationWithProcessIdentifier:),
                @selector(sb_ht_runningApplicationWithProcessIdentifier:));
}

static void ht_drain_inbox(MacShell *s) {
    HostEvent tmp[16];
    pthread_mutex_lock(&s->mu);
    while (inbox_drain_locked(s, tmp, 16) > 0) {}
    pthread_mutex_unlock(&s->mu);
}

static void ht_arm_panel(MacShell *ps, HandoffSpyPanel *pwin, pid_t over_pid,
                         bool over_self_active, uint64_t std_gen, BOOL is_key) {
    atomic_store_explicit(&ps->visible, true, memory_order_release);
    ps->shown_over_pid = over_pid;
    ps->shown_over_self_active = over_self_active;
    ps->shown_std_gen = std_gen;
    ps->shown_origin_valid = true;
    pwin.fakeKey = is_key;
}

static void test_panel_handoff_yield(void) {
    reset_quit_test_state();
    cancel_panel_yield_all();

    const pid_t self_pid = getpid();
    const pid_t ext_a = (self_pid == 5150) ? 5151 : 5150;
    const pid_t ext_b = ext_a + 1 == self_pid ? ext_a + 2 : ext_a + 1;

    uint64_t ph = blood_ui_open(200, 120, (const uint8_t *)"hpan", 4,
                                UI_WINDOW_FLOATING_PANEL | UI_WINDOW_HEADLESS_DAEMON |
                                UI_WINDOW_SCALE_1X | UI_WINDOW_START_HIDDEN);
    uint64_t sh = blood_ui_open(320, 240, (const uint8_t *)"hstd", 4,
                                UI_WINDOW_STANDARD | UI_WINDOW_HEADLESS_DAEMON |
                                UI_WINDOW_SCALE_1X | UI_WINDOW_START_HIDDEN);
    assert(ph != 0 && sh != 0);
    MacShell *ps = shell_for_handle(ph);
    MacShell *ss = shell_for_handle(sh);

    NSWindowStyleMask pmask = NSWindowStyleMaskBorderless |
                              NSWindowStyleMaskNonactivatingPanel |
                              NSWindowStyleMaskFullSizeContentView;
    HandoffSpyPanel *pwin = [[HandoffSpyPanel alloc] initWithContentRect:NSMakeRect(0, 0, 200, 120)
                                                               styleMask:pmask
                                                                 backing:NSBackingStoreBuffered
                                                                   defer:YES];
    pwin.releasedWhenClosed = NO;
    NSWindowStyleMask smask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView;
    HandoffSpyWindow *swin = [[HandoffSpyWindow alloc] initWithContentRect:NSMakeRect(0, 0, 320, 240)
                                                                 styleMask:smask
                                                                   backing:NSBackingStoreBuffered
                                                                     defer:NO];
    swin.releasedWhenClosed = NO;
    UiMetalView *smv = [[UiMetalView alloc] initWithFrame:NSMakeRect(0, 0, 320, 240)];
    smv.shellHandle = sh;
    [swin.contentView addSubview:smv];
    UiWinDelegate *sdel = [[UiWinDelegate alloc] init];
    sdel.shellHandle = sh;

    ps->headless = false;
    ps->is_panel = true;
    ps->window = pwin;
    ss->headless = false;
    ss->is_panel = false;
    ss->is_overlay = false;
    ss->window = swin;
    ss->metal_view = smv;
    atomic_store_explicit(&ss->visible, true, memory_order_release);

    HandoffFakeRunningApp *fake_a = [[HandoffFakeRunningApp alloc] init];
    fake_a.processIdentifier = ext_a;
    fake_a.activateResult = YES;

    __block UiMacPanelYield seen_in_order_out = { 0 };
    __block UiMacPanelYield seen_in_activate = { 0 };
    __block bool promote_in_order_out = true;
    pwin.onOrderOut = ^{
        seen_in_order_out = blood_mac_panel_yield_state(ph);
        if (promote_in_order_out) {
            [sdel windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:swin]];
        }
    };
    fake_a.onActivate = ^{
        seen_in_activate = blood_mac_panel_yield_state(ph);
    };

    ht_toggle_swizzles();
    @try {
        g_ht_fake_target = fake_a;
        g_ht_active_override = 1;
        g_ht_yield_calls = 0;
        g_ht_last_yield_pid = 0;
        g_ht_hide_calls = 0;

        // 1. set_visible(0): synchronous sibling promotion inside orderOut:nil bumps g_std_show_gen,
        //    yet the pre-orderOut snapshot still yields to ext_a and transitions
        //    ORDER_OUT -> DISPATCHING -> IN_FLIGHT without hiding NSApp.
        uint64_t g0 = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g0, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(atomic_load_explicit(&g_std_show_gen, memory_order_acquire) == g0 + 1uLL);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_ORDER_OUT &&
               seen_in_order_out.target_pid == (int32_t)ext_a &&
               seen_in_order_out.token != 0uLL);
        assert(seen_in_activate.phase == UI_MAC_YIELD_DISPATCHING &&
               seen_in_activate.token == seen_in_order_out.token);
        assert(g_ht_yield_calls == 1 && g_ht_last_yield_pid == ext_a &&
               fake_a.activateCount == 1 && g_ht_hide_calls == 0);
        UiMacPanelYield after = blood_mac_panel_yield_state(ph);
        assert(after.phase == UI_MAC_YIELD_IN_FLIGHT && after.token == seen_in_order_out.token &&
               after.target_pid == (int32_t)ext_a);
        assert(blood_mac_panel_yield_state(sh).phase == UI_MAC_YIELD_NONE);
        ht_drain_inbox(ss);

        // 2. Sibling becoming key again after orderOut:nil (IN_FLIGHT) cancels the yield.
        [sdel windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:swin]];
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        ht_drain_inbox(ss);

        // 3. Prior sibling show/focus (g_std_show_gen bumped BEFORE set_visible(0)),
        //    over_self_active, or non-key panel must NOT arm a yield or activate ext_a.
        uint64_t g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        fake_a.activateCount = 0; g_ht_yield_calls = 0;
        ht_arm_panel(ps, pwin, ext_a, false, g_now - 1uLL, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE && fake_a.activateCount == 0 && g_ht_yield_calls == 0);

        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, true, g_now, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE && fake_a.activateCount == 0);

        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, NO);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE && fake_a.activateCount == 0);

        // 4. Failed yield in set_visible(0) (activateWithOptions: NO, terminated, already active,
        //    or missing target) clears yield state back to NONE while keeping sibling visible.
        fake_a.activateResult = NO;
        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_ORDER_OUT && fake_a.activateCount == 1);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE && g_ht_hide_calls == 0);

        fake_a.activateResult = YES;
        fake_a.terminated = YES;
        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        fake_a.terminated = NO;

        fake_a.active = YES;
        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        fake_a.active = NO;

        // 5. blood_ui_hide_to_app: ORDER_OUT -> DISPATCHING -> IN_FLIGHT, and a redundant
        //    set_visible(0) (as app_hide does right after open_dialog_use / ax_paste_back)
        //    preserves the in-flight yield and token.
        fake_a.activateCount = 0; g_ht_yield_calls = 0;
        g_now = atomic_load_explicit(&g_std_show_gen, memory_order_acquire);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_ORDER_OUT &&
               seen_in_order_out.target_pid == (int32_t)ext_a);
        assert(seen_in_activate.phase == UI_MAC_YIELD_DISPATCHING &&
               seen_in_activate.token == seen_in_order_out.token);
        uint64_t htok = seen_in_order_out.token;
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_IN_FLIGHT &&
               blood_mac_panel_yield_state(ph).token == htok);
        promote_in_order_out = false;
        assert(blood_ui_set_visible(ph, 0) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_IN_FLIGHT &&
               blood_mac_panel_yield_state(ph).token == htok);
        // A hide_to_app for a different PID cancels the in-flight yield to ext_a.
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_b) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        promote_in_order_out = true;

        // 6. blood_ui_hide_to_app: failed activate, pid 0, self pid, and non-key panel fail closed.
        fake_a.activateResult = NO;
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_ORDER_OUT);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE && g_ht_hide_calls == 0);
        // Without a visible sibling, failed activateWithOptions: falls back to [NSApp hide:nil].
        atomic_store_explicit(&ss->visible, false, memory_order_release);
        promote_in_order_out = false;
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE && g_ht_hide_calls == 1);
        atomic_store_explicit(&ss->visible, true, memory_order_release);
        promote_in_order_out = true;
        fake_a.activateResult = YES;

        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, 0) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)self_pid) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE);
        ht_arm_panel(ps, pwin, ext_a, false, g_now, NO);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(seen_in_order_out.phase == UI_MAC_YIELD_NONE);

        // 7. Abandonment: sibling KeyDown, sibling IME insertText:, showing panel/sibling, and
        //    fan_out_quit all cancel IN_FLIGHT; KeyUp does not.
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_IN_FLIGHT);
        g_ht_active_override = -1;
        NSEvent *kup = [NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint
                                   modifierFlags:0 timestamp:0 windowNumber:swin.windowNumber
                                         context:nil characters:@"\r" charactersIgnoringModifiers:@"\r"
                                       isARepeat:NO keyCode:kVK_Return];
        [NSApp postEvent:kup atStart:YES];
        { HostEvent buf[8]; (void)blood_ui_poll(sh, 0, buf, 8); }
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_IN_FLIGHT);
        (void)send_key(sh, swin, 0, kVK_ANSI_A, @"a", @"a", NULL, NULL);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);

        g_ht_active_override = 1;
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        UiImeCursor icur = { .w = 1.0f, .h = 16.0f, .active = 1u };
        assert(blood_ui_set_ime_cursor(sh, &icur, 1) == 1u);
        [smv insertText:@"x" replacementRange:NSMakeRange(NSNotFound, 0)];
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        ht_drain_inbox(ss);

        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        g_ht_active_override = -1;
        assert(blood_ui_set_visible(ph, 1) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        remove_global_mouse_mon(ps);

        g_ht_active_override = 1;
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        g_ht_active_override = -1;
        assert(blood_ui_set_visible(sh, 1) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);

        g_ht_active_override = 1;
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        (void)fan_out_quit();
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
        reset_quit_test_state();

        // 8. Closing the yielding panel cancels its in-flight yield.
        ht_arm_panel(ps, pwin, ext_a, false, g_now, YES);
        assert(blood_ui_hide_to_app(ph, (int32_t)ext_a) == 1u);
        assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_IN_FLIGHT);
    } @finally {
        g_ht_active_override = -1;
        g_ht_fake_target = nil;
        ht_toggle_swizzles();
    }

    pwin.onOrderOut = nil;
    fake_a.onActivate = nil;
    remove_global_mouse_mon(ps);
    cancel_hide_trim(ps);
    cancel_hide_trim(ss);
    smv.shellHandle = 0uLL;
    sdel.shellHandle = 0uLL;
    ss->metal_view = nil;
    ss->window = nil;
    ss->headless = true;
    ps->window = nil;
    ps->headless = true;
    [swin close];
    blood_ui_close(ph);
    assert(blood_mac_panel_yield_state(ph).phase == UI_MAC_YIELD_NONE);
    blood_ui_close(sh);
    reset_quit_test_state();
}

@interface SpyImeInputContext : NSObject
@property (nonatomic, assign) int discardCount;
@property (nonatomic, assign) int deactivateCount;
@property (nonatomic, copy) void (^onDiscard)(void);
@end
@implementation SpyImeInputContext
- (void)discardMarkedText {
    self.discardCount++;
    if (self.onDiscard) self.onDiscard();
}
- (void)deactivate { self.deactivateCount++; }
- (void)activate {}
- (void)invalidateCharacterCoordinates {}
@end

@interface SpyImeMetalView : UiMetalView
@property (nonatomic, strong) SpyImeInputContext *spyContext;
@end
@implementation SpyImeMetalView
- (NSTextInputContext *)inputContext {
    return (NSTextInputContext *)self.spyContext;
}
@end

static void test_ime_inactive_preedit_cleanup(void) {
    const NSRange none = NSMakeRange(NSNotFound, 0);
    uint64_t sh = blood_ui_open(240, 160, (const uint8_t *)"imeclr", 6,
                                UI_WINDOW_STANDARD | UI_WINDOW_HEADLESS_DAEMON |
                                UI_WINDOW_SCALE_1X | UI_WINDOW_START_HIDDEN);
    assert(sh != 0);
    MacShell *ss = shell_for_handle(sh);
    HandoffSpyWindow *win = [[HandoffSpyWindow alloc] initWithContentRect:NSMakeRect(0, 0, 240, 160)
                                                                styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                                  backing:NSBackingStoreBuffered
                                                                    defer:YES];
    win.releasedWhenClosed = NO;
    SpyImeMetalView *mv = [[SpyImeMetalView alloc] initWithFrame:NSMakeRect(0, 0, 240, 160)];
    SpyImeInputContext *ic = [[SpyImeInputContext alloc] init];
    mv.spyContext = ic;
    mv.shellHandle = sh;
    [win.contentView addSubview:mv];
    ss->headless = false;
    ss->is_panel = false;
    ss->is_overlay = false;
    ss->window = win;
    ss->metal_view = mv;
    atomic_store_explicit(&ss->visible, true, memory_order_release);

    UiImeCursor active = { .w = 1.0f, .h = 16.0f, .sel_start = 1u, .sel_end = 1u, .active = 1u };
    UiImeCursor inactive = { 0 };
    uint8_t pbuf[32];

    // 1. 1 -> 0 deactivation discards marked text and drops re-entrant IME callbacks without
    //    recursing or arming ime_needs_discard.
    assert(blood_ui_set_ime_cursor(sh, &active, 1) == 1u);
    [mv setMarkedText:@"に" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    assert([mv hasMarkedText]);
    ht_drain_inbox(ss);
    __weak SpyImeMetalView *weak_mv = mv;
    ic.onDiscard = ^{
        [weak_mv setMarkedText:@"再" selectedRange:NSMakeRange(1, 0) replacementRange:none];
        [weak_mv insertText:@"X" replacementRange:none];
        UiImeCursor off = { 0 };
        (void)blood_ui_set_ime_cursor(sh, &off, 1);
    };
    assert(blood_ui_set_ime_cursor(sh, &inactive, 1) == 1u);
    ic.onDiscard = nil;
    assert(ic.discardCount == 1 && ![mv hasMarkedText] && !ss->ime_needs_discard && !ss->ime_discarding);
    assert(ss->inbox_head == ss->inbox_tail && ss->ime_commits.count == 0u);
    memset(pbuf, 'z', sizeof(pbuf));
    assert(blood_ui_ime_preedit(sh, pbuf, sizeof(pbuf)) == 0u && pbuf[0] == 0u);

    // 2. Steady-state 0 -> 0 with no preedit does not spam discardMarkedText.
    assert(blood_ui_set_ime_cursor(sh, &inactive, 1) == 1u);
    assert(ic.discardCount == 1);

    // 3. 0 -> 0 with stale local preedit clears it AND calls discardMarkedText.
    pthread_mutex_lock(&ss->mu);
    memcpy(ss->ime_preedit, "\xE3\x81\x82", 4);
    ss->ime_preedit_len = 3u;
    ss->ime_had_preedit = true;
    pthread_mutex_unlock(&ss->mu);
    assert(blood_ui_set_ime_cursor(sh, &inactive, 1) == 1u);
    assert(ic.discardCount == 2 && ![mv hasMarkedText] && !ss->ime_had_preedit);

    // 4. While visible with ime_cursor.active == 0, setMarkedText:/insertText:/unmarkText are
    //    rejected, unmarkText clears ime_had_preedit, and 0 -> 0 flushes the pending discard.
    [mv setMarkedText:@"あ" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    [mv insertText:@"本" replacementRange:none];
    pthread_mutex_lock(&ss->mu); ss->ime_had_preedit = true; pthread_mutex_unlock(&ss->mu);
    [mv unmarkText];
    assert(![mv hasMarkedText] && !ss->ime_had_preedit && ss->ime_needs_discard);
    assert(ss->inbox_head == ss->inbox_tail && ss->ime_commits.count == 0u);
    assert(blood_ui_set_ime_cursor(sh, &inactive, 1) == 1u);
    assert(ic.discardCount == 3 && !ss->ime_needs_discard);

    // 5. Pending discard from a rejected inactive setMarkedText: also flushes on 0 -> 1
    //    reactivation, then new input is accepted normally.
    [mv setMarkedText:@"い" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    assert(ss->ime_needs_discard);
    assert(blood_ui_set_ime_cursor(sh, &active, 1) == 1u);
    assert(ic.discardCount == 4 && !ss->ime_needs_discard);
    [mv setMarkedText:@"う" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    assert([mv hasMarkedText]);
    ht_drain_inbox(ss);

    // 6. Deferred discard runs on the main run loop when no set_ime_cursor follows.
    assert(blood_ui_set_ime_cursor(sh, &inactive, 1) == 1u);
    assert(ic.discardCount == 5);
    [mv setMarkedText:@"え" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    assert(ss->ime_needs_discard);
    double deadline = quit_test_now_ms() + 1000.0;
    while (ss->ime_needs_discard && quit_test_now_ms() < deadline) {
        CFRunLoopRunResult rc = CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
        if (rc == kCFRunLoopRunFinished) usleep(5000);
    }
    assert(!ss->ime_needs_discard && ic.discardCount == 6);

    // 7. set_visible(0) and hide_to_app flush pending discards and active-cursor IME state.
    [mv setMarkedText:@"お" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    assert(blood_ui_set_visible(sh, 0) == 1u);
    assert(ic.discardCount == 7 && !ss->ime_needs_discard);
    atomic_store_explicit(&ss->visible, true, memory_order_release);
    assert(blood_ui_set_ime_cursor(sh, &active, 1) == 1u);
    assert(blood_ui_hide_to_app(sh, 0) == 1u);
    assert(ic.discardCount == 8);

    // 8. windowWillClose: guards discardMarkedText with ime_discarding so re-entrant
    //    setMarkedText: does not re-arm ime_needs_discard, and resets ime_discarding afterward.
    atomic_store_explicit(&ss->visible, true, memory_order_release);
    UiWinDelegate *wdel = [[UiWinDelegate alloc] init];
    wdel.shellHandle = sh;
    ic.onDiscard = ^{
        [weak_mv setMarkedText:@"か" selectedRange:NSMakeRange(1, 0) replacementRange:none];
    };
    [wdel windowWillClose:[NSNotification notificationWithName:NSWindowWillCloseNotification object:win]];
    ic.onDiscard = nil;
    assert(ic.discardCount == 9 && !ss->ime_needs_discard && !ss->ime_discarding && ![mv hasMarkedText]);

    cancel_hide_trim(ss);
    mv.shellHandle = 0uLL;
    wdel.shellHandle = 0uLL;
    ss->metal_view = nil;
    ss->window = nil;
    ss->headless = true;
    [win close];
    blood_ui_close(sh);
}

#include "shell_mac_chrome_test_cases.h"

static void test_panel_handoff_and_ime_cleanup(void) {
    test_panel_handoff_yield();
    test_ime_inactive_preedit_cleanup();
    test_standard_native_titlebar_and_spaces();
}
