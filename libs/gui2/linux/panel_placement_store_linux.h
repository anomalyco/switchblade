// Local atomic persistence for the dragged Linux launcher placement.
// Stored at $SWITCHBLADE_HOME/share/panel-placement.tsv (or
// $HOME/.local/share/switchblade/panel-placement.tsv) with 0600 permissions inside a
// 0700 directory. Matches macOS panel_placement_store_mac.h (v1 TSV format) and is
// disabled in demo, headless, and unconfigured test runs unless an explicit path is set.
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "panel_placement_linux.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SB_LIN_PANEL_STORE_MAX_BYTES 256u

static inline bool sb_lin_env_truthy(const char *name) {
    const char *v = getenv(name);
    return v && v[0] != '\0' && strcmp(v, "0") != 0;
}

static inline bool sb_lin_store_is_isolated_arg(const char *arg) {
    if (!arg) return false;
    return strcmp(arg, "--demo") == 0 ||
           strcmp(arg, "--headless") == 0 ||
           strcmp(arg, "--headless-daemon") == 0 ||
           strcmp(arg, "--headless-render") == 0 ||
           strcmp(arg, "--motion-trace") == 0;
}

// Stream NUL-separated argv entries from `fd` (e.g. /proc/self/cmdline) without a fixed
// total-length cap. Skips argv[0], stops at "--", and retries interrupted reads.
static inline bool sb_lin_store_cmdline_fd_isolated(int fd) {
    char buf[4096];
    char tok[32];
    size_t tlen = 0u;
    bool over = false;
    bool saw_argv0 = false;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++) {
            char c = buf[i];
            if (c != '\0') {
                if (!over) {
                    if (tlen + 1u < sizeof(tok)) tok[tlen++] = c;
                    else over = true;
                }
                continue;
            }
            tok[tlen] = '\0';
            if (!saw_argv0) {
                saw_argv0 = true;
            } else if (!over) {
                if (strcmp(tok, "--") == 0) return false;
                if (sb_lin_store_is_isolated_arg(tok)) return true;
            }
            tlen = 0u;
            over = false;
        }
    }
    if (saw_argv0 && !over && tlen > 0u) {
        tok[tlen] = '\0';
        if (sb_lin_store_is_isolated_arg(tok)) return true;
    }
    return false;
}

static inline bool sb_lin_store_cmdline_isolated(void) {
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool isolated = sb_lin_store_cmdline_fd_isolated(fd);
    close(fd);
    return isolated;
}

// Resolve the live store path into `out`. Always clears `out` on failure or when disabled.
static inline bool sb_lin_store_resolve_path(char *out, size_t cap, bool headless) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (headless) return false;
    if (sb_lin_env_truthy("SWITCHBLADE_HEADLESS") || sb_lin_env_truthy("SWITCHBLADE_DEMO")) {
        return false;
    }
    if (sb_lin_store_cmdline_isolated()) return false;
    const char *sb_home = getenv("SWITCHBLADE_HOME");
    bool use_sb_home = (sb_home && sb_home[0] != '\0');
    const char *base = use_sb_home ? sb_home : getenv("HOME");
    const char *suffix = use_sb_home
        ? "/share/panel-placement.tsv"
        : "/.local/share/switchblade/panel-placement.tsv";
    if (!base || base[0] == '\0') return false;
    size_t bl = strlen(base);
    while (bl > 0u && base[bl - 1u] == '/') bl--;
    size_t sl = strlen(suffix);
    if (bl >= cap || sl >= cap - bl) return false;
    if (bl > 0u) memcpy(out, base, bl);
    memcpy(out + bl, suffix, sl + 1u);
    return true;
}

// Strict plain-decimal parser in the C locale (rejects NaN, Inf, hex, exponents, whitespace).
static inline bool sb_lin_parse_decimal(const char *s, size_t len, double *out) {
    if (!s || len == 0u || len > 32u || !out) return false;
    size_t i = (s[0] == '-') ? 1u : 0u;
    bool saw_digit = false;
    bool saw_dot = false;
    for (; i < len; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            saw_digit = true;
        } else if (c == '.' && !saw_dot) {
            saw_dot = true;
        } else {
            return false;
        }
    }
    if (!saw_digit) return false;
    char tmp[33];
    memcpy(tmp, s, len);
    tmp[len] = '\0';
    locale_t loc = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (!loc) return false;
    errno = 0;
    char *end = NULL;
    double v = strtod_l(tmp, &end, loc);
    int err = errno;
    freelocale(loc);
    if (err != 0 || end != tmp + len || !isfinite(v)) return false;
    *out = (v == 0.0) ? 0.0 : v;
    return true;
}

// Locale-independent "%.2f" formatter so LC_NUMERIC (e.g. de_DE comma) never corrupts TSV.
static inline int sb_lin_fmt_centi(double v, char *out, size_t cap) {
    if (!isfinite(v) || fabs(v) > SB_LIN_PANEL_OFFSET_MAX_PT) return -1;
    int64_t centi = (int64_t)llround(v * 100.0);
    if (centi == 0) return snprintf(out, cap, "0.00");
    bool neg = centi < 0;
    uint64_t mag = (uint64_t)(neg ? -centi : centi);
    return snprintf(out, cap, "%s%llu.%02llu",
                    neg ? "-" : "",
                    (unsigned long long)(mag / 100uLL),
                    (unsigned long long)(mag % 100uLL));
}

static inline bool sb_lin_store_encode(const SbLinSavedPlacement *p, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!sb_lin_saved_is_valid(p)) return false;
    char ox[32], ti[32], ah[32];
    int no = sb_lin_fmt_centi(p->offset_x, ox, sizeof(ox));
    int nt = sb_lin_fmt_centi(p->top_inset, ti, sizeof(ti));
    int na = sb_lin_fmt_centi(p->anchor_h, ah, sizeof(ah));
    if (no <= 0 || (size_t)no >= sizeof(ox) ||
        nt <= 0 || (size_t)nt >= sizeof(ti) ||
        na <= 0 || (size_t)na >= sizeof(ah)) {
        return false;
    }
    int n = snprintf(out, cap, "v1\t%d\t%u\t%s\t%s\t%s\n",
                     p->snap_x ? 1 : 0, (unsigned)p->snap_y, ox, ti, ah);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static inline bool sb_lin_store_decode(const char *text, size_t len, SbLinSavedPlacement *out) {
    if (!out) return false;
    *out = (SbLinSavedPlacement){ 0 };
    if (!text || len == 0u || len > SB_LIN_PANEL_STORE_MAX_BYTES) return false;
    if (memchr(text, '\0', len) != NULL) return false;
    if (text[len - 1u] == '\n') {
        len--;
        if (len > 0u && text[len - 1u] == '\r') len--;
    }
    if (len == 0u) return false;

    const char *fields[6];
    size_t flens[6];
    size_t count = 0u, start = 0u;
    for (size_t i = 0u; i <= len; i++) {
        if (i == len || text[i] == '\t') {
            if (count >= 6u) return false;
            fields[count] = text + start;
            flens[count] = i - start;
            count++;
            start = i + 1u;
        }
    }
    if (count != 6u) return false;
    if (flens[0] != 2u || fields[0][0] != 'v' || fields[0][1] != '1') return false;
    if (flens[1] != 1u || (fields[1][0] != '0' && fields[1][0] != '1')) return false;
    if (flens[2] != 1u || fields[2][0] < '0' || fields[2][0] > '2') return false;

    double ox = 0.0, ti = 0.0, ah = 0.0;
    if (!sb_lin_parse_decimal(fields[3], flens[3], &ox) ||
        !sb_lin_parse_decimal(fields[4], flens[4], &ti) ||
        !sb_lin_parse_decimal(fields[5], flens[5], &ah)) {
        return false;
    }
    SbLinSavedPlacement parsed = {
        .valid = true,
        .snap_x = (fields[1][0] == '1'),
        .snap_y = (uint8_t)(fields[2][0] - '0'),
        .offset_x = ox,
        .top_inset = ti,
        .anchor_h = ah,
    };
    if (!sb_lin_saved_is_valid(&parsed)) return false;
    *out = parsed;
    return true;
}

static inline bool sb_lin_store_mkdir_parent_0700(const char *path) {
    char dir[PATH_MAX];
    size_t len = strlen(path);
    if (len == 0u || len >= sizeof(dir)) return false;
    memcpy(dir, path, len + 1u);
    char *sl = strrchr(dir, '/');
    if (!sl || sl == dir) return true;
    *sl = '\0';
    for (char *q = dir + 1; *q; q++) {
        if (*q == '/') {
            *q = '\0';
            if (mkdir(dir, 0700) == 0) (void)chmod(dir, 0700);
            *q = '/';
        }
    }
    if (mkdir(dir, 0700) == 0) return chmod(dir, 0700) == 0;
    if (errno != EEXIST) return false;
    struct stat st;
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
}

static inline bool sb_lin_store_load(const char *path, SbLinSavedPlacement *out) {
    if (!out) return false;
    *out = (SbLinSavedPlacement){ 0 };
    if (!path || path[0] == '\0') return false;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || (uint64_t)st.st_size > SB_LIN_PANEL_STORE_MAX_BYTES) {
        close(fd);
        return false;
    }
    char buf[SB_LIN_PANEL_STORE_MAX_BYTES + 1u];
    size_t total = 0u;
    while (total <= SB_LIN_PANEL_STORE_MAX_BYTES) {
        ssize_t rd = read(fd, buf + total, (SB_LIN_PANEL_STORE_MAX_BYTES + 1u) - total);
        if (rd < 0 && errno == EINTR) continue;
        if (rd < 0) { close(fd); return false; }
        if (rd == 0) break;
        total += (size_t)rd;
    }
    close(fd);
    if (total == 0u || total > SB_LIN_PANEL_STORE_MAX_BYTES) return false;
    return sb_lin_store_decode(buf, total, out);
}

static inline bool sb_lin_store_save(const char *path, const SbLinSavedPlacement *p) {
    if (!path || path[0] == '\0') return false;
    char encoded[SB_LIN_PANEL_STORE_MAX_BYTES];
    if (!sb_lin_store_encode(p, encoded, sizeof(encoded))) return false;
    size_t data_len = strlen(encoded);
    if (!sb_lin_store_mkdir_parent_0700(path)) return false;

    static _Atomic uint64_t g_sb_place_seq = 1uLL;
    char tmp[PATH_MAX + 48];
    int fd = -1;
    for (int attempt = 0; attempt < 8; attempt++) {
        uint64_t seq = atomic_fetch_add(&g_sb_place_seq, 1uLL);
        int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%d.%llu",
                          path, (int)getpid(), (unsigned long long)seq);
        if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return false;
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) return false;
    if (fchmod(fd, 0600) != 0) { close(fd); unlink(tmp); return false; }
    size_t off = 0u;
    bool ok = true;
    while (off < data_len) {
        ssize_t wr = write(fd, encoded + off, data_len - off);
        if (wr < 0 && errno == EINTR) continue;
        if (wr <= 0) { ok = false; break; }
        off += (size_t)wr;
    }
    while (ok && fsync(fd) != 0) {
        if (errno != EINTR) ok = false;
    }
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static inline bool sb_lin_store_clear(const char *path) {
    if (!path || path[0] == '\0') return false;
    return unlink(path) == 0 || errno == ENOENT;
}

static inline void sb_lin_store_ensure_loaded(
    SbLinSavedPlacement *saved, bool *loaded, const char *path
) {
    if (!saved || !loaded || *loaded) return;
    *loaded = true;
    if (!saved->valid && path && path[0] != '\0') {
        (void)sb_lin_store_load(path, saved);
    }
}

// Clear the persisted placement file and in-memory state. Returns false and keeps the
// in-memory state untouched when an existing file cannot be removed (e.g. EACCES/EISDIR).
static inline bool sb_lin_store_reset(
    SbLinSavedPlacement *saved, bool *loaded, const char *path
) {
    if (path && path[0] != '\0' && !sb_lin_store_clear(path)) return false;
    if (saved) *saved = (SbLinSavedPlacement){ 0 };
    if (loaded) *loaded = true;
    return true;
}
