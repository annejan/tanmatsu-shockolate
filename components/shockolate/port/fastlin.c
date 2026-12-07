// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster lit linear texture mappers, with exactly the same pixels, the same
// grs_tmap_loop_info results, return values and gOVResult as the originals
// in Flat8/fl8ll.c:
//
// - Handle_Lit_Lin_Loop_C()    (opaque, power of two texture)
// - Handle_TLit_Lin_Loop2_C()  (transparent, power of two texture)
//
// Both are called only from gri_lit_lin_umap_loop() in the same object,
// which is reached only through tli->loop_func, set by
// gri_opaque_lit_lin_umap_init() and gri_trans_lit_lin_umap_init(). Those
// are called through grd_tmap_init_table (Flat8/fl8ft.c, another object),
// so they are wrapped: they run the original init, then point loop_func
// here. lit_lin_loop() does what gri_lit_lin_umap_loop() does before its
// two "optimized cases"; all other cases (vtab textures) go to the
// original gri_lit_lin_umap_loop() unchanged.
//
// Per pixel the originals compute
//   k     = ((fix_fint(v) << wlog) + fix_fint(u)) & mask
//   pixel = ltab[bits[k] + fix_light(i)]
// Two changes, both exact:
//
// 1. Light runs (as port/fastmap.c): fix_light(i) only changes when
//    i >> 16 changes, so each span is drawn as runs of one light row, with
//    exact run lengths.
//
// 2. Packed texel index. mask = 2^K - 1 (set so by the init functions;
//    anything else takes the original formula). With h = K - wlog,
//    K <= 16 and wlog <= K, keep u'' = u << (16 - K) and
//    v'' = v << (16 - h) (mod 2^32, so they step by du'', dv'' exactly
//    like u and v). Then
//      (v'' & (0xFFFF0000 << (16 - h)))  == ((V << wlog) mod 2^K) << (32 - K)
//      u''                               == (U << (32 - K)) + r,
//                                           r = frac(u) << (16 - K) < 2^(32 - K)
//    with V = fix_fint(v), U = fix_fint(u), so the top K bits of their
//    32-bit sum are ((V << wlog) + U) mod 2^K == k, and r never carries
//    into them:
//      k == ((v'' & M1) + u'') >> (32 - K)
//    That is 3 operations instead of 5 (srai, srai, sll, add, and).
//
// The outer loops are copied statement for statement from the originals,
// with fix_mul() and fix_mul_asm_safe() inlined (the same arithmetic).

#include <stdint.h>

#include "cnvdat.h"
#include "fix.h"
#include "poly.h"
#include "scrmac.h"
#include "tmapint.h"
#include "fastguard.h"

int gri_lit_lin_umap_loop(grs_tmap_loop_info *tli);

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

// -- the packed texel index --------------------------------------------------

typedef struct {
    uint32_t m1;  // keeps the integer bits of v''
    uint32_t ks;  // 32 - K
    uint32_t shu; // u'' = u << shu
    uint32_t shv; // v'' = v << shv
    int ok;
} uv_fmt;

static inline uv_fmt uv_setup(uint32_t mask, uint32_t wlog) {
    uv_fmt f = {0, 0, 0, 0, 0};
    if (mask == 0 || mask > 0xFFFFu || (mask & (mask + 1)) != 0) {
        return f;
    }
    uint32_t K = (uint32_t)__builtin_ctz(mask + 1);  // 1..16
    if (wlog > K) {
        return f;
    }
    uint32_t h = K - wlog;  // 0..16
    f.m1       = 0xFFFF0000u << (16 - h);
    f.ks       = 32 - K;
    f.shu      = 16 - K;
    f.shv      = 16 - h;
    f.ok       = 1;
    return f;
}

// -- one span --------------------------------------------------------------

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

// Draws n > 0 pixels at p, p + 1, ... like the original LOG2 loops, with
// the packed index (fmt.ok). u, v and i are not needed afterwards.
static inline __attribute__((always_inline)) void lin_span_fast(uchar *p, int n, const uchar *bits,
                                                                const uchar *ltab, uint32_t u, uint32_t du,
                                                                uint32_t v, uint32_t dv, fix i, fix di,
                                                                const uv_fmt fmt, const int trans) {
    const uint32_t m1 = fmt.m1, ks = fmt.ks;
    uint32_t uu  = u << fmt.shu;
    uint32_t duu = du << fmt.shu;
    uint32_t vv  = v << fmt.shv;
    uint32_t dvv = dv << fmt.shv;

#define TEXEL() bits[((vv & m1) + uu) >> ks]

    // The runs need every i + j*di (j < n) to fit 32 bits: true when the
    // last one does, as they lie between i and the last. Otherwise (the
    // original's 32-bit adds wrap), for very short spans, and when the
    // light changes faster than every 8 pixels or so: per pixel.
    int32_t prod, last;
    if (n < 4 || (uint32_t)di + 8192u > 16384u || __builtin_mul_overflow(n - 1, di, &prod) ||
        __builtin_add_overflow(i, prod, &last)) {
        uint32_t ii = (uint32_t)i;
        do {
            uint32_t t = TEXEL();
            if (!trans || t != 0) {
                *p = ltab[t + (((int32_t)ii >> 8) & 0xff00)];
            }
            p++;
            uu += duu;
            vv += dvv;
            ii += (uint32_t)di;
        } while (--n > 0);
        return;
    }

    const fix last_level = last >> 16;
    for (;;) {
        const int run     = ((i >> 16) == last_level) ? n : light_run(i, di, n);
        const uchar *lrow = ltab + ((i >> 8) & 0xff00);
        uchar *pe         = p + run;
        n -= run;
        if (trans) {
            do {
                uint32_t t = TEXEL();
                if (t != 0) {
                    *p = lrow[t];
                }
                p++;
                uu += duu;
                vv += dvv;
            } while (p != pe);
        } else {
            if (run & 1) {
                *p++ = lrow[TEXEL()];
                uu += duu;
                vv += dvv;
            }
            while (p != pe) {
                uint32_t t0 = TEXEL();
                uu += duu;
                vv += dvv;
                uint32_t t1 = TEXEL();
                uu += duu;
                vv += dvv;
                p[0] = lrow[t0];
                p[1] = lrow[t1];
                p += 2;
            }
        }
        if (n == 0) {
            return;
        }
        i += run * di;  // between the first i and last: no overflow
    }
#undef TEXEL
}

// The original inner loops, for masks the packed index cannot do.
static inline __attribute__((always_inline)) void lin_span_orig(uchar *p_dest, int x, const uchar *t_bits,
                                                                const uchar *g_ltab, fix u, fix du, fix v,
                                                                fix dv, fix i, fix di, uchar t_wlog,
                                                                ulong t_mask, const int trans) {
    uint32_t uu = (uint32_t)u, vv = (uint32_t)v, ii = (uint32_t)i;
    for (; x > 0; x--) {
        // ((fix_fint(v) << t_wlog) + fix_fint(u)) & t_mask, in unsigned
        // arithmetic: the same bits, without signed overflow.
        uint32_t s = ((uint32_t)fix_fint((fix)vv) << t_wlog) + (uint32_t)fix_fint((fix)uu);
        int k;
        if (trans) {
            k = s & t_mask;  // an int index, as the original
            k = t_bits[k];
        } else {
            k = t_bits[s & t_mask];  // an unsigned index, as the original
        }
        if (!trans || k != 0) {
            *p_dest = g_ltab[k + fix_light((fix)ii)];
        }
        p_dest++;
        uu += (uint32_t)du;
        vv += (uint32_t)dv;
        ii += (uint32_t)di;
    }
}

static inline __attribute__((always_inline)) void lin_span(uchar *p, int x, const uchar *bits, const uchar *ltab,
                                                           fix u, fix du, fix v, fix dv, fix i, fix di,
                                                           uchar t_wlog, ulong t_mask, const uv_fmt fmt,
                                                           const int trans) {
    if (fmt.ok) {
        lin_span_fast(p, x, bits, ltab, (uint32_t)u, (uint32_t)du, (uint32_t)v, (uint32_t)dv, i, di, fmt, trans);
    } else {
        lin_span_orig(p, x, bits, ltab, u, du, v, dv, i, di, t_wlog, t_mask, trans);
    }
}

// -- Handle_Lit_Lin_Loop_C (Flat8/fl8ll.c) ---------------------------------

static int lit_lin_opaque(fix u, fix v, fix du, fix dv, fix dx, grs_tmap_loop_info *tli, uchar *start_pdest,
                          uchar *t_bits, long gr_row, fix i, fix di, uchar *g_ltab, uchar t_wlog, ulong t_mask) {
    int x, t_xl, t_xr;
    uchar *p_dest;
    const uv_fmt fmt = uv_setup((uint32_t)t_mask, t_wlog);

    tli->y += tli->n;

    do {
        if ((x = fix_ceil(tli->right.x) - fix_ceil(tli->left.x)) > 0) {
            x  = fix_div(fix_make(1, 0) << 8, dx);
            di = fm_safe_light(di, x);
            x >>= 8;
            du = fm_safe(du, x);
            dv = fm_safe(dv, x);

            x = fix_ceil(tli->left.x) - tli->left.x;
            u += fm(du, x);
            v += fm(dv, x);
            i += fm(di, x);

            // copy out tli-> stuff into locals
            t_xl   = fix_cint(tli->left.x);
            t_xr   = fix_cint(tli->right.x);
            p_dest = start_pdest + t_xl;
            x      = t_xr - t_xl;

            if (x > 0)
                lin_span(p_dest, x, t_bits, g_ltab, u, du, v, dv, i, di, t_wlog, t_mask, fmt, 0);
        } else if (x < 0)
            return TRUE; // punt this tmap

        u = (tli->left.u += tli->left.du);
        tli->right.u += tli->right.du;
        du = tli->right.u - u;
        v  = (tli->left.v += tli->left.dv);
        tli->right.v += tli->right.dv;
        dv = tli->right.v - v;
        i  = (tli->left.i += tli->left.di);
        tli->right.i += tli->right.di;
        di = tli->right.i - i;
        tli->left.x += tli->left.dx;
        tli->right.x += tli->right.dx;
        dx = tli->right.x - tli->left.x;
        start_pdest += gr_row;
    } while (--(tli->n) > 0);
    return FALSE; // tmap OK
}

// -- Handle_TLit_Lin_Loop2_C (Flat8/fl8ll.c) -------------------------------

static int lit_lin_trans(fix u, fix v, fix du, fix dv, fix dx, grs_tmap_loop_info *tli, uchar *start_pdest,
                         uchar *t_bits, long gr_row, fix i, fix di, uchar *g_ltab, uchar t_wlog, ulong t_mask) {
    int x, k;
    uchar *p_dest;
    int t_xl, t_xr;
    int lx, rx;
    const uv_fmt fmt = uv_setup((uint32_t)t_mask, t_wlog);

    lx = tli->left.x;
    rx = tli->right.x;

    tli->y += tli->n;
    do {
        if ((x = fix_ceil(rx) - fix_ceil(lx)) > 0) {
            x = fix_ceil(lx) - lx;

            k  = fix_div(fix_make(1, 0) << 8, dx);
            di = fm_safe_light(di, k);
            k >>= 8;
            du = fm_safe(du, k);
            dv = fm_safe(dv, k);

            u += fm(du, x);
            v += fm(dv, x);
            i += fm(di, x);

            // copy out tli-> stuff into locals
            t_xl   = fix_cint(lx);
            t_xr   = fix_cint(rx);
            p_dest = start_pdest + t_xl;
            x      = t_xr - t_xl;

            if (x > 0)
                lin_span(p_dest, x, t_bits, g_ltab, u, du, v, dv, i, di, t_wlog, t_mask, fmt, 1);
        } else if (x < 0)
            return TRUE; // punt this tmap

        u = (tli->left.u += tli->left.du);
        tli->right.u += tli->right.du;
        du = tli->right.u - u;
        v  = (tli->left.v += tli->left.dv);
        tli->right.v += tli->right.dv;
        dv = tli->right.v - v;
        i  = (tli->left.i += tli->left.di);
        tli->right.i += tli->right.di;
        di = tli->right.i - i;
        lx += tli->left.dx;
        rx += tli->right.dx;
        dx = rx - lx;
        start_pdest += gr_row;
    } while (--(tli->n) > 0);

    tli->left.x  = lx;
    tli->right.x = rx;

    return FALSE; // tmap OK
}

// -- gri_lit_lin_umap_loop (Flat8/fl8ll.c), up to its optimized cases -------

static int lit_lin_loop(grs_tmap_loop_info *tli) {
    if (tli->bm.hlog != (GRL_OPAQUE | GRL_LOG2) && tli->bm.hlog != (GRL_TRANS | GRL_LOG2))
        return gri_lit_lin_umap_loop(tli);

    fix u, v, i, du, dv, di, dx;
    uchar t_wlog;
    ulong t_mask;
    uchar *t_bits;
    uchar *g_ltab;
    long gr_row;
    uchar *start_pdest;

    u  = tli->left.u;
    du = tli->right.u - u;
    v  = tli->left.v;
    dv = tli->right.v - v;
    i  = tli->left.i;
    di = tli->right.i - i;
    dx = tli->right.x - tli->left.x;

    t_mask = tli->mask;
    t_wlog = tli->bm.wlog;
    g_ltab = grd_screen->ltab;

    t_bits      = tli->bm.bits;
    gr_row      = grd_bm.row;
    start_pdest = grd_bm.bits + (gr_row * (tli->y));

    if (tli->bm.hlog == (GRL_OPAQUE | GRL_LOG2))
        return lit_lin_opaque(u, v, du, dv, dx, tli, start_pdest, t_bits, gr_row, i, di, g_ltab, t_wlog, t_mask);
    return lit_lin_trans(u, v, du, dv, dx, tli, start_pdest, t_bits, gr_row, i, di, g_ltab, t_wlog, t_mask);
}

// -- the init functions, wrapped ---------------------------------------------

#define WRAP_INIT(name, loop)                                \
    void __real_##name(grs_tmap_loop_info *tli);             \
    void __wrap_##name(grs_tmap_loop_info *tli) {            \
        __real_##name(tli);                                  \
        if (!fast_texture_in_canvas(&tli->bm))               \
            tli->loop_func = (void (*)())(loop);             \
    }

WRAP_INIT(gri_opaque_lit_lin_umap_init, lit_lin_loop)
WRAP_INIT(gri_trans_lit_lin_umap_init, lit_lin_loop)
