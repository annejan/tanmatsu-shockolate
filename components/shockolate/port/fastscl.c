// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster bitmap scaler, with exactly the same pixels, the same
// grs_tmap_loop_info results and return values as the original
// gri_scale_umap_loop_PPC() (Flat8/fl8s.c). It draws the scaled bitmaps:
// the HUD, the MFD art and the icons, which the game draws at 320x200
// coordinates and gr2ss.c scales to the 640x480 screen.
//
// The loop is only reached through tli->loop_func, which the five scaler
// init functions set in the same object, so --wrap cannot catch the loop
// itself. The init functions are called through grd_tmap_init_table
// (Flat8/fl8ft.c, another object), so those are wrapped: they run the
// original init, then point loop_func here.
//
// Per pixel the original computes texel s[fix_fint(u)], then u += du. A
// row is n = xr - xl pixels from u = ul, the same for every row. Three
// changes, all exact:
//
// 1. Twice as wide (du == 0x8000): that is what SCONV_X() makes of a
//    320-pixel wide picture at 640x480. With ul = A * 2^16 + h * 2^15 + r,
//    h in {0, 1} and 0 <= r < 2^15, and no 32-bit wrap of u over the row,
//      fix_fint(ul + j * 2^15) == A + (h + j) / 2
//    (r never carries into the integer part), so the row is texels A,
//    A + 1, ... drawn twice each, the first one once when h == 1: one
//    texel load per two pixels instead of one per pixel.
//
// 2. Same width (du == 0x10000), opaque: fix_fint(ul + j * 2^16) == A + j,
//    so the row is a memcpy() of n texels.
//
// 3. Any other du: four texels are loaded before the four pixels are
//    stored. The original must store each pixel before loading the next
//    texel (a uchar store may change any byte), which leaves no time for
//    the load. clut and solid are read once per row instead of once per
//    pixel.
//
// Loading before storing, and reading clut once per row, are only exact if
// a row's stores do not change the texels or clut entries that row reads.
// That is checked for every row: the texels a row reads lie between
// s[fix_fint(ul)] and s[fix_fint(u_last)] when u does not wrap, and the
// clut has 256 entries. A row that fails the check (none does in the game:
// the scaler draws from a resource or an off-screen bitmap onto a canvas),
// or whose u wraps, is drawn by a copy of the original loop. The
// grs_tmap_loop_info is h_umap()'s local and grd_canvas is not a pixel
// buffer, so the pixels never overlap those.

#include <stdint.h>
#include <string.h>

#include "cnvdat.h"
#include "fix.h"
#include "poly.h"
#include "tmapint.h"

// -- fix_mul, as in Libraries/FIX/Source/fix.c -----------------------------

static inline fix fm(fix a, fix b) { return (fix)(((int64_t)(a) * (int64_t)(b)) >> 16); }

// -- the original row loop -------------------------------------------------

// The switch of gri_scale_umap_loop_PPC(), statement for statement, with
// u in unsigned arithmetic (the same bits as the original's wrapping adds).
static void row_orig(grs_tmap_loop_info *tli, uchar *p_src, uchar *p_dest, fix xl, fix xr, fix ul, fix du) {
    uint32_t u;
    fix x;
    uchar k;

#define FINT(u) ((int32_t)(u) >> 16)
    switch (tli->bm.hlog) {
    case GRL_OPAQUE:
        for (x = xl, u = ul; x < xr; x++) {
            *(p_dest++) = p_src[FINT(u)];
            u += du;
        }
        break;
    case GRL_TRANS:
        for (x = xl, u = ul; x < xr; x++) {
            k = p_src[FINT(u)];
            if (k != 0)
                *p_dest = k;
            u += du;
            p_dest++;
        }
        break;
    case GRL_OPAQUE | GRL_CLUT:
        for (x = xl, u = ul; x < xr; x++) {
            *(p_dest++) = tli->clut[p_src[FINT(u)]];
            u += du;
        }
        break;
    case GRL_TRANS | GRL_CLUT:
        for (x = xl, u = ul; x < xr; x++) {
            k = p_src[FINT(u)];
            if (k != 0)
                *p_dest = tli->clut[k];
            u += du;
            p_dest++;
        }
        break;
    case GRL_TRANS | GRL_SOLID:
        for (x = xl, u = ul; x < xr; x++) {
            k = p_src[FINT(u)];
            if (k != 0)
                *p_dest = tli->solid;
            u += du;
            p_dest++;
        }
        break;
    }
}

// -- the fast rows ---------------------------------------------------------

enum { M_OPAQUE, M_CLUT, M_TRANS, M_TRANS_CLUT, M_TRANS_SOLID };

// The pixel for texel k, and whether texel 0 is left out.
#define OUT(k) ((mode == M_CLUT || mode == M_TRANS_CLUT) ? clut[k] : (mode == M_TRANS_SOLID) ? solid : (uchar)(k))
#define TRANS  (mode >= M_TRANS)

// du == 0x8000: q points at texel A, h is the half of ul. n > 0.
static inline __attribute__((always_inline)) void span_double(uchar *p, uint32_t n, const uchar *q, uint32_t h,
                                                              const uchar *clut, uchar solid, const int mode) {
    uint32_t k0, k1;
    if (h) {
        k0 = *q++;
        if (!TRANS || k0 != 0)
            p[0] = OUT(k0);
        p++;
        n--;
    }
    for (; n >= 4; n -= 4) {
        k0 = q[0];
        k1 = q[1];
        q += 2;
        if (!TRANS || k0 != 0) {
            const uchar c = OUT(k0);
            p[0]          = c;
            p[1]          = c;
        }
        if (!TRANS || k1 != 0) {
            const uchar c = OUT(k1);
            p[2]          = c;
            p[3]          = c;
        }
        p += 4;
    }
    if (n >= 2) {
        k0 = *q++;
        if (!TRANS || k0 != 0) {
            const uchar c = OUT(k0);
            p[0]          = c;
            p[1]          = c;
        }
        p += 2;
        n -= 2;
    }
    if (n) {
        k0 = *q;
        if (!TRANS || k0 != 0)
            p[0] = OUT(k0);
    }
}

// Any du: s is p_src, u = ul. n > 0.
static inline __attribute__((always_inline)) void span_any(uchar *p, uint32_t n, const uchar *s, uint32_t u,
                                                           uint32_t du, const uchar *clut, uchar solid,
                                                           const int mode) {
    const uint32_t du2 = du * 2, du3 = du * 3, du4 = du * 4;
    for (; n >= 4; n -= 4) {
        const uint32_t k0 = s[(int32_t)u >> 16];
        const uint32_t k1 = s[(int32_t)(u + du) >> 16];
        const uint32_t k2 = s[(int32_t)(u + du2) >> 16];
        const uint32_t k3 = s[(int32_t)(u + du3) >> 16];
        u += du4;
        if (TRANS) {
            // Skip four transparent pixels at once (the edges of sprites).
            if ((k0 | k1 | k2 | k3) != 0) {
                if (k0 != 0)
                    p[0] = OUT(k0);
                if (k1 != 0)
                    p[1] = OUT(k1);
                if (k2 != 0)
                    p[2] = OUT(k2);
                if (k3 != 0)
                    p[3] = OUT(k3);
            }
        } else {
            p[0] = OUT(k0);
            p[1] = OUT(k1);
            p[2] = OUT(k2);
            p[3] = OUT(k3);
        }
        p += 4;
    }
    for (; n > 0; n--) {
        const uint32_t k = s[(int32_t)u >> 16];
        if (!TRANS || k != 0)
            *p = OUT(k);
        p++;
        u += du;
    }
}

static inline __attribute__((always_inline)) void row_fast(uchar *p, uint32_t n, const uchar *s, fix ul, fix du,
                                                           const uchar *clut, uchar solid, const int mode) {
    if (du == 0x8000) {
        span_double(p, n, s + (ul >> 16), ((uint32_t)ul >> 15) & 1, clut, solid, mode);
    } else if (mode == M_OPAQUE && du == 0x10000) {
        memcpy(p, s + (ul >> 16), n);
    } else {
        span_any(p, n, s, (uint32_t)ul, (uint32_t)du, clut, solid, mode);
    }
}

// Whether [a, a + an) and [b, b + bn) share a byte.
static inline int overlap(uintptr_t a, uintptr_t an, uintptr_t b, uintptr_t bn) { return a < b + bn && b < a + an; }

// -- gri_scale_umap_loop_PPC (Flat8/fl8s.c) --------------------------------

static int scale_loop(grs_tmap_loop_info *tli) {
    fix ul, du;
    fix xl, xr, dx, d;

    // fix_cint() and fix_ceil(), in unsigned arithmetic (the same bits).
    xl = (fix)((uint32_t)tli->left.x + 0xffffu) >> 16;
    xr = (fix)((uint32_t)tli->right.x + 0xffffu) >> 16;
    if (xr <= xl)
        return TRUE;
    ul = tli->left.u;
    dx = (fix)((uint32_t)tli->right.x - (uint32_t)tli->left.x);
    du = fix_div((fix)((uint32_t)tli->right.u - (uint32_t)ul), dx);
    d  = (fix)((((uint32_t)tli->left.x + 65535u) & 0xffff0000u) - (uint32_t)tli->left.x);
    ul = (fix)((uint32_t)ul + (uint32_t)fm(du, d));

    // The row is n pixels; u goes from ul to u_last. Without wrap (u_last
    // fits 32 bits), the texels read lie between fix_fint(ul) and
    // fix_fint(u_last).
    const uint32_t n = (uint32_t)xr - (uint32_t)xl;
    int fast         = 0;
    int32_t lo = 0, hi = 0;
    if (n <= 0x100000u) {
        const int64_t last = (int64_t)ul + (int64_t)(n - 1) * du;
        if (last >= INT32_MIN && last <= INT32_MAX) {
            fast = 1;
            lo   = ul >> 16;
            hi   = (int32_t)last >> 16;
            if (hi < lo) {
                const int32_t t = lo;
                lo              = hi;
                hi              = t;
            }
        }
    }

    do {
        uchar *p_src  = tli->bm.bits + tli->bm.row * fix_int(tli->left.v);
        uchar *p_dest = grd_bm.bits + (int32_t)((uint32_t)grd_bm.row * (uint32_t)tli->y) + xl;
        const uint32_t hlog = tli->bm.hlog;
        const uchar *clut   = tli->clut;
        const uchar solid   = tli->solid;

        int ok = fast && !overlap((uintptr_t)(p_src + lo), (uintptr_t)(hi - lo) + 1, (uintptr_t)p_dest, n);
        if (ok && (hlog & GRL_CLUT))
            ok = !overlap((uintptr_t)clut, 256, (uintptr_t)p_dest, n);

        if (!ok) {
            row_orig(tli, p_src, p_dest, xl, xr, ul, du);
        } else {
            switch (hlog) {
            case GRL_OPAQUE:
                row_fast(p_dest, n, p_src, ul, du, clut, solid, M_OPAQUE);
                break;
            case GRL_TRANS:
                row_fast(p_dest, n, p_src, ul, du, clut, solid, M_TRANS);
                break;
            case GRL_OPAQUE | GRL_CLUT:
                row_fast(p_dest, n, p_src, ul, du, clut, solid, M_CLUT);
                break;
            case GRL_TRANS | GRL_CLUT:
                row_fast(p_dest, n, p_src, ul, du, clut, solid, M_TRANS_CLUT);
                break;
            case GRL_TRANS | GRL_SOLID:
                row_fast(p_dest, n, p_src, ul, du, clut, solid, M_TRANS_SOLID);
                break;
            }
        }
        tli->left.v = (fix)((uint32_t)tli->left.v + (uint32_t)tli->left.dv);
        tli->y++;
    } while (--(tli->n) > 0);

    return FALSE; /* tmap OK */
}

// -- the init functions, wrapped ---------------------------------------------

// h_umap() (Gen/gentm.c) calls them as init(tli, vpl) and ignores the result.
#define WRAP_INIT(name)                                                  \
    int __real_##name(grs_tmap_loop_info *tli, grs_vertex **vert);       \
    int __wrap_##name(grs_tmap_loop_info *tli, grs_vertex **vert) {      \
        int r          = __real_##name(tli, vert);                       \
        tli->loop_func = (void (*)())scale_loop;                         \
        return r;                                                        \
    }

WRAP_INIT(gri_opaque_scale_umap_init)
WRAP_INIT(gri_trans_scale_umap_init)
WRAP_INIT(gri_opaque_clut_scale_umap_init)
WRAP_INIT(gri_trans_clut_scale_umap_init)
WRAP_INIT(gri_trans_solid_scale_umap_init)
