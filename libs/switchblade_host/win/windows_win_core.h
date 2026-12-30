// Pure geometry helpers for Windows window placement (windows_win.c).
// No Win32 headers, so tests/windows_win_core_test.c can compile and run on any host.
#pragma once

#include <stdint.h>

// Clamp one axis of a fixed-size window's origin so [pos, pos + size] stays inside [lo, hi].
// When the window is larger than the span, anchor to lo so the left/top edge (title bar) stays
// reachable.
static inline int32_t wm_clamp_fixed_axis(int32_t pos, int32_t size, int32_t lo, int32_t hi) {
    if (hi <= lo || size <= 0) return pos;
    int64_t max_pos = (int64_t)hi - (int64_t)size;
    if (max_pos < (int64_t)lo) return lo;
    if ((int64_t)pos < (int64_t)lo) return lo;
    if ((int64_t)pos > max_pos) return (int32_t)max_pos;
    return pos;
}

// Shift a fixed-size window's visible origin (x, y) into the target monitor's work area without
// changing its preserved (w, h).
static inline void wm_clamp_fixed_origin(int32_t *x, int32_t *y, int32_t w, int32_t h,
                                         int32_t work_left, int32_t work_top,
                                         int32_t work_right, int32_t work_bottom) {
    if (x) *x = wm_clamp_fixed_axis(*x, w, work_left, work_right);
    if (y) *y = wm_clamp_fixed_axis(*y, h, work_top, work_bottom);
}
