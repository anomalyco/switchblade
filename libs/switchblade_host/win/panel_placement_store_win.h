// Local atomic persistence for the dragged Windows launcher placement (#2216).
// Stored at %SWITCHBLADE_HOME%\share\panel-placement.tsv (or
// %USERPROFILE%\.local\share\switchblade\panel-placement.tsv, matching
// src/host/host_store.blood's host_data_dir and macOS panel_placement_store_mac.h)
// with an owner-only DACL (via os_win.c's switchblade_win_owner_sd when available,
// or a local SDDL helper in standalone builds). Disabled in demo and headless runs.
#pragma once

#include <windows.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "panel_placement_codec_win_core.h"

#define SB_WIN_PANEL_PATH_CAP 1024u

#ifndef SB_WIN_PANEL_STORE_NO_OWNER_SD_EXTERN
extern PSECURITY_DESCRIPTOR switchblade_win_owner_sd(bool dir);
#endif

static inline bool sb_win_store_env_truthy(const wchar_t *name) {
    wchar_t buf[16];
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0u) return false;
    if (n >= (DWORD)(sizeof(buf) / sizeof(buf[0]))) return true;
    return buf[0] != L'\0' && wcscmp(buf, L"0") != 0;
}

static inline bool sb_win_store_is_isolated_arg_w(const wchar_t *arg) {
    if (!arg) return false;
    char ascii[32];
    size_t i = 0u;
    while (arg[i] != L'\0') {
        if (i + 1u >= sizeof(ascii) || (unsigned int)arg[i] > 0x7Fu) return false;
        ascii[i] = (char)arg[i];
        i++;
    }
    ascii[i] = '\0';
    return sb_win_placement_is_isolated_arg(ascii);
}

static inline void sb_win_store_normalize_root(wchar_t *p) {
    if (!p) return;
    for (size_t i = 0u; p[i] != L'\0'; i++) {
        if (p[i] == L'/') p[i] = L'\\';
    }
    size_t len = wcslen(p);
    // Keep drive roots (C:\) and single '\' intact while stripping trailing separators.
    while (len > 1u && p[len - 1u] == L'\\') {
        if (len == 3u && p[1] == L':') break;
        p[--len] = L'\0';
    }
}

static inline bool sb_win_store_join(wchar_t *out, size_t cap,
                                     const wchar_t *root, const wchar_t *suffix) {
    if (!out || cap == 0u || !root || root[0] == L'\0' || !suffix) return false;
    size_t rlen = wcslen(root);
    const wchar_t *sep = (rlen > 0u && root[rlen - 1u] == L'\\') ? L"" : L"\\";
    int n = swprintf(out, cap, L"%ls%ls%ls", root, sep, suffix);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = L'\0';
        return false;
    }
    return true;
}

// Resolve the live store path into `out`. Always clears `out` on failure or when disabled.
static inline bool sb_win_placement_store_resolve_path(wchar_t *out, size_t cap, bool headless) {
    if (!out || cap == 0u) return false;
    out[0] = L'\0';
    if (headless) return false;
    if (sb_win_store_env_truthy(L"SWITCHBLADE_HEADLESS") ||
        sb_win_store_env_truthy(L"SWITCHBLADE_DEMO")) {
        return false;
    }
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        bool isolated = false;
        for (int i = 1; i < argc; i++) {
            if (sb_win_store_is_isolated_arg_w(argv[i])) {
                isolated = true;
                break;
            }
        }
        LocalFree(argv);
        if (isolated) return false;
    }

    wchar_t base[SB_WIN_PANEL_PATH_CAP];
    DWORD n = GetEnvironmentVariableW(L"SWITCHBLADE_HOME", base,
                                      (DWORD)(sizeof(base) / sizeof(base[0])));
    if (n >= (DWORD)(sizeof(base) / sizeof(base[0]))) return false;
    if (n > 0u && base[0] != L'\0') {
        sb_win_store_normalize_root(base);
        return sb_win_store_join(out, cap, base, L"share\\panel-placement.tsv");
    }

    n = GetEnvironmentVariableW(L"USERPROFILE", base,
                                (DWORD)(sizeof(base) / sizeof(base[0])));
    if (n == 0u || n >= (DWORD)(sizeof(base) / sizeof(base[0]))) {
        n = GetEnvironmentVariableW(L"HOME", base,
                                    (DWORD)(sizeof(base) / sizeof(base[0])));
    }
    if (n > 0u && n < (DWORD)(sizeof(base) / sizeof(base[0])) && base[0] != L'\0') {
        sb_win_store_normalize_root(base);
        return sb_win_store_join(out, cap, base,
                                 L".local\\share\\switchblade\\panel-placement.tsv");
    }
    return false;
}

static inline bool sb_win_store_dir_safe(const wchar_t *dir) {
    if (!dir || dir[0] == L'\0') return false;
    DWORD a = GetFileAttributesW(dir);
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    return (a & FILE_ATTRIBUTE_DIRECTORY) != 0u && (a & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
}

static inline bool sb_win_store_mkdir_one(const wchar_t *dir, LPSECURITY_ATTRIBUTES sa) {
    if (CreateDirectoryW(dir, sa)) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        return sb_win_store_dir_safe(dir);
    }
    DWORD a = GetFileAttributesW(dir);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0u;
}

// Create missing directory components using an owner-only DACL (0700 equivalent).
static inline bool sb_win_store_mkdirs(wchar_t *path) {
    if (!path || path[0] == L'\0') return false;
    PSECURITY_DESCRIPTOR sd = switchblade_win_owner_sd(true);
    if (!sd) return false;
    SECURITY_ATTRIBUTES sa = {
        .nLength = (DWORD)sizeof(SECURITY_ATTRIBUTES),
        .lpSecurityDescriptor = sd,
        .bInheritHandle = FALSE,
    };
    LPSECURITY_ATTRIBUTES psa = &sa;

    wchar_t *start = path;
    if (wcsncmp(start, L"\\\\?\\UNC\\", 8u) == 0) {
        start += 8;
        while (*start && *start != L'\\') start++;
        if (*start == L'\\') start++;
        while (*start && *start != L'\\') start++;
        if (*start == L'\\') start++;
    } else if (wcsncmp(start, L"\\\\?\\", 4u) == 0) {
        start += 4;
        if (start[0] && start[1] == L':') {
            start += 2;
            if (*start == L'\\') start++;
        }
    } else if (start[0] == L'\\' && start[1] == L'\\') {
        start += 2;
        while (*start && *start != L'\\') start++;
        if (*start == L'\\') start++;
        while (*start && *start != L'\\') start++;
        if (*start == L'\\') start++;
    } else if (start[0] && start[1] == L':') {
        start += 2;
        if (*start == L'\\') start++;
    } else if (start[0] == L'\\') {
        start++;
    }

    bool ok = true;
    for (wchar_t *p = start; ok && *p; p++) {
        if (*p != L'\\') continue;
        if (p == start || p[-1] == L'\\') continue;
        *p = L'\0';
        if (path[0] && !sb_win_store_mkdir_one(path, psa)) ok = false;
        *p = L'\\';
    }
    if (ok && *start) ok = sb_win_store_mkdir_one(path, psa);
    if (sd) LocalFree(sd);
    return ok && sb_win_store_dir_safe(path);
}

static inline bool sb_win_placement_store_load(const wchar_t *path, SbWinSavedPlacement *out) {
    if (!out) return false;
    *out = (SbWinSavedPlacement){ 0 };
    if (!path || path[0] == L'\0') return false;

    HANDLE h = CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
            FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_NO_RECALL,
        NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    if (GetFileType(h) != FILE_TYPE_DISK) {
        CloseHandle(h);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    memset(&info, 0, sizeof(info));
    if (!GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u ||
        info.nFileSizeHigh != 0u ||
        info.nFileSizeLow == 0u ||
        info.nFileSizeLow > SB_WIN_PANEL_STORE_MAX_BYTES) {
        CloseHandle(h);
        return false;
    }

    char buf[SB_WIN_PANEL_STORE_MAX_BYTES + 1u];
    size_t total = 0u;
    while (total <= SB_WIN_PANEL_STORE_MAX_BYTES) {
        DWORD got = 0u;
        DWORD want = (DWORD)((SB_WIN_PANEL_STORE_MAX_BYTES + 1u) - total);
        if (!ReadFile(h, buf + total, want, &got, NULL)) {
            CloseHandle(h);
            return false;
        }
        if (got == 0u) break;
        total += (size_t)got;
    }
    CloseHandle(h);
    if (total == 0u || total > SB_WIN_PANEL_STORE_MAX_BYTES) return false;
    return sb_win_placement_decode(buf, total, out);
}

static inline bool sb_win_store_is_transient_err(DWORD err) {
    return err == ERROR_SHARING_VIOLATION ||
           err == ERROR_ACCESS_DENIED ||
           err == ERROR_LOCK_VIOLATION;
}

static inline bool sb_win_placement_store_save(const wchar_t *path,
                                               const SbWinSavedPlacement *p) {
    if (!path || path[0] == L'\0') return false;
    char encoded[SB_WIN_PANEL_STORE_MAX_BYTES];
    if (!sb_win_placement_encode(p, encoded, sizeof(encoded))) return false;
    size_t data_len = strlen(encoded);

    size_t plen = wcslen(path);
    if (plen == 0u || plen >= SB_WIN_PANEL_PATH_CAP) return false;
    wchar_t norm[SB_WIN_PANEL_PATH_CAP];
    memcpy(norm, path, (plen + 1u) * sizeof(wchar_t));
    for (size_t i = 0u; i < plen; i++) {
        if (norm[i] == L'/') norm[i] = L'\\';
    }

    wchar_t *slash = wcsrchr(norm, L'\\');
    if (slash && !(slash == norm + 2 && norm[1] == L':')) {
        *slash = L'\0';
        bool dir_ok = sb_win_store_mkdirs(norm);
        *slash = L'\\';
        if (!dir_ok) return false;
    }

    DWORD fa = GetFileAttributesW(norm);
    if (fa != INVALID_FILE_ATTRIBUTES &&
        (fa & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return false;
    }

    PSECURITY_DESCRIPTOR sd = switchblade_win_owner_sd(false);
    if (!sd) return false;
    SECURITY_ATTRIBUTES sa = {
        .nLength = (DWORD)sizeof(SECURITY_ATTRIBUTES),
        .lpSecurityDescriptor = sd,
        .bInheritHandle = FALSE,
    };
    LPSECURITY_ATTRIBUTES psa = &sa;

    static volatile LONG s_tmp_seq = 0;
    wchar_t tmp[SB_WIN_PANEL_PATH_CAP + 64u];
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 4; attempt++) {
        LONG seq = InterlockedIncrement(&s_tmp_seq);
        int tn = swprintf(tmp, sizeof(tmp) / sizeof(tmp[0]), L"%ls.tmp.%lu.%lu.%ld",
                          norm, (unsigned long)GetCurrentProcessId(),
                          (unsigned long)GetCurrentThreadId(), (long)seq);
        if (tn <= 0 || (size_t)tn >= sizeof(tmp) / sizeof(tmp[0])) {
            if (sd) LocalFree(sd);
            return false;
        }
        h = CreateFileW(tmp, GENERIC_WRITE, 0u, psa, CREATE_NEW,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (sd) LocalFree(sd);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool ok = (GetFileType(h) == FILE_TYPE_DISK);
    size_t off = 0u;
    while (ok && off < data_len) {
        DWORD wrote = 0u;
        if (!WriteFile(h, encoded + off, (DWORD)(data_len - off), &wrote, NULL) || wrote == 0u) {
            ok = false;
        } else {
            off += (size_t)wrote;
        }
    }
    if (ok && !FlushFileBuffers(h)) ok = false;
    if (!CloseHandle(h)) ok = false;
    if (ok) {
        static const DWORD k_delays_ms[] = { 10u, 20u, 40u, 80u };
        bool moved = false;
        for (size_t attempt = 0u;; attempt++) {
            if (MoveFileExW(tmp, norm, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                moved = true;
                break;
            }
            DWORD err = GetLastError();
            if (attempt >= sizeof(k_delays_ms) / sizeof(k_delays_ms[0]) ||
                !sb_win_store_is_transient_err(err)) {
                break;
            }
            Sleep(k_delays_ms[attempt]);
        }
        ok = moved;
    }
    if (!ok) {
        (void)DeleteFileW(tmp);
        return false;
    }
    return true;
}

static inline bool sb_win_placement_store_clear(const wchar_t *path) {
    if (!path || path[0] == L'\0') return false;
    DWORD fa = GetFileAttributesW(path);
    if (fa == INVALID_FILE_ATTRIBUTES) {
        DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    }
    if ((fa & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return false;
    }
    static const DWORD k_delays_ms[] = { 10u, 20u, 40u, 80u };
    for (size_t attempt = 0u;; attempt++) {
        if (DeleteFileW(path)) return true;
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return true;
        if (attempt >= sizeof(k_delays_ms) / sizeof(k_delays_ms[0]) ||
            !sb_win_store_is_transient_err(err)) {
            SetLastError(err);
            return false;
        }
        Sleep(k_delays_ms[attempt]);
    }
}

static inline bool sb_win_placement_store_apply(
    SbWinRect monitor, SbWinRect work,
    int32_t cur_w, int32_t cur_h,
    double cur_dpi_scale, double target_dpi_scale, double ui_scale,
    SbWinSavedPlacement *saved, bool *loaded, const wchar_t *path,
    SbWinRect *out
) {
    if (saved && loaded && !*loaded) {
        *loaded = true;
        if (!saved->valid && path && path[0] != L'\0') {
            (void)sb_win_placement_store_load(path, saved);
        }
    }
    return sb_win_placement_resolve(
        monitor, work, cur_w, cur_h, cur_dpi_scale, target_dpi_scale, ui_scale,
        (saved && saved->valid) ? saved : NULL, out);
}

// Remove the persisted file (when configured) and clear in-memory placement.
// Returns false on delete failure while still clearing in-memory placement so the
// active session can move back to default, and callers surface the failure toast.
static inline bool sb_win_placement_store_reset(
    SbWinSavedPlacement *saved, bool *loaded, const wchar_t *path
) {
    bool ok = true;
    if (path && path[0] != L'\0') {
        ok = sb_win_placement_store_clear(path);
    }
    if (saved) *saved = (SbWinSavedPlacement){ 0 };
    if (loaded) *loaded = true;
    return ok;
}
