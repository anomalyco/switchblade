// Standalone headless unit test for libs/switchblade_host/mac/input_source_mac.m (#430).
// Intercepts TIS calls via SB_TIS_* macros so the real desktop keyboard layout is never touched.
//
// Compile & run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework Carbon \
//     tests/input_source_mac_test.m -o /tmp/input_source_mac_test && /tmp/input_source_mac_test
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static NSMutableArray<NSDictionary *> *g_fake_sources = nil;
static NSDictionary *g_fake_current = nil;
static NSDictionary *g_fake_ascii = nil;
static OSStatus g_fake_select_status = noErr;
static bool g_fake_secure_input = false;
static unsigned g_fake_select_calls = 0;

static NSDictionary *make_src(NSString *sid, NSString *name, bool enabled, bool selectable) {
    return @{
        (__bridge NSString *)kTISPropertyInputSourceID: sid,
        (__bridge NSString *)kTISPropertyLocalizedName: name,
        (__bridge NSString *)kTISPropertyInputSourceIsEnabled: @(enabled),
        (__bridge NSString *)kTISPropertyInputSourceIsSelectCapable: @(selectable),
        (__bridge NSString *)kTISPropertyInputSourceCategory: (__bridge NSString *)kTISCategoryKeyboardInputSource,
    };
}

static TISInputSourceRef fake_copy_current(void) {
    return g_fake_current ? (TISInputSourceRef)CFRetain((__bridge CFTypeRef)g_fake_current) : NULL;
}

static TISInputSourceRef fake_copy_ascii(void) {
    return g_fake_ascii ? (TISInputSourceRef)CFRetain((__bridge CFTypeRef)g_fake_ascii) : NULL;
}

static CFArrayRef fake_create_list(CFDictionaryRef filter, Boolean include_all) {
    (void)filter;
    assert(!include_all);
    NSMutableArray *out = [NSMutableArray array];
    for (NSDictionary *d in g_fake_sources) {
        BOOL en = [d[(__bridge NSString *)kTISPropertyInputSourceIsEnabled] boolValue];
        BOOL sel = [d[(__bridge NSString *)kTISPropertyInputSourceIsSelectCapable] boolValue];
        if (en && sel) [out addObject:d];
    }
    return (CFArrayRef)CFBridgingRetain(out);
}

static void *fake_get_prop(TISInputSourceRef src, CFStringRef key) {
    if (!src || !key) return NULL;
    NSDictionary *d = (__bridge NSDictionary *)src;
    id val = d[(__bridge NSString *)key];
    return (__bridge void *)val;
}

static OSStatus fake_select(TISInputSourceRef src) {
    g_fake_select_calls++;
    if (g_fake_select_status != noErr) return g_fake_select_status;
    g_fake_current = (__bridge NSDictionary *)src;
    return noErr;
}

static Boolean fake_secure_input(void) {
    return g_fake_secure_input ? true : false;
}

#define SB_TIS_COPY_CURRENT fake_copy_current
#define SB_TIS_COPY_ASCII   fake_copy_ascii
#define SB_TIS_CREATE_LIST  fake_create_list
#define SB_TIS_GET_PROP     fake_get_prop
#define SB_TIS_SELECT       fake_select
#define SB_IS_SECURE_INPUT  fake_secure_input

#include "input_source_mac.m"

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;

static uint64_t apply_str(uint64_t host, const char *pref) {
    return switchblade_mac_input_source_apply(host, (const uint8_t *)pref, strlen(pref));
}

int main(void) {
    @autoreleasepool {
        NSDictionary *abc = make_src(@"com.apple.keylayout.ABC", @"ABC", true, true);
        NSDictionary *us = make_src(@"com.apple.keylayout.US", @"U.S.", true, true);
        NSDictionary *ru = make_src(@"com.apple.keylayout.Russian", @"Russian", true, true);
        NSDictionary *de = make_src(@"com.apple.keylayout.German", @"German", true, true);
        NSDictionary *off = make_src(@"com.apple.keylayout.Dvorak", @"Dvorak", false, true);
        g_fake_sources = [@[abc, us, ru, de, off] mutableCopy];
        g_fake_current = ru;
        g_fake_ascii = abc;

        SwitchbladeDesktop *d = (SwitchbladeDesktop *)calloc(1, sizeof(SwitchbladeDesktop));
        assert(d != NULL);
        d->host = 42u;
        d->headless = true;
        atomic_store(&g_desktop, d);

        // Null host, wrong host, and headless host are rejected without calling TISSelectInputSource.
        uint8_t buf[1024];
        assert(switchblade_mac_input_sources_list(0, buf, sizeof(buf)) == 0);
        assert(switchblade_mac_input_sources_list(42, buf, sizeof(buf)) == 0);
        assert(apply_str(42, "latin") == 0);
        assert(switchblade_mac_input_source_restore(42) == 0);
        assert(g_fake_select_calls == 0);

        d->headless = false;
        assert(switchblade_mac_input_sources_list(99, buf, sizeof(buf)) == 0);
        assert(apply_str(0, "latin") == 0);
        assert(apply_str(99, "latin") == 0);

        // List returns enabled selectable sources only.
        uint64_t n = switchblade_mac_input_sources_list(42, buf, sizeof(buf));
        NSString *tsv = [[NSString alloc] initWithBytes:buf length:(NSUInteger)n encoding:NSUTF8StringEncoding];
        assert([tsv containsString:@"com.apple.keylayout.ABC\tABC\n"]);
        assert([tsv containsString:@"com.apple.keylayout.Russian\tRussian\n"]);
        assert(![tsv containsString:@"Dvorak"]);

        // keep is a no-op; latin switches Russian -> ABC and restores Russian.
        assert(apply_str(42, "keep") == 0 && g_fake_select_calls == 0);
        assert(apply_str(42, "latin") == 1 && g_fake_current == abc);
        assert(apply_str(42, "com.apple.keylayout.US") == 0 && g_fake_current == abc);
        assert(switchblade_mac_input_source_restore(42) == 1 && g_fake_current == ru);
        assert(switchblade_mac_input_source_restore(42) == 0);

        // Specific enabled source switches; manual change to German is preserved on restore.
        assert(apply_str(42, "com.apple.keylayout.US") == 1 && g_fake_current == us);
        g_fake_current = de;
        assert(switchblade_mac_input_source_restore(42) == 0 && g_fake_current == de);

        // Disabled or missing source leaves current untouched.
        g_fake_current = ru;
        unsigned before = g_fake_select_calls;
        assert(apply_str(42, "com.apple.keylayout.Dvorak") == 0);
        assert(apply_str(42, "com.apple.keylayout.Missing") == 0);
        assert(g_fake_select_calls == before && g_fake_current == ru);

        // Disabled ASCII-capable source is rejected.
        g_fake_ascii = off;
        assert(apply_str(42, "latin") == 0 && g_fake_current == ru);
        g_fake_ascii = abc;

        // Selection failure does not arm restore.
        g_fake_select_status = paramErr;
        assert(apply_str(42, "latin") == 0 && g_fake_current == ru);
        g_fake_select_status = noErr;
        assert(switchblade_mac_input_source_restore(42) == 0);

        // Secure Event Input skips switching.
        g_fake_secure_input = true;
        before = g_fake_select_calls;
        assert(apply_str(42, "latin") == 0 && g_fake_select_calls == before);
        g_fake_secure_input = false;

        // Internal restore hook (used by on_set_visible(0) and detach_panel) restores cleanly.
        assert(apply_str(42, "latin") == 1 && g_fake_current == abc);
        switchblade_input_source_restore();
        assert(g_fake_current == ru);

        atomic_store(&g_desktop, NULL);
        free(d);
        printf("input_source_mac_test: ok\n");
    }
    return 0;
}
