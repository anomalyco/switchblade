// Exercise the real trust handoff and tap run loop using an inert Mach port.
// Never ask TCC, install a system tap or post a key.
#include "desktop_internal.h"
#include <assert.h>

static _Atomic bool granted;
static unsigned wakes;
static unsigned installs;
static CGEventType disable_reason;
static CGEventMask mask_seen;

static bool probe(void) {
    assert(!pthread_main_np());
    return atomic_load(&granted);
}

static void no_messages(CFMachPortRef port, void *msg, CFIndex size, void *info) {
    (void)port; (void)msg; (void)size; (void)info;
    abort();
}

static CFMachPortRef fake_tap(CGEventMask mask, CGEventTapCallBack callback) {
    assert(!pthread_main_np());
    assert(CFRunLoopGetCurrent() != CFRunLoopGetMain());
    mask_seen = mask;
    installs++;
    CFRunLoopPerformBlock(CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, ^{
        // Disabled notifications ignore both opaque arguments.
        callback((CGEventTapProxy)&installs, disable_reason, (CGEventRef)&mask_seen, NULL);
    });
    return CFMachPortCreate(NULL, no_messages, NULL, NULL);
}

#define AXIsProcessTrusted() probe()
#define AXIsProcessTrustedWithOptions(opts) ((void)(opts), abort())
#define CGRequestPostEventAccess() abort()
#define CGEventTapCreate(loc, pos, opt, mask, cb, ctx) fake_tap(mask, cb)
#define CGEventTapEnable(port, enabled) assert(!(enabled))
#define CGEventPost(loc, event) abort()
#define IsSecureEventInputEnabled() false
#define CGEventSourceKeyState(src, key) false
#include "ax_access_mac.m"
#include "summon_keys_mac.m"

_Atomic(SwitchbladeDesktop *) g_desktop;
_Atomic uint64_t g_active_host = 1;

bool switchblade_desktop_is_headless(void) { return false; }
uint64_t switchblade_desktop_live_host(uint64_t host) { return host; }
void switchblade_desktop_notify_host(uint64_t host, int32_t menu) { (void)host; (void)menu; abort(); }
void *blood_mac_nswindow(uint64_t host) { (void)host; return NULL; }
uint64_t blood_mac_set_shortcut_capture(uint64_t host, uint64_t enabled) { (void)host; return enabled; }
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)mods; (void)b;
    assert(a == SWITCHBLADE_TICK_AX_CHANGED);
    assert(pthread_main_np() && host == 1 && kind == SWITCHBLADE_EV_TICK);
    wakes++;
    return 1;
}
void switchblade_hyperkey_on_tap(bool live) { (void)live; }
bool switchblade_hyperkey_consuming(void) { return false; }
void switchblade_hyperkey_toggle_caps_lock(void) { abort(); }
void switchblade_hyperkey_shutdown(void) {}

static void refresh(bool value) {
    atomic_store(&granted, value);
    ax_access_on_key();
    // The serial queue posts its result to main before this fence.
    dispatch_sync(ax_access_queue(), ^{});
    __block bool done = false;
    dispatch_async(dispatch_get_main_queue(), ^{ done = true; });
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
    assert(done && switchblade_mac_ax_is_trusted() == value);
}

static void run_tap(CGEventType reason) {
    disable_reason = reason;
    atomic_store(&g_sk_running, true);
    pthread_t thread;
    assert(pthread_create(&thread, NULL, sk_thread_main, NULL) == 0);
    assert(pthread_join(thread, NULL) == 0);
    assert(!atomic_load(&g_sk_running) && !atomic_load(&g_sk_live));
    assert(!sk_needed());
}

int main(void) {
    @autoreleasepool {
        SwitchbladeDesktop desktop = { .host = 1 };
        atomic_store(&desktop.visible, true);
        atomic_store(&g_desktop, &desktop);
        atomic_store(&g_sk_hot_key, 49);
        refresh(false);
        refresh(true);
        refresh(true);
        assert(wakes == 1 && !atomic_load(&g_sk_running));
        refresh(false);
        assert(wakes == 2 && !sk_needed());
        refresh(true);
        assert(wakes == 3 && sk_needed());
        run_tap(kCGEventTapDisabledByTimeout);
        assert(installs == 1 && atomic_load(&g_sk_retry) != UINT64_MAX);
        assert(mask_seen == (CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp)));
        atomic_store(&g_sk_cmd_tab_on, true);
        assert(sk_event_mask(false) == (mask_seen | CGEventMaskBit(kCGEventFlagsChanged)));
        atomic_store(&g_sk_cmd_tab_on, false);
        atomic_store(&g_sk_retry, 0);
        atomic_store(&g_sk_hyper_requested, true);
        run_tap(kCGEventTapDisabledByUserInput);
        assert(installs == 2 && atomic_load(&g_sk_retry) == UINT64_MAX);
        assert(mask_seen & CGEventMaskBit(kCGEventFlagsChanged));
        assert(mask_seen & CGEventMaskBit(kCGEventLeftMouseDown));
        assert(!(mask_seen & CGEventMaskBit(kCGEventMouseMoved)));
        puts("Accessibility: simulated grant, revoke, wake and tap teardown passed");
    }
}
