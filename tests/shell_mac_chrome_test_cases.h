// Native-titlebar standard window and opt-in pinned all-Spaces regression tests (#2335).
// Included by tests/shell_mac_handoff_test_cases.h so tests/shell_mac_test.m stays <= 800 lines.

@interface ChromeSpyWindow : NSWindow
@property (nonatomic, assign) BOOL fakeFullScreen;
@property (nonatomic, assign) CGFloat maxFrameHeight;
@end

@implementation ChromeSpyWindow
- (void)orderFrontRegardless {}
- (void)makeKeyAndOrderFront:(id)sender { (void)sender; }
- (void)orderOut:(id)sender { (void)sender; }
- (void)mouseDown:(NSEvent *)e { (void)e; }
- (NSWindowStyleMask)styleMask {
    return [super styleMask] | (self.fakeFullScreen ? NSWindowStyleMaskFullScreen : 0u);
}
- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen *)screen {
    (void)screen;
    if (self.maxFrameHeight > 0.0 && frameRect.size.height > self.maxFrameHeight) {
        CGFloat top = NSMaxY(frameRect);
        frameRect.size.height = self.maxFrameHeight;
        frameRect.origin.y = top - self.maxFrameHeight;
    }
    return frameRect;
}
- (void)setFrame:(NSRect)frameRect display:(BOOL)flag {
    // Apply constrainFrameRect even on screenless CI runners where AppKit skips screen clamping.
    [super setFrame:[self constrainFrameRect:frameRect toScreen:self.screen] display:flag];
}
@end

@interface ChromeSpyRootView : NSView
@end

@implementation ChromeSpyRootView
- (void)mouseDown:(NSEvent *)e { (void)e; }
@end

@interface ChromeTestMouseEvent : UiTestMouseEvent
@end

@implementation ChromeTestMouseEvent
- (NSEventModifierFlags)modifierFlags { return 0u; }
@end

static void test_chrome_open_flag_scoping(void) {
    const uint64_t ext = UI_MAC_WINDOW_NATIVE_TITLEBAR | UI_MAC_WINDOW_PIN_ALL_SPACES;
    const uint64_t hl = UI_WINDOW_HEADLESS_DAEMON | UI_WINDOW_SCALE_1X | UI_WINDOW_START_HIDDEN;

    uint64_t h_std = blood_ui_open(420, 360, (const uint8_t *)"sp", 2, UI_WINDOW_STANDARD | hl | ext);
    assert(h_std != 0);
    MacShell *s_std = shell_for_handle(h_std);
    assert(!s_std->is_panel && !s_std->is_overlay && s_std->native_titlebar && s_std->pin_all_spaces);
    blood_ui_close(h_std);

    uint64_t h_plain = blood_ui_open(420, 360, (const uint8_t *)"plain", 5, UI_WINDOW_STANDARD | hl);
    assert(h_plain != 0);
    MacShell *s_plain = shell_for_handle(h_plain);
    assert(!s_plain->native_titlebar && !s_plain->pin_all_spaces);
    blood_ui_close(h_plain);

    uint64_t h_uni = blood_ui_open(420, 360, (const uint8_t *)"uni", 3,
                                   UI_WINDOW_STANDARD | UI_WINDOW_UNIFIED_TOOLBAR | hl | ext);
    assert(h_uni != 0);
    MacShell *s_uni = shell_for_handle(h_uni);
    assert(!s_uni->native_titlebar && s_uni->pin_all_spaces);
    blood_ui_close(h_uni);

    uint64_t h_pan = blood_ui_open(420, 360, (const uint8_t *)"pan", 3, UI_WINDOW_FLOATING_PANEL | hl | ext);
    assert(h_pan != 0);
    MacShell *s_pan = shell_for_handle(h_pan);
    assert(s_pan->is_panel && !s_pan->native_titlebar && !s_pan->pin_all_spaces);
    blood_ui_close(h_pan);

    uint64_t h_hud = blood_ui_open(420, 360, (const uint8_t *)"hud", 3, UI_WINDOW_OVERLAY_HUD | hl | ext);
    assert(h_hud != 0);
    MacShell *s_hud = shell_for_handle(h_hud);
    assert(s_hud->is_overlay && !s_hud->native_titlebar && !s_hud->pin_all_spaces);
    blood_ui_close(h_hud);
}

static void test_chrome_native_titlebar_geometry_and_input(void) {
    // Style masks: native titlebar omits FullSizeContentView; default standard keeps it.
    NSWindowStyleMask native_mask = standard_window_style_mask(true);
    NSWindowStyleMask default_mask = standard_window_style_mask(false);
    const NSWindowStyleMask base_mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                        NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    assert((native_mask & base_mask) == base_mask);
    assert((native_mask & NSWindowStyleMaskFullSizeContentView) == 0u);
    assert((default_mask & (base_mask | NSWindowStyleMaskFullSizeContentView)) ==
           (base_mask | NSWindowStyleMaskFullSizeContentView));

    // Default standard window chrome remains transparent/hidden-title with FullScreenPrimary.
    ChromeSpyWindow *def_win = [[ChromeSpyWindow alloc] initWithContentRect:NSMakeRect(100, 100, 420, 360)
                                                                  styleMask:default_mask
                                                                    backing:NSBackingStoreBuffered
                                                                      defer:YES];
    def_win.releasedWhenClosed = NO;
    configure_standard_window_chrome(def_win, false, false);
    assert(def_win.titlebarAppearsTransparent == YES);
    assert(def_win.titleVisibility == NSWindowTitleHidden);
    assert((def_win.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary) != 0u);
    NSRect def_next = shell_frame_for_content_size(def_win, def_win.frame, 500.0, 320.0);
    assert(fabs(def_next.size.width - 500.0) < 0.5 && fabs(def_next.size.height - 320.0) < 0.5);
    assert(fabs(NSMaxY(def_next) - NSMaxY(def_win.frame)) < 0.5);
    [def_win close];

    // Native-titlebar Scratchpad window keeps content strictly below AppKit's titlebar at all scales.
    uint64_t h = blood_ui_open(420, 360, (const uint8_t *)"Scratchpad", 10,
                               UI_WINDOW_STANDARD | UI_WINDOW_HEADLESS_DAEMON | UI_WINDOW_SCALE_1X |
                               UI_WINDOW_START_HIDDEN | UI_MAC_WINDOW_NATIVE_TITLEBAR |
                               UI_MAC_WINDOW_PIN_ALL_SPACES);
    assert(h != 0);
    MacShell *s = shell_for_handle(h);

    NSRect init_c = NSMakeRect(100, 100, 420, 360);
    ChromeSpyWindow *win = [[ChromeSpyWindow alloc] initWithContentRect:init_c
                                                              styleMask:native_mask
                                                                backing:NSBackingStoreBuffered
                                                                  defer:YES];
    win.releasedWhenClosed = NO;
    win.title = @"Scratchpad";
    win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    configure_standard_window_chrome(win, true, true);
    assert(win.titlebarAppearsTransparent == NO);
    assert(win.titleVisibility == NSWindowTitleVisible);
    assert([win.title isEqualToString:@"Scratchpad"]);
    if (@available(macOS 11.0, *)) {
        assert(win.titlebarSeparatorStyle == NSTitlebarSeparatorStyleLine);
    }

    ChromeSpyRootView *root = [[ChromeSpyRootView alloc] initWithFrame:NSMakeRect(0, 0, 420, 360)];
    root.wantsLayer = YES;
    win.contentView = root;
    NSView *cbg = [[NSView alloc] initWithFrame:root.bounds];
    cbg.wantsLayer = YES;
    cbg.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    set_content_bg_color(cbg, false);
    [root addSubview:cbg];
    UiMetalView *mv = [[UiMetalView alloc] initWithFrame:root.bounds];
    mv.shellHandle = h;
    mv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:mv];

    s->headless = false;
    s->window = win;
    s->content_bg = cbg;
    s->metal_view = mv;
    assert(blood_mac_is_standard_window((__bridge void *)win) == 1u);
    assert([mv mouseDownCanMoveWindow] == NO);

    CGFloat tb_h = win.frame.size.height - [win contentRectForFrameRect:win.frame].size.height;
    assert(tb_h > 0.0);

    const uint64_t scales[] = { 750uLL, 900uLL, 1000uLL, 1150uLL, 1300uLL, 1600uLL };
    const NSWindowButton btns[] = { NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton };
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        uint64_t sm = scales[i];
        float sc = (float)sm / 1000.0f;
        assert(blood_ui_set_ui_scale(h, sm) == 1u);
        assert(blood_ui_set_min_size(h, 280.0f, 200.0f) == 1u);
        CGFloat top_before = NSMaxY(win.frame);
        blood_ui_set_logical_size(h, 320u, 240u);
        NSRect mid_c = [win contentRectForFrameRect:win.frame];
        assert(fabs(mid_c.size.width - round(320.0 * (CGFloat)sc)) < 0.5);
        assert(fabs(mid_c.size.height - round(240.0 * (CGFloat)sc)) < 0.5);
        assert(fabs(NSMaxY(win.frame) - top_before) < 0.5);
        blood_ui_set_logical_size(h, 280u, 200u);

        CGFloat want_w = round(280.0 * (CGFloat)sc);
        CGFloat want_h = round(200.0 * (CGFloat)sc);
        NSRect cur_c = [win contentRectForFrameRect:win.frame];
        assert(fabs(cur_c.size.width - want_w) < 0.5);
        assert(fabs(cur_c.size.height - want_h) < 0.5);
        assert(fabs(win.frame.size.height - (want_h + tb_h)) < 0.5);
        assert(fabs(NSMaxY(win.frame) - top_before) < 0.5);
        assert(fabs(win.contentMinSize.width - want_w) < 0.5);
        assert(fabs(win.contentMinSize.height - want_h) < 0.5);

        [win.contentView.superview layoutSubtreeIfNeeded];
        NSRect mv_in_win = [mv convertRect:mv.bounds toView:nil];
        assert(fabs(mv_in_win.size.width - want_w) < 0.5);
        assert(fabs(mv_in_win.size.height - want_h) < 0.5);
        assert(NSMaxY(mv_in_win) <= win.frame.size.height - tb_h + 0.5);
        assert(NSMaxY(mv_in_win) <= NSMaxY(win.contentLayoutRect) + 0.5);
        for (size_t b = 0; b < sizeof(btns) / sizeof(btns[0]); b++) {
            NSButton *btn = [win standardWindowButton:btns[b]];
            if (btn && btn.superview && !NSIsEmptyRect(btn.bounds)) {
                NSRect br = [btn convertRect:btn.bounds toView:nil];
                assert(NSMinY(br) >= NSMaxY(mv_in_win) - 0.5);
            }
        }

        // Native titlebar point (above contentView) is classified as native chrome; pill center
        // inside the in-client toolbar (logical x=24, y=19) is inside content and maps accurately.
        NSPoint tb_pt = NSMakePoint(want_w * 0.5, NSMaxY(mv_in_win) + tb_h * 0.5);
        assert(shell_point_in_native_chrome(s, tb_pt));
        NSPoint pill_local = NSMakePoint(24.0 * (CGFloat)sc, 19.0 * (CGFloat)sc);
        NSPoint pill_win = [mv convertPoint:pill_local toView:nil];
        assert(!shell_point_in_native_chrome(s, pill_win));

        HostEvent drained[16];
        (void)test_drain_inbox(s, drained, 16u);
        ChromeTestMouseEvent *down = [[ChromeTestMouseEvent alloc] init];
        down.testType = NSEventTypeLeftMouseDown;
        down.testLocation = pill_win;
        down.testWindow = win;
        [mv mouseDown:down];
        uint32_t n = test_drain_inbox(s, drained, 16u);
        assert(n == 1u && drained[0].kind == 4u);
        assert(abs(drained[0].a - 24 * 16) <= 1 && abs(drained[0].b - 19 * 16) <= 1);
    }

    // Non-modal drags latched in native chrome (owner 4) forward to AppKit without queuing EV_MOVE.
    HostEvent ev[16];
    (void)test_drain_inbox(s, ev, 16u);
    s->left_drag_owner = 4u;
    ChromeTestMouseEvent *drag = [[ChromeTestMouseEvent alloc] init];
    drag.testType = NSEventTypeLeftMouseDragged;
    drag.testLocation = NSMakePoint(40.0, win.frame.size.height - 6.0);
    drag.testWindow = win;
    assert(shell_handle_pointer_move(s, drag, 123uLL) == true);
    assert(test_drain_inbox(s, ev, 16u) == 0u);
    s->left_drag_owner = 0u;

    // AppKit shrinking a tall native-titlebar frame in setFrame:display: syncs s->h_pt and queues EV_RESIZE.
    assert(blood_ui_set_ui_scale(h, 1000uLL) == 1u);
    assert(blood_ui_set_min_size(h, 280.0f, 200.0f) == 1u);
    blood_ui_set_logical_size(h, 420u, 360u);
    (void)test_drain_inbox(s, ev, 16u);
    win.maxFrameHeight = 500.0 + tb_h;
    s->has_origin = true;
    blood_ui_set_logical_size(h, 420u, 700u);
    assert(s->w_pt == 420u && s->h_pt == 500u);
    assert(fabs((CGFloat)s->win_y - win.frame.origin.y) < 0.5);
    uint32_t rn = test_drain_inbox(s, ev, 16u);
    assert(rn == 1u && ev[0].kind == 2u && ev[0].a == 420 * 16 && ev[0].b == 500 * 16);
    win.maxFrameHeight = 0.0;

    // Returning from a fullscreen Space: the content fits exactly, but the titlebar is hidden.
    NSRect desktop = NSMakeRect(0.0, 25.0, 1280.0, 720.0);
    blood_ui_set_logical_size(h, 420u, 360u);
    [win setFrameOrigin:NSMakePoint(100.0, 385.0)];
    (void)test_drain_inbox(s, ev, 16u);
    fit_native_titlebar_on_show(s, desktop);
    assert(fabs(NSMaxY(win.frame) - NSMaxY(desktop)) < 0.5);
    assert(s->h_pt == 360u && fabs((CGFloat)s->win_y - win.frame.origin.y) < 0.5);
    assert(test_drain_inbox(s, ev, 16u) == 0u);
    // A smaller work area must accommodate both the titlebar and the entire editor.
    NSRect shorter = NSMakeRect(0.0, 25.0, 1280.0, 360.0);
    fit_native_titlebar_on_show(s, shorter);
    assert(fabs(win.frame.size.height - shorter.size.height) < 0.5);
    assert(fabs(win.frame.origin.y - shorter.origin.y) < 0.5);
    assert(s->h_pt == (uint32_t)lround(360.0 - tb_h));
    rn = test_drain_inbox(s, ev, 16u);
    assert(rn == 1u && ev[0].kind == 2u && ev[0].b == (int32_t)(s->h_pt * 16u));
    fit_native_titlebar_on_show(s, shorter);
    assert(test_drain_inbox(s, ev, 16u) == 0u);

    // Opaque (zero glass/frost) Light/Dark knobs still sync the visible native titlebar appearance.
    s->glass = (GlassKnobs){ .glass_opacity = 0.0f, .frost_opacity = 0.0f, .appearance = GlassAppearance_Light };
    apply_glass_to_root(s, root);
    assert([win.appearance.name isEqualToString:NSAppearanceNameAqua]);
    assert(cg_color_red_near(cbg.layer.backgroundColor, 236.0 / 255.0));
    s->glass.appearance = GlassAppearance_Dark;
    apply_glass_to_root(s, root);
    assert([win.appearance.name isEqualToString:NSAppearanceNameDarkAqua]);
    assert(cg_color_red_near(cbg.layer.backgroundColor, 22.0 / 255.0));

    // Pinned all-Spaces collectionBehavior toggles cleanly without throwing or setting FullScreenPrimary/Stationary.
    const NSWindowCollectionBehavior want_unpinned =
        NSWindowCollectionBehaviorManaged |
        NSWindowCollectionBehaviorParticipatesInCycle |
        NSWindowCollectionBehaviorFullScreenAuxiliary;
    const NSWindowCollectionBehavior want_pinned =
        NSWindowCollectionBehaviorCanJoinAllSpaces |
        NSWindowCollectionBehaviorFullScreenAuxiliary;
    assert(win.collectionBehavior == want_unpinned);
    assert(blood_ui_toggle_fullscreen(h) == 0u);
    @try {
        assert(blood_ui_set_window_level(h, UI_WINDOW_LEVEL_FLOATING) == 1u);
        assert(win.level == NSFloatingWindowLevel);
        assert(win.collectionBehavior == want_pinned);
        assert((win.collectionBehavior & (NSWindowCollectionBehaviorFullScreenPrimary |
                                          NSWindowCollectionBehaviorStationary)) == 0u);

        assert(blood_ui_set_window_level(h, UI_WINDOW_LEVEL_NORMAL) == 1u);
        assert(win.level == NSNormalWindowLevel);
        assert(win.collectionBehavior == want_unpinned);
        assert((win.collectionBehavior & NSWindowCollectionBehaviorCanJoinAllSpaces) == 0u);

        // Defensive guard: never mutate collectionBehavior while NSWindowStyleMaskFullScreen is set.
        win.fakeFullScreen = YES;
        assert(blood_ui_set_window_level(h, UI_WINDOW_LEVEL_FLOATING) == 1u);
        assert(win.collectionBehavior == want_unpinned);
        win.fakeFullScreen = NO;
    } @catch (NSException *ex) {
        (void)ex;
        assert(false);
    }

    // Origin clamping keeps the full outer native titlebar inside visibleFrame (no menu-bar tuck).
    NSRect vf = NSMakeRect(0.0, 25.0, 1280.0, 720.0); // top = 745
    NSPoint top_clamped = clamp_native_titlebar_origin(NSMakeRect(100.0, 385.0, 420.0, 388.0), 28.0, vf);
    assert(fabs(top_clamped.x - 100.0) < 0.01 && fabs(top_clamped.y - 357.0) < 0.01);
    NSPoint stable = clamp_native_titlebar_origin(NSMakeRect(100.0, 357.0, 420.0, 388.0), 28.0, vf);
    assert(fabs(stable.y - 357.0) < 0.01);
    NSPoint bot_clamped = clamp_native_titlebar_origin(NSMakeRect(100.0, -500.0, 420.0, 388.0), 28.0, vf);
    assert(fabs(bot_clamped.y - (25.0 + 28.0 - 388.0)) < 0.01);
    NSRect tiny_vf = NSMakeRect(0.0, 10.0, 600.0, 180.0); // top = 190
    NSPoint tiny_top = clamp_native_titlebar_origin(NSMakeRect(0.0, 500.0, 420.0, 388.0), 28.0, tiny_vf);
    assert(fabs(tiny_top.y + 388.0 - 190.0) < 0.01);

    // Other standard windows (without UI_MAC_WINDOW_PIN_ALL_SPACES) keep existing behavior.
    assert(ui_shell_test_panel_level_behavior());

    // Without native_titlebar, UiMetalView defers mouseDownCanMoveWindow to NSView.
    s->native_titlebar = false;
    NSView *plain_v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
    assert([mv mouseDownCanMoveWindow] == [plain_v mouseDownCanMoveWindow]);
    assert(!shell_point_in_native_chrome(s, NSMakePoint(20.0, win.frame.size.height - 4.0)));

    mv.shellHandle = 0uLL;
    s->metal_view = nil;
    s->content_bg = nil;
    s->window = nil;
    s->headless = true;
    [win close];
    blood_ui_close(h);
}

static void test_standard_native_titlebar_and_spaces(void) {
    test_chrome_open_flag_scoping();
    test_chrome_native_titlebar_geometry_and_input();
}
