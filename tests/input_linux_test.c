// Standalone tests for Linux pointer-leave hover clearing (Wayland + X11) and
// X11 global hotkey auto-repeat suppression in shell_linux_display.c (no display required):
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac -Ilibs/ui/.build/linux \
//     tests/input_linux_test.c libs/gui2/linux/shell_linux_xkb.c \
//     libs/ui/.build/linux/xdg-shell.o \
//     $(pkg-config --cflags --libs xkbcommon xcb wayland-client) -lm \
//     -o .build/input_linux_test && .build/input_linux_test
#define _GNU_SOURCE
#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shell_linux_display.c"

// Minimal GPU and monitor stubs required by shell_linux_display.c.
struct Gui2LinuxGpu { int dummy; };
static struct Gui2LinuxGpu g_fake_gpu;
Gui2LinuxGpu *gui2_linux_gpu_create(const Gui2LinuxSurfaceDesc *sd, uint32_t w, uint32_t h, float sc, bool light) {
    (void)sd; (void)w; (void)h; (void)sc; (void)light;
    return &g_fake_gpu;
}
bool gui2_linux_gpu_rebind_surface(Gui2LinuxGpu *g, const Gui2LinuxSurfaceDesc *sd, uint32_t w, uint32_t h, float sc) {
    (void)g; (void)sd; (void)w; (void)h; (void)sc;
    return true;
}
void gui2_linux_gpu_release_hidden(Gui2LinuxGpu *g) { (void)g; }
void gui2_linux_gpu_resize(Gui2LinuxGpu *g, uint32_t w, uint32_t h, float sc) {
    (void)g; (void)w; (void)h; (void)sc;
}
uint32_t os_lin_x11_monitors(xcb_connection_t *c, xcb_window_t root, OsLinMonitor *out, uint32_t cap) {
    (void)c; (void)root; (void)out; (void)cap;
    return 0u;
}
uint8_t os_lin_x11_randr_select_screen_change(xcb_connection_t *c, xcb_window_t root) {
    (void)c; (void)root;
    return 0u;
}
void os_lin_x11_pick_panel_pos(const OsLinMonitor *mons, uint32_t nmon, int32_t rw, int32_t rh,
                               bool has_ptr, int32_t px, int32_t py, bool has_act, int32_t ax, int32_t ay,
                               uint16_t pw, uint16_t ph, int16_t *ox, int16_t *oy) {
    (void)mons; (void)nmon; (void)rw; (void)rh; (void)has_ptr; (void)px; (void)py;
    (void)has_act; (void)ax; (void)ay; (void)pw; (void)ph;
    if (ox) *ox = 0;
    if (oy) *oy = 0;
}

// Fake XCB event queue and no-op transport overrides.
static xcb_generic_event_t *g_xcb_q[128];
static size_t               g_xcb_head = 0u;
static size_t               g_xcb_tail = 0u;

xcb_generic_event_t *xcb_poll_for_event(xcb_connection_t *c) {
    (void)c;
    if (g_xcb_head == g_xcb_tail) return NULL;
    return g_xcb_q[g_xcb_head++];
}
xcb_void_cookie_t xcb_unmap_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; (void)w;
    return (xcb_void_cookie_t){ 0 };
}
int xcb_flush(xcb_connection_t *c) { (void)c; return 1; }
void xcb_disconnect(xcb_connection_t *c) { (void)c; }

static void q_reset(void) {
    while (g_xcb_head < g_xcb_tail) free(g_xcb_q[g_xcb_head++]);
    g_xcb_head = 0u;
    g_xcb_tail = 0u;
}

static void q_push(const void *ev, size_t sz) {
    assert(g_xcb_tail < sizeof(g_xcb_q) / sizeof(g_xcb_q[0]));
    xcb_generic_event_t *copy = (xcb_generic_event_t *)calloc(1, sz < sizeof(*copy) ? sizeof(*copy) : sz);
    assert(copy);
    memcpy(copy, ev, sz);
    g_xcb_q[g_xcb_tail++] = copy;
}

static HostEvent g_evs[128];
static size_t    g_nev = 0u;

void sb_sh_push_ev(LinuxShell *s, HostEvent ev) {
    (void)s;
    assert(g_nev < sizeof(g_evs) / sizeof(g_evs[0]));
    g_evs[g_nev++] = ev;
}

static bool fake_grab(void *ctx, uint8_t kc, uint16_t mods) {
    (void)ctx; (void)kc; (void)mods;
    return true;
}
static void fake_ungrab(void *ctx, uint8_t kc, uint16_t mods) {
    (void)ctx; (void)kc; (void)mods;
}

static void test_wayland_pointer_leave(void) {
    static int surf_tag = 0;
    static int backdrop_tag = 0;
    struct wl_surface *panel = (struct wl_surface *)&surf_tag;
    struct wl_surface *backdrop = (struct wl_surface *)&backdrop_tag;

    LinuxShell s;
    memset(&s, 0, sizeof(s));
    s.kind = GUI2_LINUX_SURFACE_WAYLAND;
    s.visible = true;
    s.ui_scale = 1.0f;
    s.wl_surf = panel;
    s.wl_backdrops[0].surf = backdrop;
    g_nev = 0u;

    // Enter panel, then leave: emits off-panel move (-16, -16) matching macOS/Windows.
    ptr_l.enter(&s, NULL, 1u, panel, wl_fixed_from_int(100), wl_fixed_from_int(120));
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == 1600 && g_evs[0].b == 1920);
    g_nev = 0u;

    ptr_l.leave(&s, NULL, 2u, panel);
    assert(s.wl_ptr_surf == NULL);
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == -16 && g_evs[0].b == -16);
    g_nev = 0u;

    // Leaving a backdrop or NULL surface must not emit an off-panel move.
    ptr_l.enter(&s, NULL, 3u, backdrop, wl_fixed_from_int(10), wl_fixed_from_int(10));
    ptr_l.leave(&s, NULL, 4u, backdrop);
    ptr_l.leave(&s, NULL, 5u, NULL);
    assert(g_nev == 0u);

    // Re-entering restores pointer coordinates; normal drag past the edge keeps tracking
    // until button release, then the post-release leave clears hover.
    ptr_l.enter(&s, NULL, 6u, panel, wl_fixed_from_int(50), wl_fixed_from_int(60));
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == 800 && g_evs[0].b == 960);
    g_nev = 0u;

    ptr_l.button(&s, NULL, 7u, 10u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    ptr_l.motion(&s, NULL, 20u, wl_fixed_from_int(900), wl_fixed_from_int(120));
    ptr_l.button(&s, NULL, 8u, 30u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    ptr_l.leave(&s, NULL, 9u, panel);
    assert(g_nev == 4u);
    assert(g_evs[0].kind == GUI2_EV_DOWN);
    assert(g_evs[1].kind == GUI2_EV_MOVE && g_evs[1].a == 900 * 16 && g_evs[1].b == 120 * 16);
    assert(g_evs[2].kind == GUI2_EV_UP);
    assert(g_evs[3].kind == GUI2_EV_MOVE && g_evs[3].a == -16 && g_evs[3].b == -16);
    g_nev = 0u;

    // A leave delivered while button 1 is still down does not yank an active drag to (-1, -1),
    // and clears wl_ptr_down so a subsequent enter/leave clears hover normally.
    ptr_l.enter(&s, NULL, 10u, panel, wl_fixed_from_int(40), wl_fixed_from_int(40));
    ptr_l.button(&s, NULL, 11u, 40u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    g_nev = 0u;
    ptr_l.leave(&s, NULL, 12u, panel);
    assert(g_nev == 0u && !s.wl_ptr_down);

    ptr_l.enter(&s, NULL, 13u, panel, wl_fixed_from_int(40), wl_fixed_from_int(40));
    g_nev = 0u;
    ptr_l.leave(&s, NULL, 14u, panel);
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == -16 && g_evs[0].b == -16);

    // Destroying the Wayland surface extensions also clears wl_ptr_down.
    s.wl_backdrops[0].surf = NULL;
    s.wl_ptr_down = true;
    sb_sh_wl_destroy_surface_exts(&s);
    assert(!s.wl_ptr_down);
}

static void init_xcb_shell(LinuxShell *s, SbHotkeyMgr *mgr, bool detectable) {
    static int fake_conn_tag = 0;
    memset(s, 0, sizeof(*s));
    memset(mgr, 0, sizeof(*mgr));
    s->kind = GUI2_LINUX_SURFACE_XCB;
    s->visible = true;
    s->scale = 1.0f;
    s->xcb_conn = (xcb_connection_t *)&fake_conn_tag;
    s->xcb_root = 0x100u;
    s->xcb_win = 0x200u;
    s->xcb_rep.detectable = detectable;
    s->xcb_hk_rep.detectable = detectable;
    s->hk = mgr;
    s->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    assert(s->xkb_ctx);
    struct xkb_rule_names rn = { .rules = "evdev", .model = "pc105", .layout = "us" };
    s->xkb_map = xkb_keymap_new_from_names(s->xkb_ctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS);
    assert(s->xkb_map);
    s->xkb_st = xkb_state_new(s->xkb_map);
    assert(s->xkb_st);
    q_reset();
    g_nev = 0u;
}

static void push_leave(xcb_window_t win, uint8_t detail, uint8_t mode, uint16_t state) {
    xcb_leave_notify_event_t ln = {
        .response_type = XCB_LEAVE_NOTIFY,
        .detail = detail,
        .event = win,
        .state = state,
        .mode = mode,
    };
    q_push(&ln, sizeof(ln));
}

static void push_key(uint8_t type, xcb_window_t win, uint8_t kc, uint16_t state, xcb_timestamp_t t) {
    xcb_key_press_event_t ke = {
        .response_type = type,
        .detail = kc,
        .time = t,
        .event = win,
        .state = state,
    };
    q_push(&ke, sizeof(ke));
}

static void test_x11_pointer_leave(void) {
    assert((SB_SH_XCB_WIN_EVENT_MASK & XCB_EVENT_MASK_LEAVE_WINDOW) != 0u);

    LinuxShell s;
    SbHotkeyMgr mgr;
    init_xcb_shell(&s, &mgr, true);

    // Normal leave clears hover.
    push_leave(s.xcb_win, XCB_NOTIFY_DETAIL_ANCESTOR, XCB_NOTIFY_MODE_NORMAL, 0u);
    sb_sh_display_pump(&s);
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == -16 && g_evs[0].b == -16);
    g_nev = 0u;

    // Other window, inferior child, and transient grab leaves are ignored.
    push_leave(s.xcb_root, XCB_NOTIFY_DETAIL_ANCESTOR, XCB_NOTIFY_MODE_NORMAL, 0u);
    push_leave(s.xcb_win, XCB_NOTIFY_DETAIL_INFERIOR, XCB_NOTIFY_MODE_NORMAL, 0u);
    push_leave(s.xcb_win, XCB_NOTIFY_DETAIL_ANCESTOR, XCB_NOTIFY_MODE_GRAB, 0u);
    sb_sh_display_pump(&s);
    assert(g_nev == 0u);

    // Dragging with button 1 held ignores LeaveNotify and keeps motion coordinates;
    // releasing outside delivers UP followed by NotifyUngrab -> off-panel MOVE.
    push_leave(s.xcb_win, XCB_NOTIFY_DETAIL_ANCESTOR, XCB_NOTIFY_MODE_NORMAL, XCB_BUTTON_MASK_1);
    xcb_motion_notify_event_t mn = {
        .response_type = XCB_MOTION_NOTIFY, .event = s.xcb_win,
        .event_x = 900, .event_y = 200, .state = XCB_BUTTON_MASK_1,
    };
    q_push(&mn, sizeof(mn));
    xcb_button_release_event_t br = {
        .response_type = XCB_BUTTON_RELEASE, .detail = 1, .event = s.xcb_win,
        .event_x = 900, .event_y = 200, .state = XCB_BUTTON_MASK_1,
    };
    q_push(&br, sizeof(br));
    push_leave(s.xcb_win, XCB_NOTIFY_DETAIL_ANCESTOR, XCB_NOTIFY_MODE_UNGRAB, 0u);
    sb_sh_display_pump(&s);
    assert(g_nev == 3u);
    assert(g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == 900 * 16 && g_evs[0].b == 200 * 16);
    assert(g_evs[1].kind == GUI2_EV_UP);
    assert(g_evs[2].kind == GUI2_EV_MOVE && g_evs[2].a == -16 && g_evs[2].b == -16);
    g_nev = 0u;

    // Returning inside sends normal pointer coordinates again.
    mn.event_x = 80; mn.event_y = 90; mn.state = 0u;
    q_push(&mn, sizeof(mn));
    sb_sh_display_pump(&s);
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_MOVE && g_evs[0].a == 80 * 16 && g_evs[0].b == 90 * 16);

    sb_sh_display_cleanup(&s);
}

static size_t count_hotkeys(int32_t id) {
    size_t n = 0u;
    for (size_t i = 0u; i < g_nev; i++) {
        if (g_evs[i].kind == GUI2_EV_HOTKEY && (id == 0 || g_evs[i].a == id)) n++;
    }
    return n;
}

static void test_x11_hotkey_repeat_detectable(void) {
    LinuxShell s;
    SbHotkeyMgr mgr;
    init_xcb_shell(&s, &mgr, true);
    SbHkX11Ops ops = { .grab = fake_grab, .ungrab = fake_ungrab };
    // Alt+Space (mac kc 49) -> id 1; Ctrl+Alt+D (mac kc 2) -> id 100.
    assert(sb_hk_x11_register(&mgr, &ops, s.xkb_map, 1, 49, UI_MOD_OPT));
    assert(sb_hk_x11_register(&mgr, &ops, s.xkb_map, 100, 2, UI_MOD_CMD | UI_MOD_OPT));

    const uint8_t kc_space = (uint8_t)(KEY_SPACE + 8u);
    const uint8_t kc_d = (uint8_t)(KEY_D + 8u);
    const uint8_t kc_x = (uint8_t)(KEY_X + 8u);
    const uint8_t kc_alt = (uint8_t)(KEY_LEFTALT + 8u);
    const uint16_t m_alt = XCB_MOD_MASK_1;
    const uint16_t m_ca = XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1;

    // Initial press fires once.
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_space, m_alt, 100u);
    sb_sh_display_pump(&s);
    assert(count_hotkeys(1) == 1u);
    g_nev = 0u;

    // Panel focus changes and hide/show reset xcb_rep, NOT xcb_hk_rep.
    xcb_focus_in_event_t fi = { .response_type = XCB_FOCUS_IN, .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .event = s.xcb_win };
    xcb_focus_out_event_t fo = { .response_type = XCB_FOCUS_OUT, .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .event = s.xcb_win, .mode = XCB_NOTIFY_MODE_NORMAL };
    q_push(&fi, sizeof(fi));
    q_push(&fo, sizeof(fo));
    sb_sh_display_pump(&s);
    sb_sh_display_hide(&s);
    g_nev = 0u;

    // 35 consecutive auto-repeat KeyPress events are all suppressed.
    for (uint32_t i = 0u; i < 35u; i++) {
        push_key(XCB_KEY_PRESS, s.xcb_root, kc_space, m_alt, 760u + i * 40u);
    }
    sb_sh_display_pump(&s);
    assert(count_hotkeys(0) == 0u);
    q_reset();

    // Releasing only Space (Alt stays held) and pressing again fires a new hotkey event.
    push_key(XCB_KEY_RELEASE, s.xcb_root, kc_space, m_alt, 2200u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_space, m_alt, 2300u);
    sb_sh_display_pump(&s);
    assert(count_hotkeys(1) == 1u);
    g_nev = 0u;

    // Even if a server emits a synthetic same-timestamp Release/Press pair across a passive grab,
    // it is still suppressed; releasing Alt alone does not clear Space's held state.
    push_key(XCB_KEY_RELEASE, s.xcb_root, kc_space, m_alt, 2960u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_space, m_alt, 2960u);
    push_key(XCB_KEY_RELEASE, s.xcb_root, kc_alt, m_alt, 3000u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_space, m_alt, 3040u);
    sb_sh_display_pump(&s);
    assert(count_hotkeys(0) == 0u);
    q_reset();

    // Overlapping unmatched key and second hotkey during Space's grab: releasing Space ends
    // the grab, so D does not stay stuck down even without a root KeyRelease for D.
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_x, m_alt, 3100u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, 3150u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, 3200u);
    push_key(XCB_KEY_RELEASE, s.xcb_root, kc_space, m_ca, 3300u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, 3500u);
    sb_sh_display_pump(&s);
    assert(count_hotkeys(100) == 2u && count_hotkeys(0) == 2u);

    sb_sh_display_cleanup(&s);
    assert(!s.xcb_hk_rep.detectable && s.xcb_hk_grab_kc == 0u);
}

static void test_x11_hotkey_repeat_legacy(void) {
    LinuxShell s;
    SbHotkeyMgr mgr;
    init_xcb_shell(&s, &mgr, false);
    SbHkX11Ops ops = { .grab = fake_grab, .ungrab = fake_ungrab };
    assert(sb_hk_x11_register(&mgr, &ops, s.xkb_map, 100, 2, UI_MOD_CMD | UI_MOD_OPT));

    const uint8_t kc_d = (uint8_t)(KEY_D + 8u);
    const uint16_t m_ca = XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1;

    push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, 100u);
    for (uint32_t i = 0u; i < 10u; i++) {
        xcb_timestamp_t t = 760u + i * 40u;
        push_key(XCB_KEY_RELEASE, s.xcb_root, kc_d, m_ca, t);
        push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, t);
    }
    sb_sh_display_pump(&s);
    assert(count_hotkeys(100) == 1u && count_hotkeys(0) == 1u);
    g_nev = 0u;

    // Distinct timestamp after real release fires again with modifiers still down.
    push_key(XCB_KEY_RELEASE, s.xcb_root, kc_d, m_ca, 2000u);
    push_key(XCB_KEY_PRESS, s.xcb_root, kc_d, m_ca, 2100u);
    sb_sh_display_pump(&s);
    assert(count_hotkeys(100) == 1u);

    sb_sh_display_cleanup(&s);
}

int main(void) {
    test_wayland_pointer_leave();
    test_x11_pointer_leave();
    test_x11_hotkey_repeat_detectable();
    test_x11_hotkey_repeat_legacy();
    printf("input_linux_test: passed\n");
    return 0;
}
