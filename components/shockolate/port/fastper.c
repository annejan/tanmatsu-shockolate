// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster lit perspective texture mappers, with exactly the same pixels and
// the same grs_per_info results as the originals:
//
// - gri_opaque_lit_per_umap_hscan_scanline()  (Flat8/fl8lop.c)
// - gri_opaque_lit_per_umap_vscan_scanline()  (Flat8/fl8lop.c)
// - gri_trans_lit_per_umap_hscan_scanline()   (Flat8/fl8ltp.c)
// - gri_trans_lit_per_umap_vscan_scanline()   (Flat8/fl8ltp.c)
//
// The scanline functions are only reached through ps->scanline_func, which
// their init functions set in the same object file, and the inner loops
// (opaque_lit_per_hscan_Loop_C() and friends) are called from the same
// object too, so --wrap cannot catch them. The init functions are called
// through grd_tmap_init_table (Flat8/fl8ft.c, another object), so those
// are wrapped: they run the original init, then point scanline_func here.
// The shells (gri_lit_per_umap_hscan/vscan, Flat8/fl8lp.c) are unchanged.
//
// The scanline functions are copied from the originals statement for
// statement (fix_div() calls included, so gOVResult is the same), with
// fix_mul_asm_safe() inlined (the same arithmetic). Only the unclipped
// middle part of the scanline, between the left and right edge loops, is
// new (per_span() below):
//
// - The light row fix_light(i) = (i >> 8) & 0xff00 only changes when
//   i >> 16 changes, and i is linear along the scanline, so the span is
//   drawn as runs of constant i >> 16, with exact run lengths (one 32-bit
//   division per change of light level), as in fastmap.c.
// - The u texel coordinate (l_u >> 16) & l_u_mask, with l_u_mask = 2^w - 1
//   (w <= 16), is the top w bits of U = l_u << (16 - w), and U advances by
//   l_du << (16 - w) (mod 2^32): one shift per pixel instead of two
//   operations.
// - The row (hscan) or column (vscan) change, fix_int(c += slope) !=
//   old cint, is found from the carry out of the low 16 bits of c: one add
//   and one compare per pixel (see per_span()).
// - Two pixels per loop, texel and shading loads first.
// Everything else (short spans, other masks, light that changes faster
// than every 8 pixels, light values that would overflow, |slope| >= 1.0)
// is drawn per pixel with the original formula.

#include <stdint.h>

#include "cnvdat.h"
#include "fix.h"
#include "pertyp.h"
#include "plytyp.h"
#include "scrdat.h"
#include "tmapint.h"
#include "fastguard.h"

// -- fix_mul_asm_safe, as in Libraries/FIX/Source/fix.c ----------------------

static inline fix fm_safe(fix a, fix b) {
    int64_t intermediate = (int64_t)(a) * (int64_t)(b);
    int32_t d2           = (int32_t)intermediate;
    fix result           = (fix)(intermediate >> 16);
    if (result == -1 && d2 != -1) {
        return 0;
    }
    return result;
}

// -- the unclipped part of a scanline ------------------------------------------

enum { SCAN_H, SCAN_V };

// Number of pixels from i on (at most left) with the same i >> 16, when
// i + (left - 1) * di does not overflow. di != 0.
static inline int light_run(fix i, fix di, int left) {
    uint32_t f = (uint32_t)i & 0xFFFFu;
    uint32_t n;
    if (di > 0) {
        n = (0xFFFFu - f) / (uint32_t)di + 1;  // i + j*di < next multiple of 2^16
    } else {
        n = f / (0u - (uint32_t)di) + 1;  // i + j*di >= this multiple of 2^16
    }
    return n < (uint32_t)left ? (int)n : left;
}

// Draws n > 0 pixels exactly like the original inner loops
// (opaque_lit_per_hscan_Loop_C, opaque_lit_per_vscan_Loop_C, and the
// middle loops of the trans scanline functions):
//
//   k = ((l_u >> 16) & l_u_mask) + ((l_v >> l_v_shift) & l_v_mask);
//   k = bm_bits[k];
//   *p = ltab[fix_light(l_i) + k];               (trans: only when k != 0)
//   old = cint; cint = fix_int(c += l_scan_slope);
//   if (old != cint) hscan: p += gr_row;  vscan: p -= old - cint;
//   p += (hscan: 1, vscan: gr_row);
//   l_u += l_du; l_v += l_dv; l_i += l_di;
//
// c is l_y_fix (hscan) or l_x_fix (vscan), cint y_cint or x_cint.
//
// The fast path needs cint == fix_int(c) on entry (the scanline functions
// keep it so), |l_scan_slope| < 1.0 (the shells check |slope| <= 1.0) and
// no 32-bit wrap of c along the span.
// fix_int(c) is c >> 16 for a 32-bit c, and c changes by s each step.
// For 0 < s < 2^16, (c + s) >> 16 differs from c >> 16 exactly when the
// low 16 bits carry, that is when (c << 16) + (s << 16) wraps around
// 2^32, and then by exactly 1. For -2^16 < s < 0 the same holds for ~c
// and -s, as ~x >> 16 == ~(x >> 16) and ~(c + s) == ~c - s (mod 2^32).
// So the step is: C += S; if (C < S) the row (hscan) or column (vscan)
// moves on: p += gr_row (hscan) or p += sign(s) (vscan). (A wrap of c
// past 2^31 also carries, but moves cint by 65535: excluded.)
static inline __attribute__((always_inline)) void per_span(int n, fix l_du, fix l_dv, fix *pl_u, fix *pl_v,
                                                           uchar **pp, fix *pl_c, int *pcint, fix l_di, fix *pl_i,
                                                           int l_u_mask, int l_v_shift, int l_v_mask,
                                                           fix l_scan_slope, uchar *bm_bits, int gr_row,
                                                           uchar *ltab, const int trans, const int kind) {
    const int32_t step = (kind == SCAN_H) ? 1 : gr_row;
    const uint32_t du = (uint32_t)l_du, dv = (uint32_t)l_dv, s = (uint32_t)l_scan_slope;
    const fix i0 = *pl_i;
    const uint32_t u0 = (uint32_t)*pl_u, c0 = (uint32_t)*pl_c;
    uint32_t v = (uint32_t)*pl_v;
    uchar *p = *pp;
    int cint = *pcint;
    const int total = n;

    // The light runs need every i + j*di (j < n) to fit 32 bits: true when
    // the last one does, as they lie between i and the last.
    // The row/column steps need |slope| < 1.0 and every c + j*s (j <= n)
    // to fit 32 bits (a wrap would move cint by 65535).
    int32_t prod, last, cprod, clast;
    if (n < 4 || l_u_mask <= 0 || l_u_mask > 0xFFFF || (l_u_mask & (l_u_mask + 1)) != 0 ||
        (uint32_t)l_di + 8192u > 16384u || __builtin_mul_overflow(n - 1, l_di, &prod) ||
        __builtin_add_overflow(i0, prod, &last) || l_scan_slope <= -65536 || l_scan_slope >= 65536 ||
        __builtin_mul_overflow(n, l_scan_slope, &cprod) || __builtin_add_overflow((int32_t)c0, cprod, &clast) ||
        cint != fix_int((int32_t)c0)) {
        // per pixel, the original formula
        uint32_t u = u0, ii = (uint32_t)i0, c = c0;
        do {
            int k = ((int32_t)u >> 16) & l_u_mask;
            k += ((int32_t)v >> l_v_shift) & l_v_mask;
            k = bm_bits[k];
            if (!trans || k)
                *p = ltab[(((int32_t)ii >> 8) & 0xff00) + k];
            int old = cint;
            c += s;
            cint = fix_int((int32_t)c);
            if (old != cint)
                p += (kind == SCAN_H) ? gr_row : cint - old;
            p += step;
            u += du;
            v += dv;
            ii += (uint32_t)l_di;
        } while (--n > 0);
        *pl_c  = (fix)c;
        *pcint = cint;
    } else {
        uint32_t w = 1;  // l_u_mask = 2^w - 1, 1 <= w <= 16
        while (((uint32_t)l_u_mask >> w) != 0)
            w++;
        const uint32_t ush = 32 - w;
        uint32_t U         = u0 << (16 - w);
        const uint32_t dU  = du << (16 - w);
        const int32_t neg  = l_scan_slope < 0;
        uint32_t C         = (neg ? ~c0 : c0) << 16;
        const uint32_t S   = (neg ? 0u - s : s) << 16;  // 0 when s == 0: never moves
        const int32_t K    = (kind == SCAN_H) ? gr_row : (neg ? -1 : 1);
        const fix last_l   = last >> 16;
        fix i              = i0;

#define TEXEL() bm_bits[(int)(U >> ush) + (((int32_t)v >> l_v_shift) & l_v_mask)]
#define MOVE(chk)          \
    do {                   \
        if (chk) {         \
            C += S;        \
            if (C < S)     \
                p += K;    \
        }                  \
    } while (0)
#define RUN(chk)                                                 \
    do {                                                         \
        for (int q_ = m >> 1; q_ != 0; q_--) {                  \
            uint32_t t0 = TEXEL();                               \
            U += dU;                                             \
            v += dv;                                             \
            uint32_t t1 = TEXEL();                               \
            U += dU;                                             \
            v += dv;                                             \
            uchar l0 = lrow[t0], l1 = lrow[t1];                  \
            if (!trans || t0 != 0)                               \
                p[0] = l0;                                       \
            MOVE(chk);                                           \
            if (!trans || t1 != 0)                               \
                p[step] = l1;                                    \
            MOVE(chk);                                           \
            p += 2 * step;                                       \
        }                                                        \
        if (m & 1) {                                             \
            uint32_t t0 = TEXEL();                               \
            U += dU;                                             \
            v += dv;                                             \
            if (!trans || t0 != 0)                               \
                *p = lrow[t0];                                   \
            MOVE(chk);                                           \
            p += step;                                           \
        }                                                        \
    } while (0)

        for (;;) {
            const int run     = ((i >> 16) == last_l) ? n : light_run(i, l_di, n);
            const uchar *lrow = ltab + ((i >> 8) & 0xff00);
            int m             = run;
            n -= run;
            if (S != 0)
                RUN(1);
            else
                RUN(0);
            if (n == 0)
                break;
            i += run * l_di;  // between the first i and the last: no overflow
        }
#undef RUN
#undef MOVE
#undef TEXEL
        *pl_c  = clast;
        *pcint = fix_int(clast);
    }

    *pl_u = (fix)(u0 + (uint32_t)total * du);
    *pl_v = (fix)v;
    *pl_i = (fix)((uint32_t)i0 + (uint32_t)total * (uint32_t)l_di);
    *pp   = p;
}

// -- gri_opaque_lit_per_umap_hscan_scanline (Flat8/fl8lop.c) -------------------

static void opaque_lit_per_hscan_scanline(grs_per_info *pi, grs_bitmap *bm) {
    uchar *ltab = grd_screen->ltab;
    int l_x, y_cint, l_u_mask, l_v_mask, l_v_shift;
    fix k, l_u, l_v, l_du, l_dv, l_i, l_di, l_y_fix, l_scan_slope;
    int gr_row;
    uchar *bm_bits, *p;

    // locals used to speed PPC code
    fix test, l_dtl, l_dxl, l_dyl, l_dtr, l_dyr;
    int l_xl, l_xr, l_xr0;

    gr_row = grd_bm.row;
    bm_bits = bm->bits;
    l_xr0 = pi->xr0;
    l_x = pi->x;
    l_di = pi->di;
    l_i = pi->i;
    l_dyr = pi->dyr;
    l_dtr = pi->dtr;
    l_dyl = pi->dyl;
    l_dxl = pi->dxl;
    l_dtl = pi->dtl;
    l_scan_slope = pi->scan_slope;
    l_y_fix = pi->y_fix;
    l_v_shift = pi->v_shift;
    l_v_mask = pi->v_mask;
    l_u_mask = pi->u_mask;
    l_xl = pi->xl;
    l_xr = pi->xr;
    l_u = pi->u;
    l_v = pi->v;
    l_du = pi->du;
    l_dv = pi->dv;

    l_y_fix = l_x * l_scan_slope + fix_make(pi->yp, 0xffff);

    if (l_scan_slope < 0)
        gr_row = -gr_row;

    k = fix_div(fix_make(1, 0), pi->denom);
    l_u = pi->u0 + fm_safe(pi->unum, k);
    l_v = pi->v0 + fm_safe(pi->vnum, k);
    l_du = fm_safe(pi->dunum, k);
    l_dv = fm_safe(pi->dvnum, k);

    l_u += l_x * l_du;
    l_v += l_x * l_dv;

    y_cint = fix_int(l_y_fix);
    p = grd_bm.bits + l_x + y_cint * grd_bm.row;
    if (l_x < l_xl) {
        test = l_x * l_dyl - y_cint * l_dxl + pi->cl;
        for (; l_x < l_xl; l_x++) {
            if (test <= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                *p = ltab[(fix_light(l_i)) + k];
            }

            k = y_cint;
            y_cint = fix_int(l_y_fix += l_scan_slope);
            if (k != y_cint) {
                p += gr_row;
                test += l_dtl;
            } else
                test += l_dyl;

            p++;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    if (l_x < l_xr0) {
        per_span(l_xr0 - l_x, l_du, l_dv, &l_u, &l_v, &p, &l_y_fix, &y_cint, l_di, &l_i, l_u_mask, l_v_shift,
                 l_v_mask, l_scan_slope, bm_bits, gr_row, ltab, 0, SCAN_H);
        l_x = l_xr0;
    }

    if (l_x < l_xr) {
        test = l_x * l_dyr - y_cint * pi->dxr + pi->cr;
        p = grd_bm.bits + l_x + y_cint * grd_bm.row;
        for (; l_x < l_xr; l_x++) {
            if (test >= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                *p = ltab[(fix_light(l_i)) + k];
            }

            k = y_cint;
            y_cint = fix_int(l_y_fix += l_scan_slope);
            if (k != y_cint) {
                p += gr_row;
                test += l_dtr;
            } else
                test += l_dyr;

            p++;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    pi->y_fix = l_y_fix;
    pi->x = l_x;
    pi->u = l_u;
    pi->v = l_v;
    pi->du = l_du;
    pi->dv = l_dv;
    pi->di = l_di;
    pi->i = l_i;
}

// -- gri_opaque_lit_per_umap_vscan_scanline (Flat8/fl8lop.c) -------------------

static void opaque_lit_per_vscan_scanline(grs_per_info *pi, grs_bitmap *bm) {
    int k, x_cint;
    uchar *ltab = grd_screen->ltab;

    // locals used to speed PPC code
    fix l_dxr, l_x_fix, l_u, l_v, l_du, l_dv, l_scan_slope, l_dtl, l_dxl, l_dyl, l_dtr, l_dyr, l_i, l_di;
    int l_yl, l_yr0, l_yr, l_y, l_u_mask, l_v_mask, l_v_shift;
    int gr_row, temp_x;
    uchar *bm_bits;
    uchar *p;

    gr_row = grd_bm.row;
    bm_bits = bm->bits;
    l_di = pi->di;
    l_i = pi->i;
    l_dxr = pi->dxr;
    l_x_fix = pi->x_fix;
    l_y = pi->y;
    l_yr = pi->yr;
    l_yr0 = pi->yr0;
    l_yl = pi->yl;
    l_dyr = pi->dyr;
    l_dtr = pi->dtr;
    l_dyl = pi->dyl;
    l_dxl = pi->dxl;
    l_dtl = pi->dtl;
    l_scan_slope = pi->scan_slope;
    l_v_shift = pi->v_shift;
    l_v_mask = pi->v_mask;
    l_u_mask = pi->u_mask;
    l_u = pi->u;
    l_v = pi->v;
    l_du = pi->du;
    l_dv = pi->dv;

    l_x_fix = l_y * l_scan_slope + fix_make(pi->xp, 0xffff);

    k = fix_div(fix_make(1, 0), pi->denom);
    l_u = pi->u0 + fm_safe(pi->unum, k);
    l_v = pi->v0 + fm_safe(pi->vnum, k);
    l_du = fm_safe(pi->dunum, k);
    l_dv = fm_safe(pi->dvnum, k);
    l_u += l_y * l_du;
    l_v += l_y * l_dv;

    x_cint = fix_int(l_x_fix);
    p = grd_bm.bits + x_cint + l_y * gr_row;
    if (l_y < l_yl) {
        fix test = l_y * l_dxl - x_cint * l_dyl + pi->cl;
        for (; l_y < l_yl; l_y++) {
            if (test <= 0) {
                int k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                *p = ltab[(fix_light(l_i)) + k];
            }

            temp_x = x_cint;
            x_cint = fix_int(l_x_fix += l_scan_slope);
            if (temp_x != x_cint) {
                test += l_dtl;
                p -= temp_x - x_cint;
            } else {
                test += l_dxl;
                x_cint = fix_int(l_x_fix);
            }

            p += gr_row;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    if (l_y < l_yr0) {
        per_span(l_yr0 - l_y, l_du, l_dv, &l_u, &l_v, &p, &l_x_fix, &x_cint, l_di, &l_i, l_u_mask, l_v_shift,
                 l_v_mask, l_scan_slope, bm_bits, gr_row, ltab, 0, SCAN_V);
        l_y = l_yr0;
    }

    if (l_y < l_yr) {
        fix test = l_y * l_dxr - x_cint * l_dyr + pi->cr;
        p = grd_bm.bits + x_cint + l_y * gr_row;
        for (; l_y < l_yr; l_y++) {
            if (test >= 0) {
                int k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                *p = ltab[(fix_light(l_i)) + k];
            }

            temp_x = x_cint;
            x_cint = fix_int(l_x_fix += l_scan_slope);
            if (temp_x != x_cint) {
                test += l_dtr;
                p -= temp_x - x_cint;
            } else {
                test += l_dxr;
                x_cint = fix_int(l_x_fix);
            }
            p += gr_row;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    pi->x_fix = l_x_fix;
    pi->y = l_y;
    pi->u = l_u;
    pi->v = l_v;
    pi->du = l_du;
    pi->dv = l_dv;
    pi->di = l_di;
    pi->i = l_i;
}

// -- gri_trans_lit_per_umap_hscan_scanline (Flat8/fl8ltp.c) --------------------

static void trans_lit_per_hscan_scanline(grs_per_info *pi, grs_bitmap *bm) {
    int k, y_cint;
    uchar *ltab = grd_screen->ltab;

    // locals used to speed PPC code
    fix test;
    fix l_u, l_v, l_du, l_dv, l_y_fix, l_scan_slope, l_dtl, l_dxl, l_dyl, l_dtr, l_dyr, l_i, l_di;
    int l_x, l_xl, l_xr, l_xr0, l_u_mask, l_v_mask, l_v_shift;
    int gr_row, temp_y;
    uchar *bm_bits, *p;

    gr_row = grd_bm.row;
    bm_bits = bm->bits;
    l_di = pi->di;
    l_i = pi->i;
    l_dyr = pi->dyr;
    l_dtr = pi->dtr;
    l_dyl = pi->dyl;
    l_dxl = pi->dxl;
    l_dtl = pi->dtl;
    l_scan_slope = pi->scan_slope;
    l_y_fix = pi->y_fix;
    l_v_shift = pi->v_shift;
    l_v_mask = pi->v_mask;
    l_u_mask = pi->u_mask;
    l_xr0 = pi->xr0;
    l_x = pi->x;
    l_xl = pi->xl;
    l_xr = pi->xr;
    l_u = pi->u;
    l_v = pi->v;
    l_du = pi->du;
    l_dv = pi->dv;

    l_y_fix = l_x * l_scan_slope + fix_make(pi->yp, 0xffff);

    k = fix_div(fix_make(1, 0), pi->denom);
    l_u = pi->u0 + fm_safe(pi->unum, k);
    l_v = pi->v0 + fm_safe(pi->vnum, k);
    l_du = fm_safe(pi->dunum, k);
    l_dv = fm_safe(pi->dvnum, k);

    l_u += l_x * l_du;
    l_v += l_x * l_dv;

    y_cint = fix_int(l_y_fix);
    if (l_scan_slope < 0)
        gr_row = -gr_row;

    p = grd_bm.bits + l_x + y_cint * grd_bm.row;
    if (l_x < l_xl) {
        test = l_x * l_dyl - y_cint * l_dxl + pi->cl;
        for (; l_x < l_xl; l_x++) {
            if (test <= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                if (k)
                    *p = ltab[(fix_light(l_i)) + k];
            }

            temp_y = y_cint;
            y_cint = fix_int(l_y_fix += l_scan_slope);
            if (temp_y != y_cint) {
                p += gr_row;
                test += l_dtl;
            } else
                test += l_dyl;

            p++;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    if (l_x < l_xr0) {
        per_span(l_xr0 - l_x, l_du, l_dv, &l_u, &l_v, &p, &l_y_fix, &y_cint, l_di, &l_i, l_u_mask, l_v_shift,
                 l_v_mask, l_scan_slope, bm_bits, gr_row, ltab, 1, SCAN_H);
        l_x = l_xr0;
    }

    if (l_x < l_xr) {
        test = l_x * l_dyr - y_cint * pi->dxr + pi->cr;
        p = grd_bm.bits + l_x + y_cint * grd_bm.row;
        for (; l_x < l_xr; l_x++) {
            if (test >= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                if (k)
                    *p = ltab[(fix_light(l_i)) + k];
            }

            temp_y = y_cint;
            y_cint = fix_int(l_y_fix += l_scan_slope);
            if (temp_y != y_cint) {
                p += gr_row;
                test += l_dtr;
            } else
                test += l_dyr;

            p++;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    pi->y_fix = l_y_fix;
    pi->x = l_x;
    pi->u = l_u;
    pi->v = l_v;
    pi->du = l_du;
    pi->dv = l_dv;
    pi->di = l_di;
    pi->i = l_i;
}

// -- gri_trans_lit_per_umap_vscan_scanline (Flat8/fl8ltp.c) --------------------

static void trans_lit_per_vscan_scanline(grs_per_info *pi, grs_bitmap *bm) {
    int k, x_cint;
    uchar *ltab = grd_screen->ltab;

    // locals used to speed PPC code
    fix test;
    fix l_dxr, l_x_fix, l_u, l_v, l_du, l_dv, l_scan_slope, l_dtl, l_dxl, l_dyl, l_dtr, l_dyr, l_i, l_di;
    int l_yl, l_yr0, l_yr, l_y, l_u_mask, l_v_mask, l_v_shift;
    int gr_row, temp_x;
    uchar *bm_bits;
    uchar *p;

    gr_row = grd_bm.row;
    bm_bits = bm->bits;
    l_di = pi->di;
    l_i = pi->i;
    l_dxr = pi->dxr;
    l_x_fix = pi->x_fix;
    l_y = pi->y;
    l_yr = pi->yr;
    l_yr0 = pi->yr0;
    l_yl = pi->yl;
    l_dyr = pi->dyr;
    l_dtr = pi->dtr;
    l_dyl = pi->dyl;
    l_dxl = pi->dxl;
    l_dtl = pi->dtl;
    l_scan_slope = pi->scan_slope;
    l_v_shift = pi->v_shift;
    l_v_mask = pi->v_mask;
    l_u_mask = pi->u_mask;
    l_u = pi->u;
    l_v = pi->v;
    l_du = pi->du;
    l_dv = pi->dv;

    l_x_fix = l_y * l_scan_slope + fix_make(pi->xp, 0xffff);

    k = fix_div(fix_make(1, 0), pi->denom);
    l_u = pi->u0 + fm_safe(pi->unum, k);
    l_v = pi->v0 + fm_safe(pi->vnum, k);
    l_du = fm_safe(pi->dunum, k);
    l_dv = fm_safe(pi->dvnum, k);

    l_u += l_y * l_du;
    l_v += l_y * l_dv;

    x_cint = fix_int(l_x_fix);
    p = grd_bm.bits + x_cint + l_y * gr_row;
    if (l_y < l_yl) {
        test = l_y * l_dxl - x_cint * l_dyl + pi->cl;
        for (; l_y < l_yl; l_y++) {
            if (test <= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                if (k)
                    *p = ltab[(fix_light(l_i)) + k];
            }

            temp_x = x_cint;
            x_cint = fix_int(l_x_fix += l_scan_slope);
            if (temp_x != x_cint) {
                test += l_dtl;
                p -= (temp_x - x_cint);
            } else
                test += l_dxl;

            p += gr_row;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    if (l_y < l_yr0) {
        per_span(l_yr0 - l_y, l_du, l_dv, &l_u, &l_v, &p, &l_x_fix, &x_cint, l_di, &l_i, l_u_mask, l_v_shift,
                 l_v_mask, l_scan_slope, bm_bits, gr_row, ltab, 1, SCAN_V);
        l_y = l_yr0;
    }

    if (l_y < l_yr) {
        test = l_y * l_dxr - x_cint * l_dyr + pi->cr;
        p = grd_bm.bits + x_cint + l_y * gr_row;
        for (; l_y < l_yr; l_y++) {
            if (test >= 0) {
                k = (l_u >> 16) & l_u_mask;
                k += (l_v >> l_v_shift) & l_v_mask;
                k = bm_bits[k];
                if (k)
                    *p = ltab[(fix_light(l_i)) + k];
            }

            temp_x = x_cint;
            x_cint = fix_int(l_x_fix += l_scan_slope);
            if (temp_x != x_cint) {
                test += l_dtr;
                p -= (temp_x - x_cint);
            } else
                test += l_dxr;

            p += gr_row;
            l_u += l_du;
            l_v += l_dv;
            l_i += l_di;
        }
    }

    pi->x_fix = l_x_fix;
    pi->y = l_y;
    pi->u = l_u;
    pi->v = l_v;
    pi->du = l_du;
    pi->dv = l_dv;
    pi->di = l_di;
    pi->i = l_i;
}

// -- the init functions, wrapped ---------------------------------------------

#define WRAP_INIT(name, scanline)                                 \
    void __real_##name(grs_bitmap *bm, grs_per_setup *ps);        \
    void __wrap_##name(grs_bitmap *bm, grs_per_setup *ps) {       \
        __real_##name(bm, ps);                                    \
        if (!fast_texture_in_canvas(bm))                          \
            ps->scanline_func = (void (*)())(scanline);           \
    }

WRAP_INIT(gri_opaque_lit_per_umap_hscan_init, opaque_lit_per_hscan_scanline)
WRAP_INIT(gri_opaque_lit_per_umap_vscan_init, opaque_lit_per_vscan_scanline)
WRAP_INIT(gri_trans_lit_per_umap_hscan_init, trans_lit_per_hscan_scanline)
WRAP_INIT(gri_trans_lit_per_umap_vscan_init, trans_lit_per_vscan_scanline)
