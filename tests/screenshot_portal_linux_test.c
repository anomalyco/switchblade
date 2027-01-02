// Unit and optional dbus-run-session integration tests for the Linux XDG
// Desktop Portal Screenshot fallback (os_linux_screenshot_portal.h, #2386).
#define _GNU_SOURCE
#include "os_linux_screenshot_portal.h"
#ifdef SB_TEST_DBUS
#include <dbus/dbus.h>
#endif

static pthread_mutex_t g_ev_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_ev_cv = PTHREAD_COND_INITIALIZER;
static int             g_ocr_ready = 0;

// Minimal stubs for shell/http symbols referenced by os_linux.c and os_linux_scripts_tools.c.
bool gui2_linux_shell_is_headless(uint64_t host) { (void)host; return false; }
uint64_t gui2_linux_shell_set_panel_height(uint64_t host, uint64_t h_pt, bool sync_tx) {
    (void)host; (void)h_pt; (void)sync_tx; return 1uLL;
}
void gui2_linux_shell_post_menu(uint64_t host, int32_t menu_id, int32_t val) {
    (void)host; (void)val;
    if (menu_id == GUI2_MENU_SCREEN_OCR_READY) {
        pthread_mutex_lock(&g_ev_mu);
        g_ocr_ready++;
        pthread_cond_signal(&g_ev_cv);
        pthread_mutex_unlock(&g_ev_mu);
    }
}
void switchblade_http_shutdown(uint64_t host) { (void)host; }

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void write_file(const char *path, const void *data, size_t len, mode_t mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0);
    if (len > 0u) CHECK(write(fd, data, len) == (ssize_t)len);
    CHECK(fchmod(fd, mode) == 0);
    CHECK(close(fd) == 0);
}

static void write_script(const char *dir, const char *name, const char *body) {
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    write_file(p, body, strlen(body), 0755);
}

static void run_ocr(char *out, size_t cap) {
    pthread_mutex_lock(&g_ev_mu);
    int before = g_ocr_ready;
    pthread_mutex_unlock(&g_ev_mu);
    CHECK(switchblade_mac_screen_ocr(1) == 1u);
    pthread_mutex_lock(&g_ev_mu);
    while (g_ocr_ready == before) pthread_cond_wait(&g_ev_cv, &g_ev_mu);
    pthread_mutex_unlock(&g_ev_mu);
    uint64_t n = switchblade_mac_screen_ocr_read(1, (uint8_t *)out, cap - 1u);
    out[n] = '\0';
}

static void rm_tree_flat(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char p[1024];
        snprintf(p, sizeof(p), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
            rm_tree_flat(p);
            (void)rmdir(p);
        } else {
            (void)unlink(p);
        }
    }
    closedir(d);
    (void)rmdir(dir);
}

static void test_decode_file_uri(void) {
    char out[OS_LIN_SS_PORTAL_PATH_MAX];
    CHECK(os_lin_ss_portal_decode_file_uri("file:///tmp/a.png", out, sizeof(out)));
    CHECK(strcmp(out, "/tmp/a.png") == 0);

    CHECK(os_lin_ss_portal_decode_file_uri("file://localhost/tmp/a%20b.png", out, sizeof(out)));
    CHECK(strcmp(out, "/tmp/a b.png") == 0);

    CHECK(os_lin_ss_portal_decode_file_uri("file:///tmp/caf%C3%A9%20%231%3f%25.png", out, sizeof(out)));
    CHECK(strcmp(out, "/tmp/caf\xC3\xA9 #1?%.png") == 0);

    // Rejections: scheme, remote host, relative, empty, trailing slash, NUL, bad %, query/fragment.
    const char *const bad[] = {
        NULL,
        "",
        "http://example.com/a.png",
        "https://localhost/a.png",
        "file://evil.com/x",
        "file://tmp/a",
        "file://",
        "file:///",
        "file://localhost",
        "file://localhost/",
        "file:///tmp/dir/",
        "file:///a%00b",
        "file:///a%2",
        "file:///a%",
        "file:///a%ZZ",
        "file:///a%2g",
        "file:///tmp/a.png?x=1",
        "file:///tmp/a.png#frag",
        "/tmp/a.png",
    };
    for (size_t i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        strcpy(out, "stale");
        CHECK(!os_lin_ss_portal_decode_file_uri(bad[i], out, sizeof(out)));
        CHECK(out[0] == '\0');
    }

    // Small caller buffer and oversized URI (> OS_LIN_SS_PORTAL_PATH_MAX).
    char tiny[8];
    CHECK(!os_lin_ss_portal_decode_file_uri("file:///tmp/a.png", tiny, sizeof(tiny)));
    CHECK(tiny[0] == '\0');

    char huge[OS_LIN_SS_PORTAL_PATH_MAX + 32u];
    memcpy(huge, "file:///", 8u);
    memset(huge + 8u, 'a', OS_LIN_SS_PORTAL_PATH_MAX + 8u);
    huge[OS_LIN_SS_PORTAL_PATH_MAX + 16u] = '\0';
    char huge_out[OS_LIN_SS_PORTAL_PATH_MAX + 64u];
    CHECK(!os_lin_ss_portal_decode_file_uri(huge, huge_out, sizeof(huge_out)));
    CHECK(huge_out[0] == '\0');
    printf("PASS test_decode_file_uri\n");
}

static void test_sender_and_request_path(void) {
    char s[64];
    CHECK(os_lin_ss_portal_sanitize_sender(":1.42", s, sizeof(s)));
    CHECK(strcmp(s, "1_42") == 0);
    CHECK(os_lin_ss_portal_sanitize_sender(":1.100.2", s, sizeof(s)));
    CHECK(strcmp(s, "1_100_2") == 0);
    CHECK(!os_lin_ss_portal_sanitize_sender(NULL, s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender("", s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender(":", s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender("1.42", s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender(":1.42'bad", s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender(":1/2", s, sizeof(s)));
    CHECK(!os_lin_ss_portal_sanitize_sender(":1.42", s, 4u));

    char req[256];
    CHECK(os_lin_ss_portal_format_request_path(":1.42", "sb_ocr_123_7", req, sizeof(req)));
    CHECK(strcmp(req, "/org/freedesktop/portal/desktop/request/1_42/sb_ocr_123_7") == 0);
    CHECK(!os_lin_ss_portal_format_request_path(":1.42", "", req, sizeof(req)));
    CHECK(!os_lin_ss_portal_format_request_path(":1.42", "bad/tok", req, sizeof(req)));
    CHECK(!os_lin_ss_portal_format_request_path(":1.42", "bad'tok", req, sizeof(req)));
    CHECK(!os_lin_ss_portal_format_request_path(":1.42", "sb_ocr_1_1", req, 20u));

    CHECK(os_lin_ss_portal_valid_obj_path("/org/freedesktop/portal/desktop/request/1_42/t"));
    CHECK(os_lin_ss_portal_valid_obj_path("/"));
    CHECK(!os_lin_ss_portal_valid_obj_path(""));
    CHECK(!os_lin_ss_portal_valid_obj_path("relative/path"));
    CHECK(!os_lin_ss_portal_valid_obj_path("/a//b"));
    CHECK(!os_lin_ss_portal_valid_obj_path("/a/b/"));
    CHECK(!os_lin_ss_portal_valid_obj_path("/a/b'c"));
    printf("PASS test_sender_and_request_path\n");
}

static void test_safe_copy(const char *root) {
    char src[512], dst[512], link_src[512], link_dst[512], subdir[512];
    char empty[512], missing[512], big[512], err[256];
    snprintf(src, sizeof(src), "%s/src.png", root);
    snprintf(dst, sizeof(dst), "%s/dst.png", root);
    snprintf(link_src, sizeof(link_src), "%s/link_src.png", root);
    snprintf(link_dst, sizeof(link_dst), "%s/link_dst.png", root);
    snprintf(subdir, sizeof(subdir), "%s/adir", root);
    snprintf(empty, sizeof(empty), "%s/empty.png", root);
    snprintf(missing, sizeof(missing), "%s/missing.png", root);
    snprintf(big, sizeof(big), "%s/big.png", root);

    const char payload[] = "\x89PNG\r\n\x1a\nhello-portal";
    write_file(src, payload, sizeof(payload) - 1u, 0644);
    CHECK(os_lin_ss_portal_copy_file(src, dst, err, sizeof(err)));

    struct stat st;
    CHECK(lstat(dst, &st) == 0 && S_ISREG(st.st_mode));
    CHECK((st.st_mode & 0777) == 0600);
    CHECK((size_t)st.st_size == sizeof(payload) - 1u);
    char got[64] = { 0 };
    int fd = open(dst, O_RDONLY);
    CHECK(fd >= 0);
    CHECK(read(fd, got, sizeof(got)) == (ssize_t)(sizeof(payload) - 1u));
    close(fd);
    CHECK(memcmp(got, payload, sizeof(payload) - 1u) == 0);
    // Source file must never be deleted.
    CHECK(lstat(src, &st) == 0 && S_ISREG(st.st_mode));

    // Symlink source rejected.
    CHECK(symlink(src, link_src) == 0);
    unlink(dst);
    CHECK(!os_lin_ss_portal_copy_file(link_src, dst, err, sizeof(err)));
    CHECK(lstat(dst, &st) != 0);

    // Symlink destination rejected (and target untouched).
    CHECK(symlink(src, link_dst) == 0);
    CHECK(!os_lin_ss_portal_copy_file(src, link_dst, err, sizeof(err)));
    CHECK(lstat(src, &st) == 0 && (size_t)st.st_size == sizeof(payload) - 1u);

    // Directory, empty, missing, and >64 MiB sparse file rejected.
    CHECK(mkdir(subdir, 0700) == 0);
    CHECK(!os_lin_ss_portal_copy_file(subdir, dst, err, sizeof(err)));
    write_file(empty, "", 0u, 0600);
    CHECK(!os_lin_ss_portal_copy_file(empty, dst, err, sizeof(err)));
    CHECK(!os_lin_ss_portal_copy_file(missing, dst, err, sizeof(err)));

    int bfd = open(big, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(bfd >= 0);
    CHECK(ftruncate(bfd, (off_t)(OS_LIN_SS_PORTAL_MAX_BYTES + 1uLL)) == 0);
    close(bfd);
    CHECK(!os_lin_ss_portal_copy_file(big, dst, err, sizeof(err)));
    printf("PASS test_safe_copy\n");
}

static void test_response_and_error_mapping(void) {
    char err[256] = { 0 };
    CHECK(os_lin_ss_portal_map_response(0u, "file:///tmp/a.png", err, sizeof(err)) == OS_LIN_SS_PORTAL_OK);
    CHECK(os_lin_ss_portal_map_response(0u, "", err, sizeof(err)) == OS_LIN_SS_PORTAL_ERR);
    CHECK(os_lin_ss_portal_map_response(0u, NULL, err, sizeof(err)) == OS_LIN_SS_PORTAL_ERR);
    CHECK(os_lin_ss_portal_map_response(1u, "", err, sizeof(err)) == OS_LIN_SS_PORTAL_CANCEL);
    CHECK(os_lin_ss_portal_map_response(2u, "", err, sizeof(err)) == OS_LIN_SS_PORTAL_ERR);
    CHECK(os_lin_ss_portal_map_response(99u, "file:///tmp/a.png", err, sizeof(err)) == OS_LIN_SS_PORTAL_ERR);

    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.ServiceUnknown"));
    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.NameHasNoOwner"));
    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.UnknownInterface"));
    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.UnknownMethod"));
    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.UnknownObject"));
    CHECK(os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.Spawn.ServiceNotValid"));
    CHECK(!os_lin_ss_portal_err_is_unavailable("org.freedesktop.portal.Error.NotAllowed"));
    CHECK(!os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.NoReply"));
    CHECK(!os_lin_ss_portal_err_is_unavailable("org.freedesktop.DBus.Error.Failed"));
    CHECK(!os_lin_ss_portal_err_is_unavailable(NULL));
    printf("PASS test_response_and_error_mapping\n");
}

static void test_unavailable_and_socr_message(const char *root) {
    SbDBusApi bad;
    CHECK(!sb_dbus_load(&bad, "libdbus-1-missing-sb-test.so.99"));
    char dst[512], err[256] = { 0 };
    snprintf(dst, sizeof(dst), "%s/out.png", root);
    CHECK(os_lin_ss_portal_capture_with_api(NULL, "unix:path=/nonexistent", dst, 100, err, sizeof(err))
          == OS_LIN_SS_PORTAL_UNAVAILABLE);
    CHECK(os_lin_ss_portal_capture_with_api(&bad, "unix:path=/nonexistent", dst, 100, err, sizeof(err))
          == OS_LIN_SS_PORTAL_UNAVAILABLE);

    char bin[512], out[512];
    snprintf(bin, sizeof(bin), "%s/bin", root);
    CHECK(mkdir(bin, 0700) == 0);
    unsetenv("DBUS_SESSION_BUS_ADDRESS");
    setenv("XDG_RUNTIME_DIR", root, 1);
    setenv("PATH", bin, 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME", 1);
    unsetenv("DISPLAY");

    CHECK(!os_lin_ss_portal_has_bus_env());
    CHECK(os_lin_ss_portal_capture(dst, err, sizeof(err)) == OS_LIN_SS_PORTAL_UNAVAILABLE);

    // Missing tesseract fails before attempting capture.
    run_ocr(out, sizeof(out));
    CHECK(strcmp(out, "ERROR\tInstall tesseract to use Screen OCR") == 0);

    // GNOME Wayland with tesseract, no CLI tools, and no session bus -> actionable error.
    write_script(bin, "tesseract", "#!/bin/sh\necho 'Hello'\n");
    run_ocr(out, sizeof(out));
    CHECK(strncmp(out, "ERROR\t", 6) == 0);
    CHECK(strstr(out, "gnome-screenshot") != NULL && strstr(out, "xdg-desktop-portal") != NULL);
    printf("PASS test_unavailable_and_socr_message\n");
}

#ifdef SB_TEST_DBUS
typedef enum {
    MOCK_OK = 0,
    MOCK_OK_ALT_PATH,
    MOCK_CANCEL,
    MOCK_FAIL,
    MOCK_MISSING_URI,
    MOCK_BAD_URI,
    MOCK_ERR_UNKNOWN_IFACE,
    MOCK_ERR_UNKNOWN_METHOD,
} MockMode;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    pthread_t       th;
    bool            ready;
    bool            stop;
    MockMode        mode;
    char            uri[512];
    int             calls;
    bool            last_sig_ok;
    bool            last_parent_empty;
    bool            last_interactive_true;
    bool            last_token_ok;
} SsMock;

static void mock_sleep_ms(int ms) {
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void mock_inspect_call(DBusMessage *msg, char *tok_out, size_t tok_cap,
                              bool *sig_ok, bool *parent_empty, bool *inter_true, bool *tok_ok) {
    tok_out[0] = '\0';
    *sig_ok = dbus_message_has_signature(msg, "sa{sv}") != 0;
    *parent_empty = false;
    *inter_true = false;
    *tok_ok = false;
    DBusMessageIter it, arr;
    if (!dbus_message_iter_init(msg, &it)) return;
    if (dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) return;
    const char *parent = NULL;
    dbus_message_iter_get_basic(&it, &parent);
    *parent_empty = (parent && parent[0] == '\0');
    if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return;
    dbus_message_iter_recurse(&it, &arr);
    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter ent, var;
        dbus_message_iter_recurse(&arr, &ent);
        const char *k = NULL;
        if (dbus_message_iter_get_arg_type(&ent) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&ent, &k);
            if (k && dbus_message_iter_next(&ent) &&
                dbus_message_iter_get_arg_type(&ent) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&ent, &var);
                if (strcmp(k, "handle_token") == 0 &&
                    dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                    const char *v = NULL;
                    dbus_message_iter_get_basic(&var, &v);
                    if (v && strncmp(v, "sb_ocr_", 7) == 0) {
                        snprintf(tok_out, tok_cap, "%s", v);
                        *tok_ok = true;
                    }
                } else if (strcmp(k, "interactive") == 0 &&
                           dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_BOOLEAN) {
                    dbus_bool_t bv = 0;
                    dbus_message_iter_get_basic(&var, &bv);
                    *inter_true = (bv == TRUE);
                }
            }
        }
        (void)dbus_message_iter_next(&arr);
    }
}

static void mock_emit_response(DBusConnection *conn, const char *req_path,
                               uint32_t code, const char *uri) {
    DBusMessage *sig = dbus_message_new_signal(req_path, OS_LIN_SS_PORTAL_REQ_IFACE, "Response");
    CHECK(sig != NULL);
    DBusMessageIter it, arr, ent, var;
    dbus_message_iter_init_append(sig, &it);
    CHECK(dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &code));
    CHECK(dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &arr));
    if (uri) {
        const char *k = "uri";
        CHECK(dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, NULL, &ent));
        CHECK(dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k));
        CHECK(dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var));
        CHECK(dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &uri));
        CHECK(dbus_message_iter_close_container(&ent, &var));
        CHECK(dbus_message_iter_close_container(&arr, &ent));
    }
    CHECK(dbus_message_iter_close_container(&it, &arr));
    CHECK(dbus_connection_send(conn, sig, NULL));
    dbus_connection_flush(conn);
    dbus_message_unref(sig);
}

static void *mock_thread(void *arg) {
    SsMock *m = (SsMock *)arg;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    CHECK(conn && !dbus_error_is_set(&err));
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    int r = dbus_bus_request_name(conn, OS_LIN_SS_PORTAL_BUS, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    CHECK(r == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER && !dbus_error_is_set(&err));

    pthread_mutex_lock(&m->mu);
    m->ready = true;
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mu);

    for (;;) {
        pthread_mutex_lock(&m->mu);
        bool stop = m->stop;
        pthread_mutex_unlock(&m->mu);
        if (stop) break;

        (void)dbus_connection_read_write(conn, 25);
        DBusMessage *msg = NULL;
        while ((msg = dbus_connection_pop_message(conn)) != NULL) {
            if (!dbus_message_is_method_call(msg, OS_LIN_SS_PORTAL_IFACE, "Screenshot")) {
                dbus_message_unref(msg);
                continue;
            }
            char tok[128];
            bool sig_ok, parent_empty, inter_true, tok_ok;
            mock_inspect_call(msg, tok, sizeof(tok), &sig_ok, &parent_empty, &inter_true, &tok_ok);

            pthread_mutex_lock(&m->mu);
            MockMode mode = m->mode;
            char uri[512];
            snprintf(uri, sizeof(uri), "%s", m->uri);
            m->calls++;
            int call_no = m->calls;
            m->last_sig_ok = sig_ok;
            m->last_parent_empty = parent_empty;
            m->last_interactive_true = inter_true;
            m->last_token_ok = tok_ok;
            pthread_mutex_unlock(&m->mu);

            if (mode == MOCK_ERR_UNKNOWN_IFACE || mode == MOCK_ERR_UNKNOWN_METHOD) {
                const char *en = (mode == MOCK_ERR_UNKNOWN_IFACE)
                                     ? DBUS_ERROR_UNKNOWN_INTERFACE
                                     : DBUS_ERROR_UNKNOWN_METHOD;
                DBusMessage *er = dbus_message_new_error(msg, en, "not implemented");
                CHECK(er && dbus_connection_send(conn, er, NULL));
                dbus_connection_flush(conn);
                dbus_message_unref(er);
                dbus_message_unref(msg);
                continue;
            }

            char req_path[256];
            if (mode == MOCK_OK_ALT_PATH) {
                snprintf(req_path, sizeof(req_path),
                         "/org/freedesktop/portal/desktop/request/alt_%d", call_no);
            } else {
                CHECK(os_lin_ss_portal_format_request_path(
                    dbus_message_get_sender(msg), tok, req_path, sizeof(req_path)));
            }
            DBusMessage *rep = dbus_message_new_method_return(msg);
            const char *rp = req_path;
            CHECK(rep && dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &rp, DBUS_TYPE_INVALID));
            if (mode == MOCK_OK) {
                // Emit Response right before the method return to prove pre-call AddMatch avoids races.
                mock_emit_response(conn, req_path, 0u, uri);
            }
            CHECK(dbus_connection_send(conn, rep, NULL));
            dbus_connection_flush(conn);
            dbus_message_unref(rep);
            dbus_message_unref(msg);

            if (mode == MOCK_OK_ALT_PATH) {
                mock_sleep_ms(60);
                mock_emit_response(conn, req_path, 0u, uri);
            } else if (mode == MOCK_CANCEL) {
                mock_emit_response(conn, req_path, 1u, NULL);
            } else if (mode == MOCK_FAIL) {
                mock_emit_response(conn, req_path, 2u, NULL);
            } else if (mode == MOCK_MISSING_URI) {
                mock_emit_response(conn, req_path, 0u, NULL);
            } else if (mode == MOCK_BAD_URI) {
                mock_emit_response(conn, req_path, 0u, "file://evil.com/etc/passwd");
            }
        }
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    return NULL;
}

static void mock_set(SsMock *m, MockMode mode) {
    pthread_mutex_lock(&m->mu);
    m->mode = mode;
    pthread_mutex_unlock(&m->mu);
}

static void test_dbus_portal(const char *root) {
    CHECK(dbus_threads_init_default());
    const char *addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    CHECK(addr && addr[0]);
    const SbDBusApi *api = os_lin_ss_portal_dbus();
    CHECK(api != NULL);

    char src[512], dst[512], err[256];
    snprintf(src, sizeof(src), "%s/shot 1.png", root);
    snprintf(dst, sizeof(dst), "%s/out.png", root);
    const char png[] = "\x89PNG\r\n\x1a\nportal-shot";
    write_file(src, png, sizeof(png) - 1u, 0644);

    // Before mock owns org.freedesktop.portal.Desktop -> ServiceUnknown -> UNAVAILABLE.
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_UNAVAILABLE);

    SsMock m;
    memset(&m, 0, sizeof(m));
    pthread_mutex_init(&m.mu, NULL);
    pthread_cond_init(&m.cv, NULL);
    snprintf(m.uri, sizeof(m.uri), "file://%s/shot%%201.png", root);
    CHECK(pthread_create(&m.th, NULL, mock_thread, &m) == 0);
    pthread_mutex_lock(&m.mu);
    while (!m.ready) pthread_cond_wait(&m.cv, &m.mu);
    pthread_mutex_unlock(&m.mu);

    // UnknownInterface and UnknownMethod -> UNAVAILABLE.
    mock_set(&m, MOCK_ERR_UNKNOWN_IFACE);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_UNAVAILABLE);
    CHECK(m.last_sig_ok && m.last_parent_empty && m.last_interactive_true && m.last_token_ok);

    mock_set(&m, MOCK_ERR_UNKNOWN_METHOD);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_UNAVAILABLE);

    // Success on predicted path (Response emitted before method return).
    mock_set(&m, MOCK_OK);
    unlink(dst);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_OK);
    struct stat st;
    CHECK(lstat(dst, &st) == 0 && (st.st_mode & 0777) == 0600 && (size_t)st.st_size == sizeof(png) - 1u);
    CHECK(lstat(src, &st) == 0);

    // Success on a different returned request object_path.
    mock_set(&m, MOCK_OK_ALT_PATH);
    unlink(dst);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_OK);
    CHECK(lstat(dst, &st) == 0 && (size_t)st.st_size == sizeof(png) - 1u);

    // Cancel, error, missing URI, and rejected remote-host URI.
    mock_set(&m, MOCK_CANCEL);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_CANCEL);
    mock_set(&m, MOCK_FAIL);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_ERR);
    mock_set(&m, MOCK_MISSING_URI);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_ERR);
    mock_set(&m, MOCK_BAD_URI);
    CHECK(os_lin_ss_portal_capture_with_api(api, addr, dst, 3000, err, sizeof(err))
          == OS_LIN_SS_PORTAL_ERR);

    // End-to-end Screen OCR on GNOME Wayland with no CLI screenshot tool installed.
    char bin[512], out[512];
    snprintf(bin, sizeof(bin), "%s/dbin", root);
    CHECK(mkdir(bin, 0700) == 0);
    write_script(bin, "tesseract",
        "#!/bin/sh\n"
        "if [ \"$1\" = \"--list-langs\" ]; then printf 'List:\\neng\\n'; exit 0; fi\n"
        "test -s \"$1\" || exit 1\n"
        "echo 'Portal OCR'\n");
    setenv("PATH", bin, 1);
    setenv("XDG_RUNTIME_DIR", root, 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME", 1);
    unsetenv("DISPLAY");

    mock_set(&m, MOCK_OK);
    run_ocr(out, sizeof(out));
    CHECK(strcmp(out, "OK\tPortal OCR") == 0);

    mock_set(&m, MOCK_CANCEL);
    run_ocr(out, sizeof(out));
    CHECK(strcmp(out, "CANCEL\n") == 0);

    // UnknownInterface with no CLI tool reports the install hint.
    mock_set(&m, MOCK_ERR_UNKNOWN_IFACE);
    run_ocr(out, sizeof(out));
    CHECK(strncmp(out, "ERROR\t", 6) == 0 && strstr(out, "xdg-desktop-portal") != NULL);

    // Failing gnome-screenshot falls back to the portal.
    write_script(bin, "gnome-screenshot", "#!/bin/sh\necho 'not permitted' >&2; exit 2\n");
    mock_set(&m, MOCK_OK);
    int before_fail = m.calls;
    run_ocr(out, sizeof(out));
    CHECK(strcmp(out, "OK\tPortal OCR") == 0 && m.calls == before_fail + 1);

    // Working gnome-screenshot is still preferred over the portal.
    write_script(bin, "gnome-screenshot", "#!/bin/sh\nprintf 'PNGDATA' > \"$3\"\n");
    int before_ok = m.calls;
    run_ocr(out, sizeof(out));
    CHECK(strcmp(out, "OK\tPortal OCR") == 0 && m.calls == before_ok);

    pthread_mutex_lock(&m.mu);
    m.stop = true;
    pthread_mutex_unlock(&m.mu);
    pthread_join(m.th, NULL);
    pthread_cond_destroy(&m.cv);
    pthread_mutex_destroy(&m.mu);
    printf("PASS test_dbus_portal\n");
}
#endif

int main(int argc, char **argv) {
    char root[] = "/tmp/sb-ss-portal-test-XXXXXX";
    CHECK(mkdtemp(root) != NULL);
    if (argc > 1 && strcmp(argv[1], "--dbus") == 0) {
#ifdef SB_TEST_DBUS
        test_dbus_portal(root);
#else
        fprintf(stderr, "built without SB_TEST_DBUS\n");
        rm_tree_flat(root);
        return 2;
#endif
    } else {
        test_decode_file_uri();
        test_sender_and_request_path();
        test_safe_copy(root);
        test_response_and_error_mapping();
        test_unavailable_and_socr_message(root);
    }
    rm_tree_flat(root);
    printf("ALL PASS\n");
    return 0;
}
