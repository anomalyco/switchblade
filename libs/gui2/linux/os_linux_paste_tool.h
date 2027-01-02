// Shared Linux paste-tool selection and --doctor clipboard/paste-back diagnostics.
// Kept free of Wayland/XCB headers so os_linux_apps.c and its standalone unit tests can include it
// without extra link dependencies; also included by os_linux_paste.h so runtime and --doctor match.
#pragma once

#include "os_linux_internal.h"
#include <sys/socket.h>
#include <sys/un.h>

typedef enum {
    PASTE_TOOL_NONE    = 0,
    PASTE_TOOL_WTYPE   = 1,
    PASTE_TOOL_YDOTOOL = 2,
    PASTE_TOOL_XDOTOOL = 3,
} PasteTool;

// Resolve the daemon socket path using ydotool 1.x's precedence (YDOTOOL_SOCKET, then
// $XDG_RUNTIME_DIR/.ydotool_socket, then /tmp/.ydotool_socket). A set-but-empty variable
// returns false because ydotool itself does not fall back past a set variable.
static inline bool os_lin_ydotool_socket_path(char *out, size_t cap) {
    if (!out || cap < 2u) return false;
    const char *ys = getenv("YDOTOOL_SOCKET");
    const char *xrd = getenv("XDG_RUNTIME_DIR");
    int n = 0;
    if (ys != NULL) {
        if (ys[0] == '\0') return false;
        n = snprintf(out, cap, "%s", ys);
    } else if (xrd != NULL) {
        if (xrd[0] == '\0') return false;
        n = snprintf(out, cap, "%s/.ydotool_socket", xrd);
    } else {
        n = snprintf(out, cap, "%s", "/tmp/.ydotool_socket");
    }
    return n > 0 && (size_t)n < cap;
}

// Probe whether ydotoold is bound and writable at the resolved AF_UNIX SOCK_DGRAM socket.
// connect() on a Unix datagram socket checks for a live receiver and permissions without
// sending any bytes to the daemon.
static inline bool os_lin_ydotoold_reachable(void) {
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    // ydotool 1.x passes sizeof(sa.sun_path) - 1 to snprintf; reject paths it would truncate.
    if (!os_lin_ydotool_socket_path(sa.sun_path, sizeof(sa.sun_path) - 1u)) return false;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    bool ok = connect(fd, (const struct sockaddr *)&sa, sizeof(sa)) == 0;
    close(fd);
    return ok;
}

// Return the desktop name when the active Wayland compositor cannot use wtype, or NULL otherwise.
// COSMIC's zwp_virtual_keyboard_v1 path drops Ctrl and clears Num Lock (#1127); GNOME (Mutter) and
// KDE (KWin) do not implement zwp_virtual_keyboard_v1, so wtype fails on both (#2449).
static inline const char *os_lin_wayland_no_wtype_desktop(void) {
    if (os_lin_is_cosmic_desktop()) return "COSMIC";
    if (os_lin_is_gnome_desktop()) return "GNOME";
    if (os_lin_is_kde_desktop()) return "KDE";
    return NULL;
}

// Returns PASTE_TOOL_NONE when no paste can be synthesized: under Wayland only wtype or ydotool
// can inject into a native client, so a missing tool means the paste-back must fail immediately
// and let callers fall back to copying. On COSMIC, GNOME, and KDE Wayland, skip wtype and select
// ydotool only when ydotoold is reachable.
static inline PasteTool pick_paste_tool(void) {
    const char *wl = getenv("WAYLAND_DISPLAY");
    bool is_wl = wl != NULL && wl[0] != '\0';
    if (is_wl) {
        if (os_lin_wayland_no_wtype_desktop() != NULL) {
            if (os_lin_has_cmd("ydotool") && os_lin_ydotoold_reachable()) {
                return PASTE_TOOL_YDOTOOL;
            }
            return PASTE_TOOL_NONE;
        }
        if (os_lin_has_cmd("wtype")) return PASTE_TOOL_WTYPE;
        if (os_lin_has_cmd("ydotool")) return PASTE_TOOL_YDOTOOL;
        return PASTE_TOOL_NONE;
    }
    // xdotool only reaches X11 clients; under Wayland it cannot deliver the paste.
    if (os_lin_has_cmd("xdotool")) return PASTE_TOOL_XDOTOOL;
    return PASTE_TOOL_NONE;
}

static inline void os_lin_format_clipboard_status(char *out, size_t cap) {
    if (!out || cap == 0u) return;
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    bool is_wl = wl != NULL && wl[0] != '\0';
    bool is_x11 = x11 != NULL && x11[0] != '\0';
    bool has_xclip = os_lin_has_cmd("xclip");
    bool has_xsel = os_lin_has_cmd("xsel");
    if (is_wl) {
        bool has_wlc = os_lin_has_cmd("wl-copy");
        bool has_wlp = os_lin_has_cmd("wl-paste");
        if (has_wlc && has_wlp) {
            snprintf(out, cap, "ready (wl-clipboard)");
        } else if (has_wlc) {
            snprintf(out, cap, "partial (wl-copy found, missing wl-paste; install wl-clipboard)");
        } else if (has_wlp) {
            snprintf(out, cap, "partial (wl-paste found, missing wl-copy; install wl-clipboard)");
        } else if (is_x11 && has_xclip) {
            snprintf(out, cap, "fallback (xclip via XWayland; install wl-clipboard for native Wayland)");
        } else if (is_x11 && has_xsel) {
            snprintf(out, cap, "partial (xsel write-only via XWayland; install wl-clipboard)");
        } else {
            snprintf(out, cap, "missing (install wl-clipboard for wl-copy and wl-paste)");
        }
        return;
    }
    if (is_x11) {
        if (has_xclip) {
            snprintf(out, cap, "ready (xclip)");
        } else if (has_xsel) {
            snprintf(out, cap, "partial (xsel write-only; install xclip for clipboard reads)");
        } else {
            snprintf(out, cap, "missing (install xclip)");
        }
        return;
    }
    snprintf(out, cap, "unavailable (no WAYLAND_DISPLAY or DISPLAY)");
}

static inline void os_lin_format_ydotoold_missing(char *out, size_t cap) {
    struct sockaddr_un sa;
    char sock[sizeof(sa.sun_path)];
    if (os_lin_ydotool_socket_path(sock, sizeof(sock) - 1u)) {
        snprintf(out, cap, "unavailable (ydotool found, ydotoold socket unreachable at %s; start ydotool.service or ydotoold)", sock);
    } else {
        snprintf(out, cap, "unavailable (ydotool found, YDOTOOL_SOCKET/XDG_RUNTIME_DIR invalid; start ydotool.service or ydotoold)");
    }
}

static inline void os_lin_format_paste_status(char *out, size_t cap) {
    if (!out || cap == 0u) return;
    const char *wl = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    bool is_wl = wl != NULL && wl[0] != '\0';
    bool is_x11 = x11 != NULL && x11[0] != '\0';
    if (!is_wl && !is_x11) {
        snprintf(out, cap, "unavailable (no WAYLAND_DISPLAY or DISPLAY)");
        return;
    }
    PasteTool tool = pick_paste_tool();
    if (is_wl) {
        if (tool == PASTE_TOOL_WTYPE) {
            snprintf(out, cap, "ready (wtype)");
        } else if (tool == PASTE_TOOL_YDOTOOL) {
            if (os_lin_ydotoold_reachable()) {
                snprintf(out, cap, "ready (ydotool)");
            } else {
                os_lin_format_ydotoold_missing(out, cap);
            }
        } else {
            const char *de = os_lin_wayland_no_wtype_desktop();
            if (de != NULL) {
                if (os_lin_has_cmd("ydotool")) {
                    os_lin_format_ydotoold_missing(out, cap);
                } else if (os_lin_has_cmd("wtype")) {
                    snprintf(out, cap, "missing (install ydotool and start ydotoold; wtype is unsupported on %s Wayland)", de);
                } else {
                    snprintf(out, cap, "missing (install ydotool and start ydotoold for %s Wayland)", de);
                }
            } else {
                snprintf(out, cap, "missing (install wtype, or ydotool with ydotoold)");
            }
        }
        return;
    }
    if (tool == PASTE_TOOL_XDOTOOL) {
        snprintf(out, cap, "ready (xdotool)");
    } else {
        snprintf(out, cap, "missing (install xdotool for X11)");
    }
}

static inline void os_lin_print_doctor_clip_paste(FILE *out) {
    if (!out) return;
    char clip_status[256];
    char paste_status[256];
    os_lin_format_clipboard_status(clip_status, sizeof(clip_status));
    os_lin_format_paste_status(paste_status, sizeof(paste_status));
    fprintf(out, "  tools           : gio=%d xdg-open=%d wl-copy=%d wl-paste=%d wtype=%d ydotool=%d xclip=%d xsel=%d xdotool=%d\n",
            os_lin_has_cmd("gio") ? 1 : 0, os_lin_has_cmd("xdg-open") ? 1 : 0,
            os_lin_has_cmd("wl-copy") ? 1 : 0, os_lin_has_cmd("wl-paste") ? 1 : 0,
            os_lin_has_cmd("wtype") ? 1 : 0, os_lin_has_cmd("ydotool") ? 1 : 0,
            os_lin_has_cmd("xclip") ? 1 : 0, os_lin_has_cmd("xsel") ? 1 : 0,
            os_lin_has_cmd("xdotool") ? 1 : 0);
    fprintf(out, "  clipboard       : %s\n", clip_status);
    fprintf(out, "  paste-back      : %s\n", paste_status);
}
