// Regression test for Wayland GlobalShortcuts portal BindShortcuts Response handling (#865).
//
// Build and run under a private session bus:
//   clang-23 -std=c11 -O2 -Wall -Wextra -Werror \
//     -Ilibs/gui2/linux -Ilibs/ui/mac -Ilibs/switchblade_host/mac \
//     tests/hotkeys_portal_linux_test.c \
//     $(pkg-config --cflags --libs xkbcommon xcb dbus-1) -ldl -lpthread \
//     -o .build/hotkeys_portal_linux_test && dbus-run-session -- .build/hotkeys_portal_linux_test
#define _GNU_SOURCE
#include "shell_linux_internal.h"
#include "shell_linux_hotkeys_portal.h"
#include <assert.h>
#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t id;
    bool     bound;
} StatusEv;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    bool            stop;
    bool            ready;
    uint32_t        create_code;
    uint32_t        bind_code;
    bool            bind_empty_shortcuts;
    int             bind_calls;
    int             close_calls;
    StatusEv        evs[16];
    size_t          n_evs;
} PortalMock;

static void on_status(void *ctx, uint32_t id, bool bound) {
    PortalMock *pm = (PortalMock *)ctx;
    pthread_mutex_lock(&pm->mu);
    assert(pm->n_evs < 16u);
    pm->evs[pm->n_evs++] = (StatusEv){ .id = id, .bound = bound };
    pthread_cond_broadcast(&pm->cv);
    pthread_mutex_unlock(&pm->mu);
}

static void send_bind_response(DBusConnection *c, const char *req_p, uint32_t code, bool empty_list) {
    DBusMessage *sig = dbus_message_new_signal(req_p, SB_PORTAL_REQ_IFACE, "Response");
    assert(sig != NULL);
    DBusMessageIter it, dict, ent, var, arr, st, sdict, sent, svar;
    dbus_uint32_t dc = code;
    dbus_message_iter_init_append(sig, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &dc);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (code == 0u) {
        const char *k = "shortcuts";
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k);
        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "a(sa{sv})", &var);
        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(sa{sv})", &arr);
        if (!empty_list) {
            const char *sid = "sb-1", *tk = "trigger_description", *tv = "CTRL+space";
            dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &sid);
            dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &sdict);
            dbus_message_iter_open_container(&sdict, DBUS_TYPE_DICT_ENTRY, NULL, &sent);
            dbus_message_iter_append_basic(&sent, DBUS_TYPE_STRING, &tk);
            dbus_message_iter_open_container(&sent, DBUS_TYPE_VARIANT, "s", &svar);
            dbus_message_iter_append_basic(&svar, DBUS_TYPE_STRING, &tv);
            dbus_message_iter_close_container(&sent, &svar);
            dbus_message_iter_close_container(&sdict, &sent);
            dbus_message_iter_close_container(&st, &sdict);
            dbus_message_iter_close_container(&arr, &st);
        }
        dbus_message_iter_close_container(&var, &arr);
        dbus_message_iter_close_container(&ent, &var);
        dbus_message_iter_close_container(&dict, &ent);
    }
    dbus_message_iter_close_container(&it, &dict);
    dbus_connection_send(c, sig, NULL);
    dbus_message_unref(sig);
}

static void *portal_thread(void *arg) {
    PortalMock *pm = (PortalMock *)arg;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *c = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(c && !dbus_error_is_set(&err));
    dbus_connection_set_exit_on_disconnect(c, FALSE);
    int r = dbus_bus_request_name(c, SB_PORTAL_BUS_NAME, DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    assert(r == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER);

    pthread_mutex_lock(&pm->mu);
    pm->ready = true;
    pthread_cond_broadcast(&pm->cv);
    pthread_mutex_unlock(&pm->mu);

    int seq = 1;
    for (;;) {
        pthread_mutex_lock(&pm->mu);
        bool stop = pm->stop;
        pthread_mutex_unlock(&pm->mu);
        if (stop) break;

        dbus_connection_read_write(c, 20);
        DBusMessage *m = NULL;
        while ((m = dbus_connection_pop_message(c)) != NULL) {
            if (dbus_message_is_method_call(m, SB_DBUS_PROPS_IFACE, "Get")) {
                DBusMessage *rep = dbus_message_new_method_return(m);
                DBusMessageIter it, var;
                dbus_uint32_t ver = 1u;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &ver);
                dbus_message_iter_close_container(&it, &var);
                dbus_connection_send(c, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(m, SB_PORTAL_GS_IFACE, "CreateSession")) {
                char req_p[128], ses_p[128];
                snprintf(req_p, sizeof(req_p), "/org/freedesktop/portal/desktop/request/p/%d", seq);
                snprintf(ses_p, sizeof(ses_p), "/org/freedesktop/portal/desktop/session/p/%d", seq++);
                const char *rp = req_p, *sp = ses_p, *key = "session_handle";
                DBusMessage *rep = dbus_message_new_method_return(m);
                dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &rp, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, NULL);
                dbus_message_unref(rep);

                pthread_mutex_lock(&pm->mu);
                dbus_uint32_t cc = pm->create_code;
                pthread_mutex_unlock(&pm->mu);

                DBusMessage *sig = dbus_message_new_signal(req_p, SB_PORTAL_REQ_IFACE, "Response");
                DBusMessageIter it, dict, ent, var;
                dbus_message_iter_init_append(sig, &it);
                dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &cc);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
                if (cc == 0u) {
                    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
                    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &sp);
                    dbus_message_iter_close_container(&ent, &var);
                    dbus_message_iter_close_container(&dict, &ent);
                }
                dbus_message_iter_close_container(&it, &dict);
                dbus_connection_send(c, sig, NULL);
                dbus_message_unref(sig);
            } else if (dbus_message_is_method_call(m, SB_PORTAL_GS_IFACE, "BindShortcuts")) {
                char req_p[128];
                snprintf(req_p, sizeof(req_p), "/org/freedesktop/portal/desktop/request/b/%d", seq++);
                const char *rp = req_p;
                DBusMessage *rep = dbus_message_new_method_return(m);
                dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &rp, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, NULL);
                dbus_message_unref(rep);

                pthread_mutex_lock(&pm->mu);
                uint32_t bc = pm->bind_code;
                bool empty = pm->bind_empty_shortcuts;
                pm->bind_calls++;
                pthread_cond_broadcast(&pm->cv);
                pthread_mutex_unlock(&pm->mu);

                send_bind_response(c, req_p, bc, empty);
            } else if (dbus_message_is_method_call(m, SB_PORTAL_SES_IFACE, "Close")) {
                pthread_mutex_lock(&pm->mu);
                pm->close_calls++;
                pthread_cond_broadcast(&pm->cv);
                pthread_mutex_unlock(&pm->mu);
            }
            dbus_connection_flush(c);
            dbus_message_unref(m);
        }
    }
    dbus_connection_close(c);
    dbus_connection_unref(c);
    return NULL;
}

static bool wait_evs(PortalMock *pm, size_t want, int min_closes, int ms) {
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    uint64_t ns = (uint64_t)dl.tv_nsec + (uint64_t)ms * 1000000uLL;
    dl.tv_sec += (time_t)(ns / 1000000000uLL);
    dl.tv_nsec = (long)(ns % 1000000000uLL);
    pthread_mutex_lock(&pm->mu);
    while (!pm->ready || pm->n_evs < want || pm->close_calls < min_closes) {
        if (pthread_cond_timedwait(&pm->cv, &pm->mu, &dl) == ETIMEDOUT) break;
    }
    bool ok = pm->ready && pm->n_evs >= want && pm->close_calls >= min_closes;
    pthread_mutex_unlock(&pm->mu);
    return ok;
}

static void test_stale_gen_suppressed(void) {
    PortalMock pm = { 0 };
    pthread_mutex_init(&pm.mu, NULL);
    pthread_cond_init(&pm.cv, NULL);
    SbHkPortal p = { 0 };
    pthread_mutex_init(&p.mu, NULL);
    p.gen = 3u;
    p.on_status = on_status;
    p.on_status_ctx = &pm;
    sb_hk_portal_emit_status(&p, 2u, 1u, false);
    assert(pm.n_evs == 0u);
    sb_hk_portal_emit_status(&p, 3u, 1u, false);
    assert(pm.n_evs == 1u && pm.evs[0].id == 1u && !pm.evs[0].bound);
    pthread_mutex_destroy(&p.mu);
    pthread_cond_destroy(&pm.cv);
    pthread_mutex_destroy(&pm.mu);
}

int main(void) {
    test_stale_gen_suppressed();

    dbus_threads_init_default();
    PortalMock pm = { 0 };
    pthread_mutex_init(&pm.mu, NULL);
    pthread_cond_init(&pm.cv, NULL);
    pm.bind_code = 1u; // cancel

    pthread_t th;
    assert(pthread_create(&th, NULL, portal_thread, &pm) == 0);
    assert(wait_evs(&pm, 0u, 0, 2000));

    SbHotkeyMgr mgr = { 0 };
    // 1. User cancels (Response 1) -> status(1, false) and session closed.
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &pm, 1u, 49u, UI_MOD_OPT));
    assert(wait_evs(&pm, 1u, 1, 2000));
    assert(pm.evs[0].id == 1u && !pm.evs[0].bound);

    // 2. Rebind declined (Response 2) -> fresh session, status(1, false), session closed.
    pthread_mutex_lock(&pm.mu);
    pm.bind_code = 2u;
    pthread_mutex_unlock(&pm.mu);
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &pm, 1u, 49u, UI_MOD_CMD));
    assert(wait_evs(&pm, 2u, 2, 2000));
    assert(pm.evs[1].id == 1u && !pm.evs[1].bound);

    // 3. Rebind approved (Response 0 with sb-1) -> status(1, true).
    pthread_mutex_lock(&pm.mu);
    pm.bind_code = 0u;
    pm.bind_empty_shortcuts = false;
    pthread_mutex_unlock(&pm.mu);
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &pm, 1u, 49u, UI_MOD_CMD));
    assert(wait_evs(&pm, 3u, 2, 2000));
    assert(pm.evs[2].id == 1u && pm.evs[2].bound);

    // 4. Response 0 with empty shortcuts array -> status(1, false).
    pthread_mutex_lock(&pm.mu);
    pm.bind_code = 0u;
    pm.bind_empty_shortcuts = true;
    pthread_mutex_unlock(&pm.mu);
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &pm, 1u, 49u, UI_MOD_OPT));
    assert(wait_evs(&pm, 4u, 3, 2000));
    assert(pm.evs[3].id == 1u && !pm.evs[3].bound);

    // 5. CreateSession refused (Response 2) -> status(1, false).
    pthread_mutex_lock(&pm.mu);
    pm.create_code = 2u;
    pthread_mutex_unlock(&pm.mu);
    assert(sb_hk_portal_register_ex(&mgr, NULL, NULL, NULL, on_status, &pm, 1u, 49u, UI_MOD_CMD));
    assert(wait_evs(&pm, 5u, 4, 2000));
    assert(pm.evs[4].id == 1u && !pm.evs[4].bound);

    sb_hk_portal_destroy(mgr.portal);
    pthread_mutex_lock(&pm.mu);
    pm.stop = true;
    pthread_mutex_unlock(&pm.mu);
    pthread_join(th, NULL);
    pthread_cond_destroy(&pm.cv);
    pthread_mutex_destroy(&pm.mu);
    printf("hotkeys_portal_linux_test: PASS\n");
    return 0;
}
