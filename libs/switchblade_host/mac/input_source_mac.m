// macOS Text Input Sources (TIS) bridge for the opt-in preferred keyboard layout on summon (#430).
// Runs TIS calls on the main thread, guards headless and null hosts, and delegates session tracking
// (switch-once, restore-only-if-unchanged) to input_source_core.h.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include <string.h>

#include "desktop_internal.h"
#include "input_source_core.h"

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

static SbInputSourceSession g_is_session;
static TISInputSourceRef    g_is_prev_ref = NULL;

static void is_on_main(void (^block)(void)) {
    if ([NSThread isMainThread]) block();
    else dispatch_sync(dispatch_get_main_queue(), block);
}

static void is_clear_prev_ref(void) {
    if (g_is_prev_ref) {
        CFRelease(g_is_prev_ref);
        g_is_prev_ref = NULL;
    }
}

static bool is_prop_bool(TISInputSourceRef src, CFStringRef key) {
    if (!src) return false;
    CFTypeRef v = SB_TIS_GET_PROP(src, key);
    return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)v);
}

static bool is_copy_prop_utf8(TISInputSourceRef src, CFStringRef key, char *dst, size_t cap) {
    if (!dst || cap == 0u) return false;
    dst[0] = '\0';
    if (!src) return false;
    CFTypeRef v = SB_TIS_GET_PROP(src, key);
    if (!v || CFGetTypeID(v) != CFStringGetTypeID()) return false;
    return CFStringGetCString((CFStringRef)v, dst, (CFIndex)cap, kCFStringEncodingUTF8) && dst[0] != '\0';
}

// Enabled, user-selectable keyboard input sources (excludes non-selectable parent IME bundles,
// palettes, and disabled layouts). Caller releases the returned CFArrayRef.
static CFArrayRef is_copy_enabled_sources(void) {
    const void *keys[] = {
        kTISPropertyInputSourceCategory,
        kTISPropertyInputSourceIsSelectCapable,
        kTISPropertyInputSourceIsEnabled,
    };
    const void *vals[] = {
        kTISCategoryKeyboardInputSource,
        kCFBooleanTrue,
        kCFBooleanTrue,
    };
    CFDictionaryRef filter = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 3,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    if (!filter) return NULL;
    CFArrayRef list = SB_TIS_CREATE_LIST(filter, false);
    CFRelease(filter);
    return list;
}

// Caller releases the returned TISInputSourceRef.
static TISInputSourceRef is_copy_enabled_by_id(const char *want_id) {
    if (!want_id || want_id[0] == '\0') return NULL;
    CFArrayRef list = is_copy_enabled_sources();
    if (!list) return NULL;
    TISInputSourceRef found = NULL;
    CFIndex n = CFArrayGetCount(list);
    char id_buf[SB_INPUT_SOURCE_ID_MAX];
    for (CFIndex i = 0; i < n; i++) {
        TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
        if (!src) continue;
        if (is_copy_prop_utf8(src, kTISPropertyInputSourceID, id_buf, sizeof(id_buf)) &&
            strcmp(id_buf, want_id) == 0) {
            found = (TISInputSourceRef)CFRetain(src);
            break;
        }
    }
    CFRelease(list);
    return found;
}

// Caller releases the returned TISInputSourceRef.
static TISInputSourceRef is_copy_target(const char *pref) {
    if (sb_input_source_pref_is_keep(pref)) return NULL;
    if (sb_input_source_pref_is_latin(pref)) {
        TISInputSourceRef ascii = SB_TIS_COPY_ASCII();
        if (!ascii) return NULL;
        if (!is_prop_bool(ascii, kTISPropertyInputSourceIsEnabled) ||
            !is_prop_bool(ascii, kTISPropertyInputSourceIsSelectCapable)) {
            CFRelease(ascii);
            return NULL;
        }
        return ascii;
    }
    return is_copy_enabled_by_id(pref);
}

static uint64_t is_list_on_main(uint8_t *buf, uint64_t cap) {
    if (!buf || cap == 0uLL) return 0uLL;
    CFArrayRef list = is_copy_enabled_sources();
    if (!list) return 0uLL;
    size_t pos = 0u;
    size_t max_cap = (size_t)cap;
    CFIndex n = CFArrayGetCount(list);
    char id_buf[SB_INPUT_SOURCE_ID_MAX];
    char name_buf[512];
    for (CFIndex i = 0; i < n; i++) {
        TISInputSourceRef src = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
        if (!src) continue;
        if (!is_copy_prop_utf8(src, kTISPropertyInputSourceID, id_buf, sizeof(id_buf))) continue;
        if (!is_copy_prop_utf8(src, kTISPropertyLocalizedName, name_buf, sizeof(name_buf))) {
            memcpy(name_buf, id_buf, strlen(id_buf) + 1u);
        }
        pos = sb_input_source_append_tsv(buf, max_cap, pos, id_buf, name_buf);
    }
    CFRelease(list);
    return (uint64_t)pos;
}

static uint64_t is_apply_on_main(const char *pref) {
    if (sb_input_source_pref_is_keep(pref) || g_is_session.active) return 0uLL;
    if (SB_IS_SECURE_INPUT()) return 0uLL;
    TISInputSourceRef cur = SB_TIS_COPY_CURRENT();
    if (!cur) return 0uLL;
    char cur_id[SB_INPUT_SOURCE_ID_MAX];
    if (!is_copy_prop_utf8(cur, kTISPropertyInputSourceID, cur_id, sizeof(cur_id))) {
        CFRelease(cur);
        return 0uLL;
    }
    TISInputSourceRef target = is_copy_target(pref);
    if (!target) {
        CFRelease(cur);
        return 0uLL;
    }
    char target_id[SB_INPUT_SOURCE_ID_MAX];
    bool ok = false;
    if (is_copy_prop_utf8(target, kTISPropertyInputSourceID, target_id, sizeof(target_id)) &&
        sb_input_source_should_switch(&g_is_session, cur_id, target_id)) {
        bool selected = (SB_TIS_SELECT(target) == noErr);
        if (sb_input_source_record_switch(&g_is_session, cur_id, target_id, selected)) {
            is_clear_prev_ref();
            g_is_prev_ref = (TISInputSourceRef)CFRetain(cur);
            ok = true;
        }
    }
    CFRelease(target);
    CFRelease(cur);
    return ok ? 1uLL : 0uLL;
}

static uint64_t is_restore_on_main(void) {
    if (!g_is_session.active) {
        is_clear_prev_ref();
        return 0uLL;
    }
    TISInputSourceRef cur = SB_TIS_COPY_CURRENT();
    char cur_id[SB_INPUT_SOURCE_ID_MAX];
    bool has_cur = is_copy_prop_utf8(cur, kTISPropertyInputSourceID, cur_id, sizeof(cur_id));
    if (cur) CFRelease(cur);

    char prev_id[SB_INPUT_SOURCE_ID_MAX];
    bool want = sb_input_source_take_restore(&g_is_session, has_cur ? cur_id : NULL, prev_id);
    TISInputSourceRef saved = g_is_prev_ref;
    g_is_prev_ref = NULL;
    if (!want) {
        if (saved) CFRelease(saved);
        return 0uLL;
    }
    bool ok = false;
    if (!SB_IS_SECURE_INPUT()) {
        if (saved && is_prop_bool(saved, kTISPropertyInputSourceIsEnabled) &&
            is_prop_bool(saved, kTISPropertyInputSourceIsSelectCapable)) {
            ok = (SB_TIS_SELECT(saved) == noErr);
        } else {
            TISInputSourceRef fallback = is_copy_enabled_by_id(prev_id);
            if (fallback) {
                ok = (SB_TIS_SELECT(fallback) == noErr);
                CFRelease(fallback);
            }
        }
    }
    if (saved) CFRelease(saved);
    return ok ? 1uLL : 0uLL;
}

void switchblade_input_source_restore(void) {
    @autoreleasepool {
        is_on_main(^{ (void)is_restore_on_main(); });
    }
}

uint64_t switchblade_mac_input_sources_list(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (host == 0uLL || !buf || cap == 0uLL) return 0uLL;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0uLL;
    __block uint64_t written = 0uLL;
    @autoreleasepool {
        is_on_main(^{ written = is_list_on_main(buf, cap); });
    }
    return written;
}

uint64_t switchblade_mac_input_source_apply(uint64_t host, const uint8_t *pref, uint64_t pref_len) {
    if (host == 0uLL || !pref || pref_len == 0uLL) return 0uLL;
    if (!sb_input_source_id_valid(pref, (size_t)pref_len)) return 0uLL;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0uLL;
    char pref_buf[SB_INPUT_SOURCE_ID_MAX];
    if (!g2_copy_nul_bytes(pref_buf, sizeof(pref_buf), pref, pref_len)) return 0uLL;
    if (sb_input_source_pref_is_keep(pref_buf)) return 0uLL;
    const char *pref_ptr = pref_buf;
    __block uint64_t changed = 0uLL;
    @autoreleasepool {
        is_on_main(^{ changed = is_apply_on_main(pref_ptr); });
    }
    return changed;
}

uint64_t switchblade_mac_input_source_restore(uint64_t host) {
    if (host == 0uLL) return 0uLL;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0uLL;
    __block uint64_t restored = 0uLL;
    @autoreleasepool {
        is_on_main(^{ restored = is_restore_on_main(); });
    }
    return restored;
}
