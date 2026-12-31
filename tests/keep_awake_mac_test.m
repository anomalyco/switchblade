// Standalone headless test for the macOS Keep Awake menu bar indicator and context menu:
// verifies 2x Retina template icon rendering, immediate on/off updates, tooltip/a11y label,
// non-clobbering of menu_bar_title, Turn Off Keep Awake visibility and action, state sync,
// hidden status item behavior, and headless mode guards.
#import <Cocoa/Cocoa.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

@interface FakeStatusButton : NSObject
@property(nonatomic, strong) NSImage *image;
@property(nonatomic, copy) NSString *title;
@property(nonatomic, copy) NSAttributedString *attributedTitle;
@property(nonatomic, copy) NSString *toolTip;
@property(nonatomic, copy) NSString *accessibilityLabel;
@property(nonatomic) NSCellImagePosition imagePosition;
@property(nonatomic) NSImageScaling imageScaling;
@property(nonatomic, weak) id target;
@property(nonatomic) SEL action;
@property(nonatomic) NSEventMask sentMask;
@property(nonatomic, strong) NSMenu *lastShownMenu;
@property(nonatomic, weak) id ownerItem;
- (NSEventMask)sendActionOn:(NSEventMask)mask;
- (void)performClick:(id)sender;
@end

@interface FakeStatusItem : NSObject
@property(nonatomic) CGFloat length;
@property(nonatomic, strong) FakeStatusButton *button;
@property(nonatomic, strong) NSMenu *menu;
@end

@implementation FakeStatusItem
@end

@implementation FakeStatusButton
- (NSEventMask)sendActionOn:(NSEventMask)mask {
    NSEventMask prev = self.sentMask;
    self.sentMask = mask;
    return prev;
}
- (void)performClick:(id)sender {
    (void)sender;
    FakeStatusItem *item = self.ownerItem;
    self.lastShownMenu = item.menu;
}
@end

static int g_status_items_created = 0;
static int g_status_items_removed = 0;

@interface FakeStatusBar : NSObject
+ (instancetype)systemStatusBar;
- (FakeStatusItem *)statusItemWithLength:(CGFloat)length;
- (void)removeStatusItem:(FakeStatusItem *)item;
@end

@implementation FakeStatusBar
+ (instancetype)systemStatusBar {
    static FakeStatusBar *bar = nil;
    if (!bar) bar = [FakeStatusBar new];
    return bar;
}
- (FakeStatusItem *)statusItemWithLength:(CGFloat)length {
    g_status_items_created++;
    FakeStatusItem *item = [FakeStatusItem new];
    item.length = length;
    FakeStatusButton *btn = [FakeStatusButton new];
    btn.title = @"";
    btn.ownerItem = item;
    item.button = btn;
    return item;
}
- (void)removeStatusItem:(FakeStatusItem *)item {
    (void)item;
    g_status_items_removed++;
}
@end

static int g_iopm_creates = 0;
static int g_iopm_releases = 0;
static IOPMAssertionID g_next_iopm_id = 42;
static IOPMAssertionID g_last_released_id = 0;

static IOReturn fake_iopm_create(CFStringRef type, IOPMAssertionLevel level, CFStringRef name, IOPMAssertionID *out_id) {
    (void)type; (void)level; (void)name;
    g_iopm_creates++;
    *out_id = g_next_iopm_id++;
    return kIOReturnSuccess;
}

static IOReturn fake_iopm_release(IOPMAssertionID id) {
    g_iopm_releases++;
    g_last_released_id = id;
    return kIOReturnSuccess;
}

#define NSStatusBar FakeStatusBar
#define NSStatusItem FakeStatusItem
#define NSStatusBarButton FakeStatusButton
#define IOPMAssertionCreateWithName fake_iopm_create
#define IOPMAssertionRelease fake_iopm_release

#include "desktop_internal.h"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "system_mac.m"
#include "desktop_chrome_mac.m"
#pragma clang diagnostic pop

#undef IOPMAssertionRelease
#undef IOPMAssertionCreateWithName
#undef NSStatusBarButton
#undef NSStatusItem
#undef NSStatusBar

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;

static int g_post_count = 0;
static uint64_t g_last_ev_kind = 0;
static int64_t g_last_ev_a = 0;
static int64_t g_last_ev_b = 0;

uint64_t switchblade_desktop_live_host(uint64_t host) { return host ? host : 99uLL; }
void ax_init_global_timeout(void) {}
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)mods;
    g_post_count++;
    g_last_ev_kind = kind;
    g_last_ev_a = a;
    g_last_ev_b = b;
    return 1uLL;
}

static void render_2x_rgba(NSImage *img, uint8_t out[40 * 40 * 4]) {
    memset(out, 0, 40 * 40 * 4);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    assert(cs != NULL);
    CGContextRef ctx = CGBitmapContextCreate(out, 40, 40, 8, 40 * 4, cs,
        (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    assert(ctx != NULL);
    CGContextScaleCTM(ctx, 2.0, 2.0);
    NSGraphicsContext *gc = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = gc;
    [img drawInRect:NSMakeRect(0, 0, 20, 20)];
    [NSGraphicsContext restoreGraphicsState];
    CGContextRelease(ctx);
}

static uint8_t alpha_at_bottom_up(const uint8_t buf[40 * 40 * 4], int x, int y_from_bottom) {
    int row = 39 - y_from_bottom;
    return buf[(row * 40 + x) * 4 + 3];
}

static NSMenuItem *find_item(NSMenu *menu, NSString *title) {
    for (NSMenuItem *it in menu.itemArray) {
        if (!it.isSeparatorItem && [it.title isEqualToString:title]) return it;
    }
    return nil;
}

static void test_template_image_2x(void) {
    NSImage *off_img = switchblade_status_bar_image(false);
    NSImage *on_img = switchblade_status_bar_image(true);
    assert(off_img.isTemplate == YES);
    assert(on_img.isTemplate == YES);
    assert([off_img.accessibilityDescription isEqualToString:@"Switchblade"]);
    assert([on_img.accessibilityDescription isEqualToString:@"Switchblade · Keep Awake On"]);

    uint8_t off_px[40 * 40 * 4];
    uint8_t on_px[40 * 40 * 4];
    render_2x_rgba(off_img, off_px);
    render_2x_rgba(on_img, on_px);

    // Dot sits at (14..18, 2..6) pt -> (28..36, 4..12) px from bottom-left; center (32, 8).
    assert(alpha_at_bottom_up(off_px, 32, 8) == 0);
    assert(alpha_at_bottom_up(on_px, 32, 8) == 255);

    // Every pixel outside the dot's padded box must be identical to the original mark.
    for (int yb = 0; yb < 40; yb++) {
        for (int x = 0; x < 40; x++) {
            bool in_dot_box = (x >= 26 && x <= 38 && yb >= 2 && yb <= 14);
            if (in_dot_box) {
                assert(alpha_at_bottom_up(off_px, x, yb) == 0);
                continue;
            }
            int row = 39 - yb;
            size_t idx = (size_t)(row * 40 + x) * 4;
            assert(memcmp(off_px + idx, on_px + idx, 4) == 0);
        }
    }
}

static void test_indicator_menu_and_sync(void) {
    SwitchbladeDesktop d = { .host = 99uLL };
    atomic_store(&g_desktop, &d);

    // Hidden status item: toggling Keep Awake must not create a status item.
    assert(switchblade_mac_system_command(SWITCHBLADE_SYS_OP_KEEP_AWAKE_TOGGLE) == 2uLL);
    assert(g_status_items_created == 0);
    assert(d.status_item == nil);
    assert(g_iopm_creates == 1);

    // Showing the status item while Keep Awake is already active renders the indicator immediately.
    assert(switchblade_mac_set_menu_bar_visible(d.host, 1uLL) == 1uLL);
    assert(g_status_items_created == 1);
    FakeStatusButton *btn = d.status_item.button;
    assert([btn.toolTip isEqualToString:@"Switchblade · Keep Awake On"]);
    assert([btn.accessibilityLabel isEqualToString:@"Switchblade · Keep Awake On"]);

    uint8_t base_px[40 * 40 * 4];
    uint8_t cur_px[40 * 40 * 4];
    render_2x_rgba(switchblade_status_bar_image(false), base_px);
    render_2x_rgba(btn.image, cur_px);
    assert(alpha_at_bottom_up(cur_px, 32, 8) == 255);

    // Live menu_bar_title is preserved across Keep Awake transitions (and vice versa).
    const char *timer = "01:30";
    assert(switchblade_mac_set_menu_bar_title(d.host, (const uint8_t *)timer, strlen(timer)) == 1uLL);
    assert([btn.title isEqualToString:@" 01:30"]);
    assert(btn.imagePosition == NSImageLeading);
    assert(d.status_item.length == NSVariableStatusItemLength);
    assert([btn.toolTip isEqualToString:@"Switchblade · Keep Awake On"]);

    // Context menu shows Turn Off Keep Awake while active (and shares one top separator with meeting).
    SwitchbladeStatusItemTarget *target = (SwitchbladeStatusItemTarget *)d.status_target;
    SwitchbladeStatusMenuActions actions = {
        .join_meeting = @selector(onJoinNextMeeting:),
        .turn_off_keep_awake = @selector(onTurnOffKeepAwake:),
        .open_app = @selector(onOpenSwitchblade:),
        .open_settings = @selector(onOpenSettings:),
        .hide_icon = @selector(onHideMenuBarIcon:),
        .quit_app = @selector(onQuitSwitchblade:),
    };
    NSMenu *active_menu = switchblade_build_status_bar_menu(target, "Join Standup", desktop_keep_awake_status(), actions);
    assert(find_item(active_menu, @"Join Standup") != nil);
    NSMenuItem *off_item = find_item(active_menu, @"Turn Off Keep Awake");
    assert(off_item != nil);
    assert(off_item.target == target);
    assert(off_item.action == @selector(onTurnOffKeepAwake:));
    assert(active_menu.itemArray[2].isSeparatorItem);
    assert(!active_menu.itemArray[1].isSeparatorItem);

    // Clicking Turn Off Keep Awake releases the assertion, restores the exact icon, and notifies Blood.
    g_post_count = 0;
    [target onTurnOffKeepAwake:nil];
    assert(!desktop_keep_awake_status());
    assert(g_iopm_releases == 1 && g_last_released_id == 42);
    assert(g_post_count == 1);
    assert(g_last_ev_kind == SWITCHBLADE_EV_MENU);
    assert(g_last_ev_a == SWITCHBLADE_MENU_STATUS_KEEP_AWAKE_OFF);
    assert([btn.toolTip isEqualToString:@"Switchblade"]);
    assert([btn.accessibilityLabel isEqualToString:@"Switchblade"]);
    render_2x_rgba(btn.image, cur_px);
    assert(memcmp(base_px, cur_px, sizeof(base_px)) == 0);
    // Timer title remains untouched.
    assert([btn.title isEqualToString:@" 01:30"]);
    assert(btn.imagePosition == NSImageLeading);
    assert(d.status_item.length == NSVariableStatusItemLength);

    // Inactive menu omits Turn Off Keep Awake.
    NSMenu *idle_menu = switchblade_build_status_bar_menu(target, "", desktop_keep_awake_status(), actions);
    assert(find_item(idle_menu, @"Turn Off Keep Awake") == nil);
    assert([idle_menu.itemArray[0].title isEqualToString:@"Open Switchblade"]);

    // Subsequent toggle from Root search turns Keep Awake ON (not a stale no-op) and keeps title.
    assert(switchblade_mac_system_command(SWITCHBLADE_SYS_OP_KEEP_AWAKE_TOGGLE) == 2uLL);
    assert(desktop_keep_awake_status());
    assert(g_iopm_creates == 2);
    assert([btn.toolTip isEqualToString:@"Switchblade · Keep Awake On"]);
    assert([btn.title isEqualToString:@" 01:30"]);
    render_2x_rgba(btn.image, cur_px);
    assert(alpha_at_bottom_up(cur_px, 32, 8) == 255);

    // Toggling off via system command restores the exact icon and releases the second assertion.
    assert(switchblade_mac_system_command(SWITCHBLADE_SYS_OP_KEEP_AWAKE_TOGGLE) == 1uLL);
    assert(!desktop_keep_awake_status());
    assert(g_iopm_releases == 2 && g_last_released_id == 43);
    render_2x_rgba(btn.image, cur_px);
    assert(memcmp(base_px, cur_px, sizeof(base_px)) == 0);

    // Clean up status item and verify headless mode never touches status bar or assertions.
    assert(switchblade_mac_set_menu_bar_visible(d.host, 0uLL) == 1uLL);
    assert(g_status_items_removed == 1 && d.status_item == nil);

    d.headless = true;
    int creates_before = g_iopm_creates;
    int items_before = g_status_items_created;
    assert(switchblade_mac_set_menu_bar_visible(d.host, 1uLL) == 1uLL);
    assert(switchblade_mac_system_command(SWITCHBLADE_SYS_OP_KEEP_AWAKE_TOGGLE) == 0uLL);
    assert(!desktop_keep_awake_disable());
    desktop_sync_keep_awake_status(true);
    assert(g_iopm_creates == creates_before);
    assert(g_status_items_created == items_before);
    assert(d.status_item == nil);

    atomic_store(&g_desktop, NULL);
}

int main(void) {
    @autoreleasepool {
        test_template_image_2x();
        test_indicator_menu_and_sync();
        printf("keep_awake_mac_test: ok\n");
    }
    return 0;
}
