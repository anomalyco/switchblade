// Regression test for macOS paste-back snapshot/restore when NSPasteboard.pasteboardItems
// (or item.types / dataForType:) returns nil on a retrieval error vs @[] for an empty board.
// Never reads or writes the real system NSPasteboard.
//
// Compile & run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework Carbon -framework ApplicationServices -framework QuartzCore \
//     -Wl,-dead_strip \
//     tests/clip_pasteback_mac_test.m -o /tmp/clip_pasteback_mac_test && /tmp/clip_pasteback_mac_test
#include "desktop_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

@interface FakePBItem : NSObject
@property (nonatomic, strong) NSMutableDictionary<NSPasteboardType, NSData *> *payload;
@property (nonatomic, assign) unsigned failTypesOnRead; // 1-based read index to return nil, 0 = never
@property (nonatomic, assign) unsigned typesReads;
@property (nonatomic, assign) bool failDataRead;
@end

@implementation FakePBItem
- (instancetype)init {
    self = [super init];
    if (self) _payload = [NSMutableDictionary dictionary];
    return self;
}
- (NSArray<NSPasteboardType> *)types {
    self.typesReads++;
    if (self.failTypesOnRead != 0 && self.typesReads == self.failTypesOnRead) return nil;
    return self.payload.allKeys;
}
- (NSData *)dataForType:(NSPasteboardType)type {
    if (self.failDataRead) return nil;
    return self.payload[type];
}
- (BOOL)setData:(NSData *)data forType:(NSPasteboardType)type {
    self.payload[type] = [data copy];
    return YES;
}
@end

@interface FakePasteboard : NSObject
@property (nonatomic, assign) NSInteger cc;
@property (nonatomic, assign) bool failNextItemsRead;
@property (nonatomic, assign) unsigned itemsReads;
@property (nonatomic, assign) unsigned clearCalls;
@property (nonatomic, strong) NSArray *items;
@end

@implementation FakePasteboard
- (instancetype)init {
    self = [super init];
    if (self) {
        _cc = 1;
        _items = @[];
    }
    return self;
}
- (NSInteger)changeCount { return self.cc; }
- (NSArray<NSPasteboardItem *> *)pasteboardItems {
    self.itemsReads++;
    if (self.failNextItemsRead) {
        self.failNextItemsRead = false;
        return nil;
    }
    return (NSArray<NSPasteboardItem *> *)self.items;
}
- (NSArray<NSPasteboardType> *)types {
    NSMutableArray<NSPasteboardType> *out = [NSMutableArray array];
    for (id item in self.items) {
        NSArray<NSPasteboardType> *ts = [item types];
        if (ts) [out addObjectsFromArray:ts];
    }
    return out;
}
- (NSPasteboardType)availableTypeFromArray:(NSArray<NSPasteboardType> *)types {
    NSArray<NSPasteboardType> *cur = [self types];
    for (NSPasteboardType t in types) {
        if ([cur containsObject:t]) return t;
    }
    return nil;
}
- (NSString *)stringForType:(NSPasteboardType)type {
    id first = self.items.firstObject;
    if (!first) return nil;
    NSData *data = [first dataForType:type];
    if (!data) return nil;
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}
- (NSInteger)clearContents {
    self.clearCalls++;
    self.items = @[];
    return ++self.cc;
}
- (BOOL)setString:(NSString *)str forType:(NSPasteboardType)type {
    if (self.items.count == 0) {
        self.items = @[[[FakePBItem alloc] init]];
    }
    NSData *data = [str dataUsingEncoding:NSUTF8StringEncoding];
    return [self.items.firstObject setData:data forType:type];
}
- (BOOL)writeObjects:(NSArray *)objects {
    NSMutableArray *copied = [NSMutableArray arrayWithCapacity:objects.count];
    for (id obj in objects) {
        if ([obj isKindOfClass:[NSPasteboardItem class]]) {
            NSPasteboardItem *src = (NSPasteboardItem *)obj;
            FakePBItem *dst = [[FakePBItem alloc] init];
            for (NSPasteboardType t in src.types) {
                NSData *d = [src dataForType:t];
                if (d) [dst setData:d forType:t];
            }
            [copied addObject:dst];
        } else {
            [copied addObject:obj];
        }
    }
    self.items = copied;
    return YES;
}
@end

static FakePasteboard *g_fake_pb = nil;

@interface NSPasteboard (ClipPastebackTest)
+ (NSPasteboard *)testGeneralPasteboard;
@end
@implementation NSPasteboard (ClipPastebackTest)
+ (NSPasteboard *)testGeneralPasteboard {
    return (NSPasteboard *)g_fake_pb;
}
@end

#define SB_DESKTOP_SIBLING_CORE_TEST_EMBED
#include "desktop_sibling_core_test.c"

static void *g_test_panel_win = NULL;
static void *g_test_std_win = NULL;
static void *g_test_std_win2 = NULL;
static UiMacPanelYield g_test_yield_state = { 0 };
static bool g_force_targets_sibling = false;
static unsigned g_stub_paste_back_calls = 0;

void *blood_mac_nswindow(uint64_t host) { (void)host; return g_test_panel_win; }
uint64_t blood_mac_is_standard_window(void *nswindow) {
    return (nswindow != NULL && (nswindow == g_test_std_win || nswindow == g_test_std_win2)) ? 1u : 0u;
}
UiMacPanelYield blood_mac_panel_yield_state(uint64_t host) {
    return host == 11u ? g_test_yield_state : (UiMacPanelYield){ 0 };
}
bool ax_can_post_events(void) { return true; }
bool ax_is_password_manager_bundle(NSString *bid) { return g2_is_password_manager_app_id(bid); }
dispatch_queue_t ax_serial_queue(void) { return dispatch_get_main_queue(); }
bool ax_selection_matches(SwitchbladeDesktop *d, pid_t pid, uint64_t seq) {
    (void)d; (void)pid; (void)seq; return false;
}
PasteDispatch desktop_paste_verified(SwitchbladeDesktop *d, pid_t pid, uint64_t seq, NSString *answer) {
    (void)d; (void)pid; (void)seq; (void)answer; return PasteCancelled;
}
uint64_t switchblade_mac_ax_paste_back(uint64_t host, const uint8_t *buf, uint64_t len, uint64_t cursor_back) {
    (void)host; (void)buf; (void)len; (void)cursor_back;
    g_stub_paste_back_calls++;
    return 1uLL;
}
static bool test_desktop_targets_sibling(SwitchbladeDesktop *d) {
    return g_force_targets_sibling || desktop_targets_sibling(d);
}

#define generalPasteboard testGeneralPasteboard
#include "desktop_clip_mac.m"
#include "desktop_mac.m"
#define desktop_targets_sibling test_desktop_targets_sibling
#include "ai_commands_mac.m"
#undef desktop_targets_sibling

static FakePasteboard *fresh_board(NSString *initial_text) {
    FakePasteboard *pb = [[FakePasteboard alloc] init];
    if (initial_text) {
        assert([pb setString:initial_text forType:NSPasteboardTypeString]);
    }
    pb.itemsReads = 0;
    pb.clearCalls = 0;
    g_fake_pb = pb;
    return pb;
}

static bool board_has_type(FakePasteboard *pb, NSPasteboardType type) {
    return [[pb types] containsObject:type];
}

int main(void) {
    @autoreleasepool {
        SwitchbladeDesktop *d = (SwitchbladeDesktop *)calloc(1, sizeof(SwitchbladeDesktop));
        assert(d != NULL);
        d->host = 11u;
        atomic_store(&g_desktop, d);

        // 0. Genuinely empty pasteboard (@[]) restores back to empty.
        {
            FakePasteboard *pb = fresh_board(nil);
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok && cc == pb.changeCount);
            assert(pb.itemsReads == 1);
            assert(board_has_type(pb, @"org.nspasteboard.TransientType"));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 1);
            assert(pb.items.count == 0);
            assert([pb stringForType:NSPasteboardTypeString] == nil);
            assert(d->pb_last_change_count == pb.changeCount);
        }

        // 1. Readable pasteboard restores previous text and reads pasteboardItems only once.
        {
            FakePasteboard *pb = fresh_board(@"old");
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok && cc == pb.changeCount);
            assert(pb.itemsReads == 1);
            assert(board_has_type(pb, @"org.nspasteboard.TransientType"));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 1);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"old"]);
            assert(d->pb_last_change_count == pb.changeCount);
        }

        // 2. nil pasteboardItems (read error) latches skip_restore and must not clear on restore.
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok && cc == pb.changeCount);
            assert(pb.itemsReads == 1);
            assert(!board_has_type(pb, @"org.nspasteboard.TransientType"));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"a\nb"]);
        }

        // 3. nil pasteboardItems followed by a newer external copy preserves the newer copy.
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok);
            [pb clearContents];
            assert([pb setString:@"new" forType:NSPasteboardTypeString]);
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"new"]);
        }

        // 4. nil item.types (first or second read) latches skip_restore and does not clear.
        for (unsigned fail_read = 1; fail_read <= 2; fail_read++) {
            FakePasteboard *pb = fresh_board(@"old");
            FakePBItem *item = (FakePBItem *)pb.items.firstObject;
            item.failTypesOnRead = fail_read;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok);
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"a\nb"]);
        }

        // 5. nil dataForType: latches skip_restore and does not clear.
        {
            FakePasteboard *pb = fresh_board(@"old");
            FakePBItem *item = (FakePBItem *)pb.items.firstObject;
            item.failDataRead = true;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            });
            assert(ok);
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"a\nb"]);
        }

        // 6. nil pasteboardItems + failed write with restore_on_fail=true must not wipe "old".
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                (void)b;
                return false;
            });
            assert(!ok && cc == pb.changeCount);
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"old"]);
        }

        // 7. A failed nested write (restore_on_fail=false) reusing a skip_restore snapshot must
        //    not clear the earlier transaction's skip_restore latch.
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc1 = -1;
            bool ok1 = desktop_paste_tx_write(d, true, &cc1, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"first\nline" forType:NSPasteboardTypeString];
            });
            assert(ok1);
            NSInteger cc2 = -1;
            bool ok2 = desktop_paste_tx_write(d, false, &cc2, ^bool(NSPasteboard *b) {
                (void)b;
                return false;
            });
            assert(!ok2 && cc2 == -1);
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc1);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"first\nline"]);
        }

        // 8. A second succeeding write reusing a skip_restore snapshot keeps skip_restore latched.
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc1 = -1;
            assert(desktop_paste_tx_write(d, true, &cc1, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"first\nline" forType:NSPasteboardTypeString];
            }));
            NSInteger cc2 = -1;
            assert(desktop_paste_tx_write(d, true, &cc2, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"second\nline" forType:NSPasteboardTypeString];
            }));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc1);
            pasteboard_restore_if_unchanged(d, cc2);
            assert(pb.clearCalls - clears_before == 0);
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"second\nline"]);
        }

        // 9. Secret paste-back after nil pasteboardItems keeps all concealed/transient markers
        //    and does not clear on restore.
        {
            FakePasteboard *pb = fresh_board(@"old");
            pb.failNextItemsRead = true;
            NSInteger cc = -1;
            bool ok = desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                return desktop_write_secret_pb(b, @"secret-token");
            });
            assert(ok);
            assert(board_has_type(pb, @"org.nspasteboard.ConcealedType"));
            assert(board_has_type(pb, @"org.nspasteboard.TransientType"));
            assert(board_has_type(pb, @"org.nspasteboard.AutoGeneratedType"));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 0);
            assert(board_has_type(pb, @"org.nspasteboard.ConcealedType"));
            assert([[pb stringForType:NSPasteboardTypeString] isEqualToString:@"secret-token"]);
        }

        // 10. pasteboard_has_lazy_promises fails closed on nil items or nil item.types.
        {
            FakePasteboard *pb = fresh_board(nil);
            assert(!pasteboard_has_lazy_promises((NSPasteboard *)pb));
            pb.failNextItemsRead = true;
            assert(pasteboard_has_lazy_promises((NSPasteboard *)pb));

            pb = fresh_board(@"plain");
            assert(!pasteboard_has_lazy_promises((NSPasteboard *)pb));
            ((FakePBItem *)pb.items.firstObject).failTypesOnRead = 2;
            assert(pasteboard_has_lazy_promises((NSPasteboard *)pb));

            pb = fresh_board(nil);
            assert([pb setString:@"" forType:@"com.apple.pasteboard.promised-file-url"]);
            assert(pasteboard_has_lazy_promises((NSPasteboard *)pb));
        }

        // 11. Subsequent genuinely empty pasteboard resets skip_restore and clears back to empty.
        {
            FakePasteboard *pb = fresh_board(nil);
            NSInteger cc = -1;
            assert(desktop_paste_tx_write(d, true, &cc, ^bool(NSPasteboard *b) {
                [b clearContents];
                return [b setString:@"a\nb" forType:NSPasteboardTypeString];
            }));
            unsigned clears_before = pb.clearCalls;
            pasteboard_restore_if_unchanged(d, cc);
            assert(pb.clearCalls - clears_before == 1);
            assert(pb.items.count == 0);
        }

        // 12. Detached-sibling AX/paste targeting & panel key-reassert rules fail closed (#1188).
        run_desktop_sibling_core_tests();
        {
            pid_t fake_ext = (getpid() == 4242) ? 4243 : 4242;
            assert(pthread_mutex_init(&d->ax_mu, NULL) == 0);
            atomic_store(&d->visible, true);
            atomic_store(&d->last_external_pid, (int32_t)fake_ext);
            d->ax.seq = 7uLL;
            d->ax.pid = 0;
            d->ax.over_sibling = true;
            uint64_t seq = 0uLL;
            assert(desktop_resolve_paste_pid(d, true, &seq) == 0 && seq == 7uLL);
            pid_t out_pid = 99;
            bool out_vis = false;
            assert(!desktop_prepare_paste_target(d, &out_pid, &seq, &out_vis));
            assert(out_pid == 99);
            d->ax.over_sibling = false;
            assert(desktop_resolve_paste_pid(d, true, &seq) == fake_ext);
            // A blur-exempt standalone panel can regain focus without a new AX capture.
            d->ax.pid = fake_ext;
            d->ax.displaced = true;
            assert(desktop_resolve_paste_pid(d, true, &seq) == 0 && seq == 7uLL);
            assert(!desktop_prepare_paste_target(d, &out_pid, &seq, &out_vis));
            assert(out_pid == 99 && !out_vis);
            d->ax.displaced = false;
            assert(desktop_resolve_paste_pid(d, true, &seq) == fake_ext);

            // 13. ai_pin_target rejects desktop_targets_sibling / over_sibling and clears prior pin;
            //     detached sibling becoming key latches d->ax.displaced across A -> sibling -> A.
            NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
            bool has_live_front = front && front.processIdentifier > 0 &&
                                  front.processIdentifier != getpid() &&
                                  !g2_is_password_manager_app_id(front.bundleIdentifier);
            pid_t pin_ext = has_live_front ? front.processIdentifier : fake_ext;
            d->ax.seq = 12uLL;
            d->ax.pid = pin_ext;
            d->ax.status = 3u; // AxEmpty (non-selection path stays synchronous in ai_paste_back)
            d->ax.displaced = false;
            d->ax.over_sibling = false;
            strlcpy(d->ax.bundle, "com.apple.Safari", sizeof(d->ax.bundle));

            // Valid pin, then rejected (and cleared) when desktop_targets_sibling is true (visible & hidden).
            atomic_store(&d->visible, true);
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL && g_ai_pin_pid == pin_ext);
            g_force_targets_sibling = true;
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);
            atomic_store(&d->visible, false);
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);
            g_force_targets_sibling = false;

            // Valid pin, then rejected (and cleared) when over_sibling is set (visible & hidden).
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL && g_ai_pin_pid == pin_ext);
            d->ax.over_sibling = true;
            atomic_store(&d->visible, true);
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);
            atomic_store(&d->visible, false);
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);
            d->ax.over_sibling = false;

            // ai_paste_back also rejects when a sibling is currently targeted and consumes the pin.
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            g_stub_paste_back_calls = 0;
            g_force_targets_sibling = true;
            assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 0uLL);
            assert(g_ai_pin_pid == 0 && g_stub_paste_back_calls == 0);
            g_force_targets_sibling = false;

            // Sanity: if a real external app is frontmost, an undisplaced pin reaches paste-back.
            if (has_live_front) {
                assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
                assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 1uLL);
                assert(g_stub_paste_back_calls == 1);
                g_stub_paste_back_calls = 0;
            }

            // A -> sibling -> A via NSWindowDidBecomeKeyNotification latches d->ax.displaced.
            NSObject *panel_tok = [[NSObject alloc] init];
            NSObject *aux_tok = [[NSObject alloc] init];
            NSObject *sib_tok = [[NSObject alloc] init];
            g_test_panel_win = (__bridge void *)panel_tok;
            g_test_std_win = (__bridge void *)sib_tok;
            NSNotificationCenter *nc = [[NSNotificationCenter alloc] init];
            id sib_obs = desktop_observe_sibling_key(d, nc);
            assert(sib_obs != nil);
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:aux_tok];
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:panel_tok];
            assert(!d->ax.displaced);
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(d->ax.displaced);
            // Returning to A (sibling no longer key) must keep displaced latched and block paste/pin.
            g_test_std_win = NULL;
            assert(d->ax.displaced);
            assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 0uLL);
            assert(g_stub_paste_back_calls == 0);
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);

            // An over_sibling snapshot (pid == 0) stays undisplaced when a sibling becomes key.
            d->ax.pid = 0;
            d->ax.over_sibling = true;
            d->ax.displaced = false;
            g_test_std_win = (__bridge void *)sib_tok;
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(!d->ax.displaced);

            // 14. Transient sibling key promotion during panel orderOut:nil yield handoff.
            NSObject *sib_tok2 = [[NSObject alloc] init];
            g_test_std_win2 = (__bridge void *)sib_tok2;
            pid_t other_ext = 4242;
            while (other_ext == pin_ext || other_ext == getpid()) other_ext++;

            // 14a. Deferred inside ORDER_OUT; pin/paste fail closed while pending; confirmed once
            //      IN_FLIGHT + NSApp resigned + target frontmost; subsequent A -> sibling -> A latches.
            d->ax.seq = 20uLL;
            d->ax.pid = pin_ext;
            d->ax.status = 3u;
            d->ax.over_sibling = false;
            d->ax.displaced = false;
            d->ax.pending_yield = (SbMacPendingSiblingYield){ 0 };
            atomic_store(&d->visible, false);
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            g_test_yield_state = (UiMacPanelYield){ .token = 101uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(!d->ax.displaced && d->ax.pending_yield.token == 101uLL);
            // DISPATCHING and unconfirmed IN_FLIGHT block paste/pin and keep AX target state pending.
            g_test_yield_state.phase = UI_MAC_YIELD_DISPATCHING;
            SbMacYieldStatus ys = SB_MAC_YIELD_STATUS_CLEAR;
            assert(desktop_ax_target_state(d, pin_ext, 20uLL, NULL, &ys) && ys == SB_MAC_YIELD_STATUS_PENDING);
            assert(!desktop_paste_ctx_ok(d, 20uLL, true, pin_ext));
            assert(desktop_resolve_paste_pid(d, true, &seq) == 0 && seq == 20uLL);
            assert(desktop_resolve_paste_pid(d, false, &seq) == 0);
            assert(!desktop_prepare_paste_target(d, &out_pid, &seq, &out_vis));
            assert(desktop_resolve_pending_yield_with(d, pin_ext, pin_ext, false, false) == SB_MAC_YIELD_STATUS_PENDING);
            g_test_yield_state.phase = UI_MAC_YIELD_IN_FLIGHT;
            assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 0uLL && g_stub_paste_back_calls == 0);
            assert(switchblade_mac_ai_pin_target(d->host) == 0uLL && g_ai_pin_pid == 0);
            assert(!d->ax.displaced && d->ax.pending_yield.token == 101uLL);
            // Confirming handoff clears pending_yield without latching displaced.
            if (has_live_front) {
                desktop_note_external_app_active(d, pin_ext);
            } else {
                assert(desktop_resolve_pending_yield_with(d, pin_ext, pin_ext, false, false) == SB_MAC_YIELD_STATUS_CLEAR);
            }
            assert(!d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            assert(desktop_paste_ctx_ok(d, 20uLL, true, pin_ext));
            assert(desktop_resolve_paste_pid(d, true, &seq) == pin_ext);
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            if (has_live_front) {
                assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 1uLL);
                assert(g_stub_paste_back_calls == 1);
                g_stub_paste_back_calls = 0;
            }
            // Genuine sibling focus after confirmation (even while yield state is still IN_FLIGHT) latches.
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            assert(!desktop_paste_ctx_ok(d, 20uLL, true, pin_ext));

            // 14b. Failed yield (shell clears state to NONE) latches displaced immediately on
            //      reconcile/read and stays blocked even when target later becomes active.
            d->ax.seq = 21uLL;
            d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ 0 };
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            g_test_yield_state = (UiMacPanelYield){ .token = 102uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(!d->ax.displaced && d->ax.pending_yield.token == 102uLL);
            g_test_yield_state = (UiMacPanelYield){ 0 };
            desktop_reconcile_pending_yield(d);
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            assert(desktop_resolve_pending_yield_with(d, pin_ext, pin_ext, false, false) == SB_MAC_YIELD_STATUS_CLEAR);
            assert(d->ax.displaced);
            assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 0uLL && g_stub_paste_back_calls == 0);
            assert(!desktop_paste_ctx_ok(d, 21uLL, true, pin_ext));

            // 14c. Abandoned yield (deadline expired) latches displaced even without reconcile call.
            d->ax.seq = 22uLL;
            d->ax.displaced = false;
            assert(switchblade_mac_ai_pin_target(d->host) == 1uLL);
            g_test_yield_state = (UiMacPanelYield){ .token = 103uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            g_test_yield_state.phase = UI_MAC_YIELD_IN_FLIGHT;
            d->ax.pending_yield.deadline_ns = desktop_now_ns(d);
            assert(desktop_resolve_pending_yield_with(d, pin_ext, pin_ext, false, false) == SB_MAC_YIELD_STATUS_DISPLACED);
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            assert(switchblade_mac_ai_paste_back(d->host, (const uint8_t *)"hi", 2u) == 0uLL && g_stub_paste_back_calls == 0);

            // 14d. Wrong target PID, second sibling window, other app activating, and self
            //      reactivating all fail closed by latching displaced.
            d->ax.seq = 23uLL; d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ .token = 104uLL, .target_pid = (int32_t)other_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);

            d->ax.seq = 24uLL; d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ .token = 105uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok2];
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);

            d->ax.seq = 25uLL; d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ .token = 106uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            g_test_yield_state.phase = UI_MAC_YIELD_IN_FLIGHT;
            desktop_note_external_app_active(d, other_ext);
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);

            d->ax.seq = 26uLL; d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ .token = 107uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            g_test_yield_state.phase = UI_MAC_YIELD_IN_FLIGHT;
            desktop_note_self_app_active(d);
            assert(d->ax.displaced && d->ax.pending_yield.token == 0uLL);

            // 14e. App-resign observer confirms when target is frontmost and NSApp is inactive.
            d->ax.seq = 27uLL; d->ax.displaced = false;
            g_test_yield_state = (UiMacPanelYield){ .token = 108uLL, .target_pid = (int32_t)pin_ext, .phase = UI_MAC_YIELD_ORDER_OUT };
            [nc postNotificationName:NSWindowDidBecomeKeyNotification object:sib_tok];
            g_test_yield_state.phase = UI_MAC_YIELD_IN_FLIGHT;
            if (has_live_front) {
                desktop_note_app_resigned(d);
                assert(!d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            } else {
                assert(desktop_resolve_pending_yield_with(d, 0, pin_ext, false, false) == SB_MAC_YIELD_STATUS_CLEAR);
                assert(!d->ax.displaced && d->ax.pending_yield.token == 0uLL);
            }
            id resign_obs = desktop_observe_app_resign(d, nc);
            assert(resign_obs != nil);
            [nc removeObserver:resign_obs];

            g_test_yield_state = (UiMacPanelYield){ 0 };
            g_test_std_win2 = NULL;
            [nc removeObserver:sib_obs];
            g_test_panel_win = NULL;
            g_test_std_win = NULL;
            atomic_store(&d->visible, false);
            pthread_mutex_destroy(&d->ax_mu);
        }

        atomic_store(&g_desktop, NULL);
        free(d);
        printf("clip_pasteback_mac_test: ok\n");
    }
    return 0;
}
