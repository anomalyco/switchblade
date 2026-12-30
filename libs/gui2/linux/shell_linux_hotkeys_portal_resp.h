// Response-tracking helpers for the Wayland GlobalShortcuts portal (included by shell_linux_hotkeys_portal.h).
#pragma once
typedef struct {
    char     create_req[256];
    uint64_t create_deadline;
    uint64_t create_gen;
    bool     create_has_summon;
    char     bind_req[256];
    uint64_t bind_gen;
    bool     bind_has_summon;
} SbHkPortalPending;

static inline bool sb_hk_portal_has_summon(const SbHkPortalEntry *entries, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) if (entries[i].id == 1u) return true;
    return false;
}

static inline void sb_hk_portal_emit_status(SbHkPortal *p, uint64_t gen, uint32_t id, bool bound) {
    SbHkPortalStatusFn fn = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&p->mu);
    if (!p->stop && p->gen == gen) { fn = p->on_status; ctx = p->on_status_ctx; }
    pthread_mutex_unlock(&p->mu);
    if (fn) fn(ctx, id, bound);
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

// Parse a BindShortcuts Request.Response (ua{sv}). Returns true iff code == 0 and, when the
// results dict includes a "shortcuts" array, `want_id` appears in it.
static inline bool sb_hk_portal_bind_resp_ok(const SbDBusApi *a, SbDBusMsg *msg, uint32_t want_id, uint32_t *out_code) {
    *out_code = 2u;
    SbDBusMessageIter it, dict, entry, var, arr, st;
    if (!a->iter_init(msg, &it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_UINT32) return false;
    a->iter_get_basic(&it, out_code);
    if (*out_code != 0u) return false;
    if (!a->iter_next(&it) || a->iter_get_arg_type(&it) != SB_DBUS_TYPE_ARRAY) return true;
    a->iter_recurse(&it, &dict);
    while (a->iter_get_arg_type(&dict) == SB_DBUS_TYPE_DICT_ENTRY) {
        a->iter_recurse(&dict, &entry);
        const char *k = NULL;
        if (a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_STRING) {
            a->iter_get_basic(&entry, &k);
            if (k && strcmp(k, "shortcuts") == 0 && a->iter_next(&entry) &&
                a->iter_get_arg_type(&entry) == SB_DBUS_TYPE_VARIANT) {
                a->iter_recurse(&entry, &var);
                if (a->iter_get_arg_type(&var) != SB_DBUS_TYPE_ARRAY) return true;
                a->iter_recurse(&var, &arr);
                while (a->iter_get_arg_type(&arr) == SB_DBUS_TYPE_STRUCT) {
                    a->iter_recurse(&arr, &st);
                    const char *sid = NULL;
                    uint32_t id = 0u;
                    if (a->iter_get_arg_type(&st) == SB_DBUS_TYPE_STRING) {
                        a->iter_get_basic(&st, &sid);
                        if (sb_hk_portal_parse_shortcut_id(sid, &id) && id == want_id) return true;
                    }
                    a->iter_next(&arr);
                }
                return false;
            }
        }
        a->iter_next(&dict);
    }
    return true;
}
