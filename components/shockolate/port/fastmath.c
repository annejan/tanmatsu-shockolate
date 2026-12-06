// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster versions of a few engine functions that the profile showed, each
// with exactly the same results as the original (linked with -Wl,--wrap).
//
// - fix_div() (Libraries/FIX/Source/fix.c) divides 64-bit by 64-bit, which
//   on RV32 is a call to the ROM's __divdi3. The texture mappers call it
//   once a scanline, mostly as fix_div(1.0, d). One or two 32-bit hardware
//   divisions give the same quotient; anything else goes to the original.
// - g3_vec_mag() (Libraries/3D/Source/vector.c) takes (fix)sqrtl() of a
//   64-bit integer: 128-bit software floating point on RV32. An integer
//   square root gives the same floor(sqrt()).

#include <stdint.h>

#include "fix.h"
#include "3d.h"

// -- fix_div --------------------------------------------------------------

fix __real_fix_div(fix a, fix b);

fix __wrap_fix_div(fix a, fix b) {
    if (b == 0) {
        return __real_fix_div(a, b);
    }
    uint32_t ua = a < 0 ? -(uint32_t)a : (uint32_t)a;
    uint32_t ub = b < 0 ? -(uint32_t)b : (uint32_t)b;
    uint32_t q;
    if (ua == 0x10000u) {
        // 1.0 / b: floor(2^32 / ub). (2^32 - 1) mod ub is ub - 1 exactly
        // when ub divides 2^32, and then the floor is one higher.
        if (ub < 2) {
            return __real_fix_div(a, b);
        }
        q = 0xFFFFFFFFu / ub;
        if (0xFFFFFFFFu - q * ub == ub - 1) {
            q++;
        }
    } else if (ua < 0x10000u) {
        q = (ua << 16) / ub;  // ua << 16 fits 32 bits
    } else if (ub < 0x10000u) {
        // Long division in base 2^16: the high part, then the remainder
        // (r < ub < 2^16, so r << 16 fits) for the low part.
        uint32_t qh = ua / ub;
        if (qh >= 0x10000u) {
            return __real_fix_div(a, b);  // overflow: the original saturates
        }
        uint32_t r = ua - qh * ub;
        q          = (qh << 16) | ((r << 16) / ub);
    } else {
        return __real_fix_div(a, b);
    }
    if (q > 0x7FFFFFFFu) {
        return __real_fix_div(a, b);  // overflow, or exactly -2^31
    }
    gOVResult = 0;
    return ((a ^ b) < 0) ? -(fix)q : (fix)q;
}

// -- g3_vec_mag -----------------------------------------------------------

fix __real_g3_vec_mag(g3s_vector* v);

static uint64_t isqrt64(uint64_t x) {
    uint64_t r = 0, bit = 1ull << 62;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

fix __wrap_g3_vec_mag(g3s_vector* v) {
    // The same sum as the original: fix64_mul() is a plain 64-bit product.
    int64_t n = (int64_t)v->gX * v->gX + (int64_t)v->gY * v->gY + (int64_t)v->gZ * v->gZ;
    if (n < 0) {
        return __real_g3_vec_mag(v);  // the sum overflowed: keep the original's answer
    }
    uint64_t r = isqrt64((uint64_t)n);
    if (r > 0x7FFFFFFFu) {
        return __real_g3_vec_mag(v);
    }
    return (fix)r;
}

