// Lazy, power-of-two growable R8 glyph atlas helpers (shared by text_linux.c and wgpu_linux*.c).
#pragma once

#include "gui2_linux.h"
#include <stdlib.h>
#include <string.h>

#define SB_GLYPH_ATLAS_INIT_DIM 512u
#define SB_ICON_ATLAS_INIT_W    512u
#define SB_ICON_ATLAS_INIT_H    256u

// Current allocated side length of the glyph atlas in pixels (0 before the first rasterized glyph).
uint32_t sb_text_atlas_dim(const Gui2LinuxText *t);

static inline uint32_t sb_atlas_next_pow2(uint32_t need, uint32_t min_dim, uint32_t max_dim) {
    uint32_t d = min_dim;
    while (d < need && d < max_dim) d *= 2u;
    return d > max_dim ? max_dim : d;
}

// Rescale normalized UVs of already-emitted GlyphInsts after a power-of-two atlas dimension change.
// Multiplying by a power-of-two ratio is exact in IEEE 754 binary16 (exponent shift only).
static inline void sb_atlas_rescale_uvs(GlyphInst *insts, uint32_t start, uint32_t end,
                                        float sx, float sy) {
    if (!insts || start >= end || (sx == 1.0f && sy == 1.0f)) return;
    for (uint32_t i = start; i < end; i++) {
        insts[i].uv_pos[0]  = (_Float16)((float)insts[i].uv_pos[0]  * sx);
        insts[i].uv_pos[1]  = (_Float16)((float)insts[i].uv_pos[1]  * sy);
        insts[i].uv_size[0] = (_Float16)((float)insts[i].uv_size[0] * sx);
        insts[i].uv_size[1] = (_Float16)((float)insts[i].uv_size[1] * sy);
    }
}

// Grow (or lazily allocate) a square R8 atlas to new_dim, preserving existing pixels at their
// exact (x, y) coordinates so cached GlyphEntry pixel rects remain valid.
static inline bool sb_r8_atlas_grow(uint8_t **io_pixels, uint32_t *io_dim, uint32_t new_dim) {
    uint32_t old_dim = *io_dim;
    if (new_dim <= old_dim) return *io_pixels != NULL;
    uint8_t *buf = (uint8_t *)calloc((size_t)new_dim * new_dim, 1u);
    if (!buf) return false;
    if (*io_pixels && old_dim > 0u) {
        for (uint32_t r = 0; r < old_dim; r++) {
            memcpy(buf + (size_t)r * new_dim, *io_pixels + (size_t)r * old_dim, old_dim);
        }
        free(*io_pixels);
    }
    *io_pixels = buf;
    *io_dim = new_dim;
    return true;
}

// Reserve a (gw x gh) slot using shelf packing, allocating lazily at SB_GLYPH_ATLAS_INIT_DIM and
// doubling up to max_dim before reporting *out_full = true. Does not advance pen_x/pen_y/shelf_h;
// the caller commits them once rasterization succeeds.
static inline bool sb_r8_atlas_reserve(
    uint8_t **io_pixels, uint32_t *io_dim, uint32_t max_dim,
    uint32_t pen_x, uint32_t pen_y, uint32_t shelf_h,
    uint32_t gw, uint32_t gh,
    uint32_t *out_px, uint32_t *out_py, uint32_t *out_sh,
    bool *out_grew, bool *out_full
) {
    if (out_grew) *out_grew = false;
    if (out_full) *out_full = false;
    if (gw + 3u > max_dim || gh + 3u > max_dim) return false;
    uint32_t dim = *io_dim;
    if (dim == 0u || !*io_pixels) {
        uint32_t need = gw > gh ? gw : gh;
        uint32_t init_dim = sb_atlas_next_pow2(need + 3u, SB_GLYPH_ATLAS_INIT_DIM, max_dim);
        if (!sb_r8_atlas_grow(io_pixels, io_dim, init_dim)) return false;
        dim = *io_dim;
        if (out_grew) *out_grew = true;
    }
    for (;;) {
        uint32_t px = pen_x, py = pen_y, sh = shelf_h;
        if (px + gw + 2u >= dim) { px = 1u; py += sh + 2u; sh = 0u; }
        if (px + gw + 2u < dim && py + gh + 2u < dim) {
            *out_px = px;
            *out_py = py;
            *out_sh = sh;
            return true;
        }
        if (dim >= max_dim) {
            if (out_full) *out_full = true;
            return false;
        }
        uint32_t next_dim = dim * 2u > max_dim ? max_dim : dim * 2u;
        if (!sb_r8_atlas_grow(io_pixels, io_dim, next_dim)) return false;
        dim = *io_dim;
        if (out_grew) *out_grew = true;
    }
}
