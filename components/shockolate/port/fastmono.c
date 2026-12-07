// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster transparent monochrome bitmaps, with exactly the same pixels as
// the original flat8_mono_ubitmap() (Flat8/fl8mono.c). Text is drawn with
// them: every character of a mono font is one call.
//
// flat8_mono_ubitmap() is called through the canvas table (Flat8/fl8cnv.c,
// another object), so it is wrapped. Opaque bitmaps, and an align past 7
// (bitmask[] has 9 entries; the string code always uses offset & 7), go to
// the original unchanged.
//
// Per pixel the original tests *p_src & bitmask[bit] (bitmask[bit] is
// 0x80 >> bit), writes grd_gc.fcolor when set, and steps bit and p_src.
// Here each source byte is shifted to the top of a 32-bit word, cut to the
// pixels the row still has, and its set bits are drawn from the top down:
// the loop ends at the last set bit, and an empty byte costs nothing. The
// same bytes are read, and the same pixels written with the same colour.
// grd_gc.fcolor is read once per call instead of once per pixel, which is
// exact as the pixels are not the canvas structure.

#include <stdint.h>

#include "bitmap.h"
#include "cnvdat.h"
#include "fastguard.h"

void __real_flat8_mono_ubitmap(grs_bitmap *bm, short x, short y);

void __wrap_flat8_mono_ubitmap(grs_bitmap *bm, short x, short y) {
    if (!(bm->flags & BMF_TRANS) || bm->align > 7 || bm->h <= 0 || bm->w <= 0) {
        __real_flat8_mono_ubitmap(bm, x, y);
        return;
    }

    short h            = bm->h;
    const uchar *p_row = bm->bits;
    uchar *p_dst       = grd_bm.bits + y * grd_bm.row + x;

    // The original reads each source byte again for every pixel, after it
    // has written the pixels before it. When the source bytes lie in the
    // pixels drawn, that differs: keep the original then.
    const uint32_t src_len = (uint32_t)(h - 1) * bm->row + (bm->align + bm->w + 7) / 8;
    const uint32_t dst_len = (uint32_t)(h - 1) * grd_bm.row + bm->w;
    if (fast_ranges_overlap(p_row, src_len, p_dst, dst_len)) {
        __real_flat8_mono_ubitmap(bm, x, y);
        return;
    }
    const uchar c      = (uchar)grd_gc.fcolor;
    const uint32_t a   = bm->align;

    while (h-- > 0) {
        int w = bm->w;
        if (w > 0) {
            const uchar *s = p_row;
            uchar *d       = p_dst;
            uint32_t avail = 8 - a;                       // pixels left in this byte
            uint32_t b     = (uint32_t)*s++ << (24 + a);  // pixel j is bit 31 - j
            for (;;) {
                const uint32_t take = (uint32_t)w < avail ? (uint32_t)w : avail;  // 1..8
                b &= ~(0xffffffffu >> take);
                for (uchar *q = d; b != 0; b <<= 1, q++) {
                    if ((int32_t)b < 0)
                        *q = c;
                }
                d += take;
                w -= (int)take;
                if (w == 0)
                    break;
                b     = (uint32_t)*s++ << 24;
                avail = 8;
            }
            p_dst = d;
        }
        p_dst += grd_bm.row - bm->w;
        p_row += bm->row;
    }
}
