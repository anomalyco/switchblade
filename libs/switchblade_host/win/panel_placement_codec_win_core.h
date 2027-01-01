// Pure C23 locale-independent v1 TSV codec and isolation-flag helper for Windows
// launcher placement persistence (#2216). Matches panel_placement_store_mac.h and
// stays free of Windows headers so unit tests run on any host.
#pragma once

#include "panel_placement_win_core.h"

// Strict plain-decimal parser independent of LC_NUMERIC (rejects NaN, Inf, hex floats,
// exponents, leading '+', and whitespace).
static inline bool sb_win_placement_parse_decimal(const char *s, size_t len, double *out) {
    if (!s || len == 0u || len > 32u || !out) return false;
    size_t i = 0u;
    bool neg = false;
    if (s[0] == '-') {
        neg = true;
        i = 1u;
    }
    bool saw_digit = false;
    bool saw_dot = false;
    double int_part = 0.0;
    double frac_part = 0.0;
    double frac_scale = 0.1;
    for (; i < len; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            saw_digit = true;
            double d = (double)(c - '0');
            if (!saw_dot) {
                int_part = int_part * 10.0 + d;
                if (int_part > 1e12) return false;
            } else {
                frac_part += d * frac_scale;
                frac_scale *= 0.1;
            }
        } else if (c == '.' && !saw_dot) {
            saw_dot = true;
        } else {
            return false;
        }
    }
    if (!saw_digit) return false;
    double v = int_part + frac_part;
    if (!isfinite(v)) return false;
    if (neg && v != 0.0) v = -v;
    *out = v;
    return true;
}

// Format a bounded finite double with exactly 2 fractional digits using '.' regardless of
// the process C locale (no snprintf_l / _snprintf_l portability gap).
static inline bool sb_win_placement_fmt_fixed2(double v, char *out, size_t cap) {
    if (!out || cap < 8u || !isfinite(v) || fabs(v) > SB_WIN_PANEL_OFFSET_MAX_PT) return false;
    int64_t cents = (int64_t)llround(v * 100.0);
    bool neg = cents < 0;
    uint64_t mag = (uint64_t)(neg ? -cents : cents);
    uint64_t whole = mag / 100u;
    uint64_t frac = mag % 100u;
    int n = snprintf(out, cap, "%s%llu.%02llu",
                     neg ? "-" : "", (unsigned long long)whole, (unsigned long long)frac);
    return n > 0 && (size_t)n < cap;
}

static inline bool sb_win_placement_encode(
    const SbWinSavedPlacement *p, char *out, size_t cap
) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!sb_win_placement_is_valid(p)) return false;
    char ox[24], ti[24], ah[24];
    if (!sb_win_placement_fmt_fixed2(p->offset_x_pt, ox, sizeof(ox)) ||
        !sb_win_placement_fmt_fixed2(p->top_inset_pt, ti, sizeof(ti)) ||
        !sb_win_placement_fmt_fixed2(p->anchor_h_pt, ah, sizeof(ah))) {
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

static inline bool sb_win_placement_decode(
    const char *text, size_t len, SbWinSavedPlacement *out
) {
    if (!out) return false;
    *out = (SbWinSavedPlacement){ 0 };
    if (!text || len == 0u || len > SB_WIN_PANEL_STORE_MAX_BYTES) return false;
    if (memchr(text, '\0', len) != NULL) return false;
    if (text[len - 1u] == '\n') {
        len--;
        if (len > 0u && text[len - 1u] == '\r') len--;
    }
    if (len == 0u) return false;

    const char *fields[6];
    size_t flens[6];
    size_t count = 0u;
    size_t start = 0u;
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
    if (!sb_win_placement_parse_decimal(fields[3], flens[3], &ox) ||
        !sb_win_placement_parse_decimal(fields[4], flens[4], &ti) ||
        !sb_win_placement_parse_decimal(fields[5], flens[5], &ah)) {
        return false;
    }
    SbWinSavedPlacement parsed = {
        .valid = true,
        .snap_x = (fields[1][0] == '1'),
        .snap_y = (uint8_t)(fields[2][0] - '0'),
        .offset_x_pt = ox,
        .top_inset_pt = ti,
        .anchor_h_pt = ah,
    };
    if (!sb_win_placement_is_valid(&parsed)) return false;
    *out = parsed;
    return true;
}

static inline bool sb_win_placement_is_isolated_arg(const char *arg) {
    if (!arg) return false;
    return strcmp(arg, "--demo") == 0 ||
           strcmp(arg, "--headless") == 0 ||
           strcmp(arg, "--headless-daemon") == 0 ||
           strcmp(arg, "--headless-render") == 0 ||
           strcmp(arg, "--motion-trace") == 0;
}
