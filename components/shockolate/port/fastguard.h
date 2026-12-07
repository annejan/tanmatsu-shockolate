// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The faster texture mappers (fastmap.c, fastper.c, fastlin.c) read texels
// ahead of the pixels they write. That gives the same pixels only when the
// texture is not the canvas being drawn. It can be: a security camera's
// canvas is also the texture of the monitors that show its picture
// (GameSrc/render.c init_hack_cameras, objsim.c bitmap_from_tpoly_data), so
// a camera that sees its own monitor draws a texture into itself. The
// original loops then read texels they have just written. When the texture
// and the canvas overlap, the init wrappers keep the original loop.

#ifndef FASTGUARD_H
#define FASTGUARD_H

#include <stdbool.h>
#include <stdint.h>

#include "bitmap.h"
#include "cnvdat.h"

static inline bool fast_ranges_overlap(const void *a, uint32_t a_len, const void *b, uint32_t b_len) {
    const uintptr_t pa = (uintptr_t)a, pb = (uintptr_t)b;
    return pa < pb + b_len && pb < pa + a_len;
}

// True when the bitmap's pixels can overlap the canvas the mappers draw on.
static inline bool fast_texture_in_canvas(const grs_bitmap *bm) {
    const uint32_t tex_len    = (uint32_t)bm->row * (uint32_t)bm->h;
    const uint32_t canvas_len = (uint32_t)grd_bm.row * (uint32_t)grd_bm.h;
    return fast_ranges_overlap(bm->bits, tex_len ? tex_len : 1, grd_bm.bits, canvas_len ? canvas_len : 1);
}

#endif
