// Standalone headless C11 tests for Linux launcher placement, drag snapping, dashed-guide
// rasterization, atomic 0600 TSV persistence, and X11 / Wayland layer-shell / xdg-toplevel
// drag lifecycles (#2217). No live display server required.
//
// Compile & run:
//   clang -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac -Ilibs/ui/.build/linux \
//     tests/panel_placement_linux_test.c libs/gui2/linux/shell_linux_xkb.c \
//     libs/ui/.build/linux/xdg-shell.o \
//     $(pkg-config --cflags --libs xkbcommon xcb wayland-client) -ldl -lm \
//     -o /tmp/panel_placement_linux_test && /tmp/panel_placement_linux_test
#define _GNU_SOURCE
#include <assert.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "shell_linux_display.c"

// ---- Minimal GPU / shell / RandR stubs ----

struct Gui2LinuxGpu { int dummy; };
static struct Gui2LinuxGpu g_fake_gpu;
Gui2LinuxGpu *gui2_linux_gpu_create(const Gui2LinuxSurfaceDesc *sd, uint32_t w, uint32_t h, float sc, bool light) {
    (void)sd; (void)w; (void)h; (void)sc; (void)light; return &g_fake_gpu;
}
bool gui2_linux_gpu_rebind_surface(Gui2LinuxGpu *g, const Gui2LinuxSurfaceDesc *sd, uint32_t w, uint32_t h, float sc) {
    (void)g; (void)sd; (void)w; (void)h; (void)sc; return true;
}
void gui2_linux_gpu_release_hidden(Gui2LinuxGpu *g) { (void)g; }
void gui2_linux_gpu_resize(Gui2LinuxGpu *g, uint32_t w, uint32_t h, float sc) {
    (void)g; (void)w; (void)h; (void)sc;
}

static HostEvent g_evs[128];
static size_t    g_nev = 0u;
void sb_sh_push_ev(LinuxShell *s, HostEvent ev) {
    (void)s;
    assert(g_nev < sizeof(g_evs) / sizeof(g_evs[0]));
    g_evs[g_nev++] = ev;
}

// ---- Fake X11 / XCB state ----

enum {
    ATOM_NET_WORKAREA = 50,
    ATOM_NET_CUR_DESK = 51,
    ATOM_NET_WM_CM_S0 = 52,
    ATOM_NET_CLIENT_LIST = 53,
    ATOM_NET_STRUT_PARTIAL = 54,
    ATOM_NET_CLIENT_LIST_STACKING = 55,
    ATOM_NET_STRUT = 56,
    ATOM_NET_WM_DESKTOP = 57,
    ATOM_NET_WM_STATE = 58,
    ATOM_NET_WM_STATE_HIDDEN = 59,
    ATOM_NET_FRAME_EXTENTS = 60,
    ATOM_NET_ACTIVE_WINDOW = 61,
};

typedef struct {
    xcb_window_t win;
    bool         has_desk;
    uint32_t     desk;
    bool         has_sp;
    uint32_t     sp[12];
    bool         has_s;
    uint32_t     s[4];
    bool         hidden;
} FakeX11Client;

typedef enum {
    FK_NONE = 0,
    FK_INTERN,
    FK_PROP,
    FK_SEL,
    FK_GEOM,
    FK_PTR,
    FK_TRANS,
    FK_QTREE,
    FK_GRAB,
} FakeXcbReqKind;

#define MAX_XCB_COOKIES 2048u
typedef struct {
    FakeXcbReqKind kind;
    bool           pending;
    uint32_t       a;
    uint32_t       b;
} FakeXcbCookie;

#define MAX_XCB_GUIDE_TRACK 32u
typedef struct {
    xcb_window_t win;
    uint32_t     last_stack_seq;
    uint32_t     first_map_seq;
} FakeXcbWinOrder;

static OsLinMonitor g_mons[8];
static uint32_t     g_nmon = 0u;
static bool         g_has_workarea = false;
static uint32_t     g_workarea[4] = { 0 };
static bool         g_has_cur_desk = false;
static uint32_t     g_cur_desk = 0u;
static FakeX11Client g_clients[64];
static uint32_t     g_nclients = 0u;
static bool         g_clients_in_stacking_only = false;
static xcb_window_t g_active_win = XCB_NONE;
static int16_t      g_active_x = 0, g_active_y = 0;
static uint16_t     g_active_w = 0, g_active_h = 0;
static bool         g_has_frame_extents = false;
static uint32_t     g_frame_extents[4] = { 0 };
static uint16_t     g_root_geom_w = 1920u, g_root_geom_h = 1080u;
static bool         g_has_compositor = true;
static bool         g_has_shape = true;
static uint16_t     g_shape_maj = 1u, g_shape_min = 1u;
static bool         g_ptr_held = false;
static int16_t      g_ptr_rx = 0, g_ptr_ry = 0;
static int32_t      g_panel_x = 0, g_panel_y = 0;
static int32_t      g_panel_cfg_x = 0, g_panel_cfg_y = 0;
static xcb_window_t g_panel_parent = 0x100u;
static uint32_t     g_next_xid = 0x1000u;
static uint32_t     g_xcb_wins_alive = 0u;
static uint32_t     g_xcb_wins_mapped = 0u;
static uint32_t     g_xcb_pixmaps_alive = 0u;
static uint32_t     g_xcb_gcs_alive = 0u;
static uint32_t     g_xcb_put_images = 0u;
static uint32_t     g_xcb_shape_input_calls = 0u;
static uint32_t     g_xcb_shape_bound_calls = 0u;
static uint32_t     g_xcb_shape_bound_last_n = 0u;
static uint32_t     g_xcb_grab_attempts = 0u;
static uint32_t     g_xcb_grabs = 0u;
static uint32_t     g_xcb_ungrabs = 0u;
static uint8_t      g_xcb_grab_status = XCB_GRAB_STATUS_SUCCESS;
static bool         g_xcb_release_on_grab = false;
static xcb_timestamp_t g_xcb_last_grab_time = 0u;
static uint32_t     g_xcb_last_create_bg = 0u;
static uint32_t     g_xcb_intern_calls = 0u;
static uint32_t     g_xcb_prop_calls = 0u;
static uint32_t     g_xcb_pending_cookies = 0u;
static uint32_t     g_xcb_roundtrips = 0u;
static bool         g_xcb_sent_since_reply = false;
static uint32_t     g_xcb_next_seq = 1u;
static FakeXcbCookie g_xcb_cookies[MAX_XCB_COOKIES];
static uint32_t     g_xcb_op_seq = 0u;
static FakeXcbWinOrder g_xcb_order[MAX_XCB_GUIDE_TRACK];
static uint32_t     g_xcb_norder = 0u;
static bool         g_xcb_has_hints = false;
static uint32_t     g_xcb_last_hints[18];
static xcb_window_t g_xcb_last_stack_sib = 0u;
static uint32_t     g_xcb_last_stack_mode = 0u;
static uint32_t     g_xcb_default_pos_calls = 0u;
static xcb_timestamp_t g_xcb_next_press_time = 1000u;
static xcb_generic_event_t *g_xcb_q[128];
static size_t       g_xcb_qh = 0u, g_xcb_qt = 0u;

static unsigned int xcb_ck_push(FakeXcbReqKind kind, uint32_t a, uint32_t b) {
    assert(g_xcb_next_seq < MAX_XCB_COOKIES);
    unsigned int seq = g_xcb_next_seq++;
    g_xcb_cookies[seq] = (FakeXcbCookie){ .kind = kind, .pending = true, .a = a, .b = b };
    g_xcb_pending_cookies++;
    g_xcb_sent_since_reply = true;
    return seq;
}

static FakeXcbCookie xcb_ck_pop(unsigned int seq, FakeXcbReqKind kind) {
    assert(seq > 0u && seq < g_xcb_next_seq);
    FakeXcbCookie *ck = &g_xcb_cookies[seq];
    assert(ck->pending && ck->kind == kind);
    ck->pending = false;
    assert(g_xcb_pending_cookies > 0u);
    g_xcb_pending_cookies--;
    if (g_xcb_sent_since_reply) {
        g_xcb_roundtrips++;
        g_xcb_sent_since_reply = false;
    }
    return *ck;
}

static FakeXcbWinOrder *xcb_order_for(xcb_window_t w) {
    for (uint32_t i = 0u; i < g_xcb_norder; i++) {
        if (g_xcb_order[i].win == w) return &g_xcb_order[i];
    }
    assert(g_xcb_norder < MAX_XCB_GUIDE_TRACK);
    FakeXcbWinOrder *o = &g_xcb_order[g_xcb_norder++];
    *o = (FakeXcbWinOrder){ .win = w };
    return o;
}

static void xcb_fake_reset(void) {
    while (g_xcb_qh < g_xcb_qt) free(g_xcb_q[g_xcb_qh++]);
    g_xcb_qh = g_xcb_qt = 0u;
    memset(g_mons, 0, sizeof(g_mons));
    g_nmon = 0u;
    g_has_workarea = false;
    g_has_cur_desk = false; g_cur_desk = 0u;
    memset(g_clients, 0, sizeof(g_clients));
    g_nclients = 0u;
    g_clients_in_stacking_only = false;
    g_active_win = XCB_NONE; g_active_x = g_active_y = 0; g_active_w = g_active_h = 0;
    g_has_frame_extents = false; memset(g_frame_extents, 0, sizeof(g_frame_extents));
    g_root_geom_w = 1920u; g_root_geom_h = 1080u;
    g_has_compositor = true;
    g_has_shape = true; g_shape_maj = 1u; g_shape_min = 1u;
    g_ptr_held = false;
    g_ptr_rx = g_ptr_ry = 0;
    g_panel_x = g_panel_y = 0;
    g_panel_cfg_x = g_panel_cfg_y = 0;
    g_panel_parent = 0x100u;
    g_next_xid = 0x1000u;
    g_xcb_wins_alive = g_xcb_wins_mapped = g_xcb_pixmaps_alive = g_xcb_gcs_alive = 0u;
    g_xcb_put_images = g_xcb_shape_input_calls = g_xcb_shape_bound_calls = g_xcb_shape_bound_last_n = 0u;
    g_xcb_grab_attempts = g_xcb_grabs = g_xcb_ungrabs = 0u;
    g_xcb_grab_status = XCB_GRAB_STATUS_SUCCESS;
    g_xcb_release_on_grab = false;
    g_xcb_last_grab_time = 0u;
    g_xcb_last_create_bg = 0u;
    g_xcb_intern_calls = g_xcb_prop_calls = 0u;
    g_xcb_pending_cookies = g_xcb_roundtrips = 0u;
    g_xcb_sent_since_reply = false;
    g_xcb_next_seq = 1u;
    memset(g_xcb_cookies, 0, sizeof(g_xcb_cookies));
    g_xcb_op_seq = 0u;
    memset(g_xcb_order, 0, sizeof(g_xcb_order));
    g_xcb_norder = 0u;
    g_xcb_has_hints = false;
    memset(g_xcb_last_hints, 0, sizeof(g_xcb_last_hints));
    g_xcb_last_stack_sib = 0u; g_xcb_last_stack_mode = 0u;
    g_xcb_default_pos_calls = 0u;
    g_xcb_next_press_time = 1000u;
    g_nev = 0u;
}

static void xcb_q_push(const void *ev, size_t sz) {
    assert(g_xcb_qt < 128u);
    xcb_generic_event_t *cp = calloc(1, sz < sizeof(*cp) ? sizeof(*cp) : sz);
    assert(cp);
    memcpy(cp, ev, sz);
    g_xcb_q[g_xcb_qt++] = cp;
}

uint32_t os_lin_x11_monitors(xcb_connection_t *c, xcb_window_t root, OsLinMonitor *out, uint32_t cap) {
    (void)c; (void)root;
    uint32_t n = g_nmon < cap ? g_nmon : cap;
    for (uint32_t i = 0u; i < n; i++) out[i] = g_mons[i];
    return n;
}
uint8_t os_lin_x11_randr_select_screen_change(xcb_connection_t *c, xcb_window_t root) {
    (void)c; (void)root; return 90u;
}
void os_lin_x11_pick_panel_pos(const OsLinMonitor *mons, uint32_t nmon, int32_t rw, int32_t rh,
                               bool has_ptr, int32_t px, int32_t py, bool has_act, int32_t ax, int32_t ay,
                               uint16_t pw, uint16_t ph, int16_t *ox, int16_t *oy) {
    (void)has_ptr; (void)px; (void)py; (void)has_act; (void)ax; (void)ay;
    g_xcb_default_pos_calls++;
    OsLinMonitor m = (mons && nmon > 0u) ? mons[0] : (OsLinMonitor){ 0, 0, rw, rh, 0, 0, true };
    if (ox) *ox = (int16_t)(m.x + (m.w > pw ? (m.w - pw) / 2 : 0));
    if (oy) *oy = (int16_t)(m.y + (m.h > ph ? (m.h - ph) / 3 : 0));
}

xcb_generic_event_t *xcb_poll_for_event(xcb_connection_t *c) {
    (void)c; return g_xcb_qh < g_xcb_qt ? g_xcb_q[g_xcb_qh++] : NULL;
}
uint32_t xcb_generate_id(xcb_connection_t *c) { (void)c; return g_next_xid++; }
int xcb_flush(xcb_connection_t *c) { (void)c; return 1; }
void xcb_disconnect(xcb_connection_t *c) { (void)c; }

static bool atom_name_eq(const char *name, uint16_t len, const char *lit) {
    size_t ll = strlen(lit);
    return (size_t)len == ll && memcmp(name, lit, ll) == 0;
}

xcb_intern_atom_cookie_t xcb_intern_atom(xcb_connection_t *c, uint8_t oie, uint16_t len, const char *name) {
    (void)c; (void)oie;
    g_xcb_intern_calls++;
    xcb_atom_t a = XCB_ATOM_NONE;
    if (atom_name_eq(name, len, "_NET_WORKAREA")) a = ATOM_NET_WORKAREA;
    else if (atom_name_eq(name, len, "_NET_CURRENT_DESKTOP")) a = ATOM_NET_CUR_DESK;
    else if (atom_name_eq(name, len, "_NET_WM_CM_S0")) a = ATOM_NET_WM_CM_S0;
    else if (atom_name_eq(name, len, "_NET_CLIENT_LIST")) a = ATOM_NET_CLIENT_LIST;
    else if (atom_name_eq(name, len, "_NET_CLIENT_LIST_STACKING")) a = ATOM_NET_CLIENT_LIST_STACKING;
    else if (atom_name_eq(name, len, "_NET_WM_STRUT_PARTIAL")) a = ATOM_NET_STRUT_PARTIAL;
    else if (atom_name_eq(name, len, "_NET_WM_STRUT")) a = ATOM_NET_STRUT;
    else if (atom_name_eq(name, len, "_NET_WM_DESKTOP")) a = ATOM_NET_WM_DESKTOP;
    else if (atom_name_eq(name, len, "_NET_WM_STATE")) a = ATOM_NET_WM_STATE;
    else if (atom_name_eq(name, len, "_NET_WM_STATE_HIDDEN")) a = ATOM_NET_WM_STATE_HIDDEN;
    else if (atom_name_eq(name, len, "_NET_FRAME_EXTENTS")) a = ATOM_NET_FRAME_EXTENTS;
    else if (atom_name_eq(name, len, "_NET_ACTIVE_WINDOW")) a = ATOM_NET_ACTIVE_WINDOW;
    return (xcb_intern_atom_cookie_t){ xcb_ck_push(FK_INTERN, a, 0u) };
}
xcb_intern_atom_reply_t *xcb_intern_atom_reply(xcb_connection_t *c, xcb_intern_atom_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_INTERN);
    xcb_intern_atom_reply_t *r = calloc(1, sizeof(*r));
    r->atom = f.a;
    return r;
}
xcb_get_selection_owner_cookie_t xcb_get_selection_owner(xcb_connection_t *c, xcb_atom_t sel) {
    (void)c; return (xcb_get_selection_owner_cookie_t){ xcb_ck_push(FK_SEL, sel, 0u) };
}
xcb_get_selection_owner_reply_t *xcb_get_selection_owner_reply(xcb_connection_t *c, xcb_get_selection_owner_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_SEL);
    xcb_get_selection_owner_reply_t *r = calloc(1, sizeof(*r));
    r->owner = (f.a == ATOM_NET_WM_CM_S0 && g_has_compositor) ? 0x999u : XCB_NONE;
    return r;
}
static xcb_get_property_reply_t *make_prop32(const uint32_t *vals, uint32_t n) {
    xcb_get_property_reply_t *r = calloc(1, sizeof(*r) + (size_t)n * 4u);
    r->format = 32; r->value_len = n; r->length = n;
    if (n > 0u) memcpy(r + 1, vals, (size_t)n * 4u);
    return r;
}
xcb_get_property_cookie_t xcb_get_property(xcb_connection_t *c, uint8_t del, xcb_window_t w, xcb_atom_t prop, xcb_atom_t type, uint32_t off, uint32_t len) {
    (void)c; (void)del; (void)type; (void)off; (void)len;
    g_xcb_prop_calls++;
    return (xcb_get_property_cookie_t){ xcb_ck_push(FK_PROP, w, prop) };
}
xcb_get_property_reply_t *xcb_get_property_reply(xcb_connection_t *c, xcb_get_property_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_PROP);
    xcb_window_t w = f.a;
    xcb_atom_t prop = f.b;
    if (prop == ATOM_NET_WORKAREA && g_has_workarea) return make_prop32(g_workarea, 4u);
    if (prop == ATOM_NET_CUR_DESK && g_has_cur_desk) return make_prop32(&g_cur_desk, 1u);
    if (prop == ATOM_NET_ACTIVE_WINDOW && g_active_win != XCB_NONE) return make_prop32(&g_active_win, 1u);
    if (prop == ATOM_NET_FRAME_EXTENTS && w == 0x200u && g_has_frame_extents) return make_prop32(g_frame_extents, 4u);
    if ((prop == ATOM_NET_CLIENT_LIST && !g_clients_in_stacking_only) ||
        (prop == ATOM_NET_CLIENT_LIST_STACKING && g_clients_in_stacking_only)) {
        if (g_nclients == 0u) return NULL;
        uint32_t ids[64];
        for (uint32_t i = 0u; i < g_nclients; i++) ids[i] = g_clients[i].win;
        return make_prop32(ids, g_nclients);
    }
    for (uint32_t i = 0u; i < g_nclients; i++) {
        const FakeX11Client *cl = &g_clients[i];
        if (cl->win != w) continue;
        if (prop == ATOM_NET_WM_DESKTOP && cl->has_desk) return make_prop32(&cl->desk, 1u);
        if (prop == ATOM_NET_STRUT_PARTIAL && cl->has_sp) return make_prop32(cl->sp, 12u);
        if (prop == ATOM_NET_STRUT && cl->has_s) return make_prop32(cl->s, 4u);
        if (prop == ATOM_NET_WM_STATE && cl->hidden) {
            uint32_t st = ATOM_NET_WM_STATE_HIDDEN;
            return make_prop32(&st, 1u);
        }
        break;
    }
    return NULL;
}
xcb_get_geometry_cookie_t xcb_get_geometry(xcb_connection_t *c, xcb_drawable_t d) {
    (void)c; return (xcb_get_geometry_cookie_t){ xcb_ck_push(FK_GEOM, d, 0u) };
}
xcb_get_geometry_reply_t *xcb_get_geometry_reply(xcb_connection_t *c, xcb_get_geometry_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_GEOM);
    xcb_get_geometry_reply_t *r = calloc(1, sizeof(*r));
    if (f.a == g_active_win && g_active_win != XCB_NONE) {
        r->width = g_active_w; r->height = g_active_h;
    } else {
        r->width = g_root_geom_w; r->height = g_root_geom_h;
    }
    return r;
}
xcb_query_pointer_cookie_t xcb_query_pointer(xcb_connection_t *c, xcb_window_t w) {
    (void)c; return (xcb_query_pointer_cookie_t){ xcb_ck_push(FK_PTR, w, g_ptr_held ? 1u : 0u) };
}
xcb_query_pointer_reply_t *xcb_query_pointer_reply(xcb_connection_t *c, xcb_query_pointer_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_PTR);
    xcb_query_pointer_reply_t *r = calloc(1, sizeof(*r));
    r->same_screen = 1;
    r->root_x = g_ptr_rx; r->root_y = g_ptr_ry;
    r->mask = f.b ? XCB_BUTTON_MASK_1 : 0u;
    return r;
}
xcb_translate_coordinates_cookie_t xcb_translate_coordinates(xcb_connection_t *c, xcb_window_t sw, xcb_window_t dw, int16_t sx, int16_t sy) {
    (void)c; (void)dw; (void)sx; (void)sy;
    return (xcb_translate_coordinates_cookie_t){ xcb_ck_push(FK_TRANS, sw, 0u) };
}
xcb_translate_coordinates_reply_t *xcb_translate_coordinates_reply(xcb_connection_t *c, xcb_translate_coordinates_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_TRANS);
    xcb_translate_coordinates_reply_t *r = calloc(1, sizeof(*r));
    r->same_screen = 1;
    if (f.a == g_active_win && g_active_win != XCB_NONE) {
        r->dst_x = g_active_x; r->dst_y = g_active_y;
    } else {
        r->dst_x = (int16_t)g_panel_x; r->dst_y = (int16_t)g_panel_y;
    }
    return r;
}
xcb_query_tree_cookie_t xcb_query_tree(xcb_connection_t *c, xcb_window_t w) {
    (void)c; return (xcb_query_tree_cookie_t){ xcb_ck_push(FK_QTREE, w, 0u) };
}
xcb_query_tree_reply_t *xcb_query_tree_reply(xcb_connection_t *c, xcb_query_tree_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_QTREE);
    xcb_query_tree_reply_t *r = calloc(1, sizeof(*r));
    r->root = 0x100u;
    r->parent = (f.a == 0x200u) ? g_panel_parent : 0x100u;
    return r;
}
xcb_grab_pointer_cookie_t xcb_grab_pointer(xcb_connection_t *c, uint8_t oe, xcb_window_t gw, uint16_t em, uint8_t pm, uint8_t km, xcb_window_t ct, xcb_cursor_t cur, xcb_timestamp_t t) {
    (void)c; (void)oe; (void)gw; (void)em; (void)pm; (void)km; (void)ct; (void)cur;
    g_xcb_grab_attempts++;
    g_xcb_last_grab_time = t;
    uint8_t st = g_xcb_grab_status;
    if (st == XCB_GRAB_STATUS_SUCCESS) g_xcb_grabs++;
    if (g_xcb_release_on_grab) { g_ptr_held = false; g_xcb_release_on_grab = false; }
    return (xcb_grab_pointer_cookie_t){ xcb_ck_push(FK_GRAB, st, 0u) };
}
xcb_grab_pointer_reply_t *xcb_grab_pointer_reply(xcb_connection_t *c, xcb_grab_pointer_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; if (e) *e = NULL;
    FakeXcbCookie f = xcb_ck_pop(ck.sequence, FK_GRAB);
    xcb_grab_pointer_reply_t *r = calloc(1, sizeof(*r));
    r->status = (uint8_t)f.a;
    return r;
}
xcb_void_cookie_t xcb_ungrab_pointer(xcb_connection_t *c, xcb_timestamp_t t) {
    (void)c; (void)t; g_xcb_ungrabs++; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_create_window(xcb_connection_t *c, uint8_t d, xcb_window_t wid, xcb_window_t p, int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t bw, uint16_t cls, xcb_visualid_t vis, uint32_t vm, const void *vl) {
    (void)c; (void)d; (void)wid; (void)p; (void)x; (void)y; (void)w; (void)h; (void)bw; (void)cls; (void)vis;
    if ((vm & XCB_CW_BACK_PIXEL) && vl) {
        const uint32_t *v = (const uint32_t *)vl;
        size_t ix = (vm & XCB_CW_BACK_PIXMAP) ? 1u : 0u;
        g_xcb_last_create_bg = v[ix];
    }
    g_xcb_wins_alive++;
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_destroy_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; (void)w; assert(g_xcb_wins_alive > 0u); g_xcb_wins_alive--;
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_map_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c;
    if (w != 0x200u) {
        g_xcb_wins_mapped++;
        FakeXcbWinOrder *o = xcb_order_for(w);
        if (o->first_map_seq == 0u) o->first_map_seq = ++g_xcb_op_seq;
    }
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_unmap_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; if (w != 0x200u && g_xcb_wins_mapped > 0u) g_xcb_wins_mapped--; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_configure_window(xcb_connection_t *c, xcb_window_t w, uint16_t mask, const void *vl) {
    (void)c;
    const uint32_t *v = (const uint32_t *)vl;
    size_t i = 0u;
    int32_t ex = (g_panel_parent != 0x100u && g_has_frame_extents) ? (int32_t)g_frame_extents[0] : 0;
    int32_t ey = (g_panel_parent != 0x100u && g_has_frame_extents) ? (int32_t)g_frame_extents[2] : 0;
    if (mask & XCB_CONFIG_WINDOW_X) {
        int32_t xv = (int32_t)v[i++];
        assert(xv >= INT16_MIN && xv <= INT16_MAX);
        if (w == 0x200u) { g_panel_cfg_x = xv; g_panel_x = xv + ex; }
    }
    if (mask & XCB_CONFIG_WINDOW_Y) {
        int32_t yv = (int32_t)v[i++];
        assert(yv >= INT16_MIN && yv <= INT16_MAX);
        if (w == 0x200u) { g_panel_cfg_y = yv; g_panel_y = yv + ey; }
    }
    if (mask & XCB_CONFIG_WINDOW_WIDTH) i++;
    if (mask & XCB_CONFIG_WINDOW_HEIGHT) i++;
    if (mask & XCB_CONFIG_WINDOW_BORDER_WIDTH) i++;
    if (mask & XCB_CONFIG_WINDOW_SIBLING) { g_xcb_last_stack_sib = v[i++]; }
    if (mask & XCB_CONFIG_WINDOW_STACK_MODE) {
        g_xcb_last_stack_mode = v[i++];
        if (w != 0x200u) xcb_order_for(w)->last_stack_seq = ++g_xcb_op_seq;
    }
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_change_property(xcb_connection_t *c, uint8_t m, xcb_window_t w, xcb_atom_t p, xcb_atom_t t, uint8_t f, uint32_t l, const void *d) {
    (void)c; (void)m; (void)t;
    if (w == 0x200u && p == XCB_ATOM_WM_NORMAL_HINTS && f == 32 && l == 18u && d) {
        memcpy(g_xcb_last_hints, d, sizeof(g_xcb_last_hints));
        g_xcb_has_hints = true;
    }
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_change_window_attributes(xcb_connection_t *c, xcb_window_t w, uint32_t m, const void *v) {
    (void)c; (void)w; (void)m; (void)v; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_clear_area(xcb_connection_t *c, uint8_t ex, xcb_window_t w, int16_t x, int16_t y, uint16_t wd, uint16_t ht) {
    (void)c; (void)ex; (void)w; (void)x; (void)y; (void)wd; (void)ht; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_create_pixmap(xcb_connection_t *c, uint8_t d, xcb_pixmap_t pid, xcb_drawable_t dr, uint16_t w, uint16_t h) {
    (void)c; (void)d; (void)pid; (void)dr; (void)w; (void)h; g_xcb_pixmaps_alive++; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_free_pixmap(xcb_connection_t *c, xcb_pixmap_t pid) {
    (void)c; (void)pid; assert(g_xcb_pixmaps_alive > 0u); g_xcb_pixmaps_alive--; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_create_gc(xcb_connection_t *c, xcb_gcontext_t cid, xcb_drawable_t dr, uint32_t m, const void *v) {
    (void)c; (void)cid; (void)dr; (void)m; (void)v; g_xcb_gcs_alive++; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_free_gc(xcb_connection_t *c, xcb_gcontext_t cid) {
    (void)c; (void)cid; assert(g_xcb_gcs_alive > 0u); g_xcb_gcs_alive--; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_put_image(xcb_connection_t *c, uint8_t fmt, xcb_drawable_t dr, xcb_gcontext_t gc, uint16_t w, uint16_t h, int16_t dx, int16_t dy, uint8_t lp, uint8_t d, uint32_t len, const uint8_t *data) {
    (void)c; (void)fmt; (void)dr; (void)gc; (void)w; (void)h; (void)dx; (void)dy; (void)lp; (void)d; (void)data;
    assert(len <= 65536u);
    g_xcb_put_images++;
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_send_event(xcb_connection_t *c, uint8_t prop, xcb_window_t dst, uint32_t em, const char *ev) {
    (void)c; (void)prop; (void)dst; (void)em; (void)ev; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_free_colormap(xcb_connection_t *c, xcb_colormap_t cm) {
    (void)c; (void)cm; return (xcb_void_cookie_t){ 0 };
}
const xcb_query_extension_reply_t *xcb_get_extension_data(xcb_connection_t *c, xcb_extension_t *ext) {
    (void)c; (void)ext;
    static xcb_query_extension_reply_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.present = g_has_shape ? 1u : 0u;
    rep.major_opcode = 129u;
    return &rep;
}
unsigned int xcb_send_request(xcb_connection_t *c, int flags, struct iovec *vector, const xcb_protocol_request_t *req) {
    (void)c; (void)flags;
    if (req->ext == &g_sb_xcb_shape_ext && req->opcode == SB_X11_SHAPE_RECTANGLES) {
        const uint8_t *raw = (const uint8_t *)vector[0].iov_base;
        uint8_t kind = raw[5];
        if (kind == SB_X11_SHAPE_SK_INPUT) g_xcb_shape_input_calls++;
        else if (kind == SB_X11_SHAPE_SK_BOUNDING) {
            g_xcb_shape_bound_calls++;
            g_xcb_shape_bound_last_n = (req->count >= 4u) ? (uint32_t)(vector[2].iov_len / sizeof(xcb_rectangle_t)) : 0u;
        }
    }
    return 77u;
}
void *xcb_wait_for_reply(xcb_connection_t *c, unsigned int req, xcb_generic_error_t **e) {
    (void)c; (void)req; if (e) *e = NULL;
    uint8_t *rep = calloc(1, 32);
    uint16_t maj = g_shape_maj, min = g_shape_min;
    memcpy(rep + 8, &maj, 2);
    memcpy(rep + 10, &min, 2);
    return rep;
}

// ---- Fake libwayland proxy runtime ----

#define MAX_WL_PROXIES 512u
typedef struct FakeWl {
    const struct wl_interface *iface;
    uint32_t version;
    bool alive;
    uint32_t destroy_seq;
    const void *listener;
    void *ldata;
    uint32_t layer;
    char ns[32];
    uint32_t anchor;
    int32_t margin_top, margin_left;
    uint32_t size_w, size_h;
    int32_t excl_zone;
    uint32_t kbd_mode;
    uint32_t acked_serial;
    uint32_t ack_seq;
    uint32_t commits;
    uint32_t last_commit_seq;
    uint32_t attaches;
    void *attached_buf;
    void *output_arg;
    bool has_empty_input_region;
    uint32_t move_calls;
    void *move_seat;
    uint32_t move_serial;
} FakeWl;

static FakeWl      g_wl[MAX_WL_PROXIES];
static uint32_t    g_nwl = 0u;
static uint32_t    g_wl_seq = 0u;
static uint32_t    g_wl_bufs_created = 0u;
static bool        g_wl_auto_sync = false;
static bool        g_wl_fail_get_viewport = false;
static bool        g_wl_fail_create_region = false;
static int         g_wl_prepare_read_busy = 0;
static LinuxShell *g_wl_dispatch_sync_shell = NULL;
static LinuxShell *g_wl_cancel_on_flush_shell = NULL;

static void wl_fake_reset(void) {
    memset(g_wl, 0, sizeof(g_wl));
    g_nwl = 0u;
    g_wl_seq = 0u;
    g_wl_bufs_created = 0u;
    g_wl_auto_sync = false;
    g_wl_fail_get_viewport = false;
    g_wl_fail_create_region = false;
    g_wl_prepare_read_busy = 0;
    g_wl_dispatch_sync_shell = NULL;
    g_wl_cancel_on_flush_shell = NULL;
    g_nev = 0u;
}
static FakeWl *wl_alloc(const struct wl_interface *iface, uint32_t ver) {
    assert(g_nwl < MAX_WL_PROXIES);
    FakeWl *p = &g_wl[g_nwl++];
    memset(p, 0, sizeof(*p));
    p->iface = iface; p->version = ver; p->alive = true;
    if (iface == &wl_buffer_interface) g_wl_bufs_created++;
    return p;
}
static FakeWl *wl_as(void *ptr) {
    assert(ptr);
    FakeWl *p = (FakeWl *)ptr;
    assert(p >= g_wl && p < g_wl + g_nwl);
    return p;
}
static uint32_t wl_count_alive(const struct wl_interface *iface) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < g_nwl; i++) if (g_wl[i].alive && g_wl[i].iface == iface) n++;
    return n;
}
static void wl_fire_sync(LinuxShell *s) {
    if (!s->wl_drag_sync) return;
    FakeWl *cb = wl_as(s->wl_drag_sync);
    assert(cb->alive && cb->listener);
    const struct wl_callback_listener *l = cb->listener;
    l->done(cb->ldata, s->wl_drag_sync, 1u);
}

static void wl_fire_rel_sync(LinuxShell *s) {
    if (!s->wl_rel_sync) return;
    FakeWl *cb = wl_as(s->wl_rel_sync);
    assert(cb->alive && cb->listener);
    const struct wl_callback_listener *l = cb->listener;
    l->done(cb->ldata, s->wl_rel_sync, 1u);
}

static void wl_send_rel_motion(LinuxShell *s, double dx, double dy) {
    assert(s->wl_rel_ptr != NULL);
    FakeWl *rp = wl_as(s->wl_rel_ptr);
    assert(rp->alive && rp->listener);
    const struct sb_zwp_relative_pointer_v1_listener *l = rp->listener;
    wl_fixed_t fx = wl_fixed_from_double(dx), fy = wl_fixed_from_double(dy);
    l->relative_motion(rp->ldata, s->wl_rel_ptr, 0u, 1u, fx, fy, fx, fy);
}

static void wl_fire_buf_release(struct wl_buffer *buf) {
    FakeWl *f = wl_as(buf);
    assert(f->alive && f->listener);
    const struct wl_buffer_listener *l = f->listener;
    l->release(f->ldata, buf);
}

uint32_t wl_proxy_get_version(struct wl_proxy *p) { return wl_as(p)->version; }
int wl_proxy_add_listener(struct wl_proxy *p, void (**impl)(void), void *d) {
    FakeWl *f = wl_as(p); f->listener = impl; f->ldata = d;
    if (g_wl_auto_sync && f->iface == &wl_callback_interface) {
        const struct wl_callback_listener *l = (const struct wl_callback_listener *)impl;
        l->done(d, (struct wl_callback *)p, 1u);
    }
    return 0;
}
void wl_proxy_destroy(struct wl_proxy *p) {
    FakeWl *f = wl_as(p); assert(f->alive); f->alive = false; f->destroy_seq = ++g_wl_seq;
}
int wl_display_flush(struct wl_display *d) {
    (void)d;
    if (g_wl_cancel_on_flush_shell) {
        LinuxShell *cs = g_wl_cancel_on_flush_shell;
        g_wl_cancel_on_flush_shell = NULL;
        sb_sh_drag_cancel(cs);
    }
    return 0;
}
int wl_display_prepare_read(struct wl_display *d) {
    (void)d;
    if (g_wl_prepare_read_busy > 0) { g_wl_prepare_read_busy--; return -1; }
    return 0;
}
void wl_display_cancel_read(struct wl_display *d) { (void)d; }
int wl_display_dispatch_pending(struct wl_display *d) {
    (void)d;
    if (g_wl_dispatch_sync_shell) {
        LinuxShell *ds = g_wl_dispatch_sync_shell;
        g_wl_dispatch_sync_shell = NULL;
        wl_fire_sync(ds);
    }
    return 0;
}

struct wl_proxy *wl_proxy_marshal_flags(struct wl_proxy *proxy, uint32_t op,
                                        const struct wl_interface *iface,
                                        uint32_t ver, uint32_t flags, ...) {
    FakeWl *p = wl_as(proxy);
    assert(p->alive);
    va_list ap; va_start(ap, flags);
    FakeWl *ret = NULL;
    if (p->iface == &sb_zwlr_layer_shell_v1_interface && op == SB_WLR_LAYER_SHELL_GET_LAYER_SURFACE) {
        (void)va_arg(ap, void *);
        (void)va_arg(ap, void *);
        void *out = va_arg(ap, void *);
        uint32_t layer = va_arg(ap, uint32_t);
        const char *ns = va_arg(ap, const char *);
        ret = wl_alloc(iface, ver);
        ret->output_arg = out;
        ret->layer = layer;
        snprintf(ret->ns, sizeof(ret->ns), "%s", ns ? ns : "");
    } else if (p->iface == &sb_wp_viewporter_interface && op == SB_WP_VIEWPORTER_GET_VIEWPORT &&
               g_wl_fail_get_viewport) {
        ret = NULL;
    } else if (p->iface == &wl_compositor_interface && op == WL_COMPOSITOR_CREATE_REGION &&
               g_wl_fail_create_region) {
        ret = NULL;
    } else if (iface != NULL) {
        ret = wl_alloc(iface, ver);
    } else if (p->iface == &sb_zwlr_layer_surface_v1_interface) {
        if (op == SB_WLR_LAYER_SURFACE_SET_SIZE) {
            p->size_w = va_arg(ap, uint32_t); p->size_h = va_arg(ap, uint32_t);
        } else if (op == SB_WLR_LAYER_SURFACE_SET_ANCHOR) {
            p->anchor = va_arg(ap, uint32_t);
        } else if (op == SB_WLR_LAYER_SURFACE_SET_EXCL_ZONE) {
            p->excl_zone = va_arg(ap, int32_t);
        } else if (op == SB_WLR_LAYER_SURFACE_SET_MARGIN) {
            p->margin_top = va_arg(ap, int32_t);
            (void)va_arg(ap, int32_t);
            (void)va_arg(ap, int32_t);
            p->margin_left = va_arg(ap, int32_t);
        } else if (op == SB_WLR_LAYER_SURFACE_SET_KBD_INTERACT) {
            p->kbd_mode = va_arg(ap, uint32_t);
        } else if (op == SB_WLR_LAYER_SURFACE_ACK_CONFIGURE) {
            p->acked_serial = va_arg(ap, uint32_t);
            p->ack_seq = ++g_wl_seq;
        }
    } else if (p->iface == &wl_surface_interface) {
        if (op == WL_SURFACE_ATTACH) { p->attached_buf = va_arg(ap, void *); p->attaches++; }
        else if (op == WL_SURFACE_COMMIT) { p->commits++; p->last_commit_seq = ++g_wl_seq; }
        else if (op == WL_SURFACE_SET_INPUT_REGION) p->has_empty_input_region = (va_arg(ap, void *) != NULL);
    } else if (p->iface == &xdg_toplevel_interface && op == XDG_TOPLEVEL_MOVE) {
        p->move_calls++;
        p->move_seat = va_arg(ap, void *);
        p->move_serial = va_arg(ap, uint32_t);
    }
    va_end(ap);
    if (flags & WL_MARSHAL_FLAG_DESTROY) { p->alive = false; p->destroy_seq = ++g_wl_seq; }
    return (struct wl_proxy *)ret;
}

// ---- Test helpers ----

static void restore_env(const char *k, const char *v) {
    if (v) setenv(k, v, 1); else unsetenv(k);
}

static void write_raw(const char *path, const char *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    assert(fd >= 0);
    if (len > 0u) assert(write(fd, data, len) == (ssize_t)len);
    assert(close(fd) == 0);
}

// ---- 1. Pure geometry, 8/12 hysteresis, independent axes, and guide rasterizer ----

static void test_geometry_and_hysteresis(void) {
    // Full screen 1440x900; left dock 80, top bar 30, bottom bar 60 -> work (80, 30, 1360, 810).
    // Full-display mid_x = 720 (NOT work mid 760), mid_y = 450.
    // Upper-third of work area = 30 + 810/3 = 300.
    SbLinRect scr = { 0, 0, 1440, 900 };
    SbLinRect wrk = { 80, 30, 1360, 810 };
    double pw = 750.0, ph = 56.0;
    // Start far from targets: origin (100, 100) -> center (475, 128).
    SbLinDragSnapState st = sb_lin_drag_begin((SbLinRect){ 100, 100, pw, ph }, (SbLinPoint){ 200, 120 });

    // 2 pt deadzone.
    SbLinDragSnapResult r = sb_lin_drag_step(&st, (SbLinPoint){ 201.0, 121.0 }, pw, ph, scr, wrk);
    assert(!r.moved && r.origin.x == 100.0 && r.origin.y == 100.0 && !r.show_x && !r.show_y);

    // Move to center_x = 720 - 8.5 = 711.5 (dx = 236.5): outside 8 pt enter threshold.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 236.5, 120.0 }, pw, ph, scr, wrk);
    assert(r.moved && !r.show_x && !r.show_y && r.origin.x == round(100.0 + 236.5));

    // Move to center_x = 720 - 8.0 = 712 (dx = 237): engages horizontal snap at full-screen 720!
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 237.0, 120.0 }, pw, ph, scr, wrk);
    assert(r.show_x && !r.show_y && r.guide_x == 720.0 && r.origin.x == 345.0);

    // Hysteresis: center_x = 720 + 12.0 = 732 (dx = 257) stays latched.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 257.0, 120.0 }, pw, ph, scr, wrk);
    assert(r.show_x && r.origin.x == 345.0);

    // center_x = 720 + 12.5 = 732.5 (dx = 257.5) releases cleanly to unsnapped delta.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 257.5, 120.0 }, pw, ph, scr, wrk);
    assert(!r.show_x && r.origin.x == round(100.0 + 257.5));

    // Independent Y snap: upper third (300) -> dy = 300 - 128 = 172, while X stays unsnapped.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 20.0, 120.0 + 172.0 - 8.0 }, pw, ph, scr, wrk);
    assert(!r.show_x && r.show_y && r.y_kind == SB_LIN_SNAP_Y_THIRD && r.guide_y == 300.0 && r.origin.y == 272.0);
    // Stays latched at +12, releases at +13.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 20.0, 120.0 + 172.0 + 12.0 }, pw, ph, scr, wrk);
    assert(r.show_y && r.y_kind == SB_LIN_SNAP_Y_THIRD);
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 20.0, 120.0 + 172.0 + 13.0 }, pw, ph, scr, wrk);
    assert(!r.show_y);

    // Full display midpoint (450, NOT work mid 435) + simultaneous X snap.
    r = sb_lin_drag_step(&st, (SbLinPoint){ 200.0 + 245.0, 120.0 + (450.0 - 128.0) + 5.0 }, pw, ph, scr, wrk);
    assert(r.show_x && r.show_y && r.y_kind == SB_LIN_SNAP_Y_HALF && r.guide_y == 450.0 && r.origin.y == 422.0);

    // Tall panel must not snap upper-third above the top bar on a short display.
    SbLinRect short_scr = { 0, 0, 1280, 600 };
    SbLinRect short_wrk = { 0, 30, 1280, 570 }; // third = 220; 220 - 230 = -10 < 30!
    assert(!sb_lin_snap_y_fits(sb_lin_snap_y_target(SB_LIN_SNAP_Y_THIRD, short_scr, short_wrk), 460.0, short_wrk));
    assert(sb_lin_snap_y_fits(sb_lin_snap_y_target(SB_LIN_SNAP_Y_HALF, short_scr, short_wrk), 460.0, short_wrk));

    // Monitor switch resets latch even when inside 12 pt (but outside 8 pt) of the new screen.
    SbLinRect scr2 = { 1440, 0, 1440, 900 };
    SbLinDragSnapState st2 = sb_lin_drag_begin((SbLinRect){ 345, 100, pw, ph }, (SbLinPoint){ 500, 120 });
    (void)sb_lin_drag_step(&st2, (SbLinPoint){ 505, 120 }, pw, ph, scr, wrk);
    assert(st2.snapped_x);
    r = sb_lin_drag_step(&st2, (SbLinPoint){ 500 + 1440 + 10, 120 }, pw, ph, scr2, scr2);
    assert(!r.show_x);

    // Multi-monitor pick: panel center wins, pointer fallback for gap.
    SbLinRect pair[2] = { { 0, 0, 1920, 1080 }, { 2000, 0, 1920, 1080 } };
    assert(sb_lin_pick_screen(pair, 2, (SbLinRect){ 1900, 100, 750, 56 }, (SbLinPoint){ 1910, 120 }) == 1);
    assert(sb_lin_pick_screen(pair, 2, (SbLinRect){ 1585, 100, 750, 56 }, (SbLinPoint){ 2010, 120 }) == 1);
    assert(sb_lin_pick_screen(pair, 2, (SbLinRect){ 1585, 100, 750, 56 }, (SbLinPoint){ 1950, 120 }) == -1);

    // Asymmetric drag-handle reachability clamp (header drag band is x 56..580 of 750 pt):
    // at 1.0x, left edge keeps 290 pt visible (x 460..750, band 460..580 = 120 pt),
    // right edge keeps 176 pt visible (x 0..176, band 56..176 = 120 pt).
    SbLinPoint cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, -50 }, 750, 56, wrk, 1.0);
    assert(cl.x == 80.0 + 290.0 - 750.0 && cl.y == 30.0);
    assert((cl.x + 580.0) - wrk.x == 120.0);
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 5000 }, 750, 56, wrk, 1.0);
    assert(cl.x == 80.0 + 1360.0 - 176.0 && cl.y == 30.0 + 810.0 - 56.0);
    assert((wrk.x + wrk.w) - (cl.x + 56.0) == 120.0);

    // UI scale 1.25x (panel_w = round(750 * 1.25) = 938, band 70..725, grab 150) and 0.75x (563, band 42..435, grab 90).
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, -50 }, 938, 70, wrk, 1.25);
    assert(cl.x == 80.0 + 363.0 - 938.0 && cl.y == 30.0);
    assert((cl.x + 725.0) - wrk.x == 150.0);
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 5000 }, 938, 70, wrk, 1.25);
    assert(cl.x == 80.0 + 1360.0 - 220.0 && cl.y == 30.0 + 810.0 - 70.0);
    assert((wrk.x + wrk.w) - (cl.x + 70.0) == 150.0);
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, 0 }, 563, 42, wrk, 0.75);
    assert(cl.x == 80.0 + 218.0 - 563.0);
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 0 }, 563, 42, wrk, 0.75);
    assert(cl.x == 80.0 + 1360.0 - 132.0);

    // Narrow work area (smaller than vis_left = 290 and even smaller than grab_w = 120)
    // still keeps the header drag band inside `work` without inverting min_x > max_x.
    SbLinRect narrow = { 10, 0, 200, 600 };
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, 0 }, 750, 56, narrow, 1.0);
    assert(cl.x == 10.0 + 120.0 - 580.0); // band 460..580 visible inside [10, 210]
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 0 }, 750, 56, narrow, 1.0);
    assert(cl.x == 10.0 + 200.0 - 176.0); // band 56..176 visible inside [10, 210]
    SbLinRect tiny_wrk = { 0, 0, 100, 600 };
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, 0 }, 750, 56, tiny_wrk, 1.0);
    assert(cl.x == -480.0); // band 480..580 fills [0, 100]
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 0 }, 750, 56, tiny_wrk, 1.0);
    assert(cl.x == -56.0);  // band 56..156 fills [0, 100]

    // Fractional scale + rotation output helper.
    SbLinRect lr = sb_lin_wl_output_logical_rect(3840, 2160, 0, 2, 1.5);
    assert(lr.w == 2560.0 && lr.h == 1440.0);
    SbLinRect rot = sb_lin_wl_output_logical_rect(1920, 1080, 1, 1, 1.25);
    assert(rot.w == 864.0 && rot.h == 1536.0);

    // Dashed guide rasterizer: premultiplied, fades to 0 at edges, has gaps between dashes, halo darker than core.
    int32_t span = 400, thick = sb_lin_guide_strip_thickness_px(1.5);
    assert(thick == 4);
    uint32_t *buf = calloc((size_t)span * (size_t)thick, sizeof(uint32_t));
    assert(buf);
    sb_lin_guide_render_strip_argb32(buf, span, thick, true, 1.5, 100.0, 156.0);
    uint32_t max_a = 0u, zero_mid = 0u, halo_only = 0u;
    for (int32_t y = 0; y < span; y++) {
        for (int32_t x = 0; x < thick; x++) {
            uint32_t px = buf[y * thick + x];
            uint32_t a = px >> 24, c = px & 0xFFu;
            assert(c <= a); // valid premultiplied ARGB
            if (a > max_a) max_a = a;
            if (a > 0u && c == 0u) halo_only++;
        }
        if (y >= 150 && y <= 230 && (buf[y * thick + thick / 2] >> 24) == 0u) zero_mid++;
    }
    assert(max_a >= 120u && max_a <= 170u); // ~0.50 + 0.24*0.50 = 0.62 -> 158
    assert(zero_mid > 10u);                 // real gaps between 4 pt dashes at 10 pt pitch
    assert(halo_only > 0u);                 // dark flanking halo for light wallpapers
    assert((buf[0] >> 24) < 10u && (buf[(span - 1) * thick + thick / 2] >> 24) < 10u);
    free(buf);
}

// ---- 2. Persistence, permissions, strict parsing, symlink refusal, env isolation ----

static void test_persistence_store(void) {
    char tmpl[] = "/tmp/sb_lin_place_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char share[PATH_MAX], path[PATH_MAX], linkp[PATH_MAX];
    snprintf(share, sizeof(share), "%s/share", dir);
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", share);
    snprintf(linkp, sizeof(linkp), "%s/link.tsv", dir);

    SbLinRect scr = { 0, 0, 1440, 900 };
    SbLinSavedPlacement cap = sb_lin_placement_capture(
        (SbLinRect){ 345, 422, 750, 56 }, scr, true, SB_LIN_SNAP_Y_HALF, 56.0);
    assert(cap.valid && sb_lin_store_save(path, &cap));

    struct stat st;
    assert(stat(share, &st) == 0 && (st.st_mode & 0777) == 0700);
    assert(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);

    // Matches macOS v1 TSV wire format.
    char enc[128];
    assert(sb_lin_store_encode(&cap, enc, sizeof(enc)));
    assert(strcmp(enc, "v1\t1\t2\t345.00\t422.00\t56.00\n") == 0);

    // Reload and resolve at expanded 750x460 (top edge stays pinned at 422) and ui_scale 1.25.
    SbLinSavedPlacement loaded = { 0 };
    assert(sb_lin_store_load(path, &loaded));
    assert(loaded.valid && loaded.snap_x && loaded.snap_y == SB_LIN_SNAP_Y_HALF && loaded.anchor_h == 56.0);
    SbLinRect res = { 0 };
    assert(sb_lin_placement_resolve_saved(scr, scr, 750, 460, 1.0, &loaded, &res));
    assert(res.x == 345.0 && res.y == 422.0 && res.w == 750.0 && res.h == 460.0);
    // Smaller output (1024x600) clamps to keep expanded panel + drag handle reachable.
    SbLinRect small = { 0, 0, 1024, 600 };
    assert(sb_lin_placement_resolve_saved(small, small, 750, 56, 1.25, &loaded, &res));
    assert(res.w == 938.0 && res.x == 43.0 && res.y == 25.0); // free_y = 600 - 575 = 25

    // Reject malformed payloads, NULs, NaN/Inf, exponents, oversized files, and symlinks.
    const char *bad[] = {
        "", "v2\t0\t0\t1\t2\t56\n", "v1\t2\t0\t1\t2\t56\n", "v1\t0\t3\t1\t2\t56\n",
        "v1\t0\t0\tnan\t2\t56\n", "v1\t0\t0\tinf\t2\t56\n", "v1\t0\t0\t1e2\t2\t56\n",
        "v1\t0\t0\t 1\t2\t56\n", "v1\t0\t0\t0x1\t2\t56\n", "v1\t0\t0\t1\t2\t10\n",
        "v1\t0\t0\t99999\t2\t56\n", "v1\t0\t0\t1\t2\n", "v1\t0\t0\t1\t2\t56\textra\n",
        "v1\t0\t0\t1,5\t2\t56\n",
    };
    SbLinSavedPlacement out = { 0 };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!sb_lin_store_decode(bad[i], strlen(bad[i]), &out));
    }
    assert(!sb_lin_store_decode("v1\t0\t0\t1\t2\t56\0", 15u, &out));
    const char *crlf = "v1\t0\t1\t-12.50\t40.25\t56.00\r\n";
    assert(sb_lin_store_decode(crlf, strlen(crlf), &out));
    assert(out.offset_x == -12.5 && out.top_inset == 40.25 && out.snap_y == SB_LIN_SNAP_Y_THIRD);

    // Exact IEEE-754 decimal parsing (no 1-ULP drift) and -0.00 normalization.
    const char *exact = "v1\t0\t0\t0.29\t-0.00\t4096.00\n";
    assert(sb_lin_store_decode(exact, strlen(exact), &out));
    assert(out.offset_x == 0.29 && out.top_inset == 0.0 && !signbit(out.top_inset) && out.anchor_h == 4096.0);
    const char *edge = "v1\t0\t0\t-32768.00\t32768.00\t16.00\n";
    assert(sb_lin_store_decode(edge, strlen(edge), &out));
    assert(out.offset_x == -32768.0 && out.top_inset == 32768.0 && out.anchor_h == 16.0);

    // Comma LC_NUMERIC locale (when installed on the host) must not alter encode/decode.
    {
        const char *prev = setlocale(LC_NUMERIC, NULL);
        char *saved_loc = prev ? strdup(prev) : NULL;
        const char *comma_locs[] = { "de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "de_DE.utf8", "fr_FR.utf8" };
        for (size_t i = 0u; i < sizeof(comma_locs) / sizeof(comma_locs[0]); i++) {
            if (setlocale(LC_NUMERIC, comma_locs[i]) != NULL) {
                char lenc[128];
                SbLinSavedPlacement lp = { .valid = true, .offset_x = 12.29, .top_inset = -3.5, .anchor_h = 56.0 };
                assert(sb_lin_store_encode(&lp, lenc, sizeof(lenc)));
                assert(strcmp(lenc, "v1\t0\t0\t12.29\t-3.50\t56.00\n") == 0);
                assert(sb_lin_store_decode(lenc, strlen(lenc), &out));
                assert(out.offset_x == 12.29 && out.top_inset == -3.5);
                assert(!sb_lin_store_decode("v1\t0\t0\t12,29\t0\t56\n", 18u, &out));
                break;
            }
        }
        if (saved_loc) { (void)setlocale(LC_NUMERIC, saved_loc); free(saved_loc); }
    }

    // Symlink and FIFO handling: load refuses both (without blocking on FIFO via O_NONBLOCK);
    // atomic save replaces the symlink/FIFO entry itself without touching the symlink target.
    char targetp[PATH_MAX], fifop[PATH_MAX], dirp[PATH_MAX];
    snprintf(targetp, sizeof(targetp), "%s/target.txt", dir);
    snprintf(fifop, sizeof(fifop), "%s/fifo.tsv", dir);
    snprintf(dirp, sizeof(dirp), "%s/as_dir.tsv", dir);
    write_raw(targetp, "sentinel", 8u);
    assert(symlink(targetp, linkp) == 0);
    assert(!sb_lin_store_load(linkp, &out));
    assert(sb_lin_store_save(linkp, &cap));
    struct stat lst;
    assert(lstat(linkp, &lst) == 0 && S_ISREG(lst.st_mode) && (lst.st_mode & 0777) == 0600);
    {
        char tbuf[16] = { 0 };
        int tfd = open(targetp, O_RDONLY | O_CLOEXEC);
        assert(tfd >= 0 && read(tfd, tbuf, sizeof(tbuf)) == 8 && memcmp(tbuf, "sentinel", 8u) == 0);
        close(tfd);
    }
    assert(mkfifo(fifop, 0600) == 0);
    assert(!sb_lin_store_load(fifop, &out)); // must not block without a writer
    assert(sb_lin_store_save(fifop, &cap));
    assert(lstat(fifop, &lst) == 0 && S_ISREG(lst.st_mode) && (lst.st_mode & 0777) == 0600);
    assert(sb_lin_store_load(fifop, &out) && out.valid && out.snap_y == SB_LIN_SNAP_Y_HALF);
    unlink(fifop);
    unlink(targetp);

    char huge[300]; memset(huge, '1', sizeof(huge));
    write_raw(path, huge, sizeof(huge));
    assert(!sb_lin_store_load(path, &out));

    // Reject NaN/Inf/invalid save.
    SbLinSavedPlacement bad_p = cap; bad_p.offset_x = NAN;
    assert(!sb_lin_store_save(path, &bad_p));
    bad_p = cap; bad_p.top_inset = INFINITY;
    assert(!sb_lin_store_save(path, &bad_p));
    bad_p = cap; bad_p.valid = false;
    assert(!sb_lin_store_save(path, &bad_p));

    // Streaming /proc/self/cmdline isolation: skips argv[0], stops at "--", handles >8 KiB and no trailing NUL.
    {
        int mfd = memfd_create("sb-cmdline-test", MFD_CLOEXEC);
        assert(mfd >= 0);
        const char c_argv0[] = "--demo\0--background\0";
        assert(write(mfd, c_argv0, sizeof(c_argv0) - 1u) == (ssize_t)(sizeof(c_argv0) - 1u));
        assert(lseek(mfd, 0, SEEK_SET) == 0 && !sb_lin_store_cmdline_fd_isolated(mfd));

        assert(ftruncate(mfd, 0) == 0 && lseek(mfd, 0, SEEK_SET) == 0);
        const char c_dd[] = "switchblade\0--\0--demo\0";
        assert(write(mfd, c_dd, sizeof(c_dd) - 1u) == (ssize_t)(sizeof(c_dd) - 1u));
        assert(lseek(mfd, 0, SEEK_SET) == 0 && !sb_lin_store_cmdline_fd_isolated(mfd));

        assert(ftruncate(mfd, 0) == 0 && lseek(mfd, 0, SEEK_SET) == 0);
        const char c_nonul[] = "switchblade\0--headless";
        assert(write(mfd, c_nonul, sizeof(c_nonul) - 1u) == (ssize_t)(sizeof(c_nonul) - 1u));
        assert(lseek(mfd, 0, SEEK_SET) == 0 && sb_lin_store_cmdline_fd_isolated(mfd));

        assert(ftruncate(mfd, 0) == 0 && lseek(mfd, 0, SEEK_SET) == 0);
        char pad[10240]; memset(pad, 'a', sizeof(pad) - 1u); pad[sizeof(pad) - 1u] = '\0';
        assert(write(mfd, "sb\0", 3u) == 3);
        assert(write(mfd, pad, sizeof(pad)) == (ssize_t)sizeof(pad));
        assert(write(mfd, "--demo\0", 7u) == 7);
        assert(lseek(mfd, 0, SEEK_SET) == 0 && sb_lin_store_cmdline_fd_isolated(mfd));
        close(mfd);
    }

    // Env path resolution, HOME fallback, trailing slashes, "/" root, truncation, & isolation.
    char *oh = getenv("SWITCHBLADE_HOME") ? strdup(getenv("SWITCHBLADE_HOME")) : NULL;
    char *ou = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    char *od = getenv("SWITCHBLADE_DEMO") ? strdup(getenv("SWITCHBLADE_DEMO")) : NULL;
    char *ol = getenv("SWITCHBLADE_HEADLESS") ? strdup(getenv("SWITCHBLADE_HEADLESS")) : NULL;
    char resolved[PATH_MAX], expected_home[PATH_MAX], slash_dir[PATH_MAX];
    setenv("SWITCHBLADE_HOME", dir, 1);
    unsetenv("SWITCHBLADE_DEMO");
    unsetenv("SWITCHBLADE_HEADLESS");
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) && strcmp(resolved, path) == 0);
    snprintf(slash_dir, sizeof(slash_dir), "%s///", dir);
    setenv("SWITCHBLADE_HOME", slash_dir, 1);
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) && strcmp(resolved, path) == 0);
    setenv("SWITCHBLADE_HOME", "/", 1);
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) &&
           strcmp(resolved, "/share/panel-placement.tsv") == 0);
    // Exact-fit buffer succeeds; one byte short fails and clears out.
    char tiny[32];
    size_t need = strlen("/share/panel-placement.tsv") + 1u;
    assert(need <= sizeof(tiny));
    assert(!sb_lin_store_resolve_path(tiny, need - 1u, false) && tiny[0] == '\0');
    assert(sb_lin_store_resolve_path(tiny, need, false) && strcmp(tiny, "/share/panel-placement.tsv") == 0);
    // HOME fallback when SWITCHBLADE_HOME is unset.
    unsetenv("SWITCHBLADE_HOME");
    setenv("HOME", dir, 1);
    snprintf(expected_home, sizeof(expected_home), "%s/.local/share/switchblade/panel-placement.tsv", dir);
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) && strcmp(resolved, expected_home) == 0);
    setenv("HOME", "/", 1);
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) &&
           strcmp(resolved, "/.local/share/switchblade/panel-placement.tsv") == 0);
    unsetenv("HOME");
    assert(!sb_lin_store_resolve_path(resolved, sizeof(resolved), false) && resolved[0] == '\0');
    setenv("SWITCHBLADE_HOME", dir, 1);
    assert(!sb_lin_store_resolve_path(resolved, sizeof(resolved), true) && resolved[0] == '\0');
    setenv("SWITCHBLADE_DEMO", "1", 1);
    assert(!sb_lin_store_resolve_path(resolved, sizeof(resolved), false));
    setenv("SWITCHBLADE_DEMO", "0", 1);
    setenv("SWITCHBLADE_HEADLESS", "1", 1);
    assert(!sb_lin_store_resolve_path(resolved, sizeof(resolved), false));
    setenv("SWITCHBLADE_HEADLESS", "0", 1);
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false));
    assert(sb_lin_store_is_isolated_arg("--demo") && sb_lin_store_is_isolated_arg("--headless-daemon"));
    assert(!sb_lin_store_is_isolated_arg("--background"));
    restore_env("SWITCHBLADE_HOME", oh); restore_env("HOME", ou);
    restore_env("SWITCHBLADE_DEMO", od); restore_env("SWITCHBLADE_HEADLESS", ol);
    free(oh); free(ou); free(od); free(ol);

    // Reset failure propagation: EISDIR (works even as root) and EACCES (when non-root).
    assert(mkdir(dirp, 0700) == 0);
    SbLinSavedPlacement rstate = cap;
    bool rloaded = false;
    assert(!sb_lin_store_reset(&rstate, &rloaded, dirp));
    assert(rstate.valid && !rloaded);
    assert(rmdir(dirp) == 0);
    assert(sb_lin_store_reset(&rstate, &rloaded, "") && !rstate.valid && rloaded);

    assert(sb_lin_store_save(path, &cap));
    if (geteuid() != 0) {
        rstate = cap; rloaded = true;
        assert(chmod(share, 0500) == 0);
        assert(!sb_lin_store_reset(&rstate, &rloaded, path));
        assert(rstate.valid && access(path, F_OK) == 0);
        assert(chmod(share, 0700) == 0);
    }
    rstate = cap; rloaded = false;
    assert(sb_lin_store_reset(&rstate, &rloaded, path) && !rstate.valid && rloaded);
    assert(access(path, F_OK) != 0);
    assert(sb_lin_store_clear(path)); // ENOENT is success
    unlink(linkp); rmdir(share); rmdir(dir);
}

// ---- 3. X11 backend: default, drag, snap, guides, cancel, hide, onboarding, fractional, unplug, reset ----

static void init_x11_shell(LinuxShell *s, const char *store_path, float base_scale) {
    static int conn_tag = 0;
    memset(s, 0, sizeof(*s));
    s->kind = GUI2_LINUX_SURFACE_XCB;
    s->visible = true;
    s->daemon_mode = true;
    s->w_pt = 750u; s->h_pt = 56u;
    s->base_scale = base_scale; s->ui_scale = 1.0f; s->scale = base_scale;
    s->window_level = UI_WINDOW_LEVEL_FLOATING;
    s->xcb_conn = (xcb_connection_t *)&conn_tag;
    s->xcb_root = 0x100u; s->xcb_win = 0x200u;
    s->xcb_root_depth = 24u; s->xcb_white_pixel = 0x00FFFFFFu;
    s->xcb_argb_visual = 0x42u; s->xcb_cmap = 0x300u;
    s->xcb_randr_event_base = 90u;
    if (store_path) snprintf(s->placement_path, sizeof(s->placement_path), "%s", store_path);
    s->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names rn = { .rules = "evdev", .model = "pc105", .layout = "us" };
    s->xkb_map = xkb_keymap_new_from_names(s->xkb_ctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS);
    s->xkb_st = xkb_state_new(s->xkb_map);
}

static xcb_timestamp_t x11_press(LinuxShell *s, int16_t rx, int16_t ry) {
    g_ptr_held = true; g_ptr_rx = rx; g_ptr_ry = ry;
    xcb_timestamp_t ts = g_xcb_next_press_time;
    g_xcb_next_press_time += 17u;
    xcb_button_press_event_t bp = {
        .response_type = XCB_BUTTON_PRESS, .detail = 1, .time = ts, .event = s->xcb_win,
        .root_x = rx, .root_y = ry, .event_x = 100, .event_y = 20,
    };
    xcb_q_push(&bp, sizeof(bp));
    sb_sh_display_pump(s);
    return ts;
}

static void x11_move(LinuxShell *s, int16_t rx, int16_t ry) {
    g_ptr_rx = rx; g_ptr_ry = ry;
    xcb_motion_notify_event_t mn = {
        .response_type = XCB_MOTION_NOTIFY, .event = s->xcb_win,
        .root_x = rx, .root_y = ry, .state = XCB_BUTTON_MASK_1,
    };
    xcb_q_push(&mn, sizeof(mn));
    sb_sh_display_pump(s);
}

static void x11_release(LinuxShell *s, int16_t rx, int16_t ry) {
    g_ptr_held = false; g_ptr_rx = rx; g_ptr_ry = ry;
    xcb_button_release_event_t br = {
        .response_type = XCB_BUTTON_RELEASE, .detail = 1, .event = s->xcb_win,
        .root_x = rx, .root_y = ry, .state = XCB_BUTTON_MASK_1,
    };
    xcb_q_push(&br, sizeof(br));
    sb_sh_display_pump(s);
}

static void test_x11_drag_lifecycle(void) {
    char tmpl[] = "/tmp/sb_x11_place_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    // 1.5x fractional scale on 2160x1350 (logical 1440x900), top panel 45 px (30 pt), reparented WM frame 0x250.
    xcb_fake_reset();
    g_mons[0] = (OsLinMonitor){ 0, 0, 2160, 1350, 0, 0, true };
    g_nmon = 1u;
    g_has_workarea = true;
    g_workarea[0] = 0; g_workarea[1] = 45; g_workarea[2] = 2160; g_workarea[3] = 1305; // work 1440x870 pt, third = 30+290 = 320 pt
    g_panel_parent = 0x250u;

    LinuxShell s;
    init_x11_shell(&s, path, 1.5f);

    // Default preserved until first drag (PPosition set, USPosition clear).
    assert(sb_sh_display_show(&s));
    assert(g_xcb_default_pos_calls == 1u);
    assert(g_xcb_has_hints && (g_xcb_last_hints[0] & (1u << 2)) != 0u && (g_xcb_last_hints[0] & (1u << 0)) == 0u);
    assert(access(path, F_OK) != 0);

    // Cannot start drag when button is not pressed.
    assert(!sb_sh_display_start_drag(&s));

    // Onboarding (NORMAL level) drag moves panel, shows guides, but does NOT persist.
    s.window_level = UI_WINDOW_LEVEL_NORMAL;
    g_panel_x = 150; g_panel_y = 150; // logical (100, 100)
    x11_press(&s, 300, 180);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 300 + 60, 180 + 60);
    x11_release(&s, 300 + 60, 180 + 60);
    assert(!s.saved_placement.valid && access(path, F_OK) != 0);
    assert(g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);

    // Floating drag snapping to horizontal center (720 pt -> x=345 pt = 518 px)
    // and upper work-area third (320 pt -> y=292 pt = 438 px).
    s.window_level = UI_WINDOW_LEVEL_FLOATING;
    g_panel_x = 150; g_panel_y = 150; // logical (100, 100), center (475, 128)
    xcb_timestamp_t press_ts = x11_press(&s, 300, 180);
    assert(sb_sh_display_start_drag(&s));
    assert(g_xcb_last_grab_time == press_ts);
    assert(g_xcb_pending_cookies == 0u);
    // Target dx = 245 - 6 = 239 pt (359 px), dy = 192 + 5 = 197 pt (296 px) -> both within 8 pt!
    g_nev = 0u;
    g_xcb_norder = 0u;
    x11_move(&s, 300 + 359, 180 + 296);
    assert(g_nev == 0u); // motion consumed during drag
    assert(g_panel_x == (int32_t)lround(345.0 * 1.5) && g_panel_y == (int32_t)lround(292.0 * 1.5));
    assert(g_xcb_wins_alive == 2u && g_xcb_put_images >= 2u);
    assert(g_xcb_shape_input_calls == 2u); // click-through via SHAPE Input
    assert(g_xcb_last_stack_sib == 0x250u && g_xcb_last_stack_mode == XCB_STACK_MODE_BELOW);
    // Each guide strip must be restacked BELOW the WM frame strictly before its first map.
    assert(g_xcb_norder == 2u);
    for (uint32_t i = 0u; i < g_xcb_norder; i++) {
        assert(g_xcb_order[i].last_stack_seq > 0u && g_xcb_order[i].first_map_seq > 0u);
        assert(g_xcb_order[i].last_stack_seq < g_xcb_order[i].first_map_seq);
    }

    // Commit on release -> saves file, updates WM_NORMAL_HINTS with USPosition, destroys guides and ungrabs.
    g_xcb_has_hints = false;
    x11_release(&s, 300 + 359, 180 + 296);
    assert(!s.drag_active && g_xcb_wins_alive == 0u && g_xcb_pixmaps_alive == 0u && g_xcb_gcs_alive == 0u);
    assert(g_xcb_grabs == g_xcb_ungrabs);
    assert(g_xcb_has_hints && (g_xcb_last_hints[0] & ((1u << 0) | (1u << 2))) == ((1u << 0) | (1u << 2)));
    assert((int32_t)g_xcb_last_hints[1] == g_panel_x && (int32_t)g_xcb_last_hints[2] == g_panel_y);
    assert(s.saved_placement.valid && s.saved_placement.snap_x && s.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);
    assert(access(path, F_OK) == 0);

    // Escape cancels drag, restores start position, destroys guides, keeps prior saved placement.
    int32_t saved_px = g_panel_x, saved_py = g_panel_y;
    x11_press(&s, 600, 450);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 600 - 300, 450 + 150);
    assert(g_panel_x != saved_px);
    xcb_key_press_event_t esc = { .response_type = XCB_KEY_PRESS, .detail = KEY_ESC + 8u, .event = s.xcb_win };
    g_nev = 0u;
    xcb_q_push(&esc, sizeof(esc));
    sb_sh_display_pump(&s);
    assert(!s.drag_active && g_nev == 0u && g_panel_x == saved_px && g_panel_y == saved_py);
    assert(g_xcb_wins_alive == 0u && s.saved_placement.snap_x && s.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);
    x11_release(&s, 300, 600);

    // Hide mid-drag cleans up guides and ungrabs without overwriting saved placement.
    x11_press(&s, 600, 450);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 600, 450 + 200); // still snapped on X -> 1 guide alive
    assert(g_xcb_wins_alive >= 1u);
    s.visible = false;
    sb_sh_display_hide(&s);
    assert(!s.drag_active && g_xcb_wins_alive == 0u && g_xcb_pixmaps_alive == 0u && g_xcb_gcs_alive == 0u);
    assert(g_xcb_grabs == g_xcb_ungrabs);
    assert(s.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);

    // Re-show after simulated restart on a smaller single monitor (output removal + scale 1.0).
    sb_sh_display_cleanup(&s);
    g_mons[0] = (OsLinMonitor){ 0, 0, 1280, 720, 0, 0, true };
    g_nmon = 1u;
    g_has_workarea = false;
    uint32_t def_before = g_xcb_default_pos_calls;
    LinuxShell s2;
    init_x11_shell(&s2, path, 1.0f);
    assert(sb_sh_display_show(&s2));
    assert(g_xcb_default_pos_calls == def_before); // used saved placement
    assert(g_xcb_has_hints && (g_xcb_last_hints[0] & (1u << 0)) != 0u); // USPosition set for saved drag
    // 1280/2 - 375 = 265; 720/3 - 28 = 212 (fits in free_y = 720 - 460 = 260).
    assert(g_panel_x == 265 && g_panel_y == 212);

    // Non-composited 24-bit X11 uses SHAPE bounding rects and 0x00D8D8D8 instead of ARGB pixmaps.
    g_has_compositor = false;
    g_xcb_put_images = 0u;
    g_xcb_shape_bound_calls = 0u;
    x11_press(&s2, 400, 230);
    assert(sb_sh_display_start_drag(&s2));
    x11_move(&s2, 403, 230);
    assert(g_xcb_put_images == 0u && g_xcb_shape_bound_calls >= 1u && g_xcb_shape_bound_last_n > 5u);
    assert(g_xcb_last_create_bg == 0x00D8D8D8u);
    // FocusOut cancels drag, clears xcb_ptr_down, ungrabs, and destroys guide windows.
    xcb_focus_out_event_t fo = {
        .response_type = XCB_FOCUS_OUT, .event = s2.xcb_win,
        .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .mode = XCB_NOTIFY_MODE_NORMAL,
    };
    xcb_q_push(&fo, sizeof(fo));
    sb_sh_display_pump(&s2);
    assert(!s2.drag_active && !s2.xcb_ptr_down && g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);

    // RandR screen-change (output removal while visible) DURING an active drag cancels it,
    // destroys guides, ungrabs, preserves prior saved placement, and reclamps to the new output.
    x11_press(&s2, 400, 230);
    assert(sb_sh_display_start_drag(&s2));
    x11_move(&s2, 400, 230 + 180); // snapped on X (guide alive), moved off saved Y
    assert(s2.drag_active && s2.drag_xcb_grabbed && g_xcb_wins_alive >= 1u && g_panel_y != 212);
    g_mons[0] = (OsLinMonitor){ 0, 0, 900, 600, 0, 0, true };
    xcb_generic_event_t rr = { .response_type = 90u };
    xcb_q_push(&rr, sizeof(rr));
    sb_sh_display_pump(&s2);
    assert(!s2.drag_active && !s2.drag_xcb_grabbed && !s2.xcb_ptr_down);
    assert(g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);
    assert(s2.saved_placement.valid && s2.saved_placement.snap_x && s2.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);
    // 900/2 - 375 = 75; 600/3 - 28 = 172 clamped to free_y = 600 - 460 = 140.
    assert(g_panel_x == 75 && g_panel_y == 140);
    x11_release(&s2, 400, 410);
    assert(s2.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);
    g_mons[0] = (OsLinMonitor){ 0, 0, 1280, 720, 0, 0, true };

    // Reset propagates unlink failure (even mid-drag: cancels drag, restores start pos, keeps saved).
    if (geteuid() != 0) {
        x11_press(&s2, 200, 160);
        assert(sb_sh_display_start_drag(&s2));
        x11_move(&s2, 200 + 80, 160 + 40);
        assert(g_panel_x == 155 && g_panel_y == 180);
        assert(chmod(dir, 0500) == 0);
        def_before = g_xcb_default_pos_calls;
        assert(!sb_sh_display_reset_position(&s2));
        assert(!s2.drag_active && !s2.xcb_ptr_down && s2.xcb_press_time == XCB_CURRENT_TIME);
        assert(g_xcb_grabs == g_xcb_ungrabs && g_xcb_wins_alive == 0u);
        assert(g_panel_x == 75 && g_panel_y == 140);
        assert(s2.saved_placement.valid && g_xcb_default_pos_calls == def_before);
        assert(access(path, F_OK) == 0);
        assert(chmod(dir, 0700) == 0);
        x11_release(&s2, 280, 200);
    }

    // Successful reset mid-drag clears xcb_ptr_down/press_time, ungrabs, destroys guides,
    // refuses re-starting a drag without a fresh ButtonPress, clears saved file, and restores
    // default position immediately (USPosition cleared).
    x11_press(&s2, 200, 160);
    assert(sb_sh_display_start_drag(&s2));
    x11_move(&s2, 200 + 190, 160 + 40); // x = 75 + 190 = 265 (snapped on X -> guide alive)
    assert(s2.drag_active && s2.drag_xcb_grabbed && s2.xcb_ptr_down && s2.xcb_press_time != XCB_CURRENT_TIME);
    assert(g_xcb_wins_alive >= 1u);
    def_before = g_xcb_default_pos_calls;
    assert(sb_sh_display_reset_position(&s2));
    assert(!s2.drag_active && !s2.drag_xcb_grabbed && !s2.xcb_ptr_down && s2.xcb_press_time == XCB_CURRENT_TIME);
    assert(g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);
    assert(!s2.saved_placement.valid && access(path, F_OK) != 0);
    assert(g_xcb_default_pos_calls == def_before + 1u);
    assert(g_panel_x == (1280 - 750) / 2 && g_panel_y == (720 - 56) / 3);
    assert(g_xcb_has_hints && (g_xcb_last_hints[0] & (1u << 0)) == 0u);
    // Even while button 1 is still physically held, no new drag starts without a fresh press.
    assert(g_ptr_held && !sb_sh_display_start_drag(&s2));
    x11_release(&s2, 390, 200);
    assert(!s2.saved_placement.valid && access(path, F_OK) != 0);
    assert(g_xcb_pending_cookies == 0u);

    sb_sh_display_cleanup(&s2);
    rmdir(dir);
}

static void test_x11_grab_and_events(void) {
    char tmpl[] = "/tmp/sb_x11_grab_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX], dirp[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);
    snprintf(dirp, sizeof(dirp), "%s/blocked.tsv", dir);

    xcb_fake_reset();
    g_mons[0] = (OsLinMonitor){ 0, 0, 1440, 900, 0, 0, true };
    g_nmon = 1u;
    g_panel_parent = 0x250u;
    g_panel_x = 100; g_panel_y = 100;

    LinuxShell s;
    init_x11_shell(&s, path, 1.0f);

    // Grab failure (AlreadyGrabbed / InvalidTime) aborts without ungrabbing or leaving drag active.
    const uint8_t fail_statuses[2] = { XCB_GRAB_STATUS_ALREADY_GRABBED, XCB_GRAB_STATUS_INVALID_TIME };
    for (size_t i = 0u; i < 2u; i++) {
        g_xcb_grab_status = fail_statuses[i];
        uint32_t props_before = g_xcb_prop_calls;
        x11_press(&s, 200, 120);
        assert(!sb_sh_display_start_drag(&s));
        assert(!s.drag_active && !s.drag_xcb_grabbed && g_xcb_grabs == 0u && g_xcb_ungrabs == 0u);
        assert(g_xcb_prop_calls == props_before && g_xcb_pending_cookies == 0u);
        x11_release(&s, 200, 120);
    }
    assert(g_xcb_grab_attempts == 2u);
    g_xcb_grab_status = XCB_GRAB_STATUS_SUCCESS;

    // Release-before-grab race: GrabPointer succeeds, pipelined QueryPointer sees button 1 up ->
    // immediately ungrabs, clears xcb_ptr_down, skips property queries, returns false.
    {
        uint32_t props_before = g_xcb_prop_calls;
        g_xcb_release_on_grab = true;
        x11_press(&s, 200, 120);
        assert(!sb_sh_display_start_drag(&s));
        assert(!s.drag_active && !s.drag_xcb_grabbed && !s.xcb_ptr_down);
        assert(g_xcb_grabs == 1u && g_xcb_ungrabs == 1u);
        assert(g_xcb_prop_calls == props_before && g_xcb_pending_cookies == 0u);
    }

    // MotionNotify with button 1 released finishes drag, saves placement, and emits GUI2_EV_UP.
    g_panel_x = 100; g_panel_y = 100;
    x11_press(&s, 200, 120);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 250, 160);
    assert(g_panel_x == 150 && g_panel_y == 140);
    g_nev = 0u;
    g_ptr_held = false;
    xcb_motion_notify_event_t mn_up = {
        .response_type = XCB_MOTION_NOTIFY, .event = s.xcb_win,
        .root_x = 250, .root_y = 160, .event_x = 100, .event_y = 20, .state = 0u,
    };
    xcb_q_push(&mn_up, sizeof(mn_up));
    sb_sh_display_pump(&s);
    assert(!s.drag_active && !s.xcb_ptr_down && g_xcb_grabs == g_xcb_ungrabs);
    assert(g_nev == 1u && g_evs[0].kind == GUI2_EV_UP && g_evs[0].a == 100 * 16 && g_evs[0].b == 20 * 16);
    assert(s.saved_placement.valid && s.saved_placement.offset_x == 150.0 && s.saved_placement.top_inset == 140.0);

    // LeaveNotify(NotifyUngrab) while button 1 is still held does NOT cancel;
    // with button 1 up it cancels (restoring start pos, keeping saved) and emits GUI2_EV_UP + hover clear.
    x11_press(&s, 250, 160);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 250 + 195, 160); // x = 345 (snapped on X -> guide alive)
    assert(g_panel_x == 345 && g_xcb_wins_alive == 1u);
    xcb_leave_notify_event_t ln_held = {
        .response_type = XCB_LEAVE_NOTIFY, .event = s.xcb_win,
        .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .mode = XCB_NOTIFY_MODE_UNGRAB,
        .state = XCB_BUTTON_MASK_1,
    };
    xcb_q_push(&ln_held, sizeof(ln_held));
    sb_sh_display_pump(&s);
    assert(s.drag_active && g_xcb_wins_alive == 1u);
    g_nev = 0u;
    xcb_leave_notify_event_t ln_up = {
        .response_type = XCB_LEAVE_NOTIFY, .event = s.xcb_win,
        .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .mode = XCB_NOTIFY_MODE_UNGRAB,
        .event_x = 12, .event_y = 8, .state = 0u,
    };
    xcb_q_push(&ln_up, sizeof(ln_up));
    sb_sh_display_pump(&s);
    assert(!s.drag_active && !s.xcb_ptr_down && g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);
    assert(g_panel_x == 150 && g_panel_y == 140 && s.saved_placement.offset_x == 150.0);
    assert(g_nev == 2u && g_evs[0].kind == GUI2_EV_UP && g_evs[1].kind == GUI2_EV_MOVE && g_evs[1].a == -16);

    // UnmapNotify on an unrelated window is ignored; on xcb_win it cancels drag and restores position.
    x11_press(&s, 250, 160);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 250 + 195, 160);
    assert(g_xcb_wins_alive == 1u);
    xcb_unmap_notify_event_t un_other = { .response_type = XCB_UNMAP_NOTIFY, .event = s.xcb_win, .window = 0x777u };
    xcb_q_push(&un_other, sizeof(un_other));
    sb_sh_display_pump(&s);
    assert(s.drag_active && g_xcb_wins_alive == 1u);
    xcb_unmap_notify_event_t un_self = { .response_type = XCB_UNMAP_NOTIFY, .event = s.xcb_win, .window = s.xcb_win };
    xcb_q_push(&un_self, sizeof(un_self));
    sb_sh_display_pump(&s);
    assert(!s.drag_active && !s.xcb_ptr_down && g_xcb_wins_alive == 0u && g_xcb_grabs == g_xcb_ungrabs);
    assert(g_panel_x == 150 && s.saved_placement.offset_x == 150.0);

    // Reparented WM with _NET_FRAME_EXTENTS = { left=2, right=2, top=20, bottom=2 }:
    // ConfigureWindow receives outer frame origin (NorthWestGravity), avoiding drift on move/cancel/commit.
    g_has_frame_extents = true;
    g_frame_extents[0] = 2u; g_frame_extents[1] = 2u; g_frame_extents[2] = 20u; g_frame_extents[3] = 2u;
    g_panel_x = 102; g_panel_y = 120; // client origin; outer frame at (100, 100)
    x11_press(&s, 200, 140);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 210, 145);
    assert(g_panel_cfg_x == 110 && g_panel_cfg_y == 105 && g_panel_x == 112 && g_panel_y == 125);
    xcb_key_press_event_t esc = { .response_type = XCB_KEY_PRESS, .detail = KEY_ESC + 8u, .event = s.xcb_win };
    xcb_q_push(&esc, sizeof(esc));
    sb_sh_display_pump(&s);
    assert(g_panel_cfg_x == 100 && g_panel_cfg_y == 100 && g_panel_x == 102 && g_panel_y == 120);
    x11_release(&s, 210, 145);
    x11_press(&s, 200, 140);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 210, 145);
    x11_release(&s, 210, 145);
    assert((int32_t)g_xcb_last_hints[1] == 110 && (int32_t)g_xcb_last_hints[2] == 105);
    assert(s.saved_placement.offset_x == 112.0 && s.saved_placement.top_inset == 125.0);
    // Re-show while still reparented subtracts _NET_FRAME_EXTENTS for both ConfigureWindow and
    // WM_NORMAL_HINTS so the client stays at (112, 125) instead of drifting to (114, 145).
    s.visible = false;
    sb_sh_display_hide(&s);
    g_panel_cfg_x = 0; g_panel_cfg_y = 0; g_panel_x = 0; g_panel_y = 0;
    g_xcb_has_hints = false;
    assert(sb_sh_display_show(&s));
    s.visible = true;
    assert(g_panel_cfg_x == 110 && g_panel_cfg_y == 105 && g_panel_x == 112 && g_panel_y == 125);
    assert(s.xcb_win_x == 112 && s.xcb_win_y == 125);
    assert(g_xcb_has_hints && (g_xcb_last_hints[0] & (1u << 0)) != 0u);
    assert((int32_t)g_xcb_last_hints[1] == 110 && (int32_t)g_xcb_last_hints[2] == 105);
    // Re-show after WM withdraws (reparents back to root) and clears _NET_FRAME_EXTENTS keeps
    // the snapshotted reparented extents so re-framing under NorthWestGravity does not drift.
    s.visible = false;
    sb_sh_display_hide(&s);
    g_panel_parent = 0x100u;
    g_has_frame_extents = false;
    g_panel_cfg_x = 0; g_panel_cfg_y = 0;
    assert(sb_sh_display_show(&s));
    assert(g_panel_cfg_x == 110 && g_panel_cfg_y == 105);
    assert((int32_t)g_xcb_last_hints[1] == 110 && (int32_t)g_xcb_last_hints[2] == 105);
    assert(s.xcb_win_x == 112 && s.xcb_win_y == 125);
    // If a fresh shell loads saved placement (never dragged), gets framed with {4,4,24,4},
    // hides (snapshots extents), and is withdrawn before re-show, re-show uses {4,24}.
    {
        LinuxShell sf;
        init_x11_shell(&sf, path, 1.0f);
        g_panel_parent = 0x250u;
        g_has_frame_extents = true;
        g_frame_extents[0] = 4u; g_frame_extents[1] = 4u; g_frame_extents[2] = 24u; g_frame_extents[3] = 4u;
        sf.visible = false;
        assert(sb_sh_display_show(&sf));
        sf.visible = true;
        assert(g_panel_cfg_x == 108 && g_panel_cfg_y == 101 && g_panel_x == 112 && g_panel_y == 125);
        // Simulate WM changing extents to {6,6,28,6} while mapped, then hiding and withdrawing.
        g_frame_extents[0] = 6u; g_frame_extents[2] = 28u;
        sf.visible = false;
        sb_sh_display_hide(&sf);
        g_panel_parent = 0x100u;
        g_has_frame_extents = false;
        assert(sb_sh_display_show(&sf));
        assert(g_panel_cfg_x == 106 && g_panel_cfg_y == 97);
        assert((int32_t)g_xcb_last_hints[1] == 106 && (int32_t)g_xcb_last_hints[2] == 97);
        // Once mapped directly under root (non-reparenting WM), cached extents are cleared.
        sf.visible = true;
        sb_sh_display_apply_size(&sf, true, false);
        assert(g_panel_cfg_x == 112 && g_panel_cfg_y == 125 && !sf.xcb_was_reparented);
        assert(sf.xcb_ext_left == 0 && sf.xcb_ext_top == 0);
        // Non-reparenting WM never subtracts _NET_FRAME_EXTENTS (matches drag_start).
        g_has_frame_extents = true;
        sf.visible = false;
        assert(sb_sh_display_show(&sf));
        assert(g_panel_cfg_x == 112 && g_panel_cfg_y == 125);
        // Default/no-saved re-show while reparented also subtracts _NET_FRAME_EXTENTS.
        g_panel_parent = 0x250u;
        g_frame_extents[0] = 2u; g_frame_extents[2] = 20u;
        sf.saved_placement = (SbLinSavedPlacement){ 0 };
        sf.placement_loaded = true;
        sf.visible = true;
        assert(sb_sh_display_show(&sf));
        int32_t def_x = (1440 - 750) / 2, def_y = (900 - 56) / 3;
        assert(g_panel_cfg_x == def_x - 2 && g_panel_cfg_y == def_y - 20);
        assert(g_panel_x == def_x && g_panel_y == def_y);
        sb_sh_display_cleanup(&sf);
        assert(!sf.xcb_was_reparented && sf.xcb_ext_left == 0 && sf.xcb_ext_top == 0);
    }
    g_panel_parent = 0x250u;
    g_has_frame_extents = false;
    s.visible = true;

    // INT16 clamping on ConfigureWindow when dragging near INT16_MAX.
    g_mons[0] = (OsLinMonitor){ 32000, 0, 2000, 900, 0, 0, true };
    g_panel_x = 32500; g_panel_y = 100;
    x11_press(&s, 32000, 120);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 32700, 120); // target 33200 -> clamped to INT16_MAX (32767)
    assert(g_panel_cfg_x == INT16_MAX);
    // Cleanup mid-drag ungrabs, destroys guides, and resets cached atoms.
    assert(s.drag_active && s.drag_xcb_grabbed && s.xcb_place_atoms.probed);
    sb_sh_display_cleanup(&s);
    assert(!s.drag_active && !s.drag_xcb_grabbed && !s.xcb_place_atoms.probed);
    assert(g_xcb_grabs == g_xcb_ungrabs && g_xcb_wins_alive == 0u && g_xcb_pending_cookies == 0u);

    // SHAPE 1.0 (no ShapeInput): snapping still works, but no non-click-through guide window is created.
    g_mons[0] = (OsLinMonitor){ 0, 0, 1440, 900, 0, 0, true };
    g_shape_maj = 1u; g_shape_min = 0u;
    for (int comp = 0; comp < 2; comp++) {
        g_has_compositor = (comp == 1);
        LinuxShell s_noin;
        init_x11_shell(&s_noin, NULL, 1.0f);
        g_panel_x = 340; g_panel_y = 100;
        x11_press(&s_noin, 400, 120);
        assert(sb_sh_display_start_drag(&s_noin));
        assert(s_noin.xcb_has_shape && !s_noin.xcb_has_shape_input);
        x11_move(&s_noin, 404, 120); // snaps to 345
        assert(g_panel_x == 345 && g_xcb_wins_alive == 0u);
        x11_release(&s_noin, 404, 120);
        sb_sh_display_cleanup(&s_noin);
    }

    // Non-composited 16-bit root uses xcb_white_pixel instead of 24-bit 0x00D8D8D8.
    g_shape_maj = 1u; g_shape_min = 1u;
    g_has_compositor = false;
    {
        LinuxShell s16;
        init_x11_shell(&s16, NULL, 1.0f);
        s16.xcb_root_depth = 16u;
        s16.xcb_white_pixel = 0x0000FFFFu;
        g_panel_x = 340; g_panel_y = 100;
        x11_press(&s16, 400, 120);
        assert(sb_sh_display_start_drag(&s16));
        x11_move(&s16, 404, 120);
        assert(g_xcb_wins_alive == 1u && g_xcb_last_create_bg == 0x0000FFFFu);
        x11_release(&s16, 404, 120);
        sb_sh_display_cleanup(&s16);
    }

    // Root-safe reset failure propagation on X11 and headless (EISDIR).
    assert(mkdir(dirp, 0700) == 0);
    {
        LinuxShell sr;
        init_x11_shell(&sr, dirp, 1.0f);
        sr.saved_placement = (SbLinSavedPlacement){ .valid = true, .offset_x = 50.0, .top_inset = 60.0, .anchor_h = 56.0 };
        sr.placement_loaded = true;
        g_panel_x = 50; g_panel_y = 60;
        assert(!sb_sh_display_reset_position(&sr) && sr.saved_placement.valid && g_panel_x == 50);
        sr.headless = true;
        assert(!sb_sh_display_reset_position(&sr) && sr.saved_placement.valid);
        sr.headless = false;
        sb_sh_display_cleanup(&sr);
    }
    assert(g_xcb_pending_cookies == 0u && g_xcb_grabs == g_xcb_ungrabs);
    rmdir(dirp); unlink(path); rmdir(dir);
}

static void test_x11_multimon_and_struts(void) {
    char tmpl[] = "/tmp/sb_x11_mm_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    // 3 monitors with gaps: Mon 0 [0,1920) primary, Mon 1 [2000,3920), Mon 2 [4020,5940).
    xcb_fake_reset();
    g_mons[0] = (OsLinMonitor){ 0, 0, 1920, 1080, 0, 0, true };
    g_mons[1] = (OsLinMonitor){ 2000, 0, 1920, 1080, 0, 0, false };
    g_mons[2] = (OsLinMonitor){ 4020, 0, 1920, 1080, 0, 0, false };
    g_nmon = 3u;
    g_root_geom_w = 5940u; g_root_geom_h = 1080u;
    g_has_cur_desk = true; g_cur_desk = 1u;

    // Client 0: 30 px top bar spanning Mon 1 only, on current desktop 1.
    g_clients[0] = (FakeX11Client){
        .win = 0x501u, .has_desk = true, .desk = 1u, .has_sp = true,
        .sp = { 0, 0, 30, 0, 0, 0, 0, 0, 2000, 3919, 0, 0 },
    };
    // Client 1: hidden 200 px top bar on Mon 1 -> must be ignored.
    g_clients[1] = (FakeX11Client){
        .win = 0x502u, .has_desk = true, .desk = 0xFFFFFFFFu, .has_sp = true, .hidden = true,
        .sp = { 0, 0, 200, 0, 0, 0, 0, 0, 2000, 3919, 0, 0 },
    };
    // Client 2: 150 px top bar on desktop 2 -> must be ignored.
    g_clients[2] = (FakeX11Client){
        .win = 0x503u, .has_desk = true, .desk = 2u, .has_sp = true,
        .sp = { 0, 0, 150, 0, 0, 0, 0, 0, 2000, 3919, 0, 0 },
    };
    // Clients 3..15: 13 ordinary windows without struts (proves O(1) pipelined roundtrips).
    for (uint32_t i = 3u; i < 16u; i++) {
        g_clients[i] = (FakeX11Client){ .win = 0x510u + i, .has_desk = true, .desk = 1u };
    }
    g_nclients = 16u;

    // Save snapped (center X, upper work-area third Y) placement.
    SbLinSavedPlacement saved = {
        .valid = true, .snap_x = true, .snap_y = SB_LIN_SNAP_Y_THIRD, .anchor_h = 56.0,
    };
    assert(sb_lin_store_save(path, &saved));

    LinuxShell s;
    init_x11_shell(&s, path, 1.0f);
    s.xcb_net_active = ATOM_NET_ACTIVE_WINDOW;

    // Pointer on Mon 1: work_y = 30, work_h = 1050 -> third = 30 + 350 = 380 -> y = 352; x = 2000 + 585 = 2585.
    g_ptr_rx = 2500; g_ptr_ry = 500;
    g_xcb_roundtrips = 0u; g_xcb_intern_calls = 0u;
    assert(sb_sh_display_show(&s));
    assert(g_panel_x == 2585 && g_panel_y == 352);
    assert(g_xcb_pending_cookies == 0u);
    assert(g_xcb_intern_calls == 11u);
    // 1 (intern batch) + 1 (root props) + 1 (16 clients' struts) + 1 (pointer + active win) = 4 RTs.
    assert(g_xcb_roundtrips <= 4u);

    // Second show with pointer on Mon 2: 0 intern calls, <= 3 RTs, Mon 1's strut does NOT affect Mon 2.
    // Mon 2: third = 1080/3 = 360 -> y = 332; x = 4020 + 585 = 4605.
    g_ptr_rx = 4500; g_ptr_ry = 500;
    g_xcb_roundtrips = 0u; g_xcb_intern_calls = 0u;
    assert(sb_sh_display_show(&s));
    assert(g_panel_x == 4605 && g_panel_y == 332);
    assert(g_xcb_intern_calls == 0u && g_xcb_roundtrips <= 3u && g_xcb_pending_cookies == 0u);

    // Pointer in gap [3920, 4020) falls back to _NET_ACTIVE_WINDOW on Mon 1; also test
    // _NET_CLIENT_LIST_STACKING fallback when _NET_CLIENT_LIST is absent.
    g_clients_in_stacking_only = true;
    g_ptr_rx = 3960; g_ptr_ry = 500;
    g_active_win = 0x600u; g_active_x = 2200; g_active_y = 200; g_active_w = 400; g_active_h = 300;
    assert(sb_sh_display_show(&s));
    assert(g_panel_x == 2585 && g_panel_y == 352 && g_xcb_pending_cookies == 0u);
    // Active window == self falls back to primary (Mon 0: x = 585, y = 332).
    g_active_win = s.xcb_win;
    assert(sb_sh_display_show(&s));
    assert(g_panel_x == 585 && g_panel_y == 332 && g_xcb_pending_cookies == 0u);
    g_clients_in_stacking_only = false;
    g_active_win = XCB_NONE;

    // Legacy _NET_WM_STRUT (4 cardinals) is honored when _NET_WM_STRUT_PARTIAL is absent.
    g_clients[0] = (FakeX11Client){ .win = 0x501u, .has_s = true, .s = { 0, 0, 60, 0 } };
    g_ptr_rx = 4500; g_ptr_ry = 500;
    assert(sb_sh_display_show(&s));
    // work_y = 60, work_h = 1020 -> third = 60 + 340 = 400 -> y = 372.
    assert(g_panel_x == 4605 && g_panel_y == 372 && g_xcb_pending_cookies == 0u);
    // Restore Mon 1-only 30 px partial strut for drag-gap test.
    g_clients[0] = (FakeX11Client){
        .win = 0x501u, .has_desk = true, .desk = 1u, .has_sp = true,
        .sp = { 0, 0, 30, 0, 0, 0, 0, 0, 2000, 3919, 0, 0 },
    };

    // Dragging from Mon 1 into the gap [3920, 4020) keeps Mon 1 (never teleports to Mon 0).
    g_panel_x = 3400; g_panel_y = 200; // center 3775 (on Mon 1)
    x11_press(&s, 3775, 220);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 3785, 220); // establishes last_screen = Mon 1
    assert(g_panel_x == 3410);
    x11_move(&s, 3960, 220); // both center (3960) and pointer (3960) in gap [3920, 4020)
    assert(g_panel_x == 3960 - 375 && s.drag_snap.last_screen.x == 2000.0);
    // Continuing into Mon 2 switches to Mon 2 and snaps using Mon 2's full 1080 height.
    x11_move(&s, 4980, 220 + 132); // center 4980 == 4020 + 960; y = 332 (center 360)
    assert(g_panel_x == 4605 && g_panel_y == 332 && s.drag_snap.last_screen.x == 4020.0);
    x11_release(&s, 4980, 352);

    // First motion jumping straight into the gap (last_screen empty) picks nearest monitor (Mon 2, not Mon 0).
    g_panel_x = 3400; g_panel_y = 200;
    x11_press(&s, 3775, 220);
    assert(sb_sh_display_start_drag(&s));
    x11_move(&s, 4000, 220); // 20 px from Mon 2, 80 px from Mon 1, 2080 px from Mon 0
    assert(s.drag_snap.last_screen.x == 4020.0 && g_panel_x == 4000 - 375);
    x11_release(&s, 4000, 220);

    // Exceeding SB_X11_MAX_STRUTS (32) still drains every pipelined GetProperty cookie.
    g_nclients = 40u;
    for (uint32_t i = 0u; i < g_nclients; i++) {
        g_clients[i] = (FakeX11Client){
            .win = 0x700u + i, .has_desk = true, .desk = 1u, .has_sp = true,
            .sp = { 0, 0, 24, 0, 0, 0, 0, 0, 2000, 3919, 0, 0 },
        };
    }
    g_ptr_rx = 2500; g_ptr_ry = 500;
    assert(sb_sh_display_show(&s));
    assert(g_xcb_pending_cookies == 0u);

    sb_sh_display_cleanup(&s);
    unlink(path); rmdir(dir);
}

// ---- 4. Wayland layer-shell: anchors/margins, configure verify, sync, fractional, output removal, reset ----

static void init_wl_layer_shell_ex(LinuxShell *s, const char *store_path, bool with_rel_ptr) {
    memset(s, 0, sizeof(*s));
    s->kind = GUI2_LINUX_SURFACE_WAYLAND;
    s->daemon_mode = true; s->visible = true;
    s->w_pt = 750u; s->h_pt = 56u;
    s->base_scale = 1.0f; s->ui_scale = 1.0f; s->scale = 1.0f;
    s->window_level = UI_WINDOW_LEVEL_FLOATING;
    s->wl_out_scale = 1;
    s->gpu = &g_fake_gpu;
    if (store_path) snprintf(s->placement_path, sizeof(s->placement_path), "%s", store_path);
    s->wl_dpy = (struct wl_display *)wl_alloc(&wl_display_interface, 1u);
    s->wl_reg = (struct wl_registry *)wl_alloc(&wl_registry_interface, 1u);
    s->wl_comp = (struct wl_compositor *)wl_alloc(&wl_compositor_interface, 4u);
    s->wl_shm = (struct wl_shm *)wl_alloc(&wl_shm_interface, 1u);
    s->wl_seat = (struct wl_seat *)wl_alloc(&wl_seat_interface, 7u);
    s->wl_ptr = (struct wl_pointer *)wl_alloc(&wl_pointer_interface, 7u);
    s->wl_viewporter = (struct sb_wp_viewporter *)wl_alloc(&sb_wp_viewporter_interface, 1u);
    s->wl_frac_mgr = (struct sb_wp_fractional_scale_manager_v1 *)wl_alloc(&sb_wp_fractional_scale_manager_v1_interface, 1u);
    s->wl_layer_shell = (struct sb_zwlr_layer_shell_v1 *)wl_alloc(&sb_zwlr_layer_shell_v1_interface, 4u);
    s->wl_layer_shell_ver = 4u;
    if (with_rel_ptr) {
        sb_sh_wl_bind_ext_global(s, s->wl_reg, 99u, "zwp_relative_pointer_manager_v1", 1u);
        assert(s->wl_rel_ptr_mgr != NULL);
    }
}

static void init_wl_layer_shell(LinuxShell *s, const char *store_path) {
    init_wl_layer_shell_ex(s, store_path, true);
}

static void wl_send_layer_cfg(struct sb_zwlr_layer_surface_v1 *ls, uint32_t ser, uint32_t w, uint32_t h) {
    FakeWl *f = wl_as(ls);
    const struct sb_zwlr_layer_surface_v1_listener *l = f->listener;
    l->configure(f->ldata, ls, ser, w, h);
}

static void wl_create_and_map_single(LinuxShell *s, uint32_t out_w, uint32_t out_h) {
    s->visible = true;
    s->configured = false;
    s->wl_surf = wl_compositor_create_surface(s->wl_comp);
    int32_t lw = 0, lh = 0;
    sb_sh_wl_setup_surface_scale(s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(s, lw, lh, true));
    sb_sh_wl_initial_commit(s);
    wl_send_layer_cfg(s->wl_backdrops[0].layer, 1u, out_w, out_h);
    wl_send_layer_cfg(s->wl_layer_surf, 2u, (uint32_t)lw, (uint32_t)lh);
    sb_sh_display_flush_present(s, true);
    const struct wl_surface_listener *sl = wl_as(s->wl_surf)->listener;
    if (s->wl_outputs[0].proxy) sl->enter(s, s->wl_surf, s->wl_outputs[0].proxy);
}

static void test_wayland_layer_shell_placement(void) {
    // Verify zwp_relative_pointer_v1 protocol descriptor wire metadata.
    assert(strcmp(sb_zwp_relative_pointer_manager_v1_interface.name, "zwp_relative_pointer_manager_v1") == 0);
    assert(sb_zwp_relative_pointer_manager_v1_interface.method_count == 2);
    assert(strcmp(sb_zwp_relative_pointer_manager_v1_interface.methods[1].signature, "no") == 0);
    assert(strcmp(sb_zwp_relative_pointer_v1_interface.name, "zwp_relative_pointer_v1") == 0);
    assert(sb_zwp_relative_pointer_v1_interface.event_count == 1);
    assert(strcmp(sb_zwp_relative_pointer_v1_interface.events[0].signature, "uuffff") == 0);

    char tmpl[] = "/tmp/sb_wl_place_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell(&s, path);
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    sb_sh_wl_output_add(&s, s.wl_reg, 20u, 3u);
    // Output 10: 1920x1080; Output 20: 1000x600.
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    int32_t lw = 0, lh = 0;
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    FakeWl *pls = wl_as(s.wl_layer_surf);
    FakeWl *psurf = wl_as(s.wl_surf);
    // Consistent full-output coordinate system: backdrop and panel both use exclusive_zone = -1.
    assert(pls->excl_zone == -1);
    assert(wl_as(s.wl_backdrops[0].layer)->excl_zone == -1);
    // Default before first drag is unanchored (0) with zero margins.
    assert(pls->anchor == 0u && pls->margin_top == 0 && pls->margin_left == 0);
    assert(psurf->commits == 1u);

    // Configure backdrops and panel on output 10 (fractional scale 1.5 -> 180/120).
    wl_send_layer_cfg(s.wl_backdrops[0].layer, 1u, 1920u, 1080u);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 2u, 1000u, 600u);
    const struct wl_surface_listener *sl = wl_as(s.wl_surf)->listener;
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(s.wl_active_output_name == 10u);
    const struct sb_wp_fractional_scale_v1_listener *fl = wl_as(s.wl_frac_scale)->listener;
    fl->preferred_scale(&s, s.wl_frac_scale, 180u); // 1.5x
    assert(fabsf(s.base_scale - 1.5f) < 0.001f);
    wl_send_layer_cfg(s.wl_layer_surf, 3u, 750u, 56u);
    assert(s.wl_layer_place.verified);
    // No extra wl_surface_commit before first presented buffer!
    assert(psurf->commits == 1u && !s.wl_has_buffer);
    // Centered origin on 1920x1080: ((1920-750)/2 = 585, (1080-56)/2 = 512).
    assert(s.wl_layer_place.origin_x == 585.0 && s.wl_layer_place.origin_y == 512.0);
    // Failed present (e.g. Outdated/Lost) must NOT mark buffer attached or clear deferred resize.
    assert(s.wl_resize_deferred);
    sb_sh_display_flush_present(&s, false);
    assert(!s.wl_has_buffer && s.wl_resize_deferred && psurf->commits == 1u);
    // Present frame 0 (marks buffer attached and clears deferred resize from preferred_scale).
    sb_sh_display_flush_present(&s, true);
    assert(s.wl_has_buffer && !s.wl_resize_deferred);

    // Live drag via zwp_relative_pointer_v1 to (1000, 100): delta (+415, -412).
    ptr_l.enter(&s, NULL, 10u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 11u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    assert(s.wl_rel_ptr != NULL && s.wl_rel_sync != NULL);
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 415.0, -412.0);
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT));
    assert(pls->margin_left == 1000 && pls->margin_top == 100);
    assert(s.wl_drag_sync != NULL);
    // Second relative motion while sync is in flight is queued/coalesced.
    wl_send_rel_motion(&s, 10.0, 0.0);
    assert(pls->margin_left == 1000 && s.wl_drag_has_queued);
    // Dispatching sync.done inside sb_sh_wayland_prepare_read flushes queued motion immediately
    // (no stall across poll()).
    g_wl_prepare_read_busy = 1;
    g_wl_dispatch_sync_shell = &s;
    assert(sb_sh_wayland_prepare_read(&s));
    assert(pls->margin_left == 1010 && pls->margin_top == 100 && !s.wl_drag_has_queued);
    assert(s.wl_drag_sync != NULL);
    wl_fire_sync(&s);
    // Stale pre-move surface-local wl_pointer.motion after sync.done MUST NOT feed back!
    ptr_l.motion(&s, NULL, 3u, wl_fixed_from_int(525), wl_fixed_from_int(-392));
    ptr_l.motion(&s, NULL, 4u, wl_fixed_from_int(525), wl_fixed_from_int(-392));
    assert(pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.button(&s, NULL, 12u, 5u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && s.wl_rel_ptr == NULL && s.wl_drag_sync == NULL);
    assert(s.saved_placement.valid && !s.saved_placement.snap_x);
    assert(s.saved_placement.offset_x == 1010.0 && s.saved_placement.top_inset == 100.0);

    // Configure verification: wider configure (1200) at left=1010 on 1920 acks, reclamps to 720,
    // and commits ack_configure + new margin; follow-up configure commits ack and marks verified.
    uint32_t c_before = psurf->commits;
    wl_send_layer_cfg(s.wl_layer_surf, 4u, 1200u, 56u);
    assert(pls->acked_serial == 4u && pls->ack_seq < psurf->last_commit_seq);
    assert(psurf->commits == c_before + 1u);
    assert(pls->margin_left == 720 && s.wl_layer_place.pending_cfg && !s.wl_layer_place.verified);
    wl_send_layer_cfg(s.wl_layer_surf, 5u, 1200u, 56u);
    assert(pls->acked_serial == 5u && pls->ack_seq < psurf->last_commit_seq);
    assert(psurf->commits == c_before + 2u);
    assert(s.wl_layer_place.verified && pls->margin_left == 720);

    // Drag to horizontal center + upper third (360 -> top 332) shows LAYER_TOP click-through guides
    // with exclusive_zone = -1 on the active output, then hide mid-drag with sync in flight.
    sb_sh_wl_layer_apply_saved(&s, true);
    assert(pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.enter(&s, NULL, 20u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 21u, 10u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, -425.0, 232.0);
    assert(pls->anchor == SB_WLR_ANCHOR_TOP && pls->margin_left == 0 && pls->margin_top == 332);
    assert(s.wl_drag_sync != NULL);
    assert(s.wl_guide_x.layer && s.wl_guide_y.layer);
    assert(wl_as(s.wl_guide_x.layer)->layer == SB_WLR_LAYER_TOP);
    assert(wl_as(s.wl_guide_x.layer)->excl_zone == -1);
    assert(wl_as(s.wl_guide_y.layer)->excl_zone == -1);
    assert(wl_as(s.wl_guide_x.layer)->output_arg == s.wl_outputs[0].proxy);
    assert(wl_as(s.wl_guide_x.layer)->kbd_mode == SB_WLR_KBD_NONE);
    assert(wl_as(s.wl_guide_x.surf)->has_empty_input_region);
    // Guide attaches buffer only after configure.
    assert(wl_as(s.wl_guide_x.surf)->attached_buf == NULL);
    wl_send_layer_cfg(s.wl_guide_x.layer, 6u, 3u, 1080u);
    assert(s.wl_guide_x.bufs[0].buf != NULL && s.wl_guide_x.bufs[0].busy);
    assert(wl_as(s.wl_guide_x.surf)->attached_buf == s.wl_guide_x.bufs[0].buf);
    // Queue another motion behind the in-flight sync, then hide.
    wl_send_rel_motion(&s, 50.0, 0.0);
    assert(s.wl_drag_has_queued);
    struct wl_callback *stale_sync = s.wl_drag_sync;
    struct sb_zwp_relative_pointer_v1 *stale_rp = s.wl_rel_ptr;
    s.visible = false;
    sb_sh_display_hide(&s);
    assert(!s.drag_active && !s.wl_drag_has_queued && s.wl_active_output_name == 0u);
    assert(s.wl_guide_x.surf == NULL && s.wl_guide_y.surf == NULL);
    assert(wl_count_alive(&wl_surface_interface) == 0u);
    assert(wl_count_alive(&wl_buffer_interface) == 0u);
    assert(wl_count_alive(&wl_callback_interface) == 0u);
    assert(wl_count_alive(&sb_zwp_relative_pointer_v1_interface) == 0u);
    // Stale callbacks after hide are safe no-ops.
    sb_sh_wl_drag_sync_done(&s, stale_sync, 99u);
    sb_sh_wl_rel_motion(&s, stale_rp, 0u, 0u, wl_fixed_from_int(10), 0, 0, 0);
    assert(s.saved_placement.offset_x == 1010.0 && !s.saved_placement.snap_x);

    // Re-create window (hide/show + reload from disk): active output is NOT stale (0u), so on
    // 2 outputs it stays centered until wl_surface.enter identifies the hosting output.
    s.saved_placement = (SbLinSavedPlacement){ 0 };
    s.placement_loaded = false;
    s.visible = true;
    s.configured = false;
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    pls = wl_as(s.wl_layer_surf);
    wl_send_layer_cfg(s.wl_backdrops[0].layer, 7u, 1920u, 1080u);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 8u, 1000u, 600u);
    assert(s.wl_active_output_name == 0u && pls->anchor == 0u);
    assert(sb_sh_wl_active_output_proxy(&s) == NULL);
    wl_send_layer_cfg(s.wl_layer_surf, 9u, 750u, 56u);
    sb_sh_display_flush_present(&s, true);
    // Refuses drag until wl_surface.enter disambiguates the 2 outputs.
    ptr_l.enter(&s, NULL, 24u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 25u, 14u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(!sb_sh_display_start_drag(&s));
    ptr_l.button(&s, NULL, 26u, 14u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    // Enter output 10 -> saved (1010, 100) applies.
    sl = wl_as(s.wl_surf)->listener;
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(pls->margin_left == 1010 && pls->margin_top == 100);

    // Escape restores (1010, 100) and does not save.
    g_wl_auto_sync = true;
    ptr_l.button(&s, NULL, 27u, 15u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, -100.0, 180.0);
    assert(pls->margin_left == 910 && pls->margin_top == 280);
    g_nev = 0u;
    kbd_l.key(&s, NULL, 28u, 17u, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED);
    assert(!s.drag_active && g_nev == 0u && pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.button(&s, NULL, 29u, 18u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(s.saved_placement.offset_x == 1010.0 && s.saved_placement.top_inset == 100.0);

    // Remove output 10 -> only output 20 (1000x600) remains, reclamps to (250, 100).
    sb_sh_wl_output_remove(&s, 10u);
    assert(s.wl_active_output_name == 0u);
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT));
    assert(pls->margin_left == 250 && pls->margin_top == 100);

    // Reset clears saved file and restores unanchored centered default.
    assert(sb_sh_display_reset_position(&s));
    assert(!s.saved_placement.valid && access(path, F_OK) != 0);
    assert(pls->anchor == 0u && pls->margin_top == 0 && pls->margin_left == 0);

    // Layer-shell with unknown output size refuses start_drag rather than silently doing nothing.
    sb_sh_wl_output_remove(&s, 20u);
    ptr_l.enter(&s, NULL, 30u, s.wl_surf, wl_fixed_from_int(50), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 31u, 20u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(!sb_sh_display_start_drag(&s));

    s.visible = false;
    sb_sh_display_hide(&s);
    sb_sh_wl_destroy_ext_globals(&s);
    assert(wl_count_alive(&sb_zwp_relative_pointer_manager_v1_interface) == 0u);
    rmdir(dir);
}

// ---- 4b. Wayland guide wl_shm buffer release gating, coalescing, resize, and teardown ----

static void test_wayland_guide_delayed_release(void) {
    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell(&s, NULL);
    SbWlGuideStrip *g = &s.wl_guide_x;

    // Pre-configure updates coalesce without allocating or attaching any wl_buffer.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 20.0, 76.0);
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 40.0, 96.0);
    FakeWl *gsurf = wl_as(g->surf);
    FakeWl *glayer = wl_as(g->layer);
    FakeWl *gvp = wl_as(g->viewport);
    assert(g->pending && !g->configured && g_wl_bufs_created == 0u && gsurf->attaches == 0u);
    assert(gsurf->commits == 1u); // initial role commit only; band-only update coalesced

    // First configure allocates slot 0, renders (40, 96), attaches, and marks slot 0 busy.
    wl_send_layer_cfg(g->layer, 1u, 3u, 400u);
    assert(!g->pending && g_wl_bufs_created == 1u && gsurf->attaches == 1u);
    assert(g->bufs[0].busy && !g->bufs[1].buf && gsurf->attached_buf == g->bufs[0].buf);
    struct wl_buffer *b0 = g->bufs[0].buf;
    size_t nbytes = g->bufs[0].data_bytes;
    uint32_t *snap0 = malloc(nbytes);
    uint32_t *snap1 = malloc(nbytes);
    uint32_t *expect = malloc(nbytes);
    assert(snap0 && snap1 && expect);
    memcpy(snap0, g->bufs[0].data, nbytes);
    sb_lin_guide_render_strip_argb32(expect, 400, 3, true, 1.0, 40.0, 96.0);
    assert(memcmp(snap0, expect, nbytes) == 0);

    // Repeat configure while idle/busy does not re-attach or mutate slot 0.
    uint32_t commits_before = gsurf->commits;
    wl_send_layer_cfg(g->layer, 2u, 3u, 400u);
    assert(gsurf->attaches == 1u && gsurf->commits == commits_before + 1u);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);

    // Second update while slot 0 is still unreleased allocates slot 1 without touching slot 0.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 120.0, 176.0);
    assert(!g->pending && g_wl_bufs_created == 2u && gsurf->attaches == 2u);
    assert(g->bufs[0].busy && g->bufs[1].busy && gsurf->attached_buf == g->bufs[1].buf);
    struct wl_buffer *b1 = g->bufs[1].buf;
    assert(b1 != b0);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);
    memcpy(snap1, g->bufs[1].data, nbytes);
    assert(memcmp(snap0, snap1, nbytes) != 0);

    // Burst of 10 updates while BOTH buffers are busy: strictly bounded at SB_WL_GUIDE_BUFS,
    // neither busy buffer's pixels are mutated, and no extra attach/commit is emitted.
    commits_before = gsurf->commits;
    for (int i = 0; i < 10; i++) {
        double lo = 160.0 + (double)i * 15.0;
        sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, lo, lo + 56.0);
    }
    // Latest requested band is (295, 351).
    assert(g->pending && g_wl_bufs_created == SB_WL_GUIDE_BUFS);
    assert(wl_count_alive(&wl_buffer_interface) == SB_WL_GUIDE_BUFS);
    assert(gsurf->attaches == 2u && gsurf->commits == commits_before);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);
    assert(memcmp(g->bufs[1].data, snap1, nbytes) == 0);

    // Configure arriving while both buffers are busy still commits ack_configure without re-attaching.
    wl_send_layer_cfg(g->layer, 3u, 3u, 400u);
    assert(g->pending && gsurf->attaches == 2u && gsurf->commits == commits_before + 1u);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);
    assert(memcmp(g->bufs[1].data, snap1, nbytes) == 0);

    // Returning to the already-committed band (120, 176) cancels the superseded pending update.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 120.0, 176.0);
    assert(!g->pending);
    // Re-queue two updates so (300, 356) is the single coalesced winner.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 220.0, 276.0);
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 300.0, 356.0);
    assert(g->pending && gsurf->attaches == 2u);

    // Delayed release of slot 0 flushes ONLY the latest coalesced state (300, 356) into slot 0,
    // reusing it with zero new allocations and leaving still-busy slot 1 untouched.
    wl_fire_buf_release(b0);
    assert(!g->pending && g_wl_bufs_created == SB_WL_GUIDE_BUFS && gsurf->attaches == 3u);
    assert(gsurf->attached_buf == b0 && g->bufs[0].busy && g->bufs[1].busy);
    sb_lin_guide_render_strip_argb32(expect, 400, 3, true, 1.0, 300.0, 356.0);
    assert(memcmp(g->bufs[0].data, expect, nbytes) == 0);
    assert(memcmp(g->bufs[1].data, snap1, nbytes) == 0);
    memcpy(snap0, g->bufs[0].data, nbytes);

    // Resize while both slots are busy: waits for release, never destroys/mutates busy buffers
    // or sends mismatched set_size ahead of the new buffer.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 520, 600, 1.0, 300.0, 356.0);
    assert(g->pending && glayer->size_h == 400u && gsurf->attaches == 3u);
    assert(wl_as(b0)->alive && wl_as(b1)->alive);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);
    assert(memcmp(g->bufs[1].data, snap1, nbytes) == 0);

    // Releasing slot 1 replaces only slot 1 with the 600 px buffer and commits new size + margin.
    wl_fire_buf_release(b1);
    assert(!g->pending && !wl_as(b1)->alive && wl_as(b0)->alive);
    assert(g->bufs[1].buf != NULL && g->bufs[1].px_h == 600 && g->bufs[1].busy);
    assert(glayer->size_h == 600u && glayer->margin_left == 519 && gsurf->attaches == 4u);
    assert(wl_count_alive(&wl_buffer_interface) == SB_WL_GUIDE_BUFS);
    assert(memcmp(g->bufs[0].data, snap0, nbytes) == 0);

    // Releasing stale-sized slot 0 with nothing pending frees it cleanly without a new commit.
    commits_before = gsurf->commits;
    wl_fire_buf_release(b0);
    assert(!wl_as(b0)->alive && g->bufs[0].buf == NULL && g->bufs[0].data == NULL);
    assert(gsurf->commits == commits_before && wl_count_alive(&wl_buffer_interface) == 1u);

    // Make both slots busy again + a pending update, then tear down (hide/destroy):
    // viewport, layer, and surface must be destroyed strictly before both busy wl_buffers,
    // and a stale release callback after teardown is a safe no-op.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 520, 600, 1.0, 100.0, 156.0);
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 520, 600, 1.0, 450.0, 506.0);
    assert(g->bufs[0].busy && g->bufs[1].busy && g->pending);
    FakeWl *fb0 = wl_as(g->bufs[0].buf);
    FakeWl *fb1 = wl_as(g->bufs[1].buf);
    struct wl_buffer *raw0 = g->bufs[0].buf;
    struct wl_buffer *raw1 = g->bufs[1].buf;

    sb_sh_wl_guides_destroy(&s);
    assert(!gvp->alive && !glayer->alive && !gsurf->alive && !fb0->alive && !fb1->alive);
    assert(gvp->destroy_seq < gsurf->destroy_seq && glayer->destroy_seq < gsurf->destroy_seq);
    assert(gsurf->destroy_seq < fb0->destroy_seq && gsurf->destroy_seq < fb1->destroy_seq);
    assert(!g->pending && g->surf == NULL && g->bufs[0].buf == NULL && g->bufs[1].buf == NULL);
    assert(wl_count_alive(&wl_buffer_interface) == 0u);
    assert(wl_count_alive(&wl_shm_pool_interface) == 0u);
    assert(wl_count_alive(&wl_surface_interface) == 0u);

    // Defensive check: invoking the listener directly with destroyed/unknown pointers is a no-op.
    uint32_t created_after = g_wl_bufs_created;
    sb_sh_wl_guide_buf_release(&s, raw0);
    sb_sh_wl_guide_buf_release(&s, raw1);
    sb_sh_wl_guide_buf_release(NULL, raw0);
    assert(g_wl_bufs_created == created_after && wl_count_alive(&wl_buffer_interface) == 0u);

    // Also verify layer_surface.closed while a buffer is busy + pending cleans up safely.
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 50.0, 106.0);
    wl_send_layer_cfg(g->layer, 10u, 3u, 400u);
    assert(g->bufs[0].busy);
    FakeWl *csurf = wl_as(g->surf);
    FakeWl *cbuf = wl_as(g->bufs[0].buf);
    const struct sb_zwlr_layer_surface_v1_listener *ll = wl_as(g->layer)->listener;
    ll->closed(&s, g->layer);
    assert(!csurf->alive && !cbuf->alive && csurf->destroy_seq < cbuf->destroy_seq);
    assert(wl_count_alive(&wl_buffer_interface) == 0u && wl_count_alive(&wl_surface_interface) == 0u);

    free(snap0); free(snap1); free(expect);
}

// ---- 4c. Wayland stable-surface fallback, predispatch motion, and rel_sync barrier ----

static void test_wayland_stable_fallback_and_predispatch(void) {
    // 1. Without zwp_relative_pointer_manager_v1: wl_surf stays stationary during drag (no
    //    feedback), guides show live when snapped, and release applies placement once.
    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell_ex(&s, NULL, false);
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    wl_create_and_map_single(&s, 1920u, 1080u);
    FakeWl *pls = wl_as(s.wl_layer_surf);
    FakeWl *psurf = wl_as(s.wl_surf);
    uint32_t c0 = psurf->commits;

    // Predispatch motion: press at (100, 20), move to (100, -160) -> centered X, upper-third Y (332)
    // BEFORE start_drag runs.
    ptr_l.enter(&s, NULL, 1u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 2u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    ptr_l.motion(&s, NULL, 2u, wl_fixed_from_int(100), wl_fixed_from_int(-160));
    assert(sb_sh_display_start_drag(&s));
    assert(s.drag_snap.moved && s.drag_cur_frame.x == 585.0 && s.drag_cur_frame.y == 332.0);
    assert(s.wl_guide_x.layer != NULL && s.wl_guide_y.layer != NULL);
    assert(pls->anchor == 0u && psurf->commits == c0); // panel stayed stationary!
    // Releasing immediately with no further motion commits the predispatch placement.
    ptr_l.button(&s, NULL, 3u, 3u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && pls->anchor == SB_WLR_ANCHOR_TOP && pls->margin_top == 332);
    assert(psurf->commits == c0 + 1u && s.saved_placement.snap_x && s.saved_placement.snap_y == SB_LIN_SNAP_Y_THIRD);

    // Repeated surface-local motions on stable surface do not compound/run away.
    c0 = psurf->commits;
    ptr_l.enter(&s, NULL, 4u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 5u, 4u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    ptr_l.motion(&s, NULL, 5u, wl_fixed_from_int(515), wl_fixed_from_int(-212)); // +415, -232 -> (1000, 100)
    ptr_l.motion(&s, NULL, 6u, wl_fixed_from_int(515), wl_fixed_from_int(-212));
    assert(psurf->commits == c0 && pls->margin_top == 332);
    ptr_l.button(&s, NULL, 7u, 7u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT));
    assert(pls->margin_left == 1000 && pls->margin_top == 100 && psurf->commits == c0 + 1u);

    // Configure reclamp during a stable-surface drag aborts the drag without reverting or saving.
    ptr_l.enter(&s, NULL, 8u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 9u, 8u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    ptr_l.motion(&s, NULL, 9u, wl_fixed_from_int(-315), wl_fixed_from_int(20)); // would snap X
    assert(s.wl_guide_x.layer != NULL);
    wl_send_layer_cfg(s.wl_layer_surf, 10u, 1200u, 56u); // reclamps 1000 -> 720
    assert(!s.drag_active && s.wl_guide_x.layer == NULL && pls->margin_left == 720);
    ptr_l.button(&s, NULL, 10u, 10u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(s.saved_placement.offset_x == 1000.0 && !s.saved_placement.snap_x);
    s.visible = false; sb_sh_display_hide(&s);

    // 2. With zwp_relative_pointer_manager_v1: predispatch + pre-barrier wl_pointer.motion +
    //    post-barrier (wl_pointer.motion, relative_motion) in either order never double-counts.
    wl_fake_reset();
    init_wl_layer_shell_ex(&s, NULL, true);
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    wl_create_and_map_single(&s, 1920u, 1080u); // start (585, 512)
    pls = wl_as(s.wl_layer_surf);
    ptr_l.enter(&s, NULL, 1u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 2u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    ptr_l.motion(&s, NULL, 2u, wl_fixed_from_int(120), wl_fixed_from_int(20)); // +20 predispatch
    assert(sb_sh_display_start_drag(&s));
    assert(s.wl_rel_sync != NULL && !s.wl_drag_rel_ready && pls->anchor == 0u);
    ptr_l.motion(&s, NULL, 3u, wl_fixed_from_int(130), wl_fixed_from_int(20)); // +10 in-flight before barrier
    wl_fire_rel_sync(&s);
    assert(s.wl_drag_rel_ready && !s.wl_drag_use_rel);
    // Post-barrier: wl_pointer.motion(+50) arrives BEFORE relative_motion(+50) -> total +80, NOT +130!
    ptr_l.motion(&s, NULL, 4u, wl_fixed_from_int(180), wl_fixed_from_int(20));
    assert(pls->anchor == 0u);
    wl_send_rel_motion(&s, 50.0, -100.0);
    assert(s.wl_drag_use_rel && pls->margin_left == 585 + 80 && pls->margin_top == 512 - 100);
    ptr_l.button(&s, NULL, 5u, 5u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(s.saved_placement.offset_x == 665.0 && s.saved_placement.top_inset == 412.0);

    // Absolute-only device with rel_ptr_mgr bound (never sends relative_motion) still commits on release.
    ptr_l.enter(&s, NULL, 6u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 7u, 6u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    ptr_l.motion(&s, NULL, 7u, wl_fixed_from_int(200), wl_fixed_from_int(20)); // +100 -> 765
    assert(!s.wl_drag_use_rel && pls->margin_left == 665);
    ptr_l.button(&s, NULL, 8u, 8u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(pls->margin_left == 765 && s.saved_placement.offset_x == 765.0);
    s.visible = false; sb_sh_display_hide(&s);
}

// ---- 4d. Commit guards (pre-buffer & deferred resize), release flush cancel, in-flight sync hide ----

static void test_wayland_commit_guards_and_release_cancel(void) {
    char tmpl[] = "/tmp/sb_wl_guard_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    SbLinSavedPlacement seed = sb_lin_placement_capture(
        (SbLinRect){ 1010, 100, 750, 56 }, (SbLinRect){ 0, 0, 1920, 1080 }, false, SB_LIN_SNAP_Y_NONE, 56.0);
    assert(sb_lin_store_save(path, &seed));

    // 1. Before first buffer: backdrop_cfg, layer_cfg (reclamp), apply_size(false), reset never commit.
    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell(&s, path);
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    int32_t lw = 0, lh = 0;
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    FakeWl *psurf = wl_as(s.wl_surf);
    FakeWl *pls = wl_as(s.wl_layer_surf);
    assert(psurf->commits == 1u);

    wl_send_layer_cfg(s.wl_backdrops[0].layer, 1u, 1920u, 1080u);
    assert(pls->margin_left == 1010 && s.wl_place_uncommitted && psurf->commits == 1u);
    // Stale configure predating uncommitted placement must NOT mark verified or commit.
    wl_send_layer_cfg(s.wl_layer_surf, 2u, 750u, 56u);
    assert(!s.wl_layer_place.verified && s.wl_layer_place.pending_cfg && psurf->commits == 1u);
    // Reclamping configure before first buffer stages margin without committing.
    wl_send_layer_cfg(s.wl_layer_surf, 3u, 1200u, 56u);
    assert(pls->margin_left == 720 && psurf->commits == 1u);
    sb_sh_display_apply_size(&s, false, false);
    assert(psurf->commits == 1u);
    // start_drag refused before first buffer.
    ptr_l.enter(&s, NULL, 1u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 2u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(!sb_sh_display_start_drag(&s));
    ptr_l.button(&s, NULL, 3u, 2u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // Failed frame 0 present (Outdated/Lost/WGPUStatus_Error) keeps commit guard & uncommitted state.
    sb_sh_display_flush_present(&s, false);
    assert(!s.wl_has_buffer && s.wl_place_uncommitted && !sb_sh_wl_can_commit(&s) && psurf->commits == 1u);
    ptr_l.button(&s, NULL, 3u, 2u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(!sb_sh_display_start_drag(&s));
    ptr_l.button(&s, NULL, 3u, 2u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    // Frame 0 present unlocks commits and clears wl_place_uncommitted.
    sb_sh_display_flush_present(&s, true);
    assert(s.wl_has_buffer && !s.wl_place_uncommitted);
    sb_sh_wl_layer_apply_saved(&s, true);
    assert(pls->margin_left == 1010 && psurf->commits == 2u);

    // 2. During deferred resize: layer_cfg, reclamp, and live drag motion emit zero commits;
    //    queued motion flushes only once a successful sb_sh_display_flush_present completes.
    ptr_l.button(&s, NULL, 4u, 3u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    uint32_t c_def = psurf->commits;
    s.h_pt = 200u;
    sb_sh_display_apply_size(&s, false, true);
    assert(s.wl_resize_deferred && psurf->commits == c_def);
    wl_send_rel_motion(&s, -110.0, 50.0); // target (900, 150), queued behind deferred resize
    assert(s.wl_drag_has_queued && pls->margin_left == 1010 && psurf->commits == c_def);
    wl_send_layer_cfg(s.wl_layer_surf, 4u, 750u, 200u);
    assert(psurf->commits == c_def); // ack_configure waits for present
    // Failed present during deferred resize must NOT clear wl_resize_deferred or flush queued drag.
    sb_sh_display_flush_present(&s, false);
    assert(s.wl_has_buffer && s.wl_resize_deferred && s.wl_drag_has_queued);
    assert(s.wl_drag_sync == NULL && pls->margin_left == 1010 && psurf->commits == c_def);
    sb_sh_display_flush_present(&s, true);
    assert(!s.wl_resize_deferred && !s.wl_drag_has_queued);
    assert(pls->margin_left == 900 && pls->margin_top == 150 && psurf->commits == c_def + 1u);
    assert(s.wl_drag_sync != NULL);

    // 3. Mid-drag configure reclamp during live relative drag preserves wl_rel_ptr + queued motion
    //    and re-arms wl_drag_sync.
    struct wl_callback *old_sync = s.wl_drag_sync;
    wl_send_rel_motion(&s, -50.0, 0.0); // queued (850, 150)
    assert(s.wl_drag_has_queued);
    wl_send_layer_cfg(s.wl_layer_surf, 5u, 1200u, 200u); // 900 -> 720
    assert(s.drag_active && s.wl_rel_ptr != NULL && s.wl_drag_has_queued);
    assert(pls->margin_left == 720 && s.wl_drag_sync != NULL && s.wl_drag_sync != old_sync);
    assert(!wl_as(old_sync)->alive);

    // 4. Release with queued motion while sync is in flight flushes and saves cleanly.
    ptr_l.button(&s, NULL, 5u, 4u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && s.wl_drag_sync == NULL && s.wl_rel_ptr == NULL);
    assert(pls->margin_left == 850 && s.saved_placement.offset_x == 850.0);

    // 5. Release flush cancel #1: output rect becomes empty before release -> cancels, does NOT save.
    ptr_l.button(&s, NULL, 6u, 5u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, -200.0, 0.0); // 650, sync in flight
    wl_send_rel_motion(&s, -50.0, 0.0);  // queued 600
    assert(s.wl_drag_has_queued);
    s.wl_backdrops[0].cfg_w = 0u; // simulate output geometry vanishing before flush
    ptr_l.button(&s, NULL, 7u, 6u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && s.wl_drag_sync == NULL && s.saved_placement.offset_x == 850.0);
    SbLinSavedPlacement disk = { 0 };
    assert(sb_lin_store_load(path, &disk) && disk.offset_x == 850.0);
    s.wl_backdrops[0].cfg_w = 1920u;
    sb_sh_wl_layer_apply_saved(&s, true);

    // 6. Release flush cancel #2: cancel triggered during flush commit -> does NOT save.
    ptr_l.button(&s, NULL, 8u, 7u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, -200.0, 0.0);
    wl_send_rel_motion(&s, -50.0, 0.0);
    assert(s.wl_drag_has_queued);
    g_wl_cancel_on_flush_shell = &s;
    ptr_l.button(&s, NULL, 9u, 8u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && s.saved_placement.offset_x == 850.0 && pls->margin_left == 850);
    assert(sb_lin_store_load(path, &disk) && disk.offset_x == 850.0);

    // 7. Release during deferred resize stages final margin without committing wl_surf.
    ptr_l.button(&s, NULL, 10u, 9u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    s.h_pt = 56u;
    sb_sh_display_apply_size(&s, false, true);
    c_def = psurf->commits;
    wl_send_rel_motion(&s, -100.0, 0.0); // queued 750
    ptr_l.button(&s, NULL, 11u, 10u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && pls->margin_left == 750 && s.wl_place_uncommitted && psurf->commits == c_def);
    assert(s.saved_placement.offset_x == 750.0);
    // Failed present leaves both wl_place_uncommitted and wl_resize_deferred intact.
    sb_sh_display_flush_present(&s, false);
    assert(s.wl_place_uncommitted && s.wl_resize_deferred && psurf->commits == c_def);
    sb_sh_display_flush_present(&s, true);
    assert(!s.wl_place_uncommitted && !s.wl_resize_deferred);

    // 7b. Failed present with mid-drag reclamped (uncommitted) placement during deferred resize
    //     must not clear wl_place_uncommitted/wl_resize_deferred or arm wl_drag_sync.
    ptr_l.button(&s, NULL, 11u, 10u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 260.0, 0.0); // 750 -> 1010 (activates wl_drag_use_rel)
    wl_fire_sync(&s);
    assert(s.wl_drag_use_rel && s.wl_drag_sync == NULL && pls->margin_left == 1010);
    s.h_pt = 120u;
    sb_sh_display_apply_size(&s, false, true);
    c_def = psurf->commits;
    wl_send_layer_cfg(s.wl_layer_surf, 6u, 1200u, 120u); // reclamps 1010 -> 720, staged only
    assert(s.wl_place_uncommitted && s.wl_resize_deferred && s.wl_drag_sync == NULL && psurf->commits == c_def);
    sb_sh_display_flush_present(&s, false);
    assert(s.wl_place_uncommitted && s.wl_resize_deferred && s.wl_drag_sync == NULL && psurf->commits == c_def);
    sb_sh_display_flush_present(&s, true);
    assert(!s.wl_place_uncommitted && !s.wl_resize_deferred && s.wl_drag_sync != NULL);
    wl_fire_sync(&s);
    kbd_l.key(&s, NULL, 11u, 10u, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED);
    ptr_l.button(&s, NULL, 11u, 10u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    s.h_pt = 56u;
    sb_sh_display_apply_size(&s, false, false);
    assert(pls->margin_left == 750 && s.saved_placement.offset_x == 750.0);

    // 8. Hide while wl_rel_sync is in flight (and s.visible still true): no stray commit, zero leaks.
    ptr_l.button(&s, NULL, 12u, 11u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    assert(s.wl_rel_sync != NULL);
    struct wl_callback *stale_rel_sync = s.wl_rel_sync;
    c_def = psurf->commits;
    sb_sh_display_hide(&s); // intentionally called with s.visible == true
    assert(psurf->commits == c_def && !s.drag_active);
    assert(wl_count_alive(&wl_callback_interface) == 0u);
    assert(wl_count_alive(&sb_zwp_relative_pointer_v1_interface) == 0u);
    sb_sh_wl_rel_sync_done(&s, stale_rel_sync, 1u);
    assert(!s.wl_drag_rel_ready);

    // 9. Hide with s.visible still true while wl_drag_sync is in flight after moving: no stray restore commit.
    wl_create_and_map_single(&s, 1920u, 1080u);
    psurf = wl_as(s.wl_surf);
    ptr_l.enter(&s, NULL, 13u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 14u, 12u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, -300.0, 0.0);
    assert(s.wl_drag_sync != NULL);
    c_def = psurf->commits;
    sb_sh_display_hide(&s);
    assert(psurf->commits == c_def && s.saved_placement.offset_x == 750.0);
    assert(wl_count_alive(&wl_callback_interface) == 0u);
    assert(wl_count_alive(&sb_zwp_relative_pointer_v1_interface) == 0u);

    unlink(path); rmdir(dir);
}

// ---- 4e. Output removal/scale cancellation, stale active output, exact Escape, onboarding ----

static void test_wayland_output_scale_and_onboarding(void) {
    char tmpl[] = "/tmp/sb_wl_onb_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    // 1. Output removal mid-drag with NO saved placement restores default anchor=0 (not stranded).
    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell(&s, path);
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    sb_sh_wl_output_add(&s, s.wl_reg, 20u, 3u);
    sb_sh_wl_output_add(&s, s.wl_reg, 30u, 3u);
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    int32_t lw = 0, lh = 0;
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    FakeWl *pls = wl_as(s.wl_layer_surf);
    FakeWl *psurf = wl_as(s.wl_surf);
    // Only output 20 configured; entering output 10 must NOT fall through to output 20's rect.
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 1u, 1000u, 600u);
    const struct wl_surface_listener *sl = wl_as(s.wl_surf)->listener;
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(sb_lin_rect_empty(sb_sh_wl_active_output_rect(&s)));
    wl_send_layer_cfg(s.wl_backdrops[0].layer, 2u, 1920u, 1080u);
    wl_send_layer_cfg(s.wl_backdrops[2].layer, 3u, 1600u, 900u);
    wl_send_layer_cfg(s.wl_layer_surf, 4u, 750u, 56u);
    sb_sh_display_flush_present(&s, true);

    ptr_l.enter(&s, NULL, 1u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 2u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 300.0, -200.0);
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT) && pls->margin_left == 885);
    // Removing unrelated output 30 leaves active drag on output 10 intact.
    sb_sh_wl_output_remove(&s, 30u);
    assert(s.drag_active && s.wl_active_output_name == 10u);
    // Removing active output 10 cancels drag and restores default anchor=0 without saving.
    sb_sh_wl_output_remove(&s, 10u);
    assert(!s.drag_active && s.wl_drag_sync == NULL && s.wl_rel_ptr == NULL);
    assert(pls->anchor == 0u && pls->margin_left == 0 && pls->margin_top == 0);
    assert(!s.saved_placement.valid && access(path, F_OK) != 0);
    ptr_l.button(&s, NULL, 3u, 2u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // 2. Scale/mode/backdrop changes mid-drag cancel and restore without saving.
    //    (Only output 20 = 1000x600 remains.)
    const struct sb_wp_fractional_scale_v1_listener *fl = wl_as(s.wl_frac_scale)->listener;
    ptr_l.button(&s, NULL, 4u, 3u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 80.0, -100.0);
    assert(pls->anchor != 0u);
    uint32_t c_sc = psurf->commits;
    fl->preferred_scale(&s, s.wl_frac_scale, 180u); // 1.5x -> deferred resize, no extra commit!
    assert(!s.drag_active && pls->anchor == 0u && s.wl_resize_deferred && psurf->commits == c_sc);
    assert(!s.saved_placement.valid);
    sb_sh_display_flush_present(&s, true);
    ptr_l.button(&s, NULL, 5u, 4u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // preferred_scale with gpu == NULL still cancels and restores immediately.
    ptr_l.button(&s, NULL, 6u, 5u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 80.0, -100.0);
    s.gpu = NULL;
    fl->preferred_scale(&s, s.wl_frac_scale, 120u);
    assert(!s.drag_active && pls->anchor == 0u && !s.wl_place_uncommitted);
    s.gpu = &g_fake_gpu;
    ptr_l.button(&s, NULL, 7u, 6u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // wl_output.scale change mid-drag cancels and restores.
    ptr_l.button(&s, NULL, 8u, 7u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 80.0, -100.0);
    const struct wl_output_listener *ol = wl_as(s.wl_outputs[1].proxy)->listener;
    ol->scale(&s, s.wl_outputs[1].proxy, 2);
    assert(!s.drag_active && pls->anchor == 0u);
    ptr_l.button(&s, NULL, 9u, 8u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // Backdrop resize mid-drag cancels and restores; grow output 20 to 1920x1080.
    ptr_l.button(&s, NULL, 10u, 9u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 80.0, -100.0);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 5u, 1920u, 1080u);
    assert(!s.drag_active && pls->anchor == 0u);
    ptr_l.button(&s, NULL, 11u, 10u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // 3. wl_surface.enter/leave tracks entered outputs: a second enter while overhanging
    //    another output (idle or mid-drag) does NOT switch the active hosting output or
    //    cancel the drag; leaving the active output hands off (if another stays entered)
    //    or clears to 0u, cancelling the drag.
    sb_sh_wl_output_add(&s, s.wl_reg, 40u, 3u);
    const struct wl_output_listener *ol40 = wl_as(s.wl_outputs[0].proxy)->listener;
    ol40->mode(&s, s.wl_outputs[0].proxy, WL_OUTPUT_MODE_CURRENT, 1280, 720, 60000);
    ol40->done(&s, s.wl_outputs[0].proxy);
    sl->enter(&s, s.wl_surf, s.wl_outputs[1].proxy); // 20 (active hosting output)
    assert(s.wl_active_output_name == 20u);
    // Second enter while idle keeps 20 active while recording 40 as entered.
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy); // 40 (overhang)
    assert(s.wl_active_output_name == 20u && (s.wl_entered_outputs_mask & 3u) == 3u);
    sl->leave(&s, s.wl_surf, s.wl_outputs[0].proxy); // 40
    assert(s.wl_active_output_name == 20u && (s.wl_entered_outputs_mask & 3u) == 2u);
    // Mid-drag overhang onto output 40 must NOT switch active output, cancel drag, or commit.
    ptr_l.button(&s, NULL, 12u, 11u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_fire_rel_sync(&s);
    wl_send_rel_motion(&s, 585.0, 0.0); // 585 + 585 = 1170 (right edge of 1920x1080)
    assert(s.drag_active && pls->margin_left == 1170);
    wl_fire_sync(&s);
    uint32_t c_ov = psurf->commits;
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy); // 40 entered while still on 20
    assert(s.drag_active && s.wl_active_output_name == 20u);
    assert((s.wl_entered_outputs_mask & 3u) == 3u);
    assert(pls->margin_left == 1170 && psurf->commits == c_ov);
    assert(sb_sh_wl_active_output_rect(&s).w == 1920.0);
    // Further drag motion still uses output 20 (1920x1080), not output 40 (1280x720).
    wl_send_rel_motion(&s, -100.0, 0.0);
    assert(s.drag_active && pls->margin_left == 1070 && s.wl_active_output_name == 20u);
    wl_fire_sync(&s);
    // Leaving non-active 40 keeps drag active on 20.
    sl->leave(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(s.drag_active && s.wl_active_output_name == 20u);
    // Re-enter 40 then leave active 20 -> hands off to 40 and cancels drag, restoring default.
    sl->enter(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(s.drag_active && s.wl_active_output_name == 20u);
    sl->leave(&s, s.wl_surf, s.wl_outputs[1].proxy);
    assert(!s.drag_active && s.wl_active_output_name == 40u && pls->anchor == 0u);
    ptr_l.button(&s, NULL, 13u, 12u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    // Leaving the sole remaining active output 40 mid-drag clears to 0u and cancels drag.
    ptr_l.button(&s, NULL, 13u, 12u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    sl->leave(&s, s.wl_surf, s.wl_outputs[0].proxy);
    assert(!s.drag_active && s.wl_active_output_name == 0u);
    ptr_l.button(&s, NULL, 13u, 12u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    sb_sh_wl_output_remove(&s, 40u);
    sl->enter(&s, s.wl_surf, s.wl_outputs[1].proxy);

    // 4. Onboarding (UI_WINDOW_LEVEL_NORMAL) with NO prior saved placement:
    //    moves panel without saving, 2nd drag + Escape restores exact unsaved (200, 150),
    //    and hide/re-show returns to default anchor=0.
    g_wl_auto_sync = true;
    s.window_level = UI_WINDOW_LEVEL_NORMAL;
    ptr_l.button(&s, NULL, 14u, 13u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, 200.0 - 585.0, 150.0 - 512.0);
    ptr_l.button(&s, NULL, 15u, 14u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(pls->margin_left == 200 && pls->margin_top == 150);
    assert(!s.saved_placement.valid && s.wl_place_ephemeral && access(path, F_OK) != 0);
    // 2nd drag + Escape restores exact (200, 150), NOT default (0, 0).
    ptr_l.button(&s, NULL, 16u, 15u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, 300.0, 200.0);
    assert(pls->margin_left == 500 && pls->margin_top == 350);
    kbd_l.key(&s, NULL, 17u, 16u, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED);
    assert(!s.drag_active && pls->margin_left == 200 && pls->margin_top == 150);
    ptr_l.button(&s, NULL, 18u, 17u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    // Hide + re-show returns to default.
    s.visible = false; sb_sh_display_hide(&s);
    s.visible = true; s.configured = false;
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    pls = wl_as(s.wl_layer_surf);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 6u, 1920u, 1080u);
    wl_send_layer_cfg(s.wl_layer_surf, 7u, 750u, 56u);
    sb_sh_display_flush_present(&s, true);
    assert(pls->anchor == 0u && !s.wl_place_ephemeral);

    // 5. Exact pre-drag restore on Escape for compact panel at y=700 (below free_y = 1080-460 = 620).
    s.window_level = UI_WINDOW_LEVEL_FLOATING;
    ptr_l.enter(&s, NULL, 19u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 20u, 18u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, 400.0 - 585.0, 700.0 - 512.0);
    ptr_l.button(&s, NULL, 21u, 19u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(pls->margin_left == 400 && pls->margin_top == 700 && s.saved_placement.top_inset == 700.0);
    ptr_l.button(&s, NULL, 22u, 20u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, -100.0, -500.0);
    assert(pls->margin_left == 300 && pls->margin_top == 200);
    kbd_l.key(&s, NULL, 23u, 21u, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED);
    assert(pls->margin_left == 400 && pls->margin_top == 700); // exact 700, NOT clamped 620!
    ptr_l.button(&s, NULL, 24u, 22u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);

    // 6. Onboarding WITH prior saved placement: does not overwrite saved file; Escape restores
    //    onboarding position; output shrink clamps ephemeral position; re-show restores saved.
    s.window_level = UI_WINDOW_LEVEL_NORMAL;
    ptr_l.button(&s, NULL, 25u, 23u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    wl_send_rel_motion(&s, 500.0, -550.0); // (900, 150)
    ptr_l.button(&s, NULL, 26u, 24u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(pls->margin_left == 900 && pls->margin_top == 150);
    assert(s.saved_placement.offset_x == 400.0 && s.saved_placement.top_inset == 700.0);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 8u, 1000u, 600u);
    assert(pls->margin_left == 250 && pls->margin_top == 150); // clamped ephemeral, not saved
    s.visible = false; sb_sh_display_hide(&s);
    s.window_level = UI_WINDOW_LEVEL_FLOATING;
    s.visible = true; s.configured = false;
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    sb_sh_wl_initial_commit(&s);
    pls = wl_as(s.wl_layer_surf);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 9u, 1920u, 1080u);
    assert(pls->margin_left == 400 && pls->margin_top == 620); // saved (400, 700) resolved on summon

    s.visible = false; sb_sh_display_hide(&s);
    unlink(path); rmdir(dir);
}

// ---- 4f. Viewport / input-region failures and single pre-configure guide commit ----

static void test_wayland_viewport_failures(void) {
    wl_fake_reset();
    LinuxShell s;
    init_wl_layer_shell(&s, NULL);
    SbWlGuideStrip *g = &s.wl_guide_x;

    // Guide get_viewport() returning NULL falls back to 1:1 buffer:logical dims (not 1.5x!).
    g_wl_fail_get_viewport = true;
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.5, 40.0, 96.0);
    assert(g->surf != NULL && g->viewport == NULL && g->scale == 1.0);
    assert(g->px_w == g->log_w && g->px_h == g->log_h && g->px_h == 400 && g->px_w == 3);
    FakeWl *gsurf = wl_as(g->surf);
    FakeWl *glayer = wl_as(g->layer);
    assert(gsurf->commits == 1u);
    // Second pre-configure update changing geometry does NOT emit a second bufferless commit.
    g_wl_fail_get_viewport = false;
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 520, 500, 2.0, 60.0, 116.0);
    assert(gsurf->commits == 1u && g->scale == 1.0 && g->px_h == 500 && g->log_h == 500);
    wl_send_layer_cfg(g->layer, 1u, 3u, 400u);
    assert(gsurf->attaches == 1u && gsurf->commits == 2u);
    assert(glayer->size_h == 500u && glayer->margin_left == 519);
    assert(g->bufs[0].px_w == 3 && g->bufs[0].px_h == 500);
    sb_sh_wl_guides_destroy(&s);
    assert(wl_count_alive(&wl_surface_interface) == 0u && wl_count_alive(&wl_buffer_interface) == 0u);

    // Guide create_region() returning NULL fails closed (never maps a clickable guide).
    g_wl_fail_create_region = true;
    sb_sh_wl_guide_strip_update(&s, g, true, true, 0, 500, 400, 1.0, 40.0, 96.0);
    assert(g->surf == NULL && g->layer == NULL && wl_count_alive(&wl_surface_interface) == 0u);
    g_wl_fail_create_region = false;

    // Panel get_viewport() returning NULL ignores stale wl_frac_scale_120 and uses integer scale.
    sb_sh_wl_output_add(&s, s.wl_reg, 10u, 3u);
    const struct wl_output_listener *ol = wl_as(s.wl_outputs[0].proxy)->listener;
    ol->scale(&s, s.wl_outputs[0].proxy, 2);
    ol->mode(&s, s.wl_outputs[0].proxy, WL_OUTPUT_MODE_CURRENT, 3840, 2160, 60000);
    ol->done(&s, s.wl_outputs[0].proxy);
    s.wl_frac_scale_120 = 180u; // stale 1.5x from an earlier show
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    g_wl_fail_get_viewport = true;
    int32_t lw = 0, lh = 0;
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(s.wl_viewport == NULL && s.wl_frac_scale == NULL && fabsf(s.base_scale - 2.0f) < 0.001f);
    SbLinRect r = sb_sh_wl_active_output_rect(&s);
    assert(r.w == 1920.0 && r.h == 1080.0); // 3840/2, NOT 3840/1.5
    g_wl_fail_get_viewport = false;

    // Backdrop configure with width > INT32_MAX is rejected cleanly.
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    wl_send_layer_cfg(s.wl_backdrops[0].layer, 1u, (uint32_t)INT32_MAX + 1u, 1080u);
    assert(!s.wl_backdrops[0].configured);
    s.visible = false; sb_sh_display_hide(&s);
}

// ---- 5. Wayland xdg-toplevel: interactive move with serial, no persistence, honest reset failure ----

static void test_wayland_xdg_toplevel(void) {
    char tmpl[] = "/tmp/sb_xdg_place_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/panel-placement.tsv", dir);

    wl_fake_reset();
    LinuxShell s;
    memset(&s, 0, sizeof(s));
    s.kind = GUI2_LINUX_SURFACE_WAYLAND;
    s.visible = true;
    s.w_pt = 750u; s.h_pt = 460u;
    s.base_scale = 1.0f; s.ui_scale = 1.0f; s.scale = 1.0f;
    s.window_level = UI_WINDOW_LEVEL_FLOATING;
    snprintf(s.placement_path, sizeof(s.placement_path), "%s", path);
    s.wl_dpy = (struct wl_display *)wl_alloc(&wl_display_interface, 1u);
    s.wl_seat = (struct wl_seat *)wl_alloc(&wl_seat_interface, 7u);
    s.wl_surf = (struct wl_surface *)wl_alloc(&wl_surface_interface, 4u);
    s.xdg_top = (struct xdg_toplevel *)wl_alloc(&xdg_toplevel_interface, 2u);
    FakeWl *top = wl_as(s.xdg_top);

    // Without a button press serial, start_drag returns false.
    assert(!sb_sh_display_start_drag(&s));
    assert(top->move_calls == 0u);

    // Button press captures serial 4242 -> start_drag calls xdg_toplevel_move(top, seat, 4242).
    ptr_l.enter(&s, NULL, 1u, s.wl_surf, wl_fixed_from_int(120), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 4242u, 10u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    assert(top->move_calls == 1u && top->move_seat == s.wl_seat && top->move_serial == 4242u);
    assert(!s.drag_active && !s.wl_ptr_down && !s.wl_has_press_serial);
    // Re-calling without a fresh press does not reuse a stale serial.
    assert(!sb_sh_display_start_drag(&s));
    assert(access(path, F_OK) != 0);

    // Reset returns false on compositor-controlled xdg-toplevel (never silently claims success).
    assert(!sb_sh_display_reset_position(&s));

    // Also test without wl_seat -> returns false cleanly.
    s.wl_seat = NULL;
    ptr_l.button(&s, NULL, 4243u, 20u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(!sb_sh_display_start_drag(&s));
    rmdir(dir);
}

int main(void) {
    test_geometry_and_hysteresis();
    test_persistence_store();
    test_x11_drag_lifecycle();
    test_x11_grab_and_events();
    test_x11_multimon_and_struts();
    test_wayland_layer_shell_placement();
    test_wayland_guide_delayed_release();
    test_wayland_stable_fallback_and_predispatch();
    test_wayland_commit_guards_and_release_cancel();
    test_wayland_output_scale_and_onboarding();
    test_wayland_viewport_failures();
    test_wayland_xdg_toplevel();
    printf("panel_placement_linux_test: ok\n");
    return 0;
}
