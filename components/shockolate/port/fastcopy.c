// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The 3D view's clear, done while the previous frame is copied out.
//
// Each frame fr_start_view() (GameSrc/frsetup.c) clears the draw canvas
// with gr_clear() (flat8_clear(), Flat8/fl8clear.c), the renderer draws into
// it, and at the end Fast_FullScreen_Copy() or Fast_Slot_Copy()
// (GameSrc/FrUtils.c) copies it to the screen with gr_bitmap(), which ends
// in flat8_flat8_ubitmap() (Flat8/fl8fl8.c): one memmove() a row. The draw
// canvas is offscreenDrawSurface's 640x480 pixels in PSRAM, larger than
// the L2 cache, so by the next frame's clear its lines are gone: the clear
// reads every line back from PSRAM just to overwrite it, and the renderer
// reads many of them again after other data pushed them out. The memset()
// of the clear and the memmove() of the copy each took about 7% of the
// game's busy time.
//
// Here the copy writes the clear colour behind it, into the row it has
// just read and that is still in the cache, and remembers that the draw
// canvas now holds that colour. The next clear of that memory with that
// colour has nothing left to write. The pixels are the same:
//
// - The screen gets exactly the bytes memmove() would copy: the source is
//   read before it is overwritten, and the copy is only taken when source
//   and destination do not overlap and the bitmap is not clipped (else
//   the original runs).
// - A clear writes its colour to every byte of its canvas. Where the
//   memory is known to hold that colour already, writing it again changes
//   nothing; all other bytes are written as before.
// - What is known is only true if nothing else writes to or reads that
//   memory between the copy and the clear. The only users of the draw
//   surface's memory are the 3D view (fullscrn.c), the on-line help scan
//   (olhscan.c, a smaller canvas at the same address) and the full screen
//   map (amaploop.c). All of them draw into it only inside fr_rend(),
//   after fr_start_view()'s clear of the canvas they draw into, or (the
//   map) after a clear of the whole surface; and they read only what they
//   drew after that clear (olh_scan_objs(), fr_get_real(); fr_get_again()
//   is never called). Nothing reads the 3D view's pixels after the copy.
//   So every clear takes its canvas out of what is known, and the memory
//   is forgotten when a surface is freed (ChangeScreenSize()), so a new
//   surface at the same address is cleared in full.
//
// The debug build checks now and then that the memory a clear skips does
// hold the colour; if not, it clears it after all, says so in the log and
// stops taking the short cut.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "SDL.h"
#include "bitmap.h"
#include "cnvdat.h"

#if defined(ESP_PLATFORM) && !defined(SHOCK_RELEASE)
#include "esp_log.h"
static char const TAG[] = "fastcopy";
#endif

#ifndef FASTCOPY_CHECK_EVERY
#define FASTCOPY_CHECK_EVERY 64  // check one in so many skipped clears
#endif

extern SDL_Surface* offscreenDrawSurface;  // MacSrc/ShockBitmap.c

void __real_flat8_clear(long color);
void __real_flat8_flat8_ubitmap(grs_bitmap* bm, short x, short y);
void __real_Fast_Slot_Copy(grs_bitmap* bm);
void __real_Fast_FullScreen_Copy(grs_bitmap* bm);
void __real_SDL_FreeSurface(SDL_Surface* surface);

#ifdef FASTCOPY_STATS
// For the host test: how much the short cut was taken.
unsigned long fastcopy_fused_copies, fastcopy_skipped_bytes, fastcopy_checks, fastcopy_check_failures;
#define STAT(x) (x)
#else
#define STAT(x) ((void)0)
#endif

// [known_lo, known_hi) holds known_c (empty if known_lo == known_hi).
static uint8_t* known_lo;
static uint8_t* known_hi;
static uint8_t  known_c;

// The last clear of the draw surface's memory, for the colour the copy
// writes behind it (the next clear's colour, nearly always).
static bool     last_valid;
static uint8_t* last_lo;
static size_t   last_len;
static uint8_t  last_c;

// Set by Fast_*_Copy() for the flat8_flat8_ubitmap() call it makes.
static grs_bitmap* fuse_bm;
static uint8_t*    fuse_bits;
static short       fuse_w, fuse_h;
static uint8_t     fuse_c;

static bool disabled;

// Takes [a, b) out of what is known (it is going to be drawn into). What
// is left may be two pieces; the larger one is kept.
static void forget(uint8_t* a, uint8_t* b) {
    if (b <= known_lo || a >= known_hi) {
        return;
    }
    if (a <= known_lo) {
        known_lo = b < known_hi ? b : known_hi;
    } else if (b >= known_hi) {
        known_hi = a;
    } else if (a - known_lo >= known_hi - b) {
        known_hi = a;
    } else {
        known_lo = b;
    }
    if (known_lo >= known_hi) {
        known_lo = known_hi = NULL;
    }
}

static void forget_all(void) {
    known_lo = known_hi = NULL;
    last_valid       = false;
    fuse_bm          = NULL;
}

#ifndef SHOCK_RELEASE
// Whether [a, b) holds c, as the short cut assumes.
static bool holds(const uint8_t* a, const uint8_t* b, uint8_t c) {
    for (; a < b; a++) {
        if (*a != c) {
            return false;
        }
    }
    return true;
}
#endif

void __wrap_flat8_clear(long color) {
    uint8_t* p   = grd_bm.bits;
    int      w   = grd_bm.w;
    int      h   = grd_bm.h;
    int      row = grd_bm.row;
    uint8_t  c   = (uint8_t)color;  // memset() takes the low byte, as color &= 0xff
    if (w <= 0 || h <= 0) {
        __real_flat8_clear(color);
        return;
    }
    // The canvas is one run of bytes if its rows follow each other;
    // otherwise [p, end) is the span its rows lie in.
    bool     run = row == w || h == 1;
    uint8_t* end = run ? p + (size_t)w * h : p + (size_t)row * (h - 1) + w;

    if (run && offscreenDrawSurface != NULL && p == offscreenDrawSurface->pixels) {
        last_valid = true;
        last_lo    = p;
        last_len   = (size_t)w * h;
        last_c     = c;
    }
    if (known_lo == NULL || end <= known_lo || p >= known_hi) {
        __real_flat8_clear(color);
        return;
    }
    if (!run || c != known_c) {
        __real_flat8_clear(color);
        forget(p, end);
        return;
    }
    // [s, e) holds c already; write the rest.
    uint8_t* s = p > known_lo ? p : known_lo;
    uint8_t* e = end < known_hi ? end : known_hi;
    if (p < s) {
        memset(p, c, s - p);
    }
    if (e < end) {
        memset(e, c, end - e);
    }
    STAT(fastcopy_skipped_bytes += e - s);
#ifndef SHOCK_RELEASE
    static unsigned skips;
    if (skips++ % FASTCOPY_CHECK_EVERY == 0) {
        STAT(fastcopy_checks++);
        if (!holds(s, e, c)) {
            STAT(fastcopy_check_failures++);
            memset(s, c, e - s);
            disabled = true;
            forget_all();
#ifdef ESP_PLATFORM
            ESP_LOGE(TAG, "The draw canvas was written after its copy: clearing in full from now on");
#endif
            return;
        }
    }
#endif
    forget(p, end);
}

// dst[0..w) = src[0..w), then src[0..w) = c. Not turned into memcpy() and
// memset() calls: the point is that each source word is overwritten while
// its cache line is still there.
__attribute__((optimize("no-tree-loop-distribute-patterns"))) static void copy_and_clear(uint8_t* dst, uint8_t* src,
                                                                                          int w, uint8_t c) {
    typedef uint32_t __attribute__((may_alias)) word;
    uint32_t cw = c * 0x01010101u;
    int      i  = 0;
    if ((((uintptr_t)src | (uintptr_t)dst) & 3) == 0) {
        word* s = (word*)src;
        word* d = (word*)dst;
        for (; i + 32 <= w; i += 32, s += 8, d += 8) {
            uint32_t a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
            uint32_t a4 = s[4], a5 = s[5], a6 = s[6], a7 = s[7];
            s[0] = cw, s[1] = cw, s[2] = cw, s[3] = cw;
            s[4] = cw, s[5] = cw, s[6] = cw, s[7] = cw;
            d[0] = a0, d[1] = a1, d[2] = a2, d[3] = a3;
            d[4] = a4, d[5] = a5, d[6] = a6, d[7] = a7;
        }
        for (; i + 4 <= w; i += 4, s++, d++) {
            uint32_t a = *s;
            *s         = cw;
            *d         = a;
        }
    }
    for (; i < w; i++) {
        dst[i] = src[i];
        src[i] = c;
    }
}

void __wrap_flat8_flat8_ubitmap(grs_bitmap* bm, short x, short y) {
    if (bm != fuse_bm || bm == NULL) {
        __real_flat8_flat8_ubitmap(bm, x, y);
        return;
    }
    fuse_bm = NULL;
    // gen_flat8_bitmap() clips by changing the bitmap; then copy as before.
    if (bm->bits != fuse_bits || bm->w != fuse_w || bm->h != fuse_h || bm->row != bm->w || (bm->flags & BMF_TRANS)) {
        __real_flat8_flat8_ubitmap(bm, x, y);
        return;
    }
    int      w    = bm->w;
    int      h    = bm->h;
    int      grow = grd_bm.row;
    uint8_t* src  = bm->bits;
    uint8_t* dst  = grd_bm.bits + grow * y + x;  // as flat8_flat8_ubitmap()
    uint8_t* send = src + (size_t)w * h;
    uint8_t* dend = dst + (size_t)grow * (h - 1) + w;
    if (dst < send && src < dend) {
        __real_flat8_flat8_ubitmap(bm, x, y);
        return;
    }
    for (int r = 0; r < h; r++, src += w, dst += grow) {
        copy_and_clear(dst, src, w, fuse_c);
    }
    STAT(fastcopy_fused_copies++);
    known_lo = bm->bits;
    known_hi = send;
    known_c  = fuse_c;
}

// Only for the draw surface's whole canvas, and only after a clear of it:
// that clear's colour is the one written behind the copy.
static void arm(grs_bitmap* bm) {
    fuse_bm = NULL;
    if (disabled || bm == NULL || offscreenDrawSurface == NULL || bm->bits != offscreenDrawSurface->pixels) {
        return;
    }
    if (bm->w <= 0 || bm->h <= 0 || bm->row != bm->w) {
        return;
    }
    if (!last_valid || last_lo != bm->bits || last_len != (size_t)bm->w * bm->h) {
        return;
    }
    fuse_bm   = bm;
    fuse_bits = bm->bits;
    fuse_w    = bm->w;
    fuse_h    = bm->h;
    fuse_c    = last_c;
}

void __wrap_Fast_FullScreen_Copy(grs_bitmap* bm) {
    arm(bm);
    __real_Fast_FullScreen_Copy(bm);
    fuse_bm = NULL;
}

void __wrap_Fast_Slot_Copy(grs_bitmap* bm) {
    arm(bm);
    __real_Fast_Slot_Copy(bm);
    fuse_bm = NULL;
}

// A new surface may get the same address: forget everything.
void __wrap_SDL_FreeSurface(SDL_Surface* surface) {
    forget_all();
    __real_SDL_FreeSurface(surface);
}
