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
};

static OsLinMonitor g_mons[8];
static uint32_t     g_nmon = 0u;
static bool         g_has_workarea = false;
static uint32_t     g_workarea[4] = { 0 };
static bool         g_has_compositor = true;
static bool         g_has_shape = true;
static bool         g_ptr_held = false;
static int16_t      g_ptr_rx = 0, g_ptr_ry = 0;
static int32_t      g_panel_x = 0, g_panel_y = 0;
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
static uint32_t     g_xcb_grabs = 0u;
static uint32_t     g_xcb_ungrabs = 0u;
static xcb_window_t g_xcb_last_stack_sib = 0u;
static uint32_t     g_xcb_last_stack_mode = 0u;
static uint32_t     g_xcb_default_pos_calls = 0u;
static uint32_t     g_xcb_last_prop_atom = 0u;
static uint32_t     g_xcb_last_intern_atom = 0u;
static uint32_t     g_xcb_last_sel_atom = 0u;
static xcb_window_t g_xcb_last_qt_win = 0u;
static xcb_generic_event_t *g_xcb_q[128];
static size_t       g_xcb_qh = 0u, g_xcb_qt = 0u;

static void xcb_fake_reset(void) {
    while (g_xcb_qh < g_xcb_qt) free(g_xcb_q[g_xcb_qh++]);
    g_xcb_qh = g_xcb_qt = 0u;
    memset(g_mons, 0, sizeof(g_mons));
    g_nmon = 0u;
    g_has_workarea = false;
    g_has_compositor = true;
    g_has_shape = true;
    g_ptr_held = false;
    g_ptr_rx = g_ptr_ry = 0;
    g_panel_x = g_panel_y = 0;
    g_panel_parent = 0x100u;
    g_next_xid = 0x1000u;
    g_xcb_wins_alive = g_xcb_wins_mapped = g_xcb_pixmaps_alive = g_xcb_gcs_alive = 0u;
    g_xcb_put_images = g_xcb_shape_input_calls = g_xcb_shape_bound_calls = g_xcb_shape_bound_last_n = 0u;
    g_xcb_grabs = g_xcb_ungrabs = 0u;
    g_xcb_last_stack_sib = 0u; g_xcb_last_stack_mode = 0u;
    g_xcb_default_pos_calls = 0u;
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

xcb_intern_atom_cookie_t xcb_intern_atom(xcb_connection_t *c, uint8_t oie, uint16_t len, const char *name) {
    (void)c; (void)oie;
    g_xcb_last_intern_atom = XCB_ATOM_NONE;
    if (len == 13 && memcmp(name, "_NET_WORKAREA", 13) == 0) g_xcb_last_intern_atom = ATOM_NET_WORKAREA;
    else if (len == 20 && memcmp(name, "_NET_CURRENT_DESKTOP", 20) == 0) g_xcb_last_intern_atom = ATOM_NET_CUR_DESK;
    else if (len == 13 && memcmp(name, "_NET_WM_CM_S0", 13) == 0) g_xcb_last_intern_atom = ATOM_NET_WM_CM_S0;
    return (xcb_intern_atom_cookie_t){ 1u };
}
xcb_intern_atom_reply_t *xcb_intern_atom_reply(xcb_connection_t *c, xcb_intern_atom_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_intern_atom_reply_t *r = calloc(1, sizeof(*r));
    r->atom = g_xcb_last_intern_atom;
    return r;
}
xcb_get_selection_owner_cookie_t xcb_get_selection_owner(xcb_connection_t *c, xcb_atom_t sel) {
    (void)c; g_xcb_last_sel_atom = sel; return (xcb_get_selection_owner_cookie_t){ 1u };
}
xcb_get_selection_owner_reply_t *xcb_get_selection_owner_reply(xcb_connection_t *c, xcb_get_selection_owner_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_get_selection_owner_reply_t *r = calloc(1, sizeof(*r));
    r->owner = (g_xcb_last_sel_atom == ATOM_NET_WM_CM_S0 && g_has_compositor) ? 0x999u : XCB_NONE;
    return r;
}
xcb_get_property_cookie_t xcb_get_property(xcb_connection_t *c, uint8_t del, xcb_window_t w, xcb_atom_t prop, xcb_atom_t type, uint32_t off, uint32_t len) {
    (void)c; (void)del; (void)w; (void)type; (void)off; (void)len;
    g_xcb_last_prop_atom = prop;
    return (xcb_get_property_cookie_t){ 1u };
}
xcb_get_property_reply_t *xcb_get_property_reply(xcb_connection_t *c, xcb_get_property_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    if (g_xcb_last_prop_atom == ATOM_NET_WORKAREA && g_has_workarea) {
        xcb_get_property_reply_t *r = calloc(1, sizeof(*r) + sizeof(g_workarea));
        r->format = 32; r->value_len = 4; r->length = 4;
        memcpy(r + 1, g_workarea, sizeof(g_workarea));
        return r;
    }
    return NULL;
}
xcb_get_geometry_cookie_t xcb_get_geometry(xcb_connection_t *c, xcb_drawable_t d) {
    (void)c; (void)d; return (xcb_get_geometry_cookie_t){ 1u };
}
xcb_get_geometry_reply_t *xcb_get_geometry_reply(xcb_connection_t *c, xcb_get_geometry_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_get_geometry_reply_t *r = calloc(1, sizeof(*r));
    r->width = 1920; r->height = 1080;
    return r;
}
xcb_query_pointer_cookie_t xcb_query_pointer(xcb_connection_t *c, xcb_window_t w) {
    (void)c; (void)w; return (xcb_query_pointer_cookie_t){ 1u };
}
xcb_query_pointer_reply_t *xcb_query_pointer_reply(xcb_connection_t *c, xcb_query_pointer_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_query_pointer_reply_t *r = calloc(1, sizeof(*r));
    r->same_screen = 1;
    r->root_x = g_ptr_rx; r->root_y = g_ptr_ry;
    r->mask = g_ptr_held ? XCB_BUTTON_MASK_1 : 0u;
    return r;
}
xcb_translate_coordinates_cookie_t xcb_translate_coordinates(xcb_connection_t *c, xcb_window_t sw, xcb_window_t dw, int16_t sx, int16_t sy) {
    (void)c; (void)sw; (void)dw; (void)sx; (void)sy; return (xcb_translate_coordinates_cookie_t){ 1u };
}
xcb_translate_coordinates_reply_t *xcb_translate_coordinates_reply(xcb_connection_t *c, xcb_translate_coordinates_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_translate_coordinates_reply_t *r = calloc(1, sizeof(*r));
    r->same_screen = 1;
    r->dst_x = (int16_t)g_panel_x; r->dst_y = (int16_t)g_panel_y;
    return r;
}
xcb_query_tree_cookie_t xcb_query_tree(xcb_connection_t *c, xcb_window_t w) {
    (void)c; g_xcb_last_qt_win = w; return (xcb_query_tree_cookie_t){ 1u };
}
xcb_query_tree_reply_t *xcb_query_tree_reply(xcb_connection_t *c, xcb_query_tree_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_query_tree_reply_t *r = calloc(1, sizeof(*r));
    r->root = 0x100u;
    r->parent = (g_xcb_last_qt_win == 0x200u) ? g_panel_parent : 0x100u;
    return r;
}
xcb_grab_pointer_cookie_t xcb_grab_pointer(xcb_connection_t *c, uint8_t oe, xcb_window_t gw, uint16_t em, uint8_t pm, uint8_t km, xcb_window_t ct, xcb_cursor_t cur, xcb_timestamp_t t) {
    (void)c; (void)oe; (void)gw; (void)em; (void)pm; (void)km; (void)ct; (void)cur; (void)t;
    g_xcb_grabs++;
    return (xcb_grab_pointer_cookie_t){ 1u };
}
xcb_grab_pointer_reply_t *xcb_grab_pointer_reply(xcb_connection_t *c, xcb_grab_pointer_cookie_t ck, xcb_generic_error_t **e) {
    (void)c; (void)ck; if (e) *e = NULL;
    xcb_grab_pointer_reply_t *r = calloc(1, sizeof(*r));
    r->status = XCB_GRAB_STATUS_SUCCESS;
    return r;
}
xcb_void_cookie_t xcb_ungrab_pointer(xcb_connection_t *c, xcb_timestamp_t t) {
    (void)c; (void)t; g_xcb_ungrabs++; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_create_window(xcb_connection_t *c, uint8_t d, xcb_window_t wid, xcb_window_t p, int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t bw, uint16_t cls, xcb_visualid_t vis, uint32_t vm, const void *vl) {
    (void)c; (void)d; (void)wid; (void)p; (void)x; (void)y; (void)w; (void)h; (void)bw; (void)cls; (void)vis; (void)vm; (void)vl;
    g_xcb_wins_alive++;
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_destroy_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; (void)w; assert(g_xcb_wins_alive > 0u); g_xcb_wins_alive--;
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_map_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; if (w != 0x200u) g_xcb_wins_mapped++; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_unmap_window(xcb_connection_t *c, xcb_window_t w) {
    (void)c; if (w != 0x200u && g_xcb_wins_mapped > 0u) g_xcb_wins_mapped--; return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_configure_window(xcb_connection_t *c, xcb_window_t w, uint16_t mask, const void *vl) {
    (void)c;
    const uint32_t *v = (const uint32_t *)vl;
    size_t i = 0u;
    if (mask & XCB_CONFIG_WINDOW_X) { if (w == 0x200u) g_panel_x = (int32_t)v[i]; i++; }
    if (mask & XCB_CONFIG_WINDOW_Y) { if (w == 0x200u) g_panel_y = (int32_t)v[i]; i++; }
    if (mask & XCB_CONFIG_WINDOW_WIDTH) i++;
    if (mask & XCB_CONFIG_WINDOW_HEIGHT) i++;
    if (mask & XCB_CONFIG_WINDOW_BORDER_WIDTH) i++;
    if (mask & XCB_CONFIG_WINDOW_SIBLING) { g_xcb_last_stack_sib = v[i++]; }
    if (mask & XCB_CONFIG_WINDOW_STACK_MODE) { g_xcb_last_stack_mode = v[i++]; }
    return (xcb_void_cookie_t){ 0 };
}
xcb_void_cookie_t xcb_change_property(xcb_connection_t *c, uint8_t m, xcb_window_t w, xcb_atom_t p, xcb_atom_t t, uint8_t f, uint32_t l, const void *d) {
    (void)c; (void)m; (void)w; (void)p; (void)t; (void)f; (void)l; (void)d; return (xcb_void_cookie_t){ 0 };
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
    uint16_t maj = 1u, min = 1u;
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
    uint32_t commits;
    uint32_t attaches;
    void *attached_buf;
    bool has_empty_input_region;
    uint32_t move_calls;
    void *move_seat;
    uint32_t move_serial;
} FakeWl;

static FakeWl   g_wl[MAX_WL_PROXIES];
static uint32_t g_nwl = 0u;
static uint32_t g_wl_seq = 0u;
static uint32_t g_wl_bufs_created = 0u;
static bool     g_wl_auto_sync = false;

static void wl_fake_reset(void) {
    memset(g_wl, 0, sizeof(g_wl));
    g_nwl = 0u;
    g_wl_seq = 0u;
    g_wl_bufs_created = 0u;
    g_wl_auto_sync = false;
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
int wl_display_flush(struct wl_display *d) { (void)d; return 0; }
int wl_display_dispatch_pending(struct wl_display *d) { (void)d; return 0; }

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
        (void)va_arg(ap, void *);
        uint32_t layer = va_arg(ap, uint32_t);
        const char *ns = va_arg(ap, const char *);
        ret = wl_alloc(iface, ver);
        ret->layer = layer;
        snprintf(ret->ns, sizeof(ret->ns), "%s", ns ? ns : "");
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
        }
    } else if (p->iface == &wl_surface_interface) {
        if (op == WL_SURFACE_ATTACH) { p->attached_buf = va_arg(ap, void *); p->attaches++; }
        else if (op == WL_SURFACE_COMMIT) p->commits++;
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

    // Drag-handle reachability clamp and saved-placement resolution across scale/output changes.
    SbLinPoint cl = sb_lin_clamp_drag_origin((SbLinPoint){ -5000, -50 }, 750, 56, wrk, 1.0);
    assert(cl.x == 80.0 + 120.0 - 750.0 && cl.y == 30.0);
    cl = sb_lin_clamp_drag_origin((SbLinPoint){ 5000, 5000 }, 750, 56, wrk, 1.0);
    assert(cl.x == 80.0 + 1360.0 - 120.0 && cl.y == 30.0 + 810.0 - 56.0);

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

    assert(symlink(path, linkp) == 0);
    assert(!sb_lin_store_load(linkp, &out));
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

    // Env path resolution & isolation.
    char *oh = getenv("SWITCHBLADE_HOME") ? strdup(getenv("SWITCHBLADE_HOME")) : NULL;
    char *od = getenv("SWITCHBLADE_DEMO") ? strdup(getenv("SWITCHBLADE_DEMO")) : NULL;
    char *ol = getenv("SWITCHBLADE_HEADLESS") ? strdup(getenv("SWITCHBLADE_HEADLESS")) : NULL;
    char resolved[PATH_MAX];
    setenv("SWITCHBLADE_HOME", dir, 1);
    unsetenv("SWITCHBLADE_DEMO");
    unsetenv("SWITCHBLADE_HEADLESS");
    assert(sb_lin_store_resolve_path(resolved, sizeof(resolved), false) && strcmp(resolved, path) == 0);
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
    restore_env("SWITCHBLADE_HOME", oh); restore_env("SWITCHBLADE_DEMO", od); restore_env("SWITCHBLADE_HEADLESS", ol);
    free(oh); free(od); free(ol);

    assert(sb_lin_store_clear(path));
    assert(access(path, F_OK) != 0);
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
    s->xcb_root_depth = 24u; s->xcb_argb_visual = 0x42u; s->xcb_cmap = 0x300u;
    s->xcb_randr_event_base = 90u;
    if (store_path) snprintf(s->placement_path, sizeof(s->placement_path), "%s", store_path);
    s->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names rn = { .rules = "evdev", .model = "pc105", .layout = "us" };
    s->xkb_map = xkb_keymap_new_from_names(s->xkb_ctx, &rn, XKB_KEYMAP_COMPILE_NO_FLAGS);
    s->xkb_st = xkb_state_new(s->xkb_map);
}

static void x11_press(LinuxShell *s, int16_t rx, int16_t ry) {
    g_ptr_held = true; g_ptr_rx = rx; g_ptr_ry = ry;
    xcb_button_press_event_t bp = {
        .response_type = XCB_BUTTON_PRESS, .detail = 1, .event = s->xcb_win,
        .root_x = rx, .root_y = ry, .event_x = 100, .event_y = 20,
    };
    xcb_q_push(&bp, sizeof(bp));
    sb_sh_display_pump(s);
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

    // Default preserved until first drag.
    assert(sb_sh_display_show(&s));
    assert(g_xcb_default_pos_calls == 1u);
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
    x11_press(&s, 300, 180);
    assert(sb_sh_display_start_drag(&s));
    // Target dx = 245 - 6 = 239 pt (359 px), dy = 192 + 5 = 197 pt (296 px) -> both within 8 pt!
    g_nev = 0u;
    x11_move(&s, 300 + 359, 180 + 296);
    assert(g_nev == 0u); // motion consumed during drag
    assert(g_panel_x == (int32_t)lround(345.0 * 1.5) && g_panel_y == (int32_t)lround(292.0 * 1.5));
    assert(g_xcb_wins_alive == 2u && g_xcb_put_images >= 2u);
    assert(g_xcb_shape_input_calls == 2u); // click-through via SHAPE Input
    assert(g_xcb_last_stack_sib == 0x250u && g_xcb_last_stack_mode == XCB_STACK_MODE_BELOW);

    // Commit on release -> saves file, destroys all guide resources and ungrabs.
    x11_release(&s, 300 + 359, 180 + 296);
    assert(!s.drag_active && g_xcb_wins_alive == 0u && g_xcb_pixmaps_alive == 0u && g_xcb_gcs_alive == 0u);
    assert(g_xcb_grabs == g_xcb_ungrabs);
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
    // 1280/2 - 375 = 265; 720/3 - 28 = 212 (fits in free_y = 720 - 460 = 260).
    assert(g_panel_x == 265 && g_panel_y == 212);

    // Non-composited X11 uses SHAPE bounding rects instead of ARGB pixmaps.
    g_has_compositor = false;
    g_xcb_put_images = 0u;
    g_xcb_shape_bound_calls = 0u;
    x11_press(&s2, 400, 230);
    assert(sb_sh_display_start_drag(&s2));
    x11_move(&s2, 403, 230);
    assert(g_xcb_put_images == 0u && g_xcb_shape_bound_calls >= 1u && g_xcb_shape_bound_last_n > 5u);
    // FocusOut cancels drag and destroys guide windows.
    xcb_focus_out_event_t fo = {
        .response_type = XCB_FOCUS_OUT, .event = s2.xcb_win,
        .detail = XCB_NOTIFY_DETAIL_ANCESTOR, .mode = XCB_NOTIFY_MODE_NORMAL,
    };
    xcb_q_push(&fo, sizeof(fo));
    sb_sh_display_pump(&s2);
    assert(!s2.drag_active && g_xcb_wins_alive == 0u);

    // Also verify RandR screen-change (output removal while visible) cancels drag and reclamps.
    g_mons[0] = (OsLinMonitor){ 0, 0, 900, 600, 0, 0, true };
    xcb_generic_event_t rr = { .response_type = 90u };
    xcb_q_push(&rr, sizeof(rr));
    sb_sh_display_pump(&s2);
    // 900/2 - 375 = 75; 600/3 - 28 = 172 clamped to free_y = 600 - 460 = 140.
    assert(g_panel_x == 75 && g_panel_y == 140);
    g_mons[0] = (OsLinMonitor){ 0, 0, 1280, 720, 0, 0, true };

    // Reset clears saved file and restores default position immediately.
    def_before = g_xcb_default_pos_calls;
    assert(sb_sh_display_reset_position(&s2));
    assert(!s2.saved_placement.valid && access(path, F_OK) != 0);
    assert(g_xcb_default_pos_calls == def_before + 1u);
    assert(g_panel_x == (1280 - 750) / 2 && g_panel_y == (720 - 56) / 3);

    sb_sh_display_cleanup(&s2);
    rmdir(dir);
}

// ---- 4. Wayland layer-shell: anchors/margins, configure verify, sync, fractional, output removal, reset ----

static void init_wl_layer_shell(LinuxShell *s, const char *store_path) {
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
    s->wl_viewporter = (struct sb_wp_viewporter *)wl_alloc(&sb_wp_viewporter_interface, 1u);
    s->wl_frac_mgr = (struct sb_wp_fractional_scale_manager_v1 *)wl_alloc(&sb_wp_fractional_scale_manager_v1_interface, 1u);
    s->wl_layer_shell = (struct sb_zwlr_layer_shell_v1 *)wl_alloc(&sb_zwlr_layer_shell_v1_interface, 4u);
    s->wl_layer_shell_ver = 4u;
}

static void wl_send_layer_cfg(struct sb_zwlr_layer_surface_v1 *ls, uint32_t ser, uint32_t w, uint32_t h) {
    FakeWl *f = wl_as(ls);
    const struct sb_zwlr_layer_surface_v1_listener *l = f->listener;
    l->configure(f->ldata, ls, ser, w, h);
}

static void test_wayland_layer_shell_placement(void) {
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
    FakeWl *pls = wl_as(s.wl_layer_surf);
    // Default before first drag is unanchored (0) with zero margins.
    assert(pls->anchor == 0u && pls->margin_top == 0 && pls->margin_left == 0);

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
    // Centered origin on 1920x1080: ((1920-750)/2 = 585, (1080-56)/2 = 512).
    assert(s.wl_layer_place.origin_x == 585.0 && s.wl_layer_place.origin_y == 512.0);

    // Drag to a free position (1000, 100): pointer starts at surface-local (100, 20) -> output (685, 532).
    ptr_l.enter(&s, NULL, 10u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 11u, 1u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    // Move +415, -412 in pre-commit surface-local coords -> (515, -392).
    ptr_l.motion(&s, NULL, 2u, wl_fixed_from_int(515), wl_fixed_from_int(-392));
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT));
    assert(pls->margin_left == 1000 && pls->margin_top == 100);
    assert(s.wl_drag_sync != NULL);
    // Second motion before sync.done is queued without double-counting the 415 px shift!
    ptr_l.motion(&s, NULL, 3u, wl_fixed_from_int(525), wl_fixed_from_int(-392));
    assert(pls->margin_left == 1000 && s.wl_drag_has_queued);
    wl_fire_sync(&s);
    sb_sh_display_pump(&s);
    assert(pls->margin_left == 1010 && pls->margin_top == 100);
    wl_fire_sync(&s);
    ptr_l.button(&s, NULL, 12u, 4u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(!s.drag_active && s.saved_placement.valid && !s.saved_placement.snap_x);
    assert(s.saved_placement.offset_x == 1010.0 && s.saved_placement.top_inset == 100.0);

    // Configure verification: if compositor configures a wider surface (1200) at left=1010 on 1920,
    // verify_configure reclamps margin_left to 1920 - 1200 = 720 and re-sends set_margin.
    wl_send_layer_cfg(s.wl_layer_surf, 4u, 1200u, 56u);
    assert(pls->margin_left == 720 && s.wl_layer_place.pending_cfg && !s.wl_layer_place.verified);
    wl_send_layer_cfg(s.wl_layer_surf, 5u, 1200u, 56u);
    assert(s.wl_layer_place.verified && pls->margin_left == 720);

    // Drag to horizontal center + upper third (360 -> top 332) shows LAYER_TOP click-through guides.
    g_wl_auto_sync = true;
    sb_sh_wl_layer_apply_saved(&s, true);
    assert(pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.enter(&s, NULL, 20u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 21u, 10u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    // From (1010, 100) to (585, 332): dx = -425, dy = +232 -> local (-325, 252).
    ptr_l.motion(&s, NULL, 11u, wl_fixed_from_int(-325), wl_fixed_from_int(252));
    assert(pls->anchor == SB_WLR_ANCHOR_TOP && pls->margin_left == 0 && pls->margin_top == 332);
    assert(s.wl_guide_x.layer && s.wl_guide_y.layer);
    assert(wl_as(s.wl_guide_x.layer)->layer == SB_WLR_LAYER_TOP);
    assert(wl_as(s.wl_guide_x.layer)->kbd_mode == SB_WLR_KBD_NONE);
    assert(wl_as(s.wl_guide_x.surf)->has_empty_input_region);
    // Guide attaches buffer only after configure.
    assert(wl_as(s.wl_guide_x.surf)->attached_buf == NULL);
    wl_send_layer_cfg(s.wl_guide_x.layer, 6u, 3u, 1080u);
    assert(s.wl_guide_x.bufs[0].buf != NULL && s.wl_guide_x.bufs[0].busy);
    assert(wl_as(s.wl_guide_x.surf)->attached_buf == s.wl_guide_x.bufs[0].buf);
    // Hide mid-drag destroys both guides, sync callback, and buffers, leaving prior saved (1010, 100).
    s.visible = false;
    sb_sh_display_hide(&s);
    assert(!s.drag_active && s.wl_guide_x.surf == NULL && s.wl_guide_y.surf == NULL);
    assert(wl_count_alive(&wl_surface_interface) == 0u);
    assert(wl_count_alive(&wl_buffer_interface) == 0u);
    assert(wl_count_alive(&wl_callback_interface) == 0u);
    assert(s.saved_placement.offset_x == 1010.0 && !s.saved_placement.snap_x);

    // Also test Escape cancellation on Wayland layer-shell and restart restore from disk.
    s.saved_placement = (SbLinSavedPlacement){ 0 };
    s.placement_loaded = false;
    // Re-create window (hide/show + reload) and verify Escape restores (1010, 100), then remove output 10.
    s.visible = true;
    s.wl_surf = wl_compositor_create_surface(s.wl_comp);
    sb_sh_wl_setup_surface_scale(&s, &lw, &lh);
    assert(sb_sh_wl_attach_layer_role(&s, lw, lh, true));
    pls = wl_as(s.wl_layer_surf);
    wl_send_layer_cfg(s.wl_backdrops[0].layer, 7u, 1920u, 1080u);
    wl_send_layer_cfg(s.wl_backdrops[1].layer, 8u, 1000u, 600u);
    assert(pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.enter(&s, NULL, 25u, s.wl_surf, wl_fixed_from_int(100), wl_fixed_from_int(20));
    ptr_l.button(&s, NULL, 26u, 15u, 272u, WL_POINTER_BUTTON_STATE_PRESSED);
    assert(sb_sh_display_start_drag(&s));
    ptr_l.motion(&s, NULL, 16u, wl_fixed_from_int(0), wl_fixed_from_int(200));
    assert(pls->margin_left == 910 && pls->margin_top == 280);
    g_nev = 0u;
    kbd_l.key(&s, NULL, 27u, 17u, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED);
    assert(!s.drag_active && g_nev == 0u && pls->margin_left == 1010 && pls->margin_top == 100);
    ptr_l.button(&s, NULL, 28u, 18u, 272u, WL_POINTER_BUTTON_STATE_RELEASED);
    assert(s.saved_placement.offset_x == 1010.0 && s.saved_placement.top_inset == 100.0);
    sb_sh_wl_output_remove(&s, 10u);
    assert(s.wl_active_output_name == 0u);
    assert(pls->anchor == (SB_WLR_ANCHOR_TOP | SB_WLR_ANCHOR_LEFT));
    assert(pls->margin_left == 250 && pls->margin_top == 100); // 1000 - 750 = 250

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
    test_wayland_layer_shell_placement();
    test_wayland_guide_delayed_release();
    test_wayland_xdg_toplevel();
    printf("panel_placement_linux_test: ok\n");
    return 0;
}
