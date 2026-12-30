// Desktop Entry Specification 1.5 helpers for visibility filtering and D-Bus activation.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

// True when ';'-separated desktop list contains `item` (length `item_len`).
static inline bool os_lin_desktop_list_has(const char *list, const char *item, size_t item_len) {
    if (!list || !list[0] || !item || item_len == 0u) return false;
    for (const char *p = list; *p; ) {
        size_t pl = strcspn(p, ";");
        if (pl == item_len && memcmp(p, item, pl) == 0) return true;
        p += pl + (p[pl] == ';' ? 1u : 0u);
    }
    return false;
}

// Desktop Entry Spec 1.5 section 6 (OnlyShowIn / NotShowIn):
// Walk ':'-separated XDG_CURRENT_DESKTOP entries in order; the first entry matching
// OnlyShowIn shows the file, and the first matching NotShowIn hides it. When no entry
// matches (including when XDG_CURRENT_DESKTOP is unset or empty), hide if OnlyShowIn
// is present and show otherwise.
static inline bool os_lin_desktop_should_show(bool has_only_in, const char *only_in,
                                              const char *not_in, const char *cur_desktop) {
    if (cur_desktop && cur_desktop[0]) {
        for (const char *c = cur_desktop; *c; ) {
            size_t cl = strcspn(c, ":");
            if (cl > 0u) {
                if (has_only_in && os_lin_desktop_list_has(only_in, c, cl)) return true;
                if (os_lin_desktop_list_has(not_in, c, cl)) return false;
            }
            c += cl + (c[cl] == ':' ? 1u : 0u);
        }
    }
    return !has_only_in;
}

// True when `name[0..len)` is a valid D-Bus well-known bus name (at least two non-empty
// '.'-separated elements, ASCII [A-Za-z0-9_-], no element starting with a digit, <= 255 bytes).
static inline bool os_lin_is_valid_dbus_name(const char *name, size_t len) {
    if (!name || len == 0u || len > 255u) return false;
    size_t dots = 0u;
    size_t elem_len = 0u;
    for (size_t i = 0u; i < len; i++) {
        char ch = name[i];
        if (ch == '.') {
            if (elem_len == 0u) return false;
            dots++;
            elem_len = 0u;
            continue;
        }
        bool is_alpha = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
        bool is_digit = (ch >= '0' && ch <= '9');
        bool is_punct = (ch == '_' || ch == '-');
        if (!is_alpha && !is_digit && !is_punct) return false;
        if (elem_len == 0u && is_digit) return false;
        elem_len++;
    }
    return elem_len > 0u && dots >= 1u;
}

// Extract the desktop file ID (basename without trailing ".desktop") when it is a valid
// D-Bus well-known bus name that cannot be mistaken for a CLI option flag.
static inline bool os_lin_desktop_path_dbus_id(const char *path, char *out, size_t out_sz) {
    if (!path || !out || out_sz == 0u) return false;
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    size_t blen = strlen(base);
    if (blen <= 8u || strcmp(base + blen - 8u, ".desktop") != 0) return false;
    size_t id_len = blen - 8u;
    if (id_len >= out_sz || base[0] == '-' || !os_lin_is_valid_dbus_name(base, id_len)) return false;
    memcpy(out, base, id_len);
    out[id_len] = '\0';
    return true;
}
