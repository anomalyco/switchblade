// macOS AX target-window selection helpers (libs/switchblade_host/mac/window_target_mac.h).
// Pure classification and selection logic is separated from AXUIElement callbacks so tests can
// verify Center dialog targeting and non-Center standard-window rules without touching real windows.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum {
    // Tiling, resizing, and saved layouts: AXStandardWindow (or empty subrole) only.
    SB_WIN_TARGET_STANDARD = 0,
    // Center: prefer a focused, independently movable dialog; never fall through past an attached
    // or immovable focused panel to the window behind it.
    SB_WIN_TARGET_CENTER   = 1,
} SbWinTargetMode;

typedef enum {
    SB_WIN_FOCUSED_SKIP   = 0, // Not a candidate; may fall back to main / first standard window.
    SB_WIN_FOCUSED_SELECT = 1, // Select this exact focused window.
    SB_WIN_FOCUSED_BLOCK  = 2, // Attached or ineligible focused panel; do not fall through.
} SbWinFocusedDecision;

typedef struct {
    const char *role;         // kAXRoleAttribute (NULL or "" when absent)
    const char *subrole;      // kAXSubroleAttribute (NULL or "" when absent)
    const char *parent_role;  // kAXRoleAttribute of kAXParentAttribute (NULL or "" when absent)
    bool        minimized;    // kAXMinimizedAttribute == true
    bool        fullscreen;   // kAXFullScreenAttribute == true
    bool        pos_settable; // AXUIElementIsAttributeSettable(kAXPositionAttribute) == true
} SbWinTargetAttrs;

// True when role/subrole identify a real standard window (AXWindow with empty or AXStandardWindow
// subrole), excluding Desktop AXScrollArea, sheets, dialogs, and bare application elements.
static inline bool sb_win_role_is_standard(const char *role, const char *subrole) {
    if (!role || strcmp(role, "AXWindow") != 0) return false;
    return !subrole || subrole[0] == '\0' || strcmp(subrole, "AXStandardWindow") == 0;
}

static inline bool sb_win_role_is_attached_panel(const char *role, const char *subrole) {
    if (!role || role[0] == '\0') return false;
    if (strcmp(role, "AXSheet") == 0 || strcmp(role, "AXDrawer") == 0) return true;
    if (strcmp(role, "AXWindow") != 0 || !subrole) return false;
    return strcmp(subrole, "AXSheet") == 0 || strcmp(subrole, "AXDrawer") == 0;
}

static inline bool sb_win_role_is_dialog(const char *role, const char *subrole) {
    if (!role || strcmp(role, "AXWindow") != 0 || !subrole) return false;
    return strcmp(subrole, "AXDialog") == 0 || strcmp(subrole, "AXSystemDialog") == 0;
}

// Decides whether the element returned by kAXFocusedWindowAttribute should be selected, skipped
// (allowing fallback to main/sibling standard windows), or treated as blocking fallback.
static inline SbWinFocusedDecision sb_win_classify_focused(const SbWinTargetAttrs *a,
                                                           SbWinTargetMode mode) {
    if (!a) return SB_WIN_FOCUSED_SKIP;
    if (sb_win_role_is_standard(a->role, a->subrole)) return SB_WIN_FOCUSED_SELECT;
    if (mode != SB_WIN_TARGET_CENTER) return SB_WIN_FOCUSED_SKIP;
    if (sb_win_role_is_attached_panel(a->role, a->subrole)) return SB_WIN_FOCUSED_BLOCK;
    if (sb_win_role_is_dialog(a->role, a->subrole)) {
        // An independent top-level dialog belongs directly to AXApplication (or has no parent).
        // A dialog parented to an AXWindow (or sheet/drawer) is attached and must not be moved.
        bool attached = a->parent_role && a->parent_role[0] != '\0'
            && strcmp(a->parent_role, "AXApplication") != 0;
        if (attached || a->minimized || a->fullscreen || !a->pos_settable) {
            return SB_WIN_FOCUSED_BLOCK;
        }
        return SB_WIN_FOCUSED_SELECT;
    }
    return SB_WIN_FOCUSED_SKIP;
}

typedef struct {
    void *ctx;
    const void *(*copy_focused)(void *ctx);
    const void *(*copy_main)(void *ctx);
    const void *(*copy_first_standard)(void *ctx);
    bool (*read_attrs)(void *ctx, const void *el, bool need_dialog_details, SbWinTargetAttrs *out);
    bool (*get_wid)(void *ctx, const void *el, uint32_t *out_wid);
    void (*release)(void *ctx, const void *el);
} SbWinTargetIo;

static inline void sb_win_target_release(const SbWinTargetIo *io, const void *el) {
    if (el && io && io->release) io->release(io->ctx, el);
}

static inline void sb_win_target_fill_wid(const SbWinTargetIo *io, const void *el,
                                          uint32_t *out_wid) {
    if (!out_wid || !el || !io || !io->get_wid) return;
    uint32_t wid = 0u;
    if (io->get_wid(io->ctx, el, &wid)) *out_wid = wid;
}

// Selects the retained target window for metrics reads according to mode.
static inline const void *sb_win_select_target(const SbWinTargetIo *io, SbWinTargetMode mode,
                                               uint32_t *out_wid) {
    if (out_wid) *out_wid = 0u;
    if (!io || !io->read_attrs) return NULL;

    const void *focused = io->copy_focused ? io->copy_focused(io->ctx) : NULL;
    if (focused) {
        SbWinTargetAttrs attrs = {0};
        bool ok = io->read_attrs(io->ctx, focused, mode == SB_WIN_TARGET_CENTER, &attrs);
        SbWinFocusedDecision dec = ok ? sb_win_classify_focused(&attrs, mode) : SB_WIN_FOCUSED_SKIP;
        if (dec == SB_WIN_FOCUSED_SELECT) {
            sb_win_target_fill_wid(io, focused, out_wid);
            return focused;
        }
        sb_win_target_release(io, focused);
        if (dec == SB_WIN_FOCUSED_BLOCK) return NULL;
    }

    const void *main_win = io->copy_main ? io->copy_main(io->ctx) : NULL;
    if (main_win) {
        SbWinTargetAttrs attrs = {0};
        if (io->read_attrs(io->ctx, main_win, false, &attrs)
            && sb_win_role_is_standard(attrs.role, attrs.subrole)) {
            sb_win_target_fill_wid(io, main_win, out_wid);
            return main_win;
        }
        sb_win_target_release(io, main_win);
    }

    const void *first_std = io->copy_first_standard ? io->copy_first_standard(io->ctx) : NULL;
    if (first_std) {
        sb_win_target_fill_wid(io, first_std, out_wid);
        return first_std;
    }
    return NULL;
}

// Resolves the retained AX window to mutate when applying a frame update. For Center, a real
// CGWindowID is matched strictly so a dismissed dialog never falls back to the main window behind
// it, and wid32 == 0 re-checks the focused window with Center's dialog/block rules.
static inline const void *sb_win_resolve_set_target(
    const SbWinTargetIo *io, uint32_t wid32, bool has_get_wid, SbWinTargetMode mode,
    const void *(*find_by_wid)(void *ctx, uint32_t wid32, bool exact)) {
    bool real_wid = (wid32 > 0u && wid32 < 0x80000000u && has_get_wid);
    if (io && io->copy_focused) {
        const void *focused = io->copy_focused(io->ctx);
        if (focused) {
            if (real_wid) {
                uint32_t cwid = 0u;
                if (io->get_wid && io->get_wid(io->ctx, focused, &cwid) && cwid == wid32) {
                    return focused;
                }
            } else if (wid32 == 0u && io->read_attrs) {
                SbWinTargetAttrs attrs = {0};
                bool ok = io->read_attrs(io->ctx, focused, mode == SB_WIN_TARGET_CENTER, &attrs);
                SbWinFocusedDecision dec = ok
                    ? sb_win_classify_focused(&attrs, mode)
                    : SB_WIN_FOCUSED_SKIP;
                if (dec == SB_WIN_FOCUSED_SELECT) return focused;
                if (dec == SB_WIN_FOCUSED_BLOCK) {
                    sb_win_target_release(io, focused);
                    return NULL;
                }
            }
            sb_win_target_release(io, focused);
        }
    }
    if (!find_by_wid) return NULL;
    bool exact = (mode == SB_WIN_TARGET_CENTER && real_wid);
    return find_by_wid(io ? io->ctx : NULL, wid32, exact);
}

#ifdef SB_WIN_TARGET_MAC_IMPL
typedef struct {
    pid_t          pid;
    AXUIElementRef app_el;
    float          timeout_s;
    char           role[64];
    char           subrole[64];
    char           parent_role[64];
} SbWinTargetMacCtx;

static inline void sb_win_mac_copy_attr_cstr(AXUIElementRef el, CFStringRef attr,
                                             char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    buf[0] = '\0';
    if (!el) return;
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(el, attr, &v) == kAXErrorSuccess && v) {
        if (CFGetTypeID(v) == CFStringGetTypeID()) {
            if (!CFStringGetCString((CFStringRef)v, buf, (CFIndex)cap, kCFStringEncodingUTF8)) {
                buf[0] = '\0';
            }
        }
        CFRelease(v);
    }
}

static inline const void *sb_win_mac_target_copy_el(SbWinTargetMacCtx *c, CFStringRef attr) {
    if (!c || !c->app_el) return NULL;
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(c->app_el, attr, &v) != kAXErrorSuccess || !v) return NULL;
    if (CFGetTypeID(v) != AXUIElementGetTypeID()) {
        CFRelease(v);
        return NULL;
    }
    AXUIElementSetMessagingTimeout((AXUIElementRef)v, c->timeout_s);
    return v;
}

static inline const void *sb_win_mac_target_copy_focused(void *ctx) {
    return sb_win_mac_target_copy_el((SbWinTargetMacCtx *)ctx, kAXFocusedWindowAttribute);
}

static inline const void *sb_win_mac_target_copy_main(void *ctx) {
    return sb_win_mac_target_copy_el((SbWinTargetMacCtx *)ctx, kAXMainWindowAttribute);
}

static inline const void *sb_win_mac_target_copy_first_std(void *ctx) {
    SbWinTargetMacCtx *c = (SbWinTargetMacCtx *)ctx;
    if (!c || !c->app_el) return NULL;
    CFTypeRef arr = NULL;
    const void *found = NULL;
    if (AXUIElementCopyAttributeValue(c->app_el, kAXWindowsAttribute, &arr) == kAXErrorSuccess && arr) {
        if (CFGetTypeID(arr) == CFArrayGetTypeID()) {
            CFArrayRef a = (CFArrayRef)arr;
            CFIndex n = CFArrayGetCount(a);
            for (CFIndex i = 0; i < n; i++) {
                AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(a, i);
                if (wins_is_standard_ax_window(w)) {
                    found = CFRetain(w);
                    break;
                }
            }
        }
        CFRelease(arr);
    }
    return found;
}

static inline bool sb_win_mac_target_read_attrs(void *ctx, const void *el,
                                                bool need_dialog_details, SbWinTargetAttrs *out) {
    SbWinTargetMacCtx *c = (SbWinTargetMacCtx *)ctx;
    AXUIElementRef w = (AXUIElementRef)el;
    if (!c || !w || !out) return false;
    sb_win_mac_copy_attr_cstr(w, kAXRoleAttribute, c->role, sizeof(c->role));
    sb_win_mac_copy_attr_cstr(w, kAXSubroleAttribute, c->subrole, sizeof(c->subrole));
    c->parent_role[0] = '\0';
    *out = (SbWinTargetAttrs){
        .role = c->role,
        .subrole = c->subrole,
        .parent_role = c->parent_role,
    };
    if (need_dialog_details && sb_win_role_is_dialog(c->role, c->subrole)) {
        CFTypeRef parent = NULL;
        if (AXUIElementCopyAttributeValue(w, kAXParentAttribute, &parent) == kAXErrorSuccess && parent) {
            if (CFGetTypeID(parent) == AXUIElementGetTypeID()) {
                AXUIElementSetMessagingTimeout((AXUIElementRef)parent, c->timeout_s);
                sb_win_mac_copy_attr_cstr((AXUIElementRef)parent, kAXRoleAttribute,
                                          c->parent_role, sizeof(c->parent_role));
            }
            CFRelease(parent);
        }
        out->minimized = wins_ax_is_bool_true(w, kAXMinimizedAttribute);
        out->fullscreen = wins_ax_is_bool_true(w, kAXFullScreenAttribute);
        out->pos_settable = wins_ax_is_settable(w, kAXPositionAttribute);
    }
    return true;
}

static inline bool sb_win_mac_target_get_wid(void *ctx, const void *el, uint32_t *out_wid) {
    (void)ctx;
    if (!el || !out_wid || !_AXUIElementGetWindow) return false;
    CGWindowID cwid = 0u;
    if (_AXUIElementGetWindow((AXUIElementRef)el, &cwid) != kAXErrorSuccess) return false;
    *out_wid = (uint32_t)cwid;
    return true;
}

static inline void sb_win_mac_target_release(void *ctx, const void *el) {
    (void)ctx;
    if (el) CFRelease(el);
}

static inline const void *sb_win_mac_target_find_by_wid(void *ctx, uint32_t wid32, bool exact) {
    SbWinTargetMacCtx *c = (SbWinTargetMacCtx *)ctx;
    return c ? wins_find_ax_window_mode(c->pid, wid32, exact) : NULL;
}

static inline SbWinTargetIo sb_win_mac_target_io(SbWinTargetMacCtx *c) {
    return (SbWinTargetIo){
        .ctx = c,
        .copy_focused = sb_win_mac_target_copy_focused,
        .copy_main = sb_win_mac_target_copy_main,
        .copy_first_standard = sb_win_mac_target_copy_first_std,
        .read_attrs = sb_win_mac_target_read_attrs,
        .get_wid = sb_win_mac_target_get_wid,
        .release = sb_win_mac_target_release,
    };
}

// Copies a retained AX window element for pid according to mode, and resolves its CGWindowID via
// the weak _AXUIElementGetWindow when available.
static inline AXUIElementRef wins_copy_focused_ax_window_mode(pid_t pid, SbWinTargetMode mode,
                                                              uint32_t *out_wid) {
    if (out_wid) *out_wid = 0u;
    if (pid <= 0 || !AXIsProcessTrusted()) return NULL;
    AXUIElementRef app_el = AXUIElementCreateApplication(pid);
    if (!app_el) return NULL;
    AXUIElementSetMessagingTimeout(app_el, 0.05f);
    SbWinTargetMacCtx ctx = { .pid = pid, .app_el = app_el, .timeout_s = 0.05f };
    SbWinTargetIo io = sb_win_mac_target_io(&ctx);
    AXUIElementRef result = (AXUIElementRef)sb_win_select_target(&io, mode, out_wid);
    CFRelease(app_el);
    return result;
}

static inline AXUIElementRef wins_resolve_set_frame_ax_window(pid_t pid, uint32_t wid32,
                                                              SbWinTargetMode mode) {
    AXUIElementRef app_el = AXUIElementCreateApplication(pid);
    if (app_el) AXUIElementSetMessagingTimeout(app_el, 0.15f);
    SbWinTargetMacCtx ctx = { .pid = pid, .app_el = app_el, .timeout_s = 0.15f };
    SbWinTargetIo io = sb_win_mac_target_io(&ctx);
    AXUIElementRef win = (AXUIElementRef)sb_win_resolve_set_target(
        &io, wid32, _AXUIElementGetWindow != NULL, mode, sb_win_mac_target_find_by_wid);
    if (app_el) CFRelease(app_el);
    return win;
}
#endif
