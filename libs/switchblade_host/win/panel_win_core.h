// Pure C23 helpers for Windows panel DWM backdrop decoding and fallback.
// Kept free of Windows headers so unit tests run on any host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Matches DWM_SYSTEMBACKDROP_TYPE and DWM_WINDOW_CORNER_PREFERENCE values.
enum {
    SB_PANEL_BACKDROP_NONE = 1,
    SB_PANEL_BACKDROP_MAINWINDOW = 2,
    SB_PANEL_BACKDROP_TRANSIENTWINDOW = 3,
    SB_PANEL_BACKDROP_TABBEDWINDOW = 4,
    SB_PANEL_CORNER_DONOTROUND = 1,
    SB_PANEL_CORNER_ROUND = 2,
};

typedef struct {
    int corner;
    int frame_margin; // -1 extends DWM frame across the client area; 0 keeps it unextended.
} SbPanelBackdropFrame;

// Decode preset_id bits 14..16 (0 Auto, 1 Mica, 2 Acrylic, 3 Tabbed, 4 None).
// Returns false for unknown modes so callers leave the window unchanged.
static inline bool sb_panel_decode_backdrop(uint32_t preset_id, int *out_backdrop) {
    if (!out_backdrop) return false;
    switch ((preset_id >> 14) & 7u) {
        case 0u: *out_backdrop = SB_PANEL_BACKDROP_NONE; return true;
        case 1u: *out_backdrop = SB_PANEL_BACKDROP_MAINWINDOW; return true;
        case 2u: *out_backdrop = SB_PANEL_BACKDROP_TRANSIENTWINDOW; return true;
        case 3u: *out_backdrop = SB_PANEL_BACKDROP_TABBEDWINDOW; return true;
        case 4u: *out_backdrop = SB_PANEL_BACKDROP_NONE; return true;
        default: return false;
    }
}

// Choose DWM corner preference and frame margin after DWMWA_SYSTEMBACKDROP_TYPE returns.
// When the attribute fails (for example E_INVALIDARG on Windows 10 or Windows 11 21H2),
// keep margins at 0 and avoid forcing DWM's 8 px corner box over the panel's own backing.
static inline SbPanelBackdropFrame sb_panel_backdrop_frame(int backdrop, bool backdrop_ok) {
    bool active = backdrop_ok && backdrop != SB_PANEL_BACKDROP_NONE;
    return (SbPanelBackdropFrame){
        .corner = active ? SB_PANEL_CORNER_ROUND : SB_PANEL_CORNER_DONOTROUND,
        .frame_margin = active ? -1 : 0,
    };
}
