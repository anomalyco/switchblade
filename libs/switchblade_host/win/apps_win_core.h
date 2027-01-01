// Pure Windows packaged-app (MSIX / shell:AppsFolder) AUMID and APPEXECLINK v3 reparse-buffer
// helpers. No Win32 headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>
#include <wctype.h>

#define SB_WIN_IO_REPARSE_TAG_APPEXECLINK 0x8000001Bu
#define SB_WIN_APPEXECLINK_VERSION        3u
#define SB_WIN_REPARSE_HEADER_SIZE        8u
#define SB_WIN_REPARSE_MAX_BUFFER_SIZE    16384u
#define SB_WIN_APPSFOLDER_PREFIX_LEN      17u // strlen("shell:AppsFolder\\")
#define SB_WIN_APPSFOLDER_TARGET_MAX      256u

typedef struct {
    const char *pfn;
    size_t pfn_len;
    const char *app_id;
    size_t app_id_len;
    const char *aumid;
    size_t aumid_len;
} SbWinAppsFolderAumid;

typedef struct {
    const uint8_t *ptr; // Unaligned-safe UTF-16LE bytes inside the caller's buffer.
    size_t units;       // Number of UTF-16LE code units, excluding any NUL terminator.
} SbWinUtf16LeSpan;

typedef struct {
    SbWinUtf16LeSpan pkg_full_name;
    SbWinUtf16LeSpan aumid;
    SbWinUtf16LeSpan target_exe;
} SbWinAppExecLinkV3;

static inline uint8_t sb_win_apps_ascii_lower_u8(uint8_t c) {
    return (c >= (uint8_t)'A' && c <= (uint8_t)'Z') ? (uint8_t)(c - (uint8_t)'A' + (uint8_t)'a') : c;
}

static inline uint16_t sb_win_apps_ascii_lower_u16(uint16_t c) {
    return (c >= (uint16_t)'A' && c <= (uint16_t)'Z') ? (uint16_t)(c - (uint16_t)'A' + (uint16_t)'a') : c;
}

static inline bool sb_win_apps_is_aumid_char(uint8_t c) {
    return (c >= (uint8_t)'A' && c <= (uint8_t)'Z')
        || (c >= (uint8_t)'a' && c <= (uint8_t)'z')
        || (c >= (uint8_t)'0' && c <= (uint8_t)'9')
        || c == (uint8_t)'.' || c == (uint8_t)'_' || c == (uint8_t)'-';
}

static inline uint16_t sb_win_read_u16le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t sb_win_read_u32le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

// Strictly parse `shell:AppsFolder\<PackageFamilyName>!<AppId>` (ASCII case-insensitive prefix,
// backslash required, no leading/trailing whitespace, total length <= 256). Both sides of the
// single `!` must be non-empty and contain only `[A-Za-z0-9._-]` with no `..` sequence. The
// package family name must not start or end with `.` or `_` and must include an interior `_`
// separator; the app id must not be `.`.
static inline bool sb_win_parse_appsfolder_aumid(const char *target, SbWinAppsFolderAumid *out) {
    if (out) {
        out->pfn = NULL;
        out->pfn_len = 0u;
        out->app_id = NULL;
        out->app_id_len = 0u;
        out->aumid = NULL;
        out->aumid_len = 0u;
    }
    if (!target || !out) return false;

    static const char kPrefix[SB_WIN_APPSFOLDER_PREFIX_LEN] = {
        's','h','e','l','l',':','a','p','p','s','f','o','l','d','e','r','\\'
    };
    for (size_t i = 0u; i < SB_WIN_APPSFOLDER_PREFIX_LEN; i++) {
        uint8_t c = (uint8_t)target[i];
        if (c == 0u || sb_win_apps_ascii_lower_u8(c) != (uint8_t)kPrefix[i]) return false;
    }

    const char *aumid = target + SB_WIN_APPSFOLDER_PREFIX_LEN;
    size_t max_aumid = SB_WIN_APPSFOLDER_TARGET_MAX - SB_WIN_APPSFOLDER_PREFIX_LEN;
    size_t bang = max_aumid + 1u;
    bool has_pfn_sep = false;
    size_t len = 0u;
    for (;;) {
        uint8_t c = (uint8_t)aumid[len];
        if (c == 0u) break;
        if (len >= max_aumid) return false;
        if (c == (uint8_t)'!') {
            if (bang <= max_aumid || len == 0u) return false;
            bang = len;
        } else {
            if (!sb_win_apps_is_aumid_char(c)) return false;
            if (c == (uint8_t)'.' && len > 0u && (uint8_t)aumid[len - 1u] == (uint8_t)'.') {
                return false;
            }
            if (c == (uint8_t)'_' && bang > max_aumid) has_pfn_sep = true;
        }
        len++;
    }

    if (bang > max_aumid || bang + 1u >= len) return false;
    size_t pfn_len = bang;
    size_t app_len = len - (bang + 1u);
    if (!has_pfn_sep) return false;
    if (aumid[0] == '.' || aumid[pfn_len - 1u] == '.') return false;
    if (aumid[0] == '_' || aumid[pfn_len - 1u] == '_') return false;
    if (app_len == 1u && aumid[bang + 1u] == '.') return false;

    out->pfn = aumid;
    out->pfn_len = pfn_len;
    out->app_id = aumid + bang + 1u;
    out->app_id_len = app_len;
    out->aumid = aumid;
    out->aumid_len = len;
    return true;
}

static inline bool sb_win_read_utf16le_z(const uint8_t *buf, size_t *pos, size_t end, SbWinUtf16LeSpan *out) {
    size_t start = *pos;
    size_t cur = start;
    while (cur + 2u <= end) {
        uint16_t u = sb_win_read_u16le(buf + cur);
        if (u == 0u) {
            size_t units = (cur - start) / 2u;
            if (units == 0u) return false;
            out->ptr = buf + start;
            out->units = units;
            *pos = cur + 2u;
            return true;
        }
        if (u >= 0xD800u && u <= 0xDBFFu) {
            if (cur + 4u > end) return false;
            uint16_t lo = sb_win_read_u16le(buf + cur + 2u);
            if (lo < 0xDC00u || lo > 0xDFFFu) return false;
            cur += 4u;
            continue;
        }
        if (u >= 0xDC00u && u <= 0xDFFFu) return false;
        cur += 2u;
    }
    return false;
}

// Parse a Windows REPARSE_DATA_BUFFER containing an IO_REPARSE_TAG_APPEXECLINK (0x8000001B) v3
// payload: 8-byte header (tag, data_len, reserved), 4-byte LE version (3), and at least three
// non-empty NUL-terminated UTF-16LE strings (PackageFullName, AppUserModelID, TargetExePath).
// Rejects wrong tags, wrong versions, truncated/oversized/odd payloads, unpaired surrogates, and
// empty or unterminated strings.
static inline bool sb_win_parse_appexeclink_v3(const uint8_t *buf, size_t len, SbWinAppExecLinkV3 *out) {
    if (out) {
        out->pkg_full_name = (SbWinUtf16LeSpan){ NULL, 0u };
        out->aumid = (SbWinUtf16LeSpan){ NULL, 0u };
        out->target_exe = (SbWinUtf16LeSpan){ NULL, 0u };
    }
    if (!buf || !out || len < SB_WIN_REPARSE_HEADER_SIZE + 4u) return false;

    uint32_t tag = sb_win_read_u32le(buf);
    uint16_t data_len = sb_win_read_u16le(buf + 4u);
    if (tag != SB_WIN_IO_REPARSE_TAG_APPEXECLINK) return false;
    if (data_len < 4u) return false;
    if ((size_t)data_len > SB_WIN_REPARSE_MAX_BUFFER_SIZE - SB_WIN_REPARSE_HEADER_SIZE) return false;
    if ((size_t)data_len > len - SB_WIN_REPARSE_HEADER_SIZE) return false;

    uint32_t version = sb_win_read_u32le(buf + SB_WIN_REPARSE_HEADER_SIZE);
    if (version != SB_WIN_APPEXECLINK_VERSION) return false;

    size_t pos = SB_WIN_REPARSE_HEADER_SIZE + 4u;
    size_t end = SB_WIN_REPARSE_HEADER_SIZE + (size_t)data_len;
    if (((end - pos) & 1u) != 0u) return false;

    SbWinAppExecLinkV3 parsed;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.pkg_full_name)) return false;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.aumid)) return false;
    if (!sb_win_read_utf16le_z(buf, &pos, end, &parsed.target_exe)) return false;

    *out = parsed;
    return true;
}

static inline bool sb_win_utf16le_eq_ascii_ci(SbWinUtf16LeSpan span, const char *ascii, size_t ascii_len) {
    if (!span.ptr || !ascii || span.units != ascii_len) return false;
    for (size_t i = 0u; i < ascii_len; i++) {
        uint16_t u = sb_win_read_u16le(span.ptr + i * 2u);
        uint8_t a = (uint8_t)ascii[i];
        if (u > 0x7Fu || a > 0x7Fu) return false;
        if (sb_win_apps_ascii_lower_u16(u) != (uint16_t)sb_win_apps_ascii_lower_u8(a)) return false;
    }
    return true;
}

static inline bool sb_win_utf16le_eq_ci(SbWinUtf16LeSpan a, SbWinUtf16LeSpan b) {
    if (!a.ptr || !b.ptr || a.units != b.units) return false;
    for (size_t i = 0u; i < a.units; i++) {
        uint16_t ua = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(a.ptr + i * 2u));
        uint16_t ub = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(b.ptr + i * 2u));
        if (ua != ub) return false;
    }
    return true;
}

static inline SbWinUtf16LeSpan sb_win_utf16le_basename(SbWinUtf16LeSpan path) {
    if (!path.ptr || path.units == 0u) return (SbWinUtf16LeSpan){ NULL, 0u };
    size_t cut = 0u;
    for (size_t i = 0u; i < path.units; i++) {
        uint16_t u = sb_win_read_u16le(path.ptr + i * 2u);
        if (u == (uint16_t)'\\' || u == (uint16_t)'/') cut = i + 1u;
    }
    return (SbWinUtf16LeSpan){ path.ptr + cut * 2u, path.units - cut };
}

// True when `name` is a single direct-child `.exe` filename (no separators, no `:`, no control
// chars, and at least one character before `.exe`).
static inline bool sb_win_is_alias_exe_name(SbWinUtf16LeSpan name) {
    if (!name.ptr || name.units < 5u) return false;
    for (size_t i = 0u; i < name.units; i++) {
        uint16_t u = sb_win_read_u16le(name.ptr + i * 2u);
        if (u < 0x20u || u == (uint16_t)'\\' || u == (uint16_t)'/' || u == (uint16_t)':') return false;
    }
    SbWinUtf16LeSpan ext = { name.ptr + (name.units - 4u) * 2u, 4u };
    return sb_win_utf16le_eq_ascii_ci(ext, ".exe", 4u);
}

// Deterministic ranking when a package registers multiple APPEXECLINK aliases for the same AUMID:
// prefer an alias matching the target executable's basename, then the shorter filename (for
// example `wt.exe` over `wtd.exe`), then ASCII case-insensitive order, then exact code-unit order.
static inline bool sb_win_alias_is_better(
    SbWinUtf16LeSpan cand, bool cand_matches_target,
    SbWinUtf16LeSpan best, bool best_matches_target
) {
    if (!best.ptr || best.units == 0u) return true;
    if (cand_matches_target != best_matches_target) return cand_matches_target;
    if (cand.units != best.units) return cand.units < best.units;
    for (size_t i = 0u; i < cand.units; i++) {
        uint16_t ca = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(cand.ptr + i * 2u));
        uint16_t ba = sb_win_apps_ascii_lower_u16(sb_win_read_u16le(best.ptr + i * 2u));
        if (ca != ba) return ca < ba;
    }
    for (size_t i = 0u; i < cand.units; i++) {
        uint16_t ca = sb_win_read_u16le(cand.ptr + i * 2u);
        uint16_t ba = sb_win_read_u16le(best.ptr + i * 2u);
        if (ca != ba) return ca < ba;
    }
    return false;
}

#define SB_WIN_BID_PATH_MAX 2048u

static inline bool sb_win_apps_is_space_w(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

static inline bool sb_win_apps_is_alpha_w(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

static inline bool sb_win_apps_is_digit_w(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

static inline wchar_t sb_win_apps_lower_w(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return (wchar_t)(c - L'A' + L'a');
    return (wchar_t)towlower((wint_t)c);
}

static inline void sb_win_apps_trim_span_w(const wchar_t *s, const wchar_t **out_p, size_t *out_n) {
    if (!s) { *out_p = NULL; *out_n = 0u; return; }
    size_t start = 0u;
    while (sb_win_apps_is_space_w(s[start])) start++;
    size_t len = wcslen(s + start);
    while (len > 0u && sb_win_apps_is_space_w(s[start + len - 1u])) len--;
    *out_p = s + start;
    *out_n = len;
}

static inline bool sb_win_apps_has_uri_scheme_span_w(const wchar_t *s, size_t n) {
    if (!s || n < 3u || !sb_win_apps_is_alpha_w(s[0])) return false;
    for (size_t i = 1u; i < n && i <= 64u; i++) {
        wchar_t c = s[i];
        if (c == L':') return i >= 2u;
        if (!sb_win_apps_is_alpha_w(c) && !sb_win_apps_is_digit_w(c) &&
            c != L'+' && c != L'-' && c != L'.') {
            return false;
        }
    }
    return false;
}

// Normalize a shortcut working directory span for dedup keys: trim ASCII whitespace, strip one
// matching pair of outer double quotes (and re-trim), fold '/' to '\', collapse repeated slashes
// while keeping a leading '\\' (UNC / extended prefix), lowercase, and drop trailing '\' except
// on roots (such as `c:\`, `\\?\c:\`, `\`, and `\\`). Returns the length written (excluding NUL).
static inline size_t sb_win_normalize_workdir_span_w(
    const wchar_t *src, size_t n, wchar_t *out, size_t cap
) {
    if (!out || cap == 0u) return 0u;
    out[0] = 0;
    if (!src || n == 0u) return 0u;

    while (n > 0u && sb_win_apps_is_space_w(src[0])) { src++; n--; }
    while (n > 0u && sb_win_apps_is_space_w(src[n - 1u])) n--;
    if (n >= 2u && src[0] == L'"' && src[n - 1u] == L'"') {
        src++;
        n -= 2u;
        while (n > 0u && sb_win_apps_is_space_w(src[0])) { src++; n--; }
        while (n > 0u && sb_win_apps_is_space_w(src[n - 1u])) n--;
    }
    if (n == 0u) return 0u;

    if (sb_win_apps_has_uri_scheme_span_w(src, n)) {
        size_t w = 0u;
        while (w < n && w + 1u < cap) { out[w] = sb_win_apps_lower_w(src[w]); w++; }
        out[w] = 0;
        return w;
    }

    size_t r = 0u, w = 0u;
    if (n >= 2u && (src[0] == L'\\' || src[0] == L'/') && (src[1] == L'\\' || src[1] == L'/')) {
        if (w + 1u < cap) out[w++] = L'\\';
        if (w + 1u < cap) out[w++] = L'\\';
        r = 2u;
        while (r < n && (src[r] == L'\\' || src[r] == L'/')) r++;
    }
    bool prev_sep = false;
    while (r < n && w + 1u < cap) {
        wchar_t c = src[r++];
        if (c == L'/' || c == L'\\') {
            if (!prev_sep) {
                out[w++] = L'\\';
                prev_sep = true;
            }
        } else {
            out[w++] = sb_win_apps_lower_w(c);
            prev_sep = false;
        }
    }

    size_t min_len = 0u;
    if (w >= 7u && out[0] == L'\\' && out[1] == L'\\' &&
        (out[2] == L'?' || out[2] == L'.') && out[3] == L'\\' &&
        sb_win_apps_is_alpha_w(out[4]) && out[5] == L':' && out[6] == L'\\') {
        min_len = 7u;
    } else if (w >= 3u && sb_win_apps_is_alpha_w(out[0]) && out[1] == L':' && out[2] == L'\\') {
        min_len = 3u;
    } else if (w >= 2u && out[0] == L'\\' && out[1] == L'\\') {
        min_len = 2u;
    } else if (w >= 1u && out[0] == L'\\') {
        min_len = 1u;
    }
    while (w > min_len && out[w - 1u] == L'\\') w--;
    out[w] = 0;
    return w;
}

static inline size_t sb_win_normalize_workdir_w(const wchar_t *src, wchar_t *out, size_t cap) {
    return sb_win_normalize_workdir_span_w(src, src ? wcslen(src) : 0u, out, cap);
}

static inline size_t sb_win_target_parent_dir_w(const wchar_t *target, wchar_t *out, size_t cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = 0;
    const wchar_t *tp = NULL;
    size_t tn = 0u;
    sb_win_apps_trim_span_w(target, &tp, &tn);
    if (tn == 0u || sb_win_apps_has_uri_scheme_span_w(tp, tn)) return 0u;
    size_t sep = tn;
    for (size_t i = 0u; i < tn; i++) {
        if (tp[i] == L'\\' || tp[i] == L'/') sep = i;
    }
    if (sep == tn || sep + 1u == tn) return 0u;
    return sb_win_normalize_workdir_span_w(tp, sep + 1u, out, cap);
}

static inline size_t sb_win_apps_append_lower_w(
    wchar_t *out, size_t cap, size_t cur, const wchar_t *src, size_t n
) {
    size_t i = 0u;
    while (i < n && cur + 1u < cap) {
        out[cur++] = sb_win_apps_lower_w(src[i++]);
    }
    out[cur] = 0;
    return cur;
}

// Compute the lowercase Windows catalog dedup key for a Start menu shortcut:
//   - explicit AUMID (trimmed): `lower(aumid)`
//   - target only (no args, empty or target-parent workdir): `lower(target)`
//   - target + args (empty or target-parent workdir): `lower(target)|lower(args)`
//   - target + non-default workdir: `lower(target)|lower(args)|cwd=<norm_workdir>`
// Omitting a workdir that matches the target's own parent folder keeps installer-default shortcuts
// aligned with bare-executable app identity (and deduplicated against shortcuts with empty Start in).
static inline void sb_win_compute_bid_lc_w(
    const wchar_t *target, const wchar_t *args, const wchar_t *workdir,
    const wchar_t *aumid, wchar_t *out, size_t cap
) {
    if (!out || cap == 0u) return;
    out[0] = 0;

    const wchar_t *ap = NULL;
    size_t an = 0u;
    sb_win_apps_trim_span_w(aumid, &ap, &an);
    if (an > 0u) {
        (void)sb_win_apps_append_lower_w(out, cap, 0u, ap, an);
        return;
    }

    size_t cur = 0u;
    if (target && target[0]) {
        cur = sb_win_apps_append_lower_w(out, cap, 0u, target, wcslen(target));
    }

    const wchar_t *gp = NULL;
    size_t gn = 0u;
    sb_win_apps_trim_span_w(args, &gp, &gn);

    wchar_t norm_cwd[SB_WIN_BID_PATH_MAX];
    size_t cwd_n = sb_win_normalize_workdir_w(workdir, norm_cwd, SB_WIN_BID_PATH_MAX);
    if (cwd_n > 0u && target && target[0]) {
        wchar_t parent[SB_WIN_BID_PATH_MAX];
        size_t parent_n = sb_win_target_parent_dir_w(target, parent, SB_WIN_BID_PATH_MAX);
        if (parent_n == cwd_n && wmemcmp(parent, norm_cwd, cwd_n) == 0) {
            cwd_n = 0u;
        }
    }

    bool wrote_args_bar = false;
    if (gn > 0u && cur + 2u < cap) {
        out[cur++] = L'|';
        cur = sb_win_apps_append_lower_w(out, cap, cur, gp, gn);
        wrote_args_bar = true;
    }

    if (cwd_n > 0u) {
        static const wchar_t kTag[] = L"|cwd=";
        const size_t tag_n = 5u;
        size_t extra_bar = wrote_args_bar ? 0u : 1u;
        // Require room for the separator(s), `cwd=`, at least one path char, and NUL.
        if (cur + extra_bar + tag_n + 1u < cap) {
            if (extra_bar) out[cur++] = L'|';
            for (size_t i = 0u; i < tag_n; i++) out[cur++] = kTag[i];
            for (size_t i = 0u; i < cwd_n && cur + 1u < cap; i++) out[cur++] = norm_cwd[i];
            out[cur] = 0;
        }
    }
}

// Extract the `args` slice from the tail of a catalog dedup key (the substring after the first
// `|`), stripping a trailing `|cwd=<dir>` suffix when present.
static inline void sb_win_bid_extract_args_w(const wchar_t *after_first_bar, wchar_t *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = 0;
    if (!after_first_bar || !after_first_bar[0]) return;
    size_t len = wcslen(after_first_bar);
    size_t end = len;
    if (len >= 5u) {
        for (size_t i = len - 5u + 1u; i > 0u; i--) {
            size_t pos = i - 1u;
            if (after_first_bar[pos] == L'|' &&
                after_first_bar[pos + 1u] == L'c' &&
                after_first_bar[pos + 2u] == L'w' &&
                after_first_bar[pos + 3u] == L'd' &&
                after_first_bar[pos + 4u] == L'=') {
                end = pos;
                break;
            }
        }
    }
    if (end >= cap) end = cap - 1u;
    if (end > 0u) wmemcpy(out, after_first_bar, end);
    out[end] = 0;
}
