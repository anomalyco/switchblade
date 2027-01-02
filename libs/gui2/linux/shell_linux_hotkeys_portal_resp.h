// Response-tracking helpers for the Wayland GlobalShortcuts portal (included by shell_linux_hotkeys_portal.h).
#pragma once
typedef struct {
    char            create_req[256];
    uint64_t        create_deadline;
    uint64_t        create_gen;
    bool            create_has_summon;
    char            bind_req[256];
    uint64_t        bind_gen;
    bool            bind_has_summon;
    bool            bind_is_restore;
    uint32_t        bind_n;
    SbHkPortalEntry bind_entries[SB_HK_MAX_SLOTS];
} SbHkPortalPending;

typedef struct {
    bool            pending;
    uint32_t        n;
    SbHkPortalEntry entries[SB_HK_MAX_SLOTS];
} SbHkPortalRestore;

static inline void sb_hk_portal_wake(SbHkPortal *p);

// Hold or release initial/batched BindShortcuts calls (used by shell_linux.c until the first
// blood_ui_poll so startup registrations from boot coalesce into one BindShortcuts, #2389).
static inline void sb_hk_portal_set_hold(SbHotkeyMgr *mgr, bool hold) {
    if (!mgr) return;
    mgr->hold_bind = hold;
    SbHkPortal *p = mgr->portal;
    if (!p) return;
    pthread_mutex_lock(&p->mu);
    bool released = p->hold_bind && !hold;
    p->hold_bind = hold;
    pthread_mutex_unlock(&p->mu);
    if (released) sb_hk_portal_wake(p);
}

static inline void sb_hk_portal_note_bind(SbHkPortalPending *pend, uint64_t gen, bool has_summon,
                                          bool is_restore, const SbHkPortalEntry *entries, uint32_t n) {
    pend->bind_gen = gen;
    pend->bind_has_summon = has_summon;
    pend->bind_is_restore = is_restore;
    pend->bind_n = n <= SB_HK_MAX_SLOTS ? n : SB_HK_MAX_SLOTS;
    if (pend->bind_n > 0u) memcpy(pend->bind_entries, entries, pend->bind_n * sizeof(entries[0]));
}

// After a declined/cancelled BindShortcuts, plan one fallback bind of the previously approved
// entries that are still requested unchanged, strictly smaller than the failed set so a declined
// shortcut never triggers a re-prompt loop (#2389).
static inline bool sb_hk_portal_plan_restore(const SbHkPortal *p, const SbHkPortalPending *pend,
                                             uint64_t snap_gen, const SbHkPortalEntry *desired,
                                             uint32_t n_desired, SbHkPortalRestore *rst) {
    rst->pending = false;
    rst->n = 0u;
    if (pend->bind_is_restore || pend->bind_gen != snap_gen || p->n_approved == 0u) return false;
    for (uint32_t i = 0u; i < p->n_approved && rst->n < SB_HK_MAX_SLOTS; i++) {
        for (uint32_t j = 0u; j < n_desired; j++) {
            if (desired[j].id == p->approved[i].id &&
                strcmp(desired[j].trigger, p->approved[i].trigger) == 0) {
                rst->entries[rst->n++] = p->approved[i];
                break;
            }
        }
    }
    if (rst->n == 0u || rst->n >= pend->bind_n) {
        rst->n = 0u;
        return false;
    }
    rst->pending = true;
    return true;
}

typedef struct {
    bool create_failed;
    bool bind_failed;
    bool lost_active;
    bool owner_changed;
    bool has_owner;
} SbHkPortalEvents;

static inline void sb_hk_portal_add_matches(const SbDBusApi *a, SbDBusConn *conn) {
    static const char *const rules[] = {
        "type='signal',interface='" SB_PORTAL_REQ_IFACE "',member='Response'",
        "type='signal',interface='" SB_PORTAL_GS_IFACE "',member='Activated'",
        "type='signal',interface='" SB_PORTAL_GS_IFACE "',member='ShortcutsChanged'",
        "type='signal',interface='" SB_PORTAL_SES_IFACE "',member='Closed'",
        "type='signal',sender='" SB_DBUS_IFACE "',interface='" SB_DBUS_IFACE
            "',member='NameOwnerChanged',arg0='" SB_PORTAL_BUS_NAME "'",
    };
    for (size_t i = 0u; i < sizeof(rules) / sizeof(rules[0]); i++) {
        SbDBusError err;
        a->error_init(&err);
        a->bus_add_match(conn, rules[i], &err);
        a->error_free(&err);
    }
    a->conn_flush(conn);
}

// Clear a dead portal session and any in-flight requests without calling Session.Close
// (the old owner is gone or already closed it; calling Close could hit a new owner or auto-start).
static inline void sb_hk_portal_drop_session(SbHkPortalPending *pend, char *session_path,
                                             bool *session_bound, SbHkPortalEvents *ev) {
    bool had_active = session_path[0] || *session_bound || pend->create_req[0] || pend->bind_req[0];
    session_path[0] = '\0';
    *session_bound = false;
    memset(pend, 0, sizeof(*pend));
    ev->create_failed = false;
    ev->bind_failed = false;
    if (had_active) ev->lost_active = true;
}

static inline bool sb_hk_portal_handle_lifecycle(const SbDBusApi *a, SbDBusMsg *msg,
                                                 SbHkPortalPending *pend, char *session_path,
                                                 bool *session_bound, SbHkPortalEvents *ev) {
    if (a->msg_is_signal(msg, SB_DBUS_IFACE, "NameOwnerChanged")) {
        const char *path = a->msg_get_path(msg);
        if (path && strcmp(path, SB_DBUS_OBJ_PATH) != 0) return true;
        SbDBusMessageIter it;
        const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
        if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &name);
        if (!name || strcmp(name, SB_PORTAL_BUS_NAME) != 0) return true;
        if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &old_owner);
        if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_STRING) return true;
        a->iter_get_basic(&it, &new_owner);
        if (!old_owner) old_owner = "";
        if (!new_owner) new_owner = "";
        if (strcmp(old_owner, new_owner) == 0) return true;
        sb_hk_portal_drop_session(pend, session_path, session_bound, ev);
        ev->owner_changed = true;
        ev->has_owner = (new_owner[0] != '\0');
        return true;
    }
    if (a->msg_is_signal(msg, SB_PORTAL_SES_IFACE, "Closed")) {
        const char *path = a->msg_get_path(msg);
        if (session_path[0] && path && strcmp(path, session_path) == 0) {
            sb_hk_portal_drop_session(pend, session_path, session_bound, ev);
        }
        return true;
    }
    return false;
}

static inline bool sb_hk_portal_has_summon(const SbHkPortalEntry *entries, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) if (entries[i].id == 1u) return true;
    return false;
}

typedef struct {
    bool     avail;
    bool     retrying;
    bool     reg_attempted;
    uint32_t retries;
    uint64_t retry_at_ns;
} SbHkPortalProbeState;

static inline bool sb_hk_portal_is_timeout_err(const SbDBusError *err) {
    if (!err || !err->name) return false;
    return strcmp(err->name, "org.freedesktop.DBus.Error.NoReply") == 0 ||
           strcmp(err->name, "org.freedesktop.DBus.Error.TimedOut") == 0;
}

static inline bool sb_hk_portal_is_sandboxed(const char *flatpak_info_path, const char *snap_env) {
    if (snap_env && snap_env[0] != '\0') return true;
    return flatpak_info_path && flatpak_info_path[0] != '\0' && access(flatpak_info_path, F_OK) == 0;
}

static inline bool sb_hk_portal_ascii_icontains(const char *s, size_t n, const char *needle) {
    size_t m = strlen(needle);
    if (m == 0u || n < m) return false;
    for (size_t i = 0u; i + m <= n; i++) {
        size_t j = 0u;
        for (; j < m; j++) {
            unsigned char c = (unsigned char)s[i + j];
            if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
            if (c != (unsigned char)needle[j]) break;
        }
        if (j == m) return true;
    }
    return false;
}

// True when /proc/self/cgroup already places this process in a systemd app-*
// unit belonging to switchblade (e.g. app-switchblade@autostart.service or
// app-com.anomaly.switchblade@autostart.service), so Registry.Register does
// not clobber an existing app ID. Terminal scopes like app-gnome-ptyxis-*.scope
// are intentionally not treated as switchblade.
static inline bool sb_hk_portal_cgroup_has_switchblade_app(const char *cgroup_text) {
    if (!cgroup_text) return false;
    const char *p = cgroup_text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        while (len > 0u && p[len - 1u] == '\r') len--;
        const char *c1 = (const char *)memchr(p, ':', len);
        const char *c2 = c1 ? (const char *)memchr(c1 + 1, ':', len - (size_t)(c1 + 1 - p)) : NULL;
        if (c2) {
            const char *path = c2 + 1;
            size_t plen = len - (size_t)(path - p);
            const char *leaf = path;
            size_t llen = plen;
            for (size_t i = plen; i > 0u; i--) {
                if (path[i - 1u] == '/') {
                    leaf = path + i;
                    llen = plen - i;
                    break;
                }
            }
            bool is_app = llen > 4u && memcmp(leaf, "app-", 4u) == 0;
            bool is_unit = (llen > 8u && memcmp(leaf + llen - 8u, ".service", 8u) == 0) ||
                           (llen > 6u && memcmp(leaf + llen - 6u, ".scope", 6u) == 0);
            if (is_app && is_unit && sb_hk_portal_ascii_icontains(leaf, llen, SB_PORTAL_APP_ID)) {
                return true;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static inline bool sb_hk_portal_dir_has_desktop(const char *dir, size_t dlen) {
    if (!dir || dlen == 0u || dlen >= 1000u || dir[0] != '/') return false;
    while (dlen > 1u && dir[dlen - 1u] == '/') dlen--;
    char path[1024];
    int n = snprintf(path, sizeof(path), "%.*s/applications/" SB_PORTAL_APP_ID ".desktop",
                     (int)dlen, dir);
    return n > 0 && (size_t)n < sizeof(path) && access(path, R_OK) == 0;
}

static inline bool sb_hk_portal_has_desktop_entry(const char *xdg_data_home, const char *home,
                                                  const char *xdg_data_dirs) {
    if (xdg_data_home && xdg_data_home[0] == '/') {
        if (sb_hk_portal_dir_has_desktop(xdg_data_home, strlen(xdg_data_home))) return true;
    } else if (home && home[0] == '/') {
        char def_home[1024];
        int n = snprintf(def_home, sizeof(def_home), "%s/.local/share", home);
        if (n > 0 && (size_t)n < sizeof(def_home) &&
            sb_hk_portal_dir_has_desktop(def_home, (size_t)n)) {
            return true;
        }
    }
    const char *dirs = (xdg_data_dirs && xdg_data_dirs[0]) ? xdg_data_dirs : "/usr/local/share:/usr/share";
    const char *p = dirs;
    for (;;) {
        const char *colon = strchr(p, ':');
        size_t len = colon ? (size_t)(colon - p) : strlen(p);
        if (len > 0u && len < 1000u && sb_hk_portal_dir_has_desktop(p, len)) return true;
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

static inline bool sb_hk_portal_should_register_app_id(const char *flatpak_info_path,
                                                       const char *snap_env,
                                                       const char *cgroup_text,
                                                       const char *xdg_data_home,
                                                       const char *home,
                                                       const char *xdg_data_dirs) {
    return !sb_hk_portal_is_sandboxed(flatpak_info_path, snap_env) &&
           !sb_hk_portal_cgroup_has_switchblade_app(cgroup_text) &&
           sb_hk_portal_has_desktop_entry(xdg_data_home, home, xdg_data_dirs);
}

static inline SbDBusMsg *sb_hk_portal_build_register_msg(const SbDBusApi *a, const char *app_id) {
    SbDBusMsg *m = a->msg_new_method_call(
        SB_PORTAL_BUS_NAME, SB_PORTAL_OBJ_PATH, SB_PORTAL_REG_IFACE, "Register");
    if (!m) return NULL;
    SbDBusMessageIter it, opts;
    a->iter_init_append(m, &it);
    bool ok = a->iter_append_basic(&it, SB_DBUS_TYPE_STRING, &app_id) &&
              a->iter_open_container(&it, SB_DBUS_TYPE_ARRAY, "{sv}", &opts) &&
              a->iter_close_container(&it, &opts);
    if (!ok) {
        a->msg_unref(m);
        return NULL;
    }
    return m;
}

// Best-effort org.freedesktop.host.portal.Registry.Register("switchblade", {}) for
// unsandboxed host processes before the first portal call caches XdpAppInfo (#2385).
// Any D-Bus error is ignored so missing or stricter Registry backends never block probing.
static inline void sb_hk_portal_maybe_register_app_id(const SbDBusApi *a, SbDBusConn *conn,
                                                      bool *timed_out) {
    if (timed_out) *timed_out = false;
    char cg[4096];
    size_t cg_len = 0u;
    int fd = open("/proc/self/cgroup", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        while (cg_len + 1u < sizeof(cg)) {
            ssize_t r = read(fd, cg + cg_len, sizeof(cg) - 1u - cg_len);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) break;
            cg_len += (size_t)r;
        }
        close(fd);
    }
    cg[cg_len] = '\0';
    if (!sb_hk_portal_should_register_app_id("/.flatpak-info", getenv("SNAP"), cg,
                                             getenv("XDG_DATA_HOME"), getenv("HOME"),
                                             getenv("XDG_DATA_DIRS"))) {
        return;
    }
    SbDBusMsg *m = sb_hk_portal_build_register_msg(a, SB_PORTAL_APP_ID);
    if (!m) return;
    SbDBusError err;
    a->error_init(&err);
    SbDBusMsg *rep = a->conn_send_with_reply_and_block(conn, m, SB_HK_PORTAL_PROBE_TIMEOUT_MS, &err);
    a->msg_unref(m);
    if (timed_out && a->error_is_set(&err)) {
        *timed_out = sb_hk_portal_is_timeout_err(&err);
    }
    if (rep) a->msg_unref(rep);
    a->error_free(&err);
}

static inline bool sb_hk_portal_probe_version(const SbDBusApi *a, SbDBusConn *conn, bool *timed_out) {
    if (timed_out) *timed_out = false;
    SbDBusMsg *req = a->msg_new_method_call(
        SB_PORTAL_BUS_NAME, SB_PORTAL_OBJ_PATH, SB_DBUS_PROPS_IFACE, "Get");
    if (!req) return false;
    const char *iface = SB_PORTAL_GS_IFACE;
    const char *prop = "version";
    SbDBusMessageIter it;
    a->iter_init_append(req, &it);
    if (!a->iter_append_basic(&it, SB_DBUS_TYPE_STRING, &iface) ||
        !a->iter_append_basic(&it, SB_DBUS_TYPE_STRING, &prop)) {
        a->msg_unref(req);
        return false;
    }
    SbDBusError err;
    a->error_init(&err);
    SbDBusMsg *rep = a->conn_send_with_reply_and_block(conn, req, SB_HK_PORTAL_PROBE_TIMEOUT_MS, &err);
    a->msg_unref(req);
    if (!rep || a->error_is_set(&err)) {
        if (timed_out && a->error_is_set(&err)) *timed_out = sb_hk_portal_is_timeout_err(&err);
        if (rep) a->msg_unref(rep);
        a->error_free(&err);
        return false;
    }
    bool ok = false;
    SbDBusMessageIter rit, vit;
    if (a->iter_init(rep, &rit) && a->iter_get_arg_type(&rit) == SB_DBUS_TYPE_VARIANT) {
        a->iter_recurse(&rit, &vit);
        if (a->iter_get_arg_type(&vit) == SB_DBUS_TYPE_UINT32) {
            uint32_t ver = 0u;
            a->iter_get_basic(&vit, &ver);
            ok = ver >= 1u;
        }
    }
    a->msg_unref(rep);
    a->error_free(&err);
    return ok;
}

static inline void sb_hk_portal_emit_status(SbHkPortal *p, uint64_t gen, uint32_t id, bool bound);

// Probe GlobalShortcuts.version once and update bounded retry/backoff state on timeout
// (e.g. D-Bus activating xdg-desktop-portal during login) without spinning when absent.
static inline bool sb_hk_portal_run_probe(SbHkPortal *p, SbDBusConn *conn,
                                          SbHkPortalProbeState *ps, bool has_summon, uint64_t gen) {
    bool timed_out = false;
    if (!ps->reg_attempted) {
        ps->reg_attempted = true;
        sb_hk_portal_maybe_register_app_id(&p->api, conn, &timed_out);
    }
    // If Register itself timed out, defer Properties.Get to the backoff retry so the
    // initial probe stays inside SB_HK_PORTAL_WAIT_MS while the portal activates.
    bool ok = !timed_out && sb_hk_portal_probe_version(&p->api, conn, &timed_out);
    bool was_retrying = ps->retrying;
    bool failed_retry = false;
    uint64_t now = sb_hk_portal_mono_ns();
    if (ok) {
        ps->avail = true;
        ps->retrying = false;
        ps->retries = 0u;
        ps->retry_at_ns = 0u;
    } else if (timed_out && ps->retries < SB_HK_PORTAL_MAX_RETRIES) {
        ps->retrying = true;
        ps->retry_at_ns = now + (SB_HK_PORTAL_RETRY_BASE_NS << ps->retries);
        ps->retries++;
    } else {
        ps->retrying = false;
        ps->retries = 0u;
        ps->retry_at_ns = 0u;
        failed_retry = was_retrying;
    }
    pthread_mutex_lock(&p->mu);
    p->available = ps->avail;
    p->retrying = ps->retrying;
    if (!ps->avail && !ps->retrying) p->next_probe_ns = now + SB_HK_PORTAL_REPROBE_COOLDOWN_NS;
    if (failed_retry) {
        gen = p->gen;
        has_summon = sb_hk_portal_has_summon(p->desired, p->n_desired);
    }
    p->probed = true;
    pthread_cond_broadcast(&p->probe_cv);
    pthread_mutex_unlock(&p->mu);
    if (failed_retry && has_summon) sb_hk_portal_emit_status(p, gen, 1u, false);
    return ok;
}

static inline bool sb_hk_portal_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Copy `src` into `out` with leading/trailing ASCII whitespace stripped, staying on a UTF-8 boundary.
static inline void sb_hk_portal_copy_trimmed(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!src) return;
    while (*src && sb_hk_portal_is_space(*src)) src++;
    size_t len = strlen(src);
    while (len > 0u && sb_hk_portal_is_space(src[len - 1u])) len--;
    if (len >= cap) {
        len = cap - 1u;
        while (len > 0u && ((unsigned char)src[len] & 0xC0u) == 0x80u) len--;
    }
    if (len > 0u) memcpy(out, src, len);
    out[len] = '\0';
}

static inline void sb_hk_portal_emit_status_ex(SbHkPortal *p, uint64_t gen, uint32_t id,
                                               bool bound, const char *trigger) {
    SbHkPortalStatusFn fn = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen) {
        if (id == 1u) {
            if (bound && trigger && trigger[0]) {
                sb_hk_portal_copy_trimmed(trigger, p->summon_trigger, sizeof(p->summon_trigger));
            } else {
                p->summon_trigger[0] = '\0';
            }
        }
        fn = p->on_status;
        ctx = p->on_status_ctx;
    }
    pthread_mutex_unlock(&p->mu);
    if (fn) fn(ctx, id, bound);
}

static inline void sb_hk_portal_emit_status(SbHkPortal *p, uint64_t gen, uint32_t id, bool bound) {
    sb_hk_portal_emit_status_ex(p, gen, id, bound, NULL);
}

// Update the stored desktop-assigned trigger for a custom hotkey (id != 1) while holding p->mu.
// Returns true iff the stored entry was added, changed, or removed.
static inline bool sb_hk_portal_set_assigned_locked(SbHkPortal *p, uint32_t id, const char *trigger) {
    char trimmed[256] = { 0 };
    if (trigger && trigger[0]) sb_hk_portal_copy_trimmed(trigger, trimmed, sizeof(trimmed));
    for (uint32_t i = 0u; i < p->n_assigned; i++) {
        if (p->assigned[i].id != id) continue;
        if (trimmed[0]) {
            if (strcmp(p->assigned[i].trigger, trimmed) == 0) return false;
            snprintf(p->assigned[i].trigger, sizeof(p->assigned[i].trigger), "%s", trimmed);
            return true;
        }
        p->assigned[i] = p->assigned[--p->n_assigned];
        return true;
    }
    if (!trimmed[0] || p->n_assigned >= SB_HK_MAX_SLOTS) return false;
    p->assigned[p->n_assigned].id = id;
    snprintf(p->assigned[p->n_assigned].trigger, sizeof(p->assigned[p->n_assigned].trigger), "%s", trimmed);
    p->n_assigned++;
    return true;
}

static inline void sb_hk_portal_prune_assigned_locked(SbHkPortal *p) {
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < p->n_assigned; i++) {
        bool keep = false;
        for (uint32_t j = 0u; j < p->n_desired; j++) {
            if (p->desired[j].id == p->assigned[i].id) { keep = true; break; }
        }
        if (keep) p->assigned[out++] = p->assigned[i];
    }
    p->n_assigned = out;
}

static inline void sb_hk_portal_emit_custom_status(SbHkPortal *p, uint64_t gen, uint32_t id,
                                                   bool bound, const char *trigger) {
    if (id <= 1u) return;
    SbHkPortalStatusFn fn = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen) {
        if (sb_hk_portal_set_assigned_locked(p, id, bound ? trigger : NULL)) {
            fn = p->on_status;
            ctx = p->on_status_ctx;
        }
    }
    pthread_mutex_unlock(&p->mu);
    if (fn) fn(ctx, id, bound);
}

static inline void sb_hk_portal_clear_custom_assigned(SbHkPortal *p, uint64_t gen) {
    uint32_t ids[SB_HK_MAX_SLOTS];
    uint32_t n = 0u;
    SbHkPortalStatusFn fn = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen && p->n_assigned > 0u) {
        for (uint32_t i = 0u; i < p->n_assigned && n < SB_HK_MAX_SLOTS; i++) {
            ids[n++] = p->assigned[i].id;
        }
        p->n_assigned = 0u;
        fn = p->on_status;
        ctx = p->on_status_ctx;
    }
    pthread_mutex_unlock(&p->mu);
    if (fn) {
        for (uint32_t i = 0u; i < n; i++) fn(ctx, ids[i], false);
    }
}

static inline uint32_t sb_hk_portal_snap_custom_ids(SbHkPortal *p, uint64_t gen,
                                                    uint32_t *out, uint32_t cap) {
    uint32_t n = 0u;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen) {
        for (uint32_t i = 0u; i < p->n_desired && n < cap; i++) {
            if (p->desired[i].id > 1u) out[n++] = p->desired[i].id;
        }
    }
    pthread_mutex_unlock(&p->mu);
    return n;
}

static inline uint64_t sb_hk_portal_read_trigger(SbHotkeyMgr *mgr, uint32_t id, uint8_t *buf, uint64_t cap) {
    if (!mgr || !mgr->portal || !buf || cap == 0u || id == 0u) return 0u;
    SbHkPortal *p = mgr->portal;
    pthread_mutex_lock(&p->mu);
    const char *src = NULL;
    if (id == 1u) {
        src = p->summon_trigger;
    } else {
        for (uint32_t i = 0u; i < p->n_assigned; i++) {
            if (p->assigned[i].id == id) { src = p->assigned[i].trigger; break; }
        }
    }
    size_t n = src ? strlen(src) : 0u;
    if (n > (size_t)cap) {
        n = (size_t)cap;
        while (n > 0u && ((unsigned char)src[n] & 0xC0u) == 0x80u) n--;
    }
    if (n > 0u) memcpy(buf, src, n);
    pthread_mutex_unlock(&p->mu);
    return (uint64_t)n;
}

static inline uint64_t sb_hk_portal_read_summon_trigger(SbHotkeyMgr *mgr, uint8_t *buf, uint64_t cap) {
    return sb_hk_portal_read_trigger(mgr, 1u, buf, cap);
}

static inline bool sb_hk_dbus_read_obj_path(const SbDBusApi *a, SbDBusMsg *rep, char *out, size_t cap) {
    SbDBusMessageIter rit;
    if (!a->iter_init(rep, &rit) || a->iter_get_arg_type(&rit) != SB_DBUS_TYPE_OBJECT_PATH) return false;
    const char *rp = NULL;
    a->iter_get_basic(&rit, &rp);
    if (!rp || !rp[0] || strlen(rp) >= cap) return false;
    snprintf(out, cap, "%s", rp);
    return true;
}

// Look up `want_id` in a GlobalShortcuts `a(sa{sv})` array iterator and extract its
// `trigger_description` string when present. Returns true iff `want_id` appears in the array.
static inline bool sb_hk_portal_find_shortcut(const SbDBusApi *a, SbDBusMessageIter *arr_it,
                                              uint32_t want_id, bool *out_has_trigger,
                                              char *out_trigger, size_t trig_cap) {
    *out_has_trigger = false;
    if (out_trigger && trig_cap > 0u) out_trigger[0] = '\0';
    SbDBusMessageIter arr, st, sdict, sent, svar;
    a->iter_recurse(arr_it, &arr);
    while (a->iter_get_arg_type(&arr) == SB_DBUS_TYPE_STRUCT) {
        a->iter_recurse(&arr, &st);
        const char *sid = NULL;
        uint32_t id = 0u;
        if (a->iter_get_arg_type(&st) == SB_DBUS_TYPE_STRING) {
            a->iter_get_basic(&st, &sid);
            if (sb_hk_portal_parse_shortcut_id(sid, &id) && id == want_id) {
                if (a->iter_next(&st) && a->iter_get_arg_type(&st) == SB_DBUS_TYPE_ARRAY) {
                    a->iter_recurse(&st, &sdict);
                    while (a->iter_get_arg_type(&sdict) == SB_DBUS_TYPE_DICT_ENTRY) {
                        a->iter_recurse(&sdict, &sent);
                        const char *sk = NULL;
                        if (a->iter_get_arg_type(&sent) == SB_DBUS_TYPE_STRING) {
                            a->iter_get_basic(&sent, &sk);
                            if (sk && strcmp(sk, "trigger_description") == 0 &&
                                a->iter_next(&sent) && a->iter_get_arg_type(&sent) == SB_DBUS_TYPE_VARIANT) {
                                a->iter_recurse(&sent, &svar);
                                if (a->iter_get_arg_type(&svar) == SB_DBUS_TYPE_STRING) {
                                    const char *tv = NULL;
                                    a->iter_get_basic(&svar, &tv);
                                    *out_has_trigger = true;
                                    sb_hk_portal_copy_trimmed(tv, out_trigger, trig_cap);
                                }
                            }
                        }
                        a->iter_next(&sdict);
                    }
                }
                return true;
            }
        }
        a->iter_next(&arr);
    }
    return false;
}

static inline bool sb_hk_portal_desktop_has_hyprland(const char *desktop) {
    if (!desktop || !desktop[0]) return false;
    static const char want[] = "hyprland";
    const char *p = desktop;
    while (*p) {
        const char *colon = strchr(p, ':');
        const char *s = p;
        const char *e = colon ? colon : p + strlen(p);
        while (s < e && sb_hk_portal_is_space(*s)) s++;
        while (e > s && sb_hk_portal_is_space(e[-1])) e--;
        if ((size_t)(e - s) == 8u) {
            bool eq = true;
            for (size_t i = 0u; i < 8u; i++) {
                char c = s[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
                if (c != want[i]) { eq = false; break; }
            }
            if (eq) return true;
        }
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

// Hyprland's GlobalShortcuts portal ignores preferred_trigger and never assigns a key itself (#917),
// so only treat a shortcut as bound there when the portal reports a non-empty trigger_description.
static inline bool sb_hk_portal_is_hyprland(void) {
    const char *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig && sig[0]) return true;
    return sb_hk_portal_desktop_has_hyprland(getenv("XDG_CURRENT_DESKTOP"));
}

static inline bool sb_hk_portal_trigger_bound(bool has_trig, const char *trig) {
    if (trig && trig[0] != '\0') return true;
    if (has_trig) return false;
    return !sb_hk_portal_is_hyprland();
}

// Parse a BindShortcuts Request.Response (ua{sv}). Returns true iff code == 0 and, when the
// results dict includes a "shortcuts" array, `want_id` appears in it without an empty
// `trigger_description` (and with a non-empty one on Hyprland). Copies the trimmed
// `trigger_description` into `out_trigger` when present.
static inline bool sb_hk_portal_bind_resp_ok(const SbDBusApi *a, SbDBusMsg *msg, uint32_t want_id,
                                             uint32_t *out_code, char *out_trigger, size_t trig_cap) {
    *out_code = 2u;
    if (out_trigger && trig_cap > 0u) out_trigger[0] = '\0';
    SbDBusMessageIter it, dict, entry, var;
    if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_UINT32) return false;
    a->iter_get_basic(&it, out_code);
    if (*out_code != 0u) return false;
    if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_ARRAY) return !sb_hk_portal_is_hyprland();
    a->iter_recurse(&it, &dict);
    while (a->iter_get_arg_type(&dict) == SB_DBUS_TYPE_DICT_ENTRY) {
        a->iter_recurse(&dict, &entry);
        const char *k = NULL;
        if (a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_STRING) {
            a->iter_get_basic(&entry, &k);
            if (k && strcmp(k, "shortcuts") == 0 && a->iter_next(&entry) &&
                a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_VARIANT) {
                a->iter_recurse(&entry, &var);
                if (a->iter_get_arg_type(&var) != SB_DBUS_TYPE_ARRAY) return !sb_hk_portal_is_hyprland();
                bool has_trig = false;
                if (!sb_hk_portal_find_shortcut(a, &var, want_id, &has_trig, out_trigger, trig_cap)) return false;
                return sb_hk_portal_trigger_bound(has_trig, out_trigger);
            }
        }
        a->iter_next(&dict);
    }
    return !sb_hk_portal_is_hyprland();
}

// Handle a BindShortcuts Request.Response for both the summon hotkey (id 1) and any registered
// custom hotkeys whose compositor-assigned trigger_description was reported or cleared (#1187).
static inline void sb_hk_portal_handle_bind_resp(SbHkPortal *p, SbDBusMsg *msg,
                                                 const SbHkPortalPending *pend,
                                                 SbHkPortalEvents *ev) {
    const SbDBusApi *a = &p->api;
    uint32_t code = 2u;
    char trig[256] = { 0 };
    bool summon_ok = sb_hk_portal_bind_resp_ok(a, msg, 1u, &code, trig, sizeof(trig));
    if (code != 0u) ev->bind_failed = true;
    if (pend->bind_has_summon) sb_hk_portal_emit_status_ex(p, pend->bind_gen, 1u, summon_ok, trig);
    if (code != 0u) {
        if (pend->bind_is_restore) p->n_approved = 0u;
        sb_hk_portal_clear_custom_assigned(p, pend->bind_gen);
        return;
    }
    uint32_t n_app = 0u;
    for (uint32_t i = 0u; i < pend->bind_n; i++) {
        uint32_t id = pend->bind_entries[i].id;
        if (id == 1u) {
            if (pend->bind_has_summon && summon_ok && n_app < SB_HK_MAX_SLOTS) {
                p->approved[n_app++] = pend->bind_entries[i];
            }
            continue;
        }
        uint32_t ccode = 2u;
        char ctrig[256] = { 0 };
        bool ok = sb_hk_portal_bind_resp_ok(a, msg, id, &ccode, ctrig, sizeof(ctrig));
        if (ok && n_app < SB_HK_MAX_SLOTS) p->approved[n_app++] = pend->bind_entries[i];
        sb_hk_portal_emit_custom_status(p, pend->bind_gen, id, ok, ctrig);
    }
    p->n_approved = n_app;
}

// Handle GlobalShortcuts.ShortcutsChanged(o session_handle, a(sa{sv}) shortcuts).
// Returns true when `msg` is a ShortcutsChanged signal (even if ignored for another session or shortcut).
static inline bool sb_hk_portal_handle_shortcuts_changed(SbHkPortal *p, SbDBusMsg *msg,
                                                         const SbHkPortalPending *pend,
                                                         const char *session_path, bool session_bound) {
    const SbDBusApi *a = &p->api;
    if (!a->msg_is_signal(msg, SB_PORTAL_GS_IFACE, "ShortcutsChanged")) return false;
    if (!session_path[0] || !session_bound || pend->bind_req[0]) return true;
    SbDBusMessageIter it;
    if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_OBJECT_PATH) return true;
    const char *sh = NULL;
    a->iter_get_basic(&it, &sh);
    if (!sh || strcmp(sh, session_path) != 0) return true;
    if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_ARRAY) return true;
    if (pend->bind_has_summon) {
        bool has_trig = false;
        char trig[256] = { 0 };
        if (sb_hk_portal_find_shortcut(a, &it, 1u, &has_trig, trig, sizeof(trig))) {
            sb_hk_portal_emit_status_ex(p, pend->bind_gen, 1u, sb_hk_portal_trigger_bound(has_trig, trig), trig);
        }
    }
    uint32_t ids[SB_HK_MAX_SLOTS];
    uint32_t n = sb_hk_portal_snap_custom_ids(p, pend->bind_gen, ids, SB_HK_MAX_SLOTS);
    for (uint32_t i = 0u; i < n; i++) {
        bool has_trig = false;
        char trig[256] = { 0 };
        if (sb_hk_portal_find_shortcut(a, &it, ids[i], &has_trig, trig, sizeof(trig))) {
            sb_hk_portal_emit_custom_status(p, pend->bind_gen, ids[i],
                                            sb_hk_portal_trigger_bound(has_trig, trig), trig);
        }
    }
    return true;
}
