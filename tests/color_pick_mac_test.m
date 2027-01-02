// Standalone regression test for macOS Pick Color clipboard changeCount guarding (#2422).
// Uses an in-memory fake pasteboard and never touches the real NSPasteboard.generalPasteboard.
#include "desktop_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSInteger g_fake_cc = 10;
static NSString *g_fake_text = @"initial";
static bool g_fail_set_string = false;
static unsigned g_cc_reads = 0;
static unsigned g_clears = 0;
static unsigned g_writes = 0;
static unsigned g_content_reads = 0;

@interface FakeColorPickPasteboard : NSObject
@end

@implementation FakeColorPickPasteboard
- (NSInteger)changeCount {
    g_cc_reads++;
    return g_fake_cc;
}
- (NSInteger)clearContents {
    g_clears++;
    g_fake_text = nil;
    return ++g_fake_cc;
}
- (BOOL)setString:(NSString *)str forType:(NSPasteboardType)type {
    g_writes++;
    if (g_fail_set_string) return NO;
    if ([type isEqualToString:NSPasteboardTypeString]) {
        g_fake_text = [str copy];
        return YES;
    }
    return NO;
}
- (NSString *)stringForType:(NSPasteboardType)type {
    (void)type;
    g_content_reads++;
    assert(false && "Pick Color must never read clipboard contents");
    return nil;
}
- (NSData *)dataForType:(NSPasteboardType)type {
    (void)type;
    g_content_reads++;
    assert(false && "Pick Color must never read clipboard contents");
    return nil;
}
- (NSArray<NSPasteboardType> *)types {
    g_content_reads++;
    assert(false && "Pick Color must never read clipboard contents");
    return @[];
}
- (NSArray<NSPasteboardItem *> *)pasteboardItems {
    g_content_reads++;
    assert(false && "Pick Color must never read clipboard contents");
    return @[];
}
- (NSPasteboardType)availableTypeFromArray:(NSArray<NSPasteboardType> *)types {
    (void)types;
    g_content_reads++;
    assert(false && "Pick Color must never read clipboard contents");
    return nil;
}
- (BOOL)writeObjects:(NSArray *)objects {
    (void)objects;
    return NO;
}
@end

static FakeColorPickPasteboard *g_fake_pb = nil;

@interface NSPasteboard (ColorPickTest)
+ (NSPasteboard *)testGeneralPasteboard;
@end
@implementation NSPasteboard (ColorPickTest)
+ (NSPasteboard *)testGeneralPasteboard {
    return (NSPasteboard *)g_fake_pb;
}
@end

#define generalPasteboard testGeneralPasteboard
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "desktop_clip_mac.m"
#include "desktop_dispatch_mac.m"
#pragma clang diagnostic pop
#undef generalPasteboard

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;
_Atomic uint64_t g_active_host = 0;
_Atomic bool g_ax_perm_prompt_active = false;
_Atomic uint64_t g_ax_perm_prompt_gen = 0;

typedef struct {
    void           *ctx;
    Gui2ColorPickCb cb;
    bool            headless;
    NSInteger       start_cc;
} PendingPick;

static PendingPick g_picks[4];
static unsigned g_pick_count = 0;

static unsigned g_posted = 0;
static int64_t g_last_a = 0;
static int64_t g_last_b = 0;

uint64_t gui2_sys_pick_color(void *ctx, Gui2ColorPickCb cb, bool headless, NSInteger start_cc) {
    assert(g_pick_count < 4u);
    g_picks[g_pick_count++] = (PendingPick){ ctx, cb, headless, start_cc };
    if (headless && cb) cb(ctx, true, 0x2Eu, 0x34u, 0x40u, start_cc);
    return 1uLL;
}

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)mods;
    assert(kind == SWITCHBLADE_EV_MENU);
    g_posted++;
    g_last_a = a;
    g_last_b = b;
    return 1uLL;
}

bool switchblade_session_on_console(void) { return true; }
bool ax_is_password_manager_bundle(NSString *bid) { (void)bid; return false; }
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
void blood_mac_set_file_drop_handler(uint64_t host, UiFileDropFn fn, void *ctx) {
    (void)host; (void)fn; (void)ctx;
}
void switchblade_desktop_notify_host(uint64_t host, int32_t menu_a) { (void)host; (void)menu_a; }
uint64_t switchblade_mac_write_private_file(const uint8_t *p, uint64_t pn, const uint8_t *d, uint64_t dn) {
    (void)p; (void)pn; (void)d; (void)dn; return 0;
}
uint64_t gui2_sys_write_pasteboard_image(const uint8_t *p, uint64_t pn) { (void)p; (void)pn; return 0; }
uint64_t gui2_sys_save_pasteboard_image(NSPasteboard *pb, const uint8_t *d, uint64_t dn, uint8_t *o, uint64_t oc) {
    (void)pb; (void)d; (void)dn; (void)o; (void)oc; return 0;
}
uint64_t desktop_run_paste_back_tx(uint64_t h, SwitchbladeDesktop *d, bool r, uint64_t cb, bool (^w)(NSPasteboard *)) {
    (void)h; (void)d; (void)r; (void)cb; (void)w; return 0;
}
uint64_t blood_ui_evict_icon(uint64_t h, const uint8_t *k, uint64_t kn) { (void)h; (void)k; (void)kn; return 0; }
uint64_t switchblade_thumbs_evict(SwitchbladeThumbCache *tc, const uint8_t *p, uint64_t pn) {
    (void)tc; (void)p; (void)pn; return 0;
}
void desktop_reassert_key(SwitchbladeDesktop *d, bool r) { (void)d; (void)r; }
void on_async_data_ready(void *ctx, int32_t a) { (void)ctx; (void)a; }
uint64_t gui2_sys_quicklook(const uint8_t *p, uint64_t n, bool h, void *ctx, Gui2QuickLookCloseCb cb) {
    (void)p; (void)n; (void)h; (void)ctx; (void)cb; return 0;
}
uint64_t gui2_scripts_run_async(void *ctx, Gui2AsyncNotifyCb cb, bool h,
    const uint8_t *p, uint64_t pn, uint64_t mc, const uint8_t *a, uint64_t an,
    const uint8_t *s, uint64_t sn, const uint8_t *c, uint64_t cn, const uint8_t *sel, uint64_t seln) {
    (void)ctx; (void)cb; (void)h; (void)p; (void)pn; (void)mc; (void)a; (void)an;
    (void)s; (void)sn; (void)c; (void)cn; (void)sel; (void)seln; return 0;
}
uint64_t gui2_ctl_read_active_browser_tab(pid_t pid, uint8_t *buf, uint64_t cap) {
    (void)pid; (void)buf; (void)cap; return 0;
}
void gui2_sys_running_apps_refresh(void) {}
uint64_t gui2_watch_start(void *ctx, Gui2AsyncNotifyCb cb,
    void (*ev)(void *, const uint8_t *, uint32_t), void (*wipe)(void *),
    const uint8_t *h, uint64_t hn, const uint8_t *r, uint64_t rn,
    const uint8_t *c, uint64_t cn, bool headless) {
    (void)ctx; (void)cb; (void)ev; (void)wipe; (void)h; (void)hn;
    (void)r; (void)rn; (void)c; (void)cn; (void)headless; return 0;
}
uint64_t switchblade_mac_ai_toast(uint64_t h, const uint8_t *t, uint64_t tn, uint64_t ttl) {
    (void)h; (void)t; (void)tn; (void)ttl; return 1uLL;
}

static void reset_counts(void) {
    g_cc_reads = 0;
    g_clears = 0;
    g_writes = 0;
    g_content_reads = 0;
    g_pick_count = 0;
    g_posted = 0;
    g_last_a = 0;
    g_last_b = 0;
    g_fail_set_string = false;
}

int main(void) {
    @autoreleasepool {
        g_fake_pb = [[FakeColorPickPasteboard alloc] init];
        SwitchbladeDesktop *d = (SwitchbladeDesktop *)calloc(1, sizeof(*d));
        assert(d != NULL);
        d->host = 7uLL;
        d->headless = false;
        d->pb_watch_enabled = false; // Clipboard history OFF.
        d->pb_last_change_count = 10;
        atomic_store(&g_desktop, d);

        // 1. Unchanged changeCount: 1 clear, 1 write (#2E3440), COPIED flag, updates pb_last_change_count.
        reset_counts();
        g_fake_cc = 10;
        g_fake_text = @"before";
        assert(switchblade_mac_pick_color(7uLL) == 1uLL && g_pick_count == 1u);
        g_picks[0].cb(g_picks[0].ctx, true, 0x2Eu, 0x34u, 0x40u, g_picks[0].start_cc);
        assert(g_clears == 1u && g_writes == 1u && g_content_reads == 0u);
        assert([g_fake_text isEqualToString:@"#2E3440"]);
        assert(g_fake_cc == 11 && d->pb_last_change_count == 11);
        assert(g_posted == 1u && g_last_a == SWITCHBLADE_MENU_COLOR_PICKED);
        assert(g_last_b == (0x2E3440 | SWITCHBLADE_COLOR_PICK_COPIED));

        // 2. Changed changeCount while sampler is open: 0 clears, 0 writes, newer item preserved.
        reset_counts();
        assert(switchblade_mac_pick_color(7uLL) == 1uLL && g_pick_count == 1u);
        g_fake_cc = 12;
        g_fake_text = @"newer-copy";
        g_picks[0].cb(g_picks[0].ctx, true, 0x2Eu, 0x34u, 0x40u, g_picks[0].start_cc);
        assert(g_clears == 0u && g_writes == 0u && g_content_reads == 0u);
        assert([g_fake_text isEqualToString:@"newer-copy"]);
        assert(g_fake_cc == 12 && d->pb_last_change_count == 11);
        assert(g_posted == 1u && g_last_a == SWITCHBLADE_MENU_COLOR_PICKED);
        assert(g_last_b == (0x2E3440 | SWITCHBLADE_COLOR_PICK_CLIP_CHANGED));

        // 3. Cancel: 0 clears, 0 writes, posts COLOR_CANCELLED with 0 payload.
        reset_counts();
        assert(switchblade_mac_pick_color(7uLL) == 1uLL && g_pick_count == 1u);
        g_picks[0].cb(g_picks[0].ctx, false, 0u, 0u, 0u, g_picks[0].start_cc);
        assert(g_clears == 0u && g_writes == 0u && g_content_reads == 0u);
        assert([g_fake_text isEqualToString:@"newer-copy"]);
        assert(g_posted == 1u && g_last_a == SWITCHBLADE_MENU_COLOR_CANCELLED && g_last_b == 0);

        // 4. Write failure when changeCount matches: COPY_FAILED flag, pb_last_change_count unchanged.
        reset_counts();
        d->pb_last_change_count = 12;
        g_fail_set_string = true;
        assert(switchblade_mac_pick_color(7uLL) == 1uLL && g_pick_count == 1u);
        g_picks[0].cb(g_picks[0].ctx, true, 0x0Au, 0x0Bu, 0x0Cu, g_picks[0].start_cc);
        assert(g_clears == 1u && g_writes == 1u && g_content_reads == 0u);
        assert(d->pb_last_change_count == 12);
        assert(g_posted == 1u && g_last_a == SWITCHBLADE_MENU_COLOR_PICKED);
        assert(g_last_b == (0x0A0B0C | SWITCHBLADE_COLOR_PICK_COPY_FAILED));

        // 5. Overlapping picks each keep their own start_cc (no shared global).
        reset_counts();
        g_fake_cc = 20;
        g_fake_text = @"v1";
        d->pb_last_change_count = 20;
        assert(switchblade_mac_pick_color(7uLL) == 1uLL);
        g_fake_cc = 21;
        g_fake_text = @"v2";
        assert(switchblade_mac_pick_color(7uLL) == 1uLL && g_pick_count == 2u);
        g_picks[0].cb(g_picks[0].ctx, true, 0x11u, 0x22u, 0x33u, g_picks[0].start_cc);
        assert(g_clears == 0u && g_writes == 0u && [g_fake_text isEqualToString:@"v2"]);
        assert(g_last_b == (0x112233 | SWITCHBLADE_COLOR_PICK_CLIP_CHANGED));
        g_picks[1].cb(g_picks[1].ctx, true, 0x44u, 0x55u, 0x66u, g_picks[1].start_cc);
        assert(g_clears == 1u && g_writes == 1u && [g_fake_text isEqualToString:@"#445566"]);
        assert(g_last_b == (0x445566 | SWITCHBLADE_COLOR_PICK_COPIED));
        assert(d->pb_last_change_count == 22 && g_content_reads == 0u);

        // 6. Headless pick never reads changeCount or writes, and leaves upper flag bits 0.
        reset_counts();
        d->headless = true;
        assert(switchblade_mac_pick_color(7uLL) == 1uLL);
        assert(g_cc_reads == 0u && g_clears == 0u && g_writes == 0u && g_content_reads == 0u);
        assert(g_posted == 1u && g_last_a == SWITCHBLADE_MENU_COLOR_PICKED && g_last_b == 0x2E3440);
        d->headless = false;

        // 7. Explicit switchblade_mac_write_clipboard still writes unconditionally.
        reset_counts();
        g_fake_cc = 30;
        g_fake_text = @"external";
        const char *explicit_hex = "#ABCDEF";
        assert(switchblade_mac_write_clipboard(7uLL, (const uint8_t *)explicit_hex, strlen(explicit_hex)) == 1uLL);
        assert(g_clears == 1u && g_writes == 1u && g_content_reads == 0u);
        assert([g_fake_text isEqualToString:@"#ABCDEF"]);
        assert(d->pb_last_change_count == 31);

        atomic_store(&g_desktop, NULL);
        free(d);
        printf("color_pick_mac_test: ok (7 cases)\n");
    }
    return 0;
}
