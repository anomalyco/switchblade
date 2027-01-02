// macOS Switch Window Accessibility scan ordering and batched attribute helpers
// (libs/switchblade_host/mac/window_ax_scan.h). Pure ordering and filtering helpers stay
// separate from CoreFoundation/AX calls so tests/window_actions_mac_test.m can verify them
// without touching real windows or issuing Accessibility IPC.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SB_WIN_AX_TIMEOUT_S 0.025f

typedef struct {
    int32_t  pid;
    uint32_t on_screen_count;
    uint64_t app_mru;
    bool     is_frontmost;
} SbWinAxScanKey;

// Deterministic AX scan order: apps with zero on-screen windows go first (most recent app_mru,
// then pid ascending) so hidden, minimized, and other-Space apps are discovered before the scan
// deadline is spent enriching titles of already-listed on-screen apps. On-screen apps follow,
// frontmost first, then app_mru descending, then pid ascending.
static inline int sb_win_ax_scan_compare(const SbWinAxScanKey *a, const SbWinAxScanKey *b) {
    bool a_off = (a->on_screen_count == 0u);
    bool b_off = (b->on_screen_count == 0u);
    if (a_off != b_off) return a_off ? -1 : 1;
    if (!a_off && a->is_frontmost != b->is_frontmost) return a->is_frontmost ? -1 : 1;
    if (a->app_mru != b->app_mru) return a->app_mru > b->app_mru ? -1 : 1;
    if (a->pid != b->pid) return a->pid < b->pid ? -1 : 1;
    return 0;
}

static inline int sb_win_ax_scan_qsort_cmp(const void *lhs, const void *rhs) {
    return sb_win_ax_scan_compare((const SbWinAxScanKey *)lhs, (const SbWinAxScanKey *)rhs);
}

static inline void sb_win_ax_scan_sort(SbWinAxScanKey *keys, size_t n) {
    if (!keys || n < 2u) return;
    qsort(keys, n, sizeof(*keys), sb_win_ax_scan_qsort_cmp);
}

// True when the AX pass should query kAXFocusedWindowAttribute / kAXMainWindowAttribute for `pid`.
// `is_app_focused` only breaks ties among sibling windows of the same PID, so 0- and 1-window apps
// skip the extra IPC. `front_pid` is already queried once before the AX pass, and an app that just
// timed out is skipped so it cannot burn another timeout slice.
static inline bool sb_win_needs_focused_wid(int32_t pid, int32_t front_pid,
                                            uint32_t listed_win_count, bool app_timed_out) {
    if (pid <= 0 || app_timed_out || listed_win_count < 2u) return false;
    if (front_pid > 0 && pid == front_pid) return false;
    return true;
}

// True when an AX window's role and subrole qualify for the switcher list. Empty or NULL values
// (missing or unsupported attributes) are accepted, matching single-attribute reads.
static inline bool sb_win_ax_role_is_listed(const char *role, const char *subrole) {
    if (role && role[0] != '\0' && strcmp(role, "AXWindow") != 0) return false;
    if (subrole && subrole[0] != '\0'
        && strcmp(subrole, "AXStandardWindow") != 0
        && strcmp(subrole, "AXDialog") != 0) {
        return false;
    }
    return true;
}

#ifdef SB_WIN_AX_SCAN_MAC_IMPL
#import <ApplicationServices/ApplicationServices.h>
#import <Foundation/Foundation.h>
#include <time.h>

static inline bool sb_win_ax_batch_timed_out(NSArray *values) {
    for (id item in values) {
        CFTypeRef v = (__bridge CFTypeRef)item;
        AXError error = kAXErrorSuccess;
        if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType(v) == kAXValueAXErrorType
            && AXValueGetValue(v, kAXValueAXErrorType, &error) && error == kAXErrorCannotComplete) return true;
    }
    return false;
}

// AXWindows can be scoped to the active Space even when AXFocusedWindow or
// AXMainWindow still identifies the app's window on another Space. Read all
// three in one round trip. Neither extra reference is evidence of visibility.
static inline NSArray *sb_win_ax_candidates(NSArray *values, id __autoreleasing *focused,
                                            id __autoreleasing *mainWindow, NSUInteger *listedCount) {
    *focused = nil;
    *mainWindow = nil;
    *listedCount = 0;
    if (values.count != 3) return nil;
    NSArray *windows = [values[0] isKindOfClass:NSArray.class] ? values[0] : nil;
    *listedCount = windows.count;
    NSMutableArray *result = nil;
    for (NSUInteger i = 1; i <= 2; i++) {
        id w = values[i];
        if (CFGetTypeID((__bridge CFTypeRef)w) != AXUIElementGetTypeID()) continue;
        if (i == 1) *focused = w;
        else *mainWindow = w;
        if ([(result ?: windows) containsObject:w]) continue;
        if (!result) result = [windows mutableCopy] ?: [NSMutableArray array];
        [result addObject:w];
    }
    return result ?: windows;
}

static inline NSArray *sb_win_mac_app_windows(AXUIElementRef app, id __autoreleasing *focused,
                                             id __autoreleasing *mainWindow, NSUInteger *listedCount,
                                             bool *timed_out, bool *single_read, uint64_t deadline) {
    *focused = nil;
    *mainWindow = nil;
    *listedCount = 0;
    *timed_out = false;
    *single_read = false;
    static NSArray *attrs;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        attrs = @[(__bridge id)kAXWindowsAttribute, (__bridge id)kAXFocusedWindowAttribute,
                  (__bridge id)kAXMainWindowAttribute];
    });
    CFArrayRef batch = NULL;
    AXError err = AXUIElementCopyMultipleAttributeValues(app, (__bridge CFArrayRef)attrs, 0, &batch);
    NSArray *values = CFBridgingRelease(batch);
    if (err == kAXErrorCannotComplete) { *timed_out = true; return nil; }
    if (err == kAXErrorSuccess && values.count == 3) {
        if (sb_win_ax_batch_timed_out(values)) { *timed_out = true; return nil; }
        return sb_win_ax_candidates(values, focused, mainWindow, listedCount);
    }
    // Preserve compatibility with apps that only implement single reads.
    if (err != kAXErrorNotImplemented && err != kAXErrorAttributeUnsupported
        && err != kAXErrorSuccess) return nil;
    if (deadline && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) >= deadline) return nil;
    *single_read = true;
    CFTypeRef single = NULL;
    err = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &single);
    id result = CFBridgingRelease(single);
    *timed_out = err == kAXErrorCannotComplete;
    if (err != kAXErrorSuccess || ![result isKindOfClass:NSArray.class]) return nil;
    *listedCount = [result count];
    return result;
}

enum {
    SB_WIN_AX_ATTR_ROLE      = 0,
    SB_WIN_AX_ATTR_SUBROLE   = 1,
    SB_WIN_AX_ATTR_TITLE     = 2,
    SB_WIN_AX_ATTR_MINIMIZED = 3,
    SB_WIN_AX_ATTR_FULLSCREEN = 4,
    SB_WIN_AX_ATTR_SIZE      = 5,
    SB_WIN_AX_ATTR_COUNT     = 6,
};

static inline CFArrayRef sb_win_mac_ax_window_attr_names(void) {
    static CFArrayRef attrs = NULL;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const void *names[SB_WIN_AX_ATTR_COUNT] = {
            kAXRoleAttribute,
            kAXSubroleAttribute,
            kAXTitleAttribute,
            kAXMinimizedAttribute,
            CFSTR("AXFullScreen"),
            kAXSizeAttribute,
        };
        attrs = CFArrayCreate(kCFAllocatorDefault, names, SB_WIN_AX_ATTR_COUNT,
                              &kCFTypeArrayCallBacks);
    });
    return attrs;
}

// Extract a string from an AXUIElementCopyMultipleAttributeValues result array. Unavailable
// attributes arrive as AXValueRef (kAXValueAXErrorType) or kCFNull and decode to nil.
static inline NSString *sb_win_mac_ax_value_string(CFArrayRef values, CFIndex idx) {
    if (!values || idx < 0 || idx >= CFArrayGetCount(values)) return nil;
    CFTypeRef v = CFArrayGetValueAtIndex(values, idx);
    if (!v || CFGetTypeID(v) != CFStringGetTypeID()) return nil;
    return [(__bridge NSString *)v copy];
}

static inline bool sb_win_mac_ax_value_bool(CFArrayRef values, CFIndex idx) {
    if (!values || idx < 0 || idx >= CFArrayGetCount(values)) return false;
    CFTypeRef v = CFArrayGetValueAtIndex(values, idx);
    if (!v || CFGetTypeID(v) != CFBooleanGetTypeID()) return false;
    return CFBooleanGetValue((CFBooleanRef)v) != false;
}

// Decode [role, subrole, title, minimized, fullscreen, size] returned by
// AXUIElementCopyMultipleAttributeValues(..., 0, &values). Returns true when the window is listed.
static inline bool sb_win_mac_decode_ax_window_attrs(CFArrayRef values,
                                                     NSString * __autoreleasing *out_title,
                                                     bool *out_minimized) {
    if (out_title) *out_title = @"";
    if (out_minimized) *out_minimized = false;
    if (!values || CFArrayGetCount(values) <= SB_WIN_AX_ATTR_MINIMIZED) return false;
    NSString *role = sb_win_mac_ax_value_string(values, SB_WIN_AX_ATTR_ROLE);
    NSString *sub = sb_win_mac_ax_value_string(values, SB_WIN_AX_ATTR_SUBROLE);
    if (!sb_win_ax_role_is_listed(role.UTF8String, sub.UTF8String)) return false;
    if (out_title) *out_title = sb_win_mac_ax_value_string(values, SB_WIN_AX_ATTR_TITLE) ?: @"";
    if (out_minimized) *out_minimized = sb_win_mac_ax_value_bool(values, SB_WIN_AX_ATTR_MINIMIZED);
    return true;
}

// Some apps also expose untitled standard windows for background helpers.
// Require an explicit window role and a focused, main or fullscreen window.
static inline bool sb_win_ax_identified_window(CFArrayRef values, bool focused_or_main) {
    NSString *role = sb_win_mac_ax_value_string(values, SB_WIN_AX_ATTR_ROLE);
    if (![role isEqualToString:@"AXWindow"]) return false;
    NSString *sub = sb_win_mac_ax_value_string(values, SB_WIN_AX_ATTR_SUBROLE);
    if (![sub isEqualToString:@"AXStandardWindow"]) return false;
    if (CFArrayGetCount(values) > SB_WIN_AX_ATTR_SIZE) {
        CFTypeRef v = CFArrayGetValueAtIndex(values, SB_WIN_AX_ATTR_SIZE);
        CGSize size;
        if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType(v) == kAXValueCGSizeType
            && AXValueGetValue(v, kAXValueCGSizeType, &size)
            && (size.width < 48.0 || size.height < 36.0)) return false;
    }
    return focused_or_main || sb_win_mac_ax_value_bool(values, SB_WIN_AX_ATTR_FULLSCREEN);
}

// Fetch window attributes in one AX IPC after setting the per-element messaging
// timeout on `w` (HIServices does not inherit timeouts from the parent app element). Returns true
// when `w` is a listed window; sets `*out_timed_out` on kAXErrorCannotComplete.
static inline bool sb_win_mac_read_ax_window(AXUIElementRef w, bool focused_or_main, bool *identified,
                                                   NSString * __autoreleasing *out_title,
                                                   bool *out_minimized,
                                                   bool *out_timed_out) {
    if (out_title) *out_title = @"";
    if (out_minimized) *out_minimized = false;
    if (out_timed_out) *out_timed_out = false;
    if (identified) *identified = false;
    if (!w || CFGetTypeID(w) != AXUIElementGetTypeID()) return false;
    CFArrayRef names = sb_win_mac_ax_window_attr_names();
    if (!names) return false;
    AXUIElementSetMessagingTimeout(w, SB_WIN_AX_TIMEOUT_S);
    CFArrayRef values = NULL;
    AXError err = AXUIElementCopyMultipleAttributeValues(w, names, 0, &values);
    if (err != kAXErrorSuccess || !values) {
        if (values) CFRelease(values);
        if (out_timed_out && err == kAXErrorCannotComplete) *out_timed_out = true;
        return false;
    }
    if (sb_win_ax_batch_timed_out((__bridge NSArray *)values)) {
        if (out_timed_out) *out_timed_out = true;
        CFRelease(values);
        return false;
    }
    bool listed = sb_win_mac_decode_ax_window_attrs(values, out_title, out_minimized);
    if (listed && identified) *identified = sb_win_ax_identified_window(values, focused_or_main);
    CFRelease(values);
    return listed;
}

static inline bool sb_win_mac_copy_ax_window_attrs(AXUIElementRef w, NSString * __autoreleasing *title,
                                                    bool *minimized, bool *timed_out) {
    return sb_win_mac_read_ax_window(w, false, NULL, title, minimized, timed_out);
}
#endif
