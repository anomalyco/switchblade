// Pure C23 rounded-dash alignment guide fade and premultiplied BGRA strip rasterizer for
// Windows launcher dragging (#2216). Kept free of Windows headers so unit tests run on
// any host. Matches the 4 pt / 1 pt / 10 pt pitch and 0.50 / 0.24 alphas of
// libs/switchblade_host/mac/drag_snap_mac.h (#1974).
#pragma once

#include "panel_placement_win_core.h"

#define SB_WIN_DRAG_SNAP_DASH_LEN_PT    4.0
#define SB_WIN_DRAG_SNAP_DASH_PITCH_PT  10.0
#define SB_WIN_DRAG_SNAP_DASH_WIDTH_PT  1.0
#define SB_WIN_DRAG_SNAP_CORE_ALPHA     0.50
#define SB_WIN_DRAG_SNAP_HALO_ALPHA     0.24

// Smooth attenuation in [0, 1] for a dash centered at `pos` along [0, span]:
// 1.0 along [band_lo, band_hi] (the launcher bar), smoothstep-fading to 0.0 at both edges.
static inline double sb_win_guide_fade(double pos, double span, double band_lo, double band_hi) {
    if (!(span > 0.0)) return 0.0;
    double lo = fmin(fmax(band_lo, 0.0), span);
    double hi = fmin(fmax(band_hi, lo), span);
    if (pos >= lo && pos <= hi) return 1.0;
    double t = 0.0;
    if (pos < lo) {
        if (lo <= 0.0) return 0.0;
        t = (lo - pos) / lo;
    } else {
        double rem = span - hi;
        if (rem <= 0.0) return 0.0;
        t = (pos - hi) / rem;
    }
    if (t >= 1.0) return 0.0;
    if (t <= 0.0) return 1.0;
    return 1.0 - t * t * (3.0 - 2.0 * t);
}

// Thickness in physical pixels of a single-axis layered guide strip window (core + 1 px
// dark halo on each side + 2 px antialiasing/rounding margin on each side).
static inline int32_t sb_win_guide_strip_thickness(double dpi_scale) {
    double sc = sb_win_norm_scale(dpi_scale, 1.0);
    double core_px = fmax(1.0, SB_WIN_DRAG_SNAP_DASH_WIDTH_PT * sc);
    double halo_px = core_px + 2.0;
    int32_t t = (int32_t)ceil(halo_px) + 4;
    if (t < 7) t = 7;
    if (t > 64) t = 64;
    return t;
}

// Compute the screen-space rect and local centerline offset (in px) for one guide strip
// spanning `work` along the perpendicular axis.
static inline bool sb_win_guide_strip_rect(
    bool vertical, double guide_coord, SbWinRect work, double dpi_scale,
    SbWinRect *out_rect, double *out_local_center
) {
    if (!out_rect || !out_local_center || sb_win_rect_empty(work) || !isfinite(guide_coord)) {
        return false;
    }
    double sc = sb_win_norm_scale(dpi_scale, 1.0);
    double core_px = fmax(1.0, SB_WIN_DRAG_SNAP_DASH_WIDTH_PT * sc);
    double snapped = round(guide_coord - core_px * 0.5) + core_px * 0.5;
    int32_t thick = sb_win_guide_strip_thickness(sc);
    int32_t origin = sb_win_round_i32(snapped - (double)thick * 0.5);
    if (vertical) {
        if (snapped < (double)work.left - 1.0 || snapped > (double)work.right + 1.0) return false;
        *out_rect = (SbWinRect){ origin, work.top, origin + thick, work.bottom };
        *out_local_center = snapped - (double)origin;
    } else {
        if (snapped < (double)work.top - 1.0 || snapped > (double)work.bottom + 1.0) return false;
        *out_rect = (SbWinRect){ work.left, origin, work.right, origin + thick };
        *out_local_center = snapped - (double)origin;
    }
    return true;
}

// Rasterize one rounded-dash alignment guide (4 pt long, 1 pt thick, 10 pt pitch,
// 0.50 white core over 0.24 black halo, smoothstep fade) into a top-down premultiplied
// BGRA buffer of size (w * h * 4) bytes, ready for UpdateLayeredWindow(AC_SRC_ALPHA).
static inline void sb_win_guide_render_strip(
    uint8_t *bgra, int32_t w, int32_t h, bool vertical,
    double local_center, double band_lo, double band_hi, double dpi_scale
) {
    if (!bgra || w <= 0 || h <= 0) return;
    size_t total = (size_t)w * (size_t)h * 4u;
    memset(bgra, 0, total);

    double sc = sb_win_norm_scale(dpi_scale, 1.0);
    int32_t span = vertical ? h : w;
    int32_t cross = vertical ? w : h;
    double core_px = fmax(1.0, SB_WIN_DRAG_SNAP_DASH_WIDTH_PT * sc);
    double core_r = core_px * 0.5;
    double halo_r = core_r + 1.0;
    double pitch = SB_WIN_DRAG_SNAP_DASH_PITCH_PT * sc;
    double half_seg = fmax(0.0, (SB_WIN_DRAG_SNAP_DASH_LEN_PT - SB_WIN_DRAG_SNAP_DASH_WIDTH_PT)
                                    * 0.5 * sc);
    double anchor = fmin(fmax(0.5 * (band_lo + band_hi), 0.0), (double)span);
    double first_k = floor((0.0 - anchor) / pitch);
    double last_k = ceil(((double)span - anchor) / pitch);
    double pad = halo_r + 0.5;

    for (double k = first_k; k <= last_k; k += 1.0) {
        double c = anchor + k * pitch;
        double fade = sb_win_guide_fade(c, (double)span, band_lo, band_hi);
        if (fade < 0.005) continue;
        int32_t s0 = (int32_t)floor(c - half_seg - pad);
        int32_t s1 = (int32_t)ceil(c + half_seg + pad);
        if (s0 < 0) s0 = 0;
        if (s1 > span - 1) s1 = span - 1;
        double halo_max = SB_WIN_DRAG_SNAP_HALO_ALPHA * fade;
        double core_max = SB_WIN_DRAG_SNAP_CORE_ALPHA * fade;

        for (int32_t s = s0; s <= s1; s++) {
            double ps = (double)s + 0.5;
            double ds = fabs(ps - c) - half_seg;
            if (ds < 0.0) ds = 0.0;
            for (int32_t u = 0; u < cross; u++) {
                double pu = (double)u + 0.5;
                double du = pu - local_center;
                double dist = sqrt(ds * ds + du * du);
                double halo_cov = fmin(fmax(halo_r + 0.5 - dist, 0.0), 1.0);
                if (halo_cov <= 0.0) continue;
                double core_cov = fmin(fmax(core_r + 0.5 - dist, 0.0), 1.0);
                double ah = halo_max * halo_cov;
                double ac = core_max * core_cov;
                // Porter-Duff source-over: white core (ac, ac) over black halo (0, ah).
                double out_a = ac + ah * (1.0 - ac);
                double out_rgb = ac;
                uint8_t a8 = (uint8_t)sb_win_clamp_i32(sb_win_round_i32(out_a * 255.0), 0, 255);
                uint8_t g8 = (uint8_t)sb_win_clamp_i32(sb_win_round_i32(out_rgb * 255.0), 0, a8);
                int32_t px = vertical ? u : s;
                int32_t py = vertical ? s : u;
                uint8_t *dst = bgra + (((size_t)py * (size_t)w + (size_t)px) * 4u);
                if (a8 > dst[3]) {
                    dst[0] = g8;
                    dst[1] = g8;
                    dst[2] = g8;
                    dst[3] = a8;
                }
            }
        }
    }
}
