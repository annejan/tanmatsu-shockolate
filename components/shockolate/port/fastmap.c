// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster lit wall and floor texture mappers, with exactly the same pixels
// and the same grs_tmap_loop_info results as the originals:
//
// - gri_lit_wall_umap_loop_1D() + HandleWallLitLoop1D_C()   (Flat8/fl8lw.c)
// - gri_lit_wall_umap_loop()                                 (Flat8/fl8lw.c)
// - gri_lit_floor_umap_loop()                                (Flat8/fl8lf.c)
//
// The loop functions are only reached through tli->loop_func, which their
// init functions set in the same object file, so --wrap cannot catch the
// loops themselves. The init functions are called through
// grd_tmap_init_table (Flat8/fl8ft.c, another object), so those are
// wrapped: they run the original init, then point loop_func here.
//
// Per pixel the originals compute the light row fix_light(i) =
// (i >> 8) & 0xff00, which only changes when i >> 16 changes. i is linear
// along a span and the shading table has 16 levels, so a span has at most
// a few light rows. The span is drawn as runs of constant i >> 16, and the
// length of each run is computed exactly (one 32-bit division per change
// of light level). The rest of the outer code is copied from the originals,
// with fix_mul() and fix_mul_asm_safe() inlined (the same arithmetic).

#include <stdint.h>

#include "cnvdat.h"
#include "fix.h"
#include "poly.h"
#include "scrmac.h"
#include "tmapint.h"
#include "fastguard.h"

// -- the fix helpers, as in Libraries/FIX/Source/fix.c ---------------------

static inline fix fm(fix a, fix b) { return (fix)(((int64_t)(a) * (int64_t)(b)) >> 16); }

static inline fix fm_safe(fix a, fix b) {
    int64_t intermediate = (int64_t)(a) * (int64_t)(b);
    int32_t d2           = (int32_t)intermediate;
    fix result           = (fix)(intermediate >> 16);
    if (result == -1 && d2 != -1) {
        return 0;
    }
    return result;
}

#define fm_safe_light(a, b) ((fm_safe(a, b) + 0x00FF) >> 8)

// -- one span --------------------------------------------------------------

enum { SPAN_1D, SPAN_2D };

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

// Draws n > 0 pixels at p, p + step, ... like the original LOG2 loops:
//   1D: k = (fix_fint(v) << wlog) & mask,                 texel bits[k]
//   2D: k = ((fix_fint(v) << wlog) + fix_fint(u)) & mask, texel bits[k]
//   pixel = ltab[texel + fix_light(i)]  (trans: not written when texel == 0)
// then u += du, v += dv, i += di. u, v and i are not needed afterwards.
//
// Within a light run the opaque pixels are software pipelined: the texels
// of the next four pixels are loaded before the four pixels in hand are
// looked up in the light table and stored. Each pixel is a chain of two
// loads and a store (texel, light table, canvas), and the profile shows
// the P4 stalling when a loaded byte is used a few instructions later;
// now about 15 instructions lie between a load and its use. The stores
// still go out in pixel order. Only the reads come earlier, which gives
// the same bytes when the canvas does not overlap the texture or the light
// table. The light table is a table of its own; a texture that overlaps the
// canvas keeps the original loop (fastguard.h).
static inline __attribute__((always_inline)) void lit_span(uchar *p, int32_t step, int n, const uchar *bits,
                                                           const uchar *ltab, uint32_t u, uint32_t du, uint32_t v,
                                                           uint32_t dv, fix i, fix di, uint32_t mask, uint32_t wlog,
                                                           const int trans, const int kind) {
    // 1D: (fix_fint(v) << wlog) & mask == (v >> (16 - wlog)) & mask & ~(2^wlog - 1)
    // bit for bit (both are bit j - wlog + 16 of v, sign-extended, for
    // j >= wlog, and 0 below), when wlog <= 16.
    const uint32_t s  = 16 - wlog;
    const uint32_t m1 = mask & ~((1u << wlog) - 1);

#define TEXEL()                                                                                         \
    (kind == SPAN_1D ? bits[(uint32_t)((int32_t)v >> s) & m1]                                           \
                     : bits[(((uint32_t)((int32_t)v >> 16) << wlog) + (uint32_t)((int32_t)u >> 16)) & mask])
#define ADVANCE() (u += du, v += dv)

    // The runs need every i + j*di (j < n) to fit 32 bits: true when the
    // last one does, as they lie between i and the last. Otherwise (the
    // original's 32-bit adds wrap), for very short spans, and when the
    // light changes faster than every 8 pixels or so: per pixel. So does a
    // zero step (no canvas has one), as the pipelined loop below stops on
    // the pointer.
    int32_t prod, last;
    if (n < 4 || step == 0 || (uint32_t)di + 8192u > 16384u || __builtin_mul_overflow(n - 1, di, &prod) ||
        __builtin_add_overflow(i, prod, &last) || (kind == SPAN_1D && wlog > 16)) {
        uint32_t ii = (uint32_t)i;
        do {
            uint32_t k;
            if (kind == SPAN_1D) {
                k = (((uint32_t)((int32_t)v >> 16)) << wlog) & mask;
            } else {
                k = (((uint32_t)((int32_t)v >> 16) << wlog) + (uint32_t)((int32_t)u >> 16)) & mask;
            }
            uint32_t t = bits[k];
            if (!trans || t != 0) {
                *p = ltab[t + (((int32_t)ii >> 8) & 0xff00)];
            }
            p += step;
            u += du;
            v += dv;
            ii += (uint32_t)di;
        } while (--n > 0);
        return;
    }

    const fix last_level = last >> 16;
    for (;;) {
        const int run     = ((i >> 16) == last_level) ? n : light_run(i, di, n);
        const uchar *lrow = ltab + ((i >> 8) & 0xff00);
        int m             = run;
        n -= run;
        if (trans) {
            // Both texels first, then the (rarely taken) stores in order.
            for (; m >= 2; m -= 2) {
                uint32_t t0 = TEXEL();
                ADVANCE();
                uint32_t t1 = TEXEL();
                ADVANCE();
                if (t0 != 0) {
                    p[0] = lrow[t0];
                }
                if (t1 != 0) {
                    p[step] = lrow[t1];
                }
                p += 2 * step;
            }
            if (m) {
                uint32_t t = TEXEL();
                ADVANCE();
                if (t != 0) {
                    *p = lrow[t];
                }
                p += step;
            }
        } else {
            if (m >= 8) {
                // t0..t3: texels of the next four pixels, not yet stored.
                uint32_t t0 = TEXEL();
                ADVANCE();
                uint32_t t1 = TEXEL();
                ADVANCE();
                uint32_t t2 = TEXEL();
                ADVANCE();
                uint32_t t3 = TEXEL();
                ADVANCE();
                // step > 0 here, so p reaches end after exactly
                // (m - 4) / 4 groups of four.
                const uchar *const end = p + (uint32_t)((m - 4) >> 2) * 4u * (uint32_t)step;
                m                      = (m - 4) & 3;
                do {
                    uint32_t c0 = lrow[t0];
                    uint32_t c1 = lrow[t1];
                    uint32_t c2 = lrow[t2];
                    uint32_t c3 = lrow[t3];
                    t0          = TEXEL();
                    ADVANCE();
                    t1 = TEXEL();
                    ADVANCE();
                    t2 = TEXEL();
                    ADVANCE();
                    t3 = TEXEL();
                    ADVANCE();
                    p[0]        = c0;
                    p[step]     = c1;
                    p[2 * step] = c2;
                    p[3 * step] = c3;
                    p += 4 * step;
                } while (p != end);
                uint32_t c0 = lrow[t0];
                uint32_t c1 = lrow[t1];
                uint32_t c2 = lrow[t2];
                uint32_t c3 = lrow[t3];
                p[0]        = c0;
                p[step]     = c1;
                p[2 * step] = c2;
                p[3 * step] = c3;
                p += 4 * step;
            }
            for (; m > 0; m--) {
                *p = lrow[TEXEL()];
                ADVANCE();
                p += step;
            }
        }
        if (n == 0) {
            return;
        }
        i += run * di;  // between the first i and last: no overflow
    }
#undef TEXEL
#undef ADVANCE
}

// -- gri_lit_wall_umap_loop_1D + HandleWallLitLoop1D_C (Flat8/fl8lw.c) -----

static int lit_wall1d_loop(grs_tmap_loop_info *tli) {
    fix u, v, i, dv, di, dy, d, inv_dy;
    fix lefty, righty;
    int32_t k, y;

    inv_dy = fix_div(fix_make(1, 0), tli->w);
    u      = fm_safe(tli->left.u, inv_dy);
    v      = fm_safe(tli->left.v, inv_dy);
    dv     = fm_safe(tli->right.v, inv_dy) - v;
    i      = fm_safe(tli->left.i, inv_dy);
    di     = fm_safe(tli->right.i, inv_dy) - i;
    if (di >= -256 && di <= 256)
        i += 512;

    dy = tli->right.y - tli->left.y;

    const uint32_t t_mask = tli->mask;
    const uint32_t t_wlog = tli->bm.wlog;
    const uchar *g_ltab   = grd_screen->ltab;
    const uchar *o_bits   = tli->bm.bits;
    const int32_t gr_row  = grd_bm.row;

    lefty  = tli->left.y;
    righty = tli->right.y;
    do {
        if ((d = fix_ceil(righty) - fix_ceil(lefty)) > 0) {
            d = fix_ceil(lefty) - lefty;

            inv_dy = fix_div(fix_make(1, 0) << 8, dy);
            dv     = fm_safe(dv, inv_dy >> 8);
            di     = fm_safe_light(di, inv_dy);

            v += fm(dv, d);
            i += fm(di, d);

            if (di >= -256 && di <= 256)
                i += 256;

            y = fix_cint(righty) - fix_cint(lefty);
            if (y > 0) {
                uchar *p_dest = grd_bm.bits + (gr_row * fix_cint(lefty)) + tli->x;
                lit_span(p_dest, gr_row, y, o_bits + fix_fint(u), g_ltab, 0, 0, (uint32_t)v, (uint32_t)dv, i, di,
                         t_mask, t_wlog, 0, SPAN_1D);
            }
        } else if (d < 0)
            return TRUE; // punt this tmap

        tli->w += tli->dw;

        // figure out new left u & v & i
        k = tli->left.u + tli->left.du;
        y = tli->left.v + tli->left.dv;
        tli->left.i += tli->left.di;

        inv_dy = fix_div(fix_make(1, 0), tli->w);
        u      = fm_safe(k, inv_dy);
        v      = fm_safe(y, inv_dy);
        i      = fm_safe(tli->left.i, inv_dy);

        tli->left.u = k;
        tli->left.v = y;

        // figure out new right u & v & i
        k = tli->right.u + tli->right.du;
        y = tli->right.v + tli->right.dv;
        tli->right.i += tli->right.di;

        dv = fm_safe(y, inv_dy) - v;
        di = fm_safe(tli->right.i, inv_dy) - i;
        if (di >= -256 && di <= 256)
            i += 1024;

        tli->right.u = k;
        tli->right.v = y;

        lefty += tli->left.dy;
        righty += tli->right.dy;
        dy = righty - lefty;
        tli->x++;
    } while (--(tli->n) > 0);

    tli->left.y  = lefty;
    tli->right.y = righty;

    return FALSE; // tmap OK
}

// -- gri_lit_wall_umap_loop (Flat8/fl8lw.c) --------------------------------

static int lit_wall_loop(grs_tmap_loop_info *tli) {
    fix u, v, i, du, dv, di, dy, d;
    int k, y;
    fix inv_dy;

    inv_dy = fix_div(fix_make(1, 0), tli->w);
    u      = fm_safe(tli->left.u, inv_dy);
    du     = fm_safe(tli->right.u, inv_dy) - u;
    v      = fm_safe(tli->left.v, inv_dy);
    dv     = fm_safe(tli->right.v, inv_dy) - v;
    i      = fm_safe(tli->left.i, inv_dy);
    di     = fm_safe(tli->right.i, inv_dy) - i;
    if (di >= -256 && di <= 256)
        i += 1024;

    dy = tli->right.y - tli->left.y;

    const uint32_t t_mask = tli->mask;
    const uint32_t t_wlog = tli->bm.wlog;
    uchar *g_ltab         = grd_screen->ltab;
    int32_t *t_vtab       = tli->vtab;
    uchar *t_bits         = tli->bm.bits;
    const int32_t gr_row  = grd_bm.row;

    do {
        if ((d = fix_ceil(tli->right.y) - fix_ceil(tli->left.y)) > 0) {
            d = fix_ceil(tli->left.y) - tli->left.y;

            inv_dy = fix_div(fix_make(1, 0) << 8, dy);
            di     = fm_safe_light(di, inv_dy);
            inv_dy >>= 8;
            du = fm_safe(du, inv_dy);
            dv = fm_safe(dv, inv_dy);
            u += fm(du, d);
            v += fm(dv, d);
            i += fm(di, d);

            y             = fix_cint(tli->right.y) - fix_cint(tli->left.y);
            uchar *p_dest = grd_bm.bits + (gr_row * fix_cint(tli->left.y)) + tli->x;

            switch (tli->bm.hlog) {
            case GRL_OPAQUE:
                for (; y > 0; y--) {
                    k       = t_vtab[fix_fint(v)] + fix_fint(u);
                    *p_dest = g_ltab[t_bits[k] + fix_light(i)];
                    p_dest += gr_row;
                    u += du;
                    v += dv;
                    i += di;
                }
                break;
            case GRL_TRANS:
                for (; y > 0; y--) {
                    k = t_vtab[fix_fint(v)] + fix_fint(u);
                    k = t_bits[k];
                    if (k != 0)
                        *p_dest = g_ltab[k + fix_light(i)];
                    p_dest += gr_row;
                    u += du;
                    v += dv;
                    i += di;
                }
                break;
            case GRL_OPAQUE | GRL_LOG2:
                if (y > 0)
                    lit_span(p_dest, gr_row, y, t_bits, g_ltab, (uint32_t)u, (uint32_t)du, (uint32_t)v,
                             (uint32_t)dv, i, di, t_mask, t_wlog, 0, SPAN_2D);
                break;
            case GRL_TRANS | GRL_LOG2:
                if (y > 0)
                    lit_span(p_dest, gr_row, y, t_bits, g_ltab, (uint32_t)u, (uint32_t)du, (uint32_t)v,
                             (uint32_t)dv, i, di, t_mask, t_wlog, 1, SPAN_2D);
                break;
            }
        } else if (d < 0)
            return TRUE; /* punt this tmap */

        tli->w += tli->dw;

        // figure out new left u & v & i
        k = tli->left.u + tli->left.du;
        y = tli->left.v + tli->left.dv;
        tli->left.i += tli->left.di;

        inv_dy = fix_div(fix_make(1, 0), tli->w);
        u      = fm_safe(k, inv_dy);
        v      = fm_safe(y, inv_dy);
        i      = fm_safe(tli->left.i, inv_dy);
        if (di >= -256 && di <= 256)
            i += 1024;

        tli->left.u = k;
        tli->left.v = y;

        // figure out new right u & v & i
        k = tli->right.u + tli->right.du;
        y = tli->right.v + tli->right.dv;
        tli->right.i += tli->right.di;

        du = fm_safe(k, inv_dy) - u;
        dv = fm_safe(y, inv_dy) - v;
        di = fm_safe(tli->right.i, inv_dy) - i;
        tli->right.u = k;
        tli->right.v = y;

        tli->left.y += tli->left.dy;
        tli->right.y += tli->right.dy;
        dy = tli->right.y - tli->left.y;
        tli->x++;
    } while (--(tli->n) > 0);

    return FALSE; /* tmap OK */
}

// -- gri_lit_floor_umap_loop (Flat8/fl8lf.c) -------------------------------

static int lit_floor_loop(grs_tmap_loop_info *tli) {
    fix inv = fix_div(fix_make(1, 0), tli->w);
    fix u   = fm_safe(tli->left.u, inv);
    fix du  = fm_safe(tli->right.u, inv) - u;
    fix v   = fm_safe(tli->left.v, inv);
    fix dv  = fm_safe(tli->right.v, inv) - v;
    fix i   = fm_safe(tli->left.i, inv);
    fix di  = fm_safe(tli->right.i, inv) - i;

    const uint32_t t_mask = tli->mask;
    const uint32_t t_wlog = tli->bm.wlog;
    uchar *g_ltab         = grd_screen->ltab;
    int32_t *t_vtab       = tli->vtab;
    uchar *t_bits         = tli->bm.bits;

    do {
        fix dx = tli->right.x - tli->left.x;
        if (dx > 0) {
            inv = fix_div(fix_make(1, 0) << 8, dx);
            di  = fm_safe_light(di, inv);
            inv >>= 8;
            du = fm_safe(du, inv);
            dv = fm_safe(dv, inv);

            fix d = fix_ceil(tli->left.x) - tli->left.x;
            u += fm(du, d);
            v += fm(dv, d);
            i += fm(di, d);

            uchar *p_dest = grd_bm.bits + (grd_bm.row * tli->y) + fix_cint(tli->left.x);

            int x = fix_cint(tli->right.x) - fix_cint(tli->left.x);

            switch (tli->bm.hlog) {
            case GRL_OPAQUE:
                // As the original: u, v and i do not advance here.
                for (; x > 0; x--) {
                    int k        = t_vtab[fix_fint(v)] + fix_fint(u);
                    *(p_dest++) = g_ltab[t_bits[k] + fix_light(i)];
                }
                break;
            case GRL_TRANS:
                for (; x > 0; x--) {
                    int k = t_vtab[fix_fint(v)] + fix_fint(u);
                    k     = t_bits[k];
                    if (k != 0)
                        *p_dest = g_ltab[k + fix_light(i)];
                    p_dest++;
                    u += du;
                    v += dv;
                    i += di;
                }
                break;
            case GRL_OPAQUE | GRL_LOG2:
                if (x > 0)
                    lit_span(p_dest, 1, x, t_bits, g_ltab, (uint32_t)u, (uint32_t)du, (uint32_t)v, (uint32_t)dv, i,
                             di, t_mask, t_wlog, 0, SPAN_2D);
                break;
            case GRL_TRANS | GRL_LOG2:
                if (x > 0)
                    lit_span(p_dest, 1, x, t_bits, g_ltab, (uint32_t)u, (uint32_t)du, (uint32_t)v, (uint32_t)dv, i,
                             di, t_mask, t_wlog, 1, SPAN_2D);
                break;
            }
        }

        tli->w += tli->dw;

        inv = fix_div(fix_make(1, 0), tli->w);
        u   = fm_safe((tli->left.u += tli->left.du), inv);
        tli->right.u += tli->right.du;
        du = fm_safe(tli->right.u, inv) - u;
        v  = fm_safe((tli->left.v += tli->left.dv), inv);
        tli->right.v += tli->right.dv;
        dv = fm_safe(tli->right.v, inv) - v;
        i  = fm_safe((tli->left.i += tli->left.di), inv);
        tli->right.i += tli->right.di;
        di = fm_safe(tli->right.i, inv) - i;

        tli->left.x += tli->left.dx;
        tli->right.x += tli->right.dx;

        tli->y++;

    } while (--(tli->n) > 0);

    return FALSE; // tmap OK
}

// -- the init functions, wrapped ---------------------------------------------

#define WRAP_INIT(name, loop)                                \
    void __real_##name(grs_tmap_loop_info *tli);             \
    void __wrap_##name(grs_tmap_loop_info *tli) {            \
        __real_##name(tli);                                  \
        if (!fast_texture_in_canvas(&tli->bm))               \
            tli->loop_func = (void (*)())(loop);             \
    }

WRAP_INIT(gri_opaque_lit_wall1d_umap_init, lit_wall1d_loop)
WRAP_INIT(gri_opaque_lit_wall_umap_init, lit_wall_loop)
WRAP_INIT(gri_trans_lit_wall_umap_init, lit_wall_loop)
WRAP_INIT(gri_opaque_lit_floor_umap_init, lit_floor_loop)
WRAP_INIT(gri_trans_lit_floor_umap_init, lit_floor_loop)
