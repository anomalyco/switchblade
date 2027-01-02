// Optional XDG Desktop Portal Screenshot (org.freedesktop.portal.Screenshot)
// interactive region capture for Linux Screen OCR and screen capture.
// Reuses the runtime-loaded libdbus-1 bindings (a11y_linux_dbus.h) with a
// private per-call session bus connection: zero build-time or DT_NEEDED
// dependency on libdbus-1, and safe to call from detached worker threads.
#pragma once

#include "a11y_linux_dbus.h"
#include "os_linux_internal.h"

#define OS_LIN_SS_PORTAL_BUS             "org.freedesktop.portal.Desktop"
#define OS_LIN_SS_PORTAL_PATH            "/org/freedesktop/portal/desktop"
#define OS_LIN_SS_PORTAL_IFACE           "org.freedesktop.portal.Screenshot"
#define OS_LIN_SS_PORTAL_REQ_IFACE       "org.freedesktop.portal.Request"
#define OS_LIN_SS_PORTAL_REQ_PREFIX      "/org/freedesktop/portal/desktop/request/"
#define OS_LIN_SS_PORTAL_TIMEOUT_MS      120000
#define OS_LIN_SS_PORTAL_CALL_TIMEOUT_MS 10000
#define OS_LIN_SS_PORTAL_POLL_SLICE_MS   200
#define OS_LIN_SS_PORTAL_PATH_MAX        4096u
#define OS_LIN_SS_PORTAL_URI_MAX         (OS_LIN_SS_PORTAL_PATH_MAX * 3u + 32u)
#define OS_LIN_SS_PORTAL_OBJ_PATH_MAX    512u
#define OS_LIN_SS_PORTAL_MAX_BYTES       (64uLL * 1024uLL * 1024uLL)

typedef enum {
    OS_LIN_SS_PORTAL_OK = 0,
    OS_LIN_SS_PORTAL_CANCEL = 1,
    OS_LIN_SS_PORTAL_UNAVAILABLE = 2,
    OS_LIN_SS_PORTAL_ERR = 3,
} OsLinSsPortalStatus;

static _Atomic uint64_t g_os_lin_ss_portal_seq = 1uLL;
static pthread_once_t   g_os_lin_ss_portal_dbus_once = PTHREAD_ONCE_INIT;
static SbDBusApi        g_os_lin_ss_portal_dbus_api;

static void os_lin_ss_portal_dbus_init(void) {
    (void)sb_dbus_load(&g_os_lin_ss_portal_dbus_api, "libdbus-1.so.3");
}

static inline const SbDBusApi *os_lin_ss_portal_dbus(void) {
    (void)pthread_once(&g_os_lin_ss_portal_dbus_once, os_lin_ss_portal_dbus_init);
    return g_os_lin_ss_portal_dbus_api.ready ? &g_os_lin_ss_portal_dbus_api : NULL;
}

static inline bool os_lin_ss_portal_elem_char_ok(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_';
}

// Resolves the session bus address without triggering X11 dbus-launch autolaunch.
static inline const char *os_lin_ss_portal_bus_addr(char *buf, size_t cap) {
    const char *addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (addr && addr[0]) return addr;
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (!rt || rt[0] != '/' || !buf || cap == 0u) return NULL;
    for (const char *p = rt; *p; p++) {
        if (*p == ',' || *p == ';' || *p == '=' || *p == '%') return NULL;
    }
    char sock[512];
    int sn = snprintf(sock, sizeof(sock), "%s/bus", rt);
    if (sn <= 0 || (size_t)sn >= sizeof(sock)) return NULL;
    struct stat st;
    if (stat(sock, &st) != 0 || !S_ISSOCK(st.st_mode)) return NULL;
    int an = snprintf(buf, cap, "unix:path=%s", sock);
    if (an <= 0 || (size_t)an >= cap) return NULL;
    return buf;
}

static inline bool os_lin_ss_portal_has_bus_env(void) {
    char buf[544];
    return os_lin_ss_portal_bus_addr(buf, sizeof(buf)) != NULL;
}

// Sanitizes a D-Bus unique sender name (e.g. ":1.42" -> "1_42") per the XDG portal Request spec.
static inline bool os_lin_ss_portal_sanitize_sender(const char *unique_name, char *out, size_t cap) {
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    if (!unique_name || unique_name[0] != ':' || unique_name[1] == '\0') return false;
    size_t o = 0u;
    for (const char *p = unique_name + 1; *p; p++) {
        char c = (*p == '.') ? '_' : *p;
        if (!os_lin_ss_portal_elem_char_ok(c) || o + 1u >= cap) {
            out[0] = '\0';
            return false;
        }
        out[o++] = c;
    }
    out[o] = '\0';
    return o > 0u;
}

static inline bool os_lin_ss_portal_valid_obj_path(const char *path) {
    if (!path || path[0] != '/') return false;
    size_t len = strlen(path);
    if (len == 0u || len >= OS_LIN_SS_PORTAL_OBJ_PATH_MAX) return false;
    if (len == 1u) return true;
    if (path[len - 1u] == '/') return false;
    for (size_t i = 1u; i < len; i++) {
        if (path[i] == '/') {
            if (path[i - 1u] == '/') return false;
        } else if (!os_lin_ss_portal_elem_char_ok(path[i])) {
            return false;
        }
    }
    return true;
}

static inline bool os_lin_ss_portal_format_request_path(const char *unique_name, const char *token,
                                                        char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!token || !token[0]) return false;
    for (const char *p = token; *p; p++) {
        if (!os_lin_ss_portal_elem_char_ok(*p)) return false;
    }
    char sender[128];
    if (!os_lin_ss_portal_sanitize_sender(unique_name, sender, sizeof(sender))) return false;
    int n = snprintf(out, cap, "%s%s/%s", OS_LIN_SS_PORTAL_REQ_PREFIX, sender, token);
    if (n <= 0 || (size_t)n >= cap || !os_lin_ss_portal_valid_obj_path(out)) {
        out[0] = '\0';
        return false;
    }
    return true;
}

// Strictly decodes a local file:///<path> or file://localhost/<path> URI into a POSIX path.
// Rejects other schemes, remote hosts, relative/empty/directory paths, unencoded query or
// fragment delimiters, invalid or truncated percent escapes, embedded %00, and oversized paths.
static inline bool os_lin_ss_portal_decode_file_uri(const char *uri, char *out, size_t cap) {
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    if (!uri || strncmp(uri, "file://", 7) != 0) return false;
    const char *p = uri + 7;
    if (p[0] == '/') {
        // file:///<path>
    } else if (strncmp(p, "localhost/", 10) == 0) {
        p += 9;
    } else {
        return false;
    }
    if (p[1] == '\0') return false;

    size_t max_out = cap < OS_LIN_SS_PORTAL_PATH_MAX ? cap : OS_LIN_SS_PORTAL_PATH_MAX;
    size_t o = 0u;
    while (*p) {
        unsigned char byte = 0u;
        if (*p == '%') {
            int hi = os_lin_hex_val(p[1]);
            int lo = (hi >= 0) ? os_lin_hex_val(p[2]) : -1;
            if (hi < 0 || lo < 0) { out[0] = '\0'; return false; }
            byte = (unsigned char)((hi << 4) | lo);
            if (byte == 0u) { out[0] = '\0'; return false; }
            p += 3;
        } else if (*p == '?' || *p == '#') {
            out[0] = '\0';
            return false;
        } else {
            byte = (unsigned char)*p;
            p += 1;
        }
        if (o + 1u >= max_out) { out[0] = '\0'; return false; }
        out[o++] = (char)byte;
    }
    if (o < 2u || out[0] != '/' || out[o - 1u] == '/') {
        out[0] = '\0';
        return false;
    }
    out[o] = '\0';
    return true;
}

static inline void os_lin_ss_portal_set_err(char *err, size_t err_sz, const char *msg) {
    if (err && err_sz > 0u) snprintf(err, err_sz, "%s", msg);
}

// Copies a portal-returned regular file to dst_path (0600, O_NOFOLLOW) without unlinking src_path.
static inline bool os_lin_ss_portal_copy_file(const char *src_path, const char *dst_path,
                                              char *err, size_t err_sz) {
    if (!src_path || src_path[0] != '/' || !dst_path || !dst_path[0]) {
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned an invalid image path");
        return false;
    }
    int sfd = open(src_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (sfd < 0) {
        os_lin_ss_portal_set_err(err, err_sz, "Could not open screenshot from portal");
        return false;
    }
    struct stat st;
    if (fstat(sfd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || (uint64_t)st.st_size > OS_LIN_SS_PORTAL_MAX_BYTES) {
        close(sfd);
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned an unsupported image file");
        return false;
    }
    int dfd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (dfd < 0) {
        close(sfd);
        os_lin_ss_portal_set_err(err, err_sz, "Could not save temporary screenshot");
        return false;
    }
    const size_t buf_sz = 65536u;
    uint8_t *buf = (uint8_t *)malloc(buf_sz);
    if (!buf) {
        close(sfd);
        close(dfd);
        unlink(dst_path);
        os_lin_ss_portal_set_err(err, err_sz, "Out of memory during screen capture");
        return false;
    }
    uint64_t total = 0uLL;
    bool ok = true;
    for (;;) {
        ssize_t r = read(sfd, buf, buf_sz);
        if (r < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (r == 0) break;
        total += (uint64_t)r;
        if (total > OS_LIN_SS_PORTAL_MAX_BYTES) { ok = false; break; }
        size_t off = 0u;
        while (off < (size_t)r) {
            ssize_t w = write(dfd, buf + off, (size_t)r - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                ok = false;
                break;
            }
            off += (size_t)w;
        }
        if (!ok) break;
    }
    free(buf);
    close(sfd);
    if (ok && total == 0uLL) ok = false;
    if (ok && fchmod(dfd, 0600) != 0) ok = false;
    if (close(dfd) != 0) ok = false;
    if (!ok) {
        unlink(dst_path);
        os_lin_ss_portal_set_err(err, err_sz, "Could not copy screenshot from portal");
    }
    return ok;
}

static inline bool os_lin_ss_portal_err_is_unavailable(const char *err_name) {
    if (!err_name || !err_name[0]) return false;
    static const char *const kNames[] = {
        "org.freedesktop.DBus.Error.ServiceUnknown",
        "org.freedesktop.DBus.Error.NameHasNoOwner",
        SB_DBUS_ERR_UNKNOWN_IFACE,
        SB_DBUS_ERR_UNKNOWN_METHOD,
        SB_DBUS_ERR_UNKNOWN_OBJECT,
        "org.freedesktop.DBus.Error.Spawn.ServiceNotValid",
        "org.freedesktop.DBus.Error.Spawn.ExecFailed",
        "org.freedesktop.DBus.Error.Spawn.FileInvalid",
        "org.freedesktop.DBus.Error.Spawn.ChildExited",
        "org.freedesktop.DBus.Error.Spawn.Failed",
    };
    for (size_t i = 0u; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
        if (strcmp(err_name, kNames[i]) == 0) return true;
    }
    return false;
}

static inline OsLinSsPortalStatus os_lin_ss_portal_map_response(uint32_t code, const char *uri,
                                                                char *err, size_t err_sz) {
    if (code == 0u) {
        if (!uri || !uri[0]) {
            os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned no image URI");
            return OS_LIN_SS_PORTAL_ERR;
        }
        return OS_LIN_SS_PORTAL_OK;
    }
    if (code == 1u) return OS_LIN_SS_PORTAL_CANCEL;
    os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal capture failed");
    return OS_LIN_SS_PORTAL_ERR;
}

static inline bool os_lin_ss_portal_append_dict_sv_bool(const SbDBusApi *d, SbDBusMessageIter *arr,
                                                        const char *k, bool val) {
    SbDBusMessageIter e, v;
    if (!d->message_iter_open_container(arr, SB_DBUS_TYPE_DICT_ENTRY, NULL, &e)) return false;
    if (!sb_dbus_append_str(d, &e, k) ||
        !d->message_iter_open_container(&e, SB_DBUS_TYPE_VARIANT, "b", &v)) {
        d->message_iter_abandon_container(arr, &e);
        return false;
    }
    sb_dbus_bool_t bv = val ? 1u : 0u;
    if (!d->message_iter_append_basic(&v, SB_DBUS_TYPE_BOOLEAN, &bv)) {
        d->message_iter_abandon_container(&e, &v);
        d->message_iter_abandon_container(arr, &e);
        return false;
    }
    if (!d->message_iter_close_container(&e, &v)) {
        d->message_iter_abandon_container(arr, &e);
        return false;
    }
    return d->message_iter_close_container(arr, &e) != 0;
}

static inline bool os_lin_ss_portal_add_response_match(const SbDBusApi *d, SbDBusConnection *conn,
                                                       const char *req_path) {
    if (!os_lin_ss_portal_valid_obj_path(req_path)) return false;
    char rule[768];
    int n = snprintf(rule, sizeof(rule),
                     "type='signal',sender='%s',interface='%s',member='Response',path='%s'",
                     OS_LIN_SS_PORTAL_BUS, OS_LIN_SS_PORTAL_REQ_IFACE, req_path);
    if (n <= 0 || (size_t)n >= sizeof(rule)) return false;
    SbDBusError derr;
    d->error_init(&derr);
    d->bus_add_match(conn, rule, &derr);
    bool ok = !d->error_is_set(&derr);
    d->error_free(&derr);
    d->connection_flush(conn);
    return ok;
}

static inline bool os_lin_ss_portal_parse_response(const SbDBusApi *d, SbDBusMessage *msg,
                                                   uint32_t *code_out, char *uri_out, size_t uri_cap) {
    if (!code_out || !uri_out || uri_cap == 0u) return false;
    uri_out[0] = '\0';
    SbDBusMessageIter it;
    if (!d->message_iter_init(msg, &it)) return false;
    if (d->message_iter_get_arg_type(&it) != SB_DBUS_TYPE_UINT32) return false;
    uint32_t code = 2u;
    d->message_iter_get_basic(&it, &code);
    *code_out = code;
    if (code != 0u) return true;
    if (!d->message_iter_next(&it) || d->message_iter_get_arg_type(&it) != SB_DBUS_TYPE_ARRAY) {
        return true;
    }
    SbDBusMessageIter arr;
    d->message_iter_recurse(&it, &arr);
    while (d->message_iter_get_arg_type(&arr) == SB_DBUS_TYPE_DICT_ENTRY) {
        SbDBusMessageIter ent, var;
        d->message_iter_recurse(&arr, &ent);
        if (d->message_iter_get_arg_type(&ent) == SB_DBUS_TYPE_STRING) {
            const char *key = NULL;
            d->message_iter_get_basic(&ent, &key);
            if (key && strcmp(key, "uri") == 0 && d->message_iter_next(&ent) &&
                d->message_iter_get_arg_type(&ent) == SB_DBUS_TYPE_VARIANT) {
                d->message_iter_recurse(&ent, &var);
                if (d->message_iter_get_arg_type(&var) == SB_DBUS_TYPE_STRING) {
                    const char *val = NULL;
                    d->message_iter_get_basic(&var, &val);
                    if (val) {
                        size_t vlen = strlen(val);
                        if (vlen >= uri_cap) return false;
                        memcpy(uri_out, val, vlen + 1u);
                    }
                }
                return true;
            }
        }
        (void)d->message_iter_next(&arr);
    }
    return true;
}

static inline SbDBusMessage *os_lin_ss_portal_build_call(const SbDBusApi *d, const char *token) {
    SbDBusMessage *call = d->message_new_method_call(
        OS_LIN_SS_PORTAL_BUS, OS_LIN_SS_PORTAL_PATH, OS_LIN_SS_PORTAL_IFACE, "Screenshot");
    if (!call) return NULL;
    SbDBusMessageIter it, opts;
    d->message_iter_init_append(call, &it);
    if (!sb_dbus_append_str(d, &it, "") ||
        !d->message_iter_open_container(&it, SB_DBUS_TYPE_ARRAY, "{sv}", &opts)) {
        d->message_unref(call);
        return NULL;
    }
    bool ok = sb_dbus_append_dict_sv_str(d, &opts, "handle_token", token) &&
              os_lin_ss_portal_append_dict_sv_bool(d, &opts, "interactive", true);
    if (!ok) {
        d->message_iter_abandon_container(&it, &opts);
        d->message_unref(call);
        return NULL;
    }
    if (!d->message_iter_close_container(&it, &opts)) {
        d->message_unref(call);
        return NULL;
    }
    return call;
}

static inline OsLinSsPortalStatus os_lin_ss_portal_wait_response(
    const SbDBusApi *d, SbDBusConnection *conn, const char *pred_path, const char *ret_path,
    int timeout_ms, char *uri_out, size_t uri_cap, char *err, size_t err_sz) {
    uint64_t deadline_ns = os_lin_mono_ns() +
                           (uint64_t)(timeout_ms > 0 ? timeout_ms : 0) * 1000000uLL;
    bool disconnected = false;
    for (;;) {
        SbDBusMessage *msg = NULL;
        while ((msg = d->connection_pop_message(conn)) != NULL) {
            bool is_resp = d->message_get_type(msg) == SB_DBUS_MESSAGE_TYPE_SIGNAL;
            if (is_resp) {
                const char *iface = d->message_get_interface(msg);
                const char *member = d->message_get_member(msg);
                const char *path = d->message_get_path(msg);
                is_resp = iface && member && path &&
                          strcmp(iface, OS_LIN_SS_PORTAL_REQ_IFACE) == 0 &&
                          strcmp(member, "Response") == 0 &&
                          (strcmp(path, ret_path) == 0 || strcmp(path, pred_path) == 0);
            }
            if (!is_resp) {
                d->message_unref(msg);
                continue;
            }
            uint32_t code = 2u;
            bool parsed = os_lin_ss_portal_parse_response(d, msg, &code, uri_out, uri_cap);
            d->message_unref(msg);
            if (!parsed) {
                os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned an invalid response");
                return OS_LIN_SS_PORTAL_ERR;
            }
            return os_lin_ss_portal_map_response(code, uri_out, err, err_sz);
        }
        if (disconnected) {
            os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal disconnected");
            return OS_LIN_SS_PORTAL_ERR;
        }
        uint64_t now_ns = os_lin_mono_ns();
        if (now_ns >= deadline_ns) {
            os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal timed out");
            return OS_LIN_SS_PORTAL_ERR;
        }
        uint64_t rem_ms = (deadline_ns - now_ns + 999999uLL) / 1000000uLL;
        int slice_ms = rem_ms > (uint64_t)OS_LIN_SS_PORTAL_POLL_SLICE_MS
                           ? OS_LIN_SS_PORTAL_POLL_SLICE_MS
                           : (int)rem_ms;
        if (!d->connection_read_write(conn, slice_ms) && !d->connection_get_is_connected(conn)) {
            disconnected = true;
        }
    }
}

static inline OsLinSsPortalStatus os_lin_ss_portal_capture_with_api(
    const SbDBusApi *d, const char *bus_addr, const char *png_path,
    int timeout_ms, char *err, size_t err_sz) {
    if (!d || !d->ready || !bus_addr || !bus_addr[0]) return OS_LIN_SS_PORTAL_UNAVAILABLE;
    if (!png_path || !png_path[0]) {
        os_lin_ss_portal_set_err(err, err_sz, "Invalid screenshot output path");
        return OS_LIN_SS_PORTAL_ERR;
    }

    SbDBusError derr;
    d->error_init(&derr);
    SbDBusConnection *conn = d->connection_open_private(bus_addr, &derr);
    if (!conn || d->error_is_set(&derr)) {
        d->error_free(&derr);
        sb_dbus_close_private(d, &conn);
        return OS_LIN_SS_PORTAL_UNAVAILABLE;
    }
    d->connection_set_exit_on_disconnect(conn, 0u);
    if (!d->bus_register(conn, &derr) || d->error_is_set(&derr)) {
        d->error_free(&derr);
        sb_dbus_close_private(d, &conn);
        return OS_LIN_SS_PORTAL_UNAVAILABLE;
    }

    const char *unique = d->bus_get_unique_name(conn);
    uint64_t seq = atomic_fetch_add(&g_os_lin_ss_portal_seq, 1uLL);
    char token[64];
    int tn = snprintf(token, sizeof(token), "sb_ocr_%d_%llu",
                      (int)getpid(), (unsigned long long)seq);
    char pred_path[OS_LIN_SS_PORTAL_OBJ_PATH_MAX];
    if (tn <= 0 || (size_t)tn >= sizeof(token) ||
        !os_lin_ss_portal_format_request_path(unique, token, pred_path, sizeof(pred_path))) {
        sb_dbus_close_private(d, &conn);
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal request setup failed");
        return OS_LIN_SS_PORTAL_ERR;
    }

    // Subscribe to Request.Response before sending Screenshot so fast replies cannot race.
    if (!os_lin_ss_portal_add_response_match(d, conn, pred_path)) {
        sb_dbus_close_private(d, &conn);
        return OS_LIN_SS_PORTAL_UNAVAILABLE;
    }

    SbDBusMessage *call = os_lin_ss_portal_build_call(d, token);
    if (!call) {
        sb_dbus_close_private(d, &conn);
        os_lin_ss_portal_set_err(err, err_sz, "Out of memory during screen capture");
        return OS_LIN_SS_PORTAL_ERR;
    }
    int call_ms = (timeout_ms > 0 && timeout_ms < OS_LIN_SS_PORTAL_CALL_TIMEOUT_MS)
                      ? timeout_ms
                      : OS_LIN_SS_PORTAL_CALL_TIMEOUT_MS;
    SbDBusMessage *reply = d->connection_send_with_reply_and_block(conn, call, call_ms, &derr);
    d->message_unref(call);
    if (!reply || d->error_is_set(&derr)) {
        bool unavail = os_lin_ss_portal_err_is_unavailable(derr.name);
        d->error_free(&derr);
        if (reply) d->message_unref(reply);
        sb_dbus_close_private(d, &conn);
        if (unavail) return OS_LIN_SS_PORTAL_UNAVAILABLE;
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal request failed");
        return OS_LIN_SS_PORTAL_ERR;
    }

    SbDBusMessageIter rit;
    const char *raw_ret = NULL;
    if (d->message_iter_init(reply, &rit) &&
        d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_OBJECT_PATH) {
        d->message_iter_get_basic(&rit, &raw_ret);
    }
    char ret_path[OS_LIN_SS_PORTAL_OBJ_PATH_MAX];
    bool ret_ok = raw_ret && os_lin_ss_portal_valid_obj_path(raw_ret);
    if (ret_ok) snprintf(ret_path, sizeof(ret_path), "%s", raw_ret);
    d->message_unref(reply);
    if (!ret_ok) {
        sb_dbus_close_private(d, &conn);
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned an invalid request path");
        return OS_LIN_SS_PORTAL_ERR;
    }
    if (strcmp(ret_path, pred_path) != 0 &&
        !os_lin_ss_portal_add_response_match(d, conn, ret_path)) {
        sb_dbus_close_private(d, &conn);
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal subscription failed");
        return OS_LIN_SS_PORTAL_ERR;
    }

    char *uri = (char *)malloc(OS_LIN_SS_PORTAL_URI_MAX);
    if (!uri) {
        sb_dbus_close_private(d, &conn);
        os_lin_ss_portal_set_err(err, err_sz, "Out of memory during screen capture");
        return OS_LIN_SS_PORTAL_ERR;
    }
    uri[0] = '\0';
    OsLinSsPortalStatus rc = os_lin_ss_portal_wait_response(
        d, conn, pred_path, ret_path, timeout_ms, uri, OS_LIN_SS_PORTAL_URI_MAX, err, err_sz);
    sb_dbus_close_private(d, &conn);
    if (rc != OS_LIN_SS_PORTAL_OK) {
        free(uri);
        return rc;
    }

    char src_path[OS_LIN_SS_PORTAL_PATH_MAX];
    bool decoded = os_lin_ss_portal_decode_file_uri(uri, src_path, sizeof(src_path));
    free(uri);
    if (!decoded) {
        os_lin_ss_portal_set_err(err, err_sz, "Screenshot portal returned an invalid file URI");
        return OS_LIN_SS_PORTAL_ERR;
    }
    if (!os_lin_ss_portal_copy_file(src_path, png_path, err, err_sz)) {
        return OS_LIN_SS_PORTAL_ERR;
    }
    return OS_LIN_SS_PORTAL_OK;
}

static inline OsLinSsPortalStatus os_lin_ss_portal_capture(const char *png_path,
                                                           char *err, size_t err_sz) {
    char addr_buf[544];
    const char *addr = os_lin_ss_portal_bus_addr(addr_buf, sizeof(addr_buf));
    if (!addr) return OS_LIN_SS_PORTAL_UNAVAILABLE;
    const SbDBusApi *d = os_lin_ss_portal_dbus();
    if (!d) return OS_LIN_SS_PORTAL_UNAVAILABLE;
    return os_lin_ss_portal_capture_with_api(
        d, addr, png_path, OS_LIN_SS_PORTAL_TIMEOUT_MS, err, err_sz);
}
