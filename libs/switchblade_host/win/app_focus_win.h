// Shared Windows helpers for matching a launch target to an existing app window and picking the
// most recently used eligible candidate (issue #352). Header-only so apps_win.c, windows_win.c,
// and standalone headless C23 unit tests share the exact same rules.
#ifndef SWITCHBLADE_APP_FOCUS_WIN_H
#define SWITCHBLADE_APP_FOCUS_WIN_H

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define SB_FOCUS_WPATH  2048u
#define SB_FOCUS_WAUMID 256u

// Resolved identity for focusing an already-running Windows app.
// Packaged apps set `aumid` (and leave `exe` empty). Win32 apps set a full normalized `exe` path
// (never a bare basename) and optionally a non-packaged `win_aumid` copied from a `.lnk` shortcut's
// System.AppUserModel.ID property to distinguish e.g. a browser window from a PWA window owned by
// the same executable.
typedef struct {
    wchar_t exe[SB_FOCUS_WPATH];
    wchar_t aumid[SB_FOCUS_WAUMID];
    wchar_t win_aumid[SB_FOCUS_WAUMID];
    bool    cabinet_only;
} SbFocusTarget;

// One top-level window visited in EnumWindows front-to-back Z-order.
typedef struct {
    uintptr_t      handle;
    DWORD          pid;
    bool           visible;
    bool           cloaked;
    bool           tool_window;
    bool           alt_tab_root;
    bool           has_title;
    bool           minimized;
    bool           hung;
    bool           is_cabinet;
    const wchar_t *exe;
    const wchar_t *proc_aumid;
    const wchar_t *win_aumid;
} SbFocusCandidate;

typedef struct {
    uintptr_t best_normal;
    uintptr_t best_minimized;
} SbFocusPick;

static inline bool sb_focus_is_space_w(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

static inline bool sb_focus_is_ascii_alpha(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

static inline bool sb_focus_is_ascii_digit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

// Locale-independent ordinal case-insensitive comparison (matches Windows path/AUMID folding).
static inline bool sb_focus_eq_i(const wchar_t *a, const wchar_t *b) {
    if (!a || !b) return false;
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

static inline bool sb_focus_starts_i(const wchar_t *s, const wchar_t *prefix) {
    if (!s || !prefix) return false;
    size_t pl = wcslen(prefix);
    size_t sl = wcslen(s);
    if (sl < pl) return false;
    return CompareStringOrdinal(s, (int)pl, prefix, (int)pl, TRUE) == CSTR_EQUAL;
}

static inline bool sb_focus_ends_i(const wchar_t *s, const wchar_t *suffix) {
    if (!s || !suffix) return false;
    size_t fl = wcslen(suffix);
    size_t sl = wcslen(s);
    if (sl < fl) return false;
    return CompareStringOrdinal(s + (sl - fl), (int)fl, suffix, (int)fl, TRUE) == CSTR_EQUAL;
}

static inline const wchar_t *sb_focus_base_w(const wchar_t *p) {
    if (!p) return L"";
    const wchar_t *base = p;
    for (const wchar_t *q = p; *q; q++) {
        if (*q == L'\\' || *q == L'/') base = q + 1;
    }
    return base;
}

static inline bool sb_focus_is_explorer_exe(const wchar_t *exe) {
    return exe && exe[0] && sb_focus_eq_i(sb_focus_base_w(exe), L"explorer.exe");
}

static inline bool sb_focus_is_skip_exe(const wchar_t *exe) {
    return exe && exe[0] && sb_focus_eq_i(sb_focus_base_w(exe), L"consent.exe");
}

static inline bool sb_focus_is_cabinet_class(const wchar_t *cls) {
    return cls && (sb_focus_eq_i(cls, L"CabinetWClass") || sb_focus_eq_i(cls, L"ExploreWClass"));
}

// Copy trimmed `src` into `dst`; returns false instead of silently truncating when it does not fit.
static inline bool sb_focus_copy_trimmed(wchar_t *dst, size_t cap, const wchar_t *src) {
    if (!dst || cap == 0u) return false;
    dst[0] = 0;
    if (!src) return true;
    while (*src && sb_focus_is_space_w(*src)) src++;
    size_t len = wcslen(src);
    while (len > 0u && sb_focus_is_space_w(src[len - 1u])) len--;
    if (len >= cap) return false;
    if (len > 0u) memcpy(dst, src, len * sizeof(wchar_t));
    dst[len] = 0;
    return true;
}

static inline bool sb_focus_is_drive_abs(const wchar_t *p) {
    if (!p || !sb_focus_is_ascii_alpha(p[0]) || p[1] != L':' || p[2] != L'\\') return false;
    // Reject NTFS alternate data streams (e.g. C:\foo.txt:bar.exe).
    return wcschr(p + 2, L':') == NULL;
}

static inline bool sb_focus_is_unc_file(const wchar_t *p) {
    if (!p || p[0] != L'\\' || p[1] != L'\\') return false;
    if (p[2] == 0 || p[2] == L'\\' || p[2] == L'?' || p[2] == L'.') return false;
    if (wcschr(p, L':') != NULL) return false;
    const wchar_t *s1 = wcschr(p + 2, L'\\');
    if (!s1 || s1[1] == 0 || s1[1] == L'\\') return false;
    const wchar_t *s2 = wcschr(s1 + 1, L'\\');
    return s2 != NULL && s2[1] != 0;
}

// Normalize a fully qualified Windows `.exe` path (drive-absolute or UNC, with optional `\\?\` or
// `\\?\UNC\` prefix, mixed slashes, repeated separators, `.`/`..` segments, and 8.3 short names).
// Rejects bare basenames, relative paths, device paths (`\\.\`), URIs, directories, and non-`.exe`.
static inline bool sb_focus_norm_exe_path(const wchar_t *in, wchar_t *out, size_t cap) {
    if (!out || cap < 4u) return false;
    out[0] = 0;
    if (!in) return false;

    wchar_t raw[SB_FOCUS_WPATH];
    if (!sb_focus_copy_trimmed(raw, SB_FOCUS_WPATH, in) || !raw[0]) return false;

    // Normalize '/' to '\' and collapse duplicate separators while preserving a leading '\\'.
    wchar_t tmp[SB_FOCUS_WPATH];
    size_t r = 0u, w = 0u;
    if ((raw[0] == L'\\' || raw[0] == L'/') && (raw[1] == L'\\' || raw[1] == L'/')) {
        tmp[w++] = L'\\';
        tmp[w++] = L'\\';
        r = 2u;
        while (raw[r] == L'\\' || raw[r] == L'/') r++;
    }
    bool prev_sep = false;
    while (raw[r]) {
        wchar_t c = raw[r++];
        if (c == L'/' || c == L'\\') {
            if (!prev_sep) {
                tmp[w++] = L'\\';
                prev_sep = true;
            }
        } else {
            tmp[w++] = c;
            prev_sep = false;
        }
    }
    tmp[w] = 0;

    // Strip extended-length verbatim prefixes; reject Win32 device namespace (`\\.\`).
    const wchar_t *p = tmp;
    wchar_t unc_buf[SB_FOCUS_WPATH];
    if (sb_focus_starts_i(p, L"\\\\?\\UNC\\")) {
        size_t rest = wcslen(p + 8);
        if (rest == 0u || rest + 2u >= SB_FOCUS_WPATH) return false;
        unc_buf[0] = L'\\';
        unc_buf[1] = L'\\';
        memcpy(unc_buf + 2, p + 8, (rest + 1u) * sizeof(wchar_t));
        p = unc_buf;
    } else if (wcsncmp(p, L"\\\\?\\", 4) == 0) {
        p += 4;
    } else if (wcsncmp(p, L"\\\\.\\", 4) == 0) {
        return false;
    }

    if (!sb_focus_is_drive_abs(p) && !sb_focus_is_unc_file(p)) return false;
    size_t plen = wcslen(p);
    if (plen == 0u || p[plen - 1u] == L'\\') return false;

    wchar_t full[SB_FOCUS_WPATH];
    DWORD fn = GetFullPathNameW(p, (DWORD)SB_FOCUS_WPATH, full, NULL);
    if (fn == 0u || fn >= (DWORD)SB_FOCUS_WPATH) return false;
    if (!sb_focus_is_drive_abs(full) && !sb_focus_is_unc_file(full)) return false;
    if (full[fn - 1u] == L'\\') return false;

    if (wcschr(full, L'~') != NULL) {
        wchar_t longp[SB_FOCUS_WPATH];
        DWORD ln = GetLongPathNameW(full, longp, (DWORD)SB_FOCUS_WPATH);
        if (ln > 0u && ln < (DWORD)SB_FOCUS_WPATH) {
            memcpy(full, longp, ((size_t)ln + 1u) * sizeof(wchar_t));
        }
    }

    const wchar_t *base = sb_focus_base_w(full);
    if (wcslen(base) <= 4u || !sb_focus_ends_i(base, L".exe")) return false;

    size_t flen = wcslen(full);
    if (flen >= cap) return false;
    memcpy(out, full, (flen + 1u) * sizeof(wchar_t));
    return true;
}

static inline bool sb_focus_token_is_benign(const wchar_t *tok, size_t len) {
    // Chromium adds `--source-shortcut-location=start-menu` (or desktop/taskbar/etc.) to standard
    // Windows browser shortcuts (Chrome, Edge, Brave, and Chromium forks). It does not select a
    // distinct profile, PWA, or window mode.
    static const wchar_t k_src[] = L"--source-shortcut-location=";
    const size_t src_len = (sizeof(k_src) / sizeof(k_src[0])) - 1u;
    if (len > src_len &&
        CompareStringOrdinal(tok, (int)src_len, k_src, (int)src_len, TRUE) == CSTR_EQUAL) {
        for (size_t i = src_len; i < len; i++) {
            wchar_t c = tok[i];
            if (!sb_focus_is_ascii_alpha(c) && !sb_focus_is_ascii_digit(c) && c != L'-' && c != L'_') {
                return false;
            }
        }
        return true;
    }

    // Windows shell prefetch hint (e.g. `/prefetch:1`).
    static const wchar_t k_pf[] = L"/prefetch:";
    const size_t pf_len = (sizeof(k_pf) / sizeof(k_pf[0])) - 1u;
    if (len > pf_len && len - pf_len <= 4u &&
        CompareStringOrdinal(tok, (int)pf_len, k_pf, (int)pf_len, TRUE) == CSTR_EQUAL) {
        for (size_t i = pf_len; i < len; i++) {
            if (!sb_focus_is_ascii_digit(tok[i])) return false;
        }
        return true;
    }
    return false;
}

// True when a `.lnk`'s arguments are empty or contain only known benign launch-origin/prefetch
// switches. Any other argument (e.g. `--app-id=...`, `--profile-directory=...`, `--incognito`,
// `--new-window`, `/k`, `/c`, `/res`, `-File`, or a path/URL) distinguishes the shortcut from the
// bare app and returns false so the caller launches the shortcut normally.
static inline bool sb_focus_args_are_benign(const wchar_t *args) {
    if (!args) return true;
    const wchar_t *p = args;
    while (*p) {
        while (*p && sb_focus_is_space_w(*p)) p++;
        if (!*p) break;
        wchar_t tok[256];
        size_t n = 0u;
        bool in_quote = false;
        while (*p && (in_quote || !sb_focus_is_space_w(*p))) {
            if (*p == L'"') {
                in_quote = !in_quote;
                p++;
                continue;
            }
            if (n + 1u >= sizeof(tok) / sizeof(tok[0])) return false;
            tok[n++] = *p++;
        }
        if (in_quote) return false;
        tok[n] = 0;
        if (!sb_focus_token_is_benign(tok, n)) return false;
    }
    return true;
}

// True when Squirrel/Velopack shortcut arguments are strictly `--processStart[AndWait] <exe>` with
// no extra flags (such as `--process-start-args` or `-a`).
static inline bool sb_focus_squirrel_args_bare(const wchar_t *args) {
    if (!args) return false;
    const wchar_t *p = args;
    while (*p && sb_focus_is_space_w(*p)) p++;
    static const wchar_t *const flags[2] = { L"--processStartAndWait", L"--processStart" };
    size_t matched = 0u;
    for (size_t i = 0u; i < 2u; i++) {
        size_t fl = wcslen(flags[i]);
        if (wcslen(p) > fl &&
            CompareStringOrdinal(p, (int)fl, flags[i], (int)fl, TRUE) == CSTR_EQUAL &&
            (p[fl] == L'=' || p[fl] == L' ' || p[fl] == L'\t')) {
            matched = fl;
            break;
        }
    }
    if (matched == 0u) return false;
    p += matched;
    if (*p == L'=') {
        p++;
    } else {
        while (*p == L' ' || *p == L'\t') p++;
    }
    size_t n = 0u;
    if (*p == L'"') {
        p++;
        while (*p && *p != L'"') { n++; p++; }
        if (*p != L'"') return false;
        p++;
    } else {
        while (*p && !sb_focus_is_space_w(*p)) { n++; p++; }
    }
    if (n == 0u) return false;
    while (*p && sb_focus_is_space_w(*p)) p++;
    return *p == 0;
}

// Classify a resolved `.lnk` shortcut into an `SbFocusTarget`, or return false when it should fall
// back to a normal launch instead of focusing an existing window.
static inline bool sb_focus_target_from_link(
    const wchar_t *target,
    const wchar_t *args,
    const wchar_t *aumid,
    bool aumid_is_packaged,
    const wchar_t *squirrel_exe,
    bool is_squirrel_args,
    const wchar_t *explorer_exe,
    SbFocusTarget *out
) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));

    wchar_t tbuf[SB_FOCUS_WPATH];
    wchar_t abuf[SB_FOCUS_WAUMID];
    if (!sb_focus_copy_trimmed(tbuf, SB_FOCUS_WPATH, target)) return false;
    if (!sb_focus_copy_trimmed(abuf, SB_FOCUS_WAUMID, aumid)) return false;

    bool is_update = tbuf[0] != 0 && sb_focus_eq_i(sb_focus_base_w(tbuf), L"update.exe");
    if (is_update || is_squirrel_args) {
        if (!squirrel_exe || !squirrel_exe[0]) return false;
        if (!sb_focus_norm_exe_path(squirrel_exe, out->exe, SB_FOCUS_WPATH)) return false;
        if (abuf[0] && !aumid_is_packaged) {
            memcpy(out->win_aumid, abuf, (wcslen(abuf) + 1u) * sizeof(wchar_t));
        }
        out->cabinet_only = sb_focus_is_explorer_exe(out->exe);
        return true;
    }

    if (!sb_focus_args_are_benign(args)) return false;

    if (aumid_is_packaged && abuf[0]) {
        memcpy(out->aumid, abuf, (wcslen(abuf) + 1u) * sizeof(wchar_t));
        return true;
    }

    if (!tbuf[0]) {
        // Windows 11's File Explorer.lnk is a virtual-PIDL shortcut with an empty target and
        // AUMID `Microsoft.Windows.Explorer`.
        if (abuf[0] && sb_focus_eq_i(abuf, L"Microsoft.Windows.Explorer") &&
            explorer_exe && explorer_exe[0]) {
            if (!sb_focus_norm_exe_path(explorer_exe, out->exe, SB_FOCUS_WPATH)) return false;
            memcpy(out->win_aumid, abuf, (wcslen(abuf) + 1u) * sizeof(wchar_t));
            out->cabinet_only = true;
            return true;
        }
        return false;
    }

    if (!sb_focus_norm_exe_path(tbuf, out->exe, SB_FOCUS_WPATH)) return false;
    if (abuf[0]) {
        memcpy(out->win_aumid, abuf, (wcslen(abuf) + 1u) * sizeof(wchar_t));
    }
    out->cabinet_only = sb_focus_is_explorer_exe(out->exe);
    return true;
}

static inline bool sb_focus_target_valid(const SbFocusTarget *t) {
    return t != NULL && (t->exe[0] != 0 || t->aumid[0] != 0);
}

// Match a candidate window against a resolved `SbFocusTarget` (whose `exe`, if set, is already
// normalized by `sb_focus_norm_exe_path`). Never matches by executable basename alone.
static inline bool sb_focus_matches(const SbFocusTarget *target, const SbFocusCandidate *cand) {
    if (!sb_focus_target_valid(target) || !cand) return false;
    if (target->aumid[0]) {
        if (!cand->proc_aumid || !cand->proc_aumid[0]) return false;
        return sb_focus_eq_i(target->aumid, cand->proc_aumid);
    }
    if (target->cabinet_only && !cand->is_cabinet) return false;
    wchar_t cexe[SB_FOCUS_WPATH];
    if (!sb_focus_norm_exe_path(cand->exe, cexe, SB_FOCUS_WPATH)) return false;
    if (sb_focus_is_skip_exe(cexe)) return false;
    if (!sb_focus_eq_i(target->exe, cexe)) return false;
    if (target->win_aumid[0] && cand->win_aumid && cand->win_aumid[0] &&
        !sb_focus_eq_i(target->win_aumid, cand->win_aumid)) {
        return false;
    }
    return true;
}

// Feed one window in EnumWindows front-to-back Z-order. Returns true once the first eligible
// non-minimized match is chosen (caller may stop enumerating); otherwise returns false.
static inline bool sb_focus_pick_step(
    SbFocusPick *pick,
    const SbFocusTarget *target,
    DWORD self_pid,
    const SbFocusCandidate *cand
) {
    if (!pick || !cand || cand->handle == 0u) return false;
    if (cand->pid == 0u || cand->pid == self_pid) return false;
    if (!cand->visible || cand->cloaked || cand->tool_window || !cand->alt_tab_root) return false;
    if (!cand->has_title || cand->hung) return false;
    if (!sb_focus_matches(target, cand)) return false;
    if (!cand->minimized) {
        if (pick->best_normal == 0u) pick->best_normal = cand->handle;
        return true;
    }
    if (pick->best_minimized == 0u) pick->best_minimized = cand->handle;
    return false;
}

// Return the chosen window handle (0 if none) and whether it was minimized and needs SW_RESTORE.
static inline uintptr_t sb_focus_pick_result(const SbFocusPick *pick, bool *out_restore) {
    if (out_restore) *out_restore = false;
    if (!pick) return 0u;
    if (pick->best_normal != 0u) return pick->best_normal;
    if (pick->best_minimized != 0u) {
        if (out_restore) *out_restore = true;
        return pick->best_minimized;
    }
    return 0u;
}

#endif // SWITCHBLADE_APP_FOCUS_WIN_H
