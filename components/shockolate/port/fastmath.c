// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Faster versions of a few engine functions that the profile showed, each
// with exactly the same results as the original (linked with -Wl,--wrap).
//
// - fix_div() (Libraries/FIX/Source/fix.c) divides 64-bit by 64-bit, which
//   on RV32 is a call to the ROM's __divdi3. The texture mappers call it
//   once a scanline or column. One or two 32-bit hardware divisions, or an
//   exact 64-by-32 long division (divlu), give the same quotient; overflow
//   and division by zero go to the original. fix_mul_div() and
//   fix_div_16_16_3() get the same treatment.
// - g3_vec_mag() (Libraries/3D/Source/vector.c) takes (fix)sqrtl() of a
//   64-bit integer: 128-bit software floating point on RV32. An integer
//   square root gives the same floor(sqrt()). g3_vec_normalize() calls it
//   inside vector.c, where --wrap does not reach, so it is wrapped too.
// - fix_sqrt() goes through double; float gives the same result.
//
// port/fix_inline.h makes fix_mul() and fix_mul_asm_safe() inline in the
// engine's sources.

#include <stdint.h>

#include "fix.h"
#include "3d.h"

// -- 64-by-32 division ----------------------------------------------------

// Hide a quotient from GCC so that x - q * y stays a multiply and a subtract
// instead of becoming a second division (remu) next to the divu.
#define OPAQUE(x) __asm__("" : "+r"(x))

// Quotient of the 64-bit number (u1:u0) by v, for u1 < v (then it fits 32
// bits). Hacker's Delight divlu: normalise v, then two 16-bit quotient
// digits, each estimated with one 32-bit divu and corrected at most twice.
static inline uint32_t divlu(uint32_t u1, uint32_t u0, uint32_t v) {
    unsigned s = 0;
    if (v < 0x00010000u) { s = 16; v <<= 16; }
    if (v < 0x01000000u) { s += 8; v <<= 8; }
    if (v < 0x10000000u) { s += 4; v <<= 4; }
    if (v < 0x40000000u) { s += 2; v <<= 2; }
    if (v < 0x80000000u) { s += 1; v <<= 1; }
    uint32_t vn1 = v >> 16, vn0 = v & 0xFFFFu;
    uint32_t un32 = s ? (u1 << s) | (u0 >> (32 - s)) : u1;
    uint32_t un10 = u0 << s;
    uint32_t un1 = un10 >> 16, un0 = un10 & 0xFFFFu;

    uint32_t q1 = un32 / vn1;
    OPAQUE(q1);
    uint32_t rhat = un32 - q1 * vn1;
    while (q1 > 0xFFFFu || q1 * vn0 > ((rhat << 16) | un1)) {
        q1--;
        rhat += vn1;
        if (rhat > 0xFFFFu) break;
    }
    uint32_t un21 = (un32 << 16) + un1 - q1 * v;  // mod 2^32, true value < v
    uint32_t q0 = un21 / vn1;
    OPAQUE(q0);
    rhat = un21 - q0 * vn1;
    while (q0 > 0xFFFFu || q0 * vn0 > ((rhat << 16) | un0)) {
        q0--;
        rhat += vn1;
        if (rhat > 0xFFFFu) break;
    }
    return (q1 << 16) | q0;
}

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
        OPAQUE(qh);
        if (qh >= 0x10000u) {
            return __real_fix_div(a, b);  // overflow: the original saturates
        }
        uint32_t r = ua - qh * ub;
        q          = (qh << 16) | ((r << 16) / ub);
    } else {
        // Both at least 1.0: ua * 2^16 has the high word ua >> 16 <= 2^15,
        // below ub, so the quotient fits 32 bits.
        q = divlu(ua >> 16, ua << 16, ub);
    }
    if (q > 0x7FFFFFFFu) {
        return __real_fix_div(a, b);  // overflow, or exactly -2^31
    }
    gOVResult = 0;
    return ((a ^ b) < 0) ? -(fix)q : (fix)q;
}

// -- fix_mul_div, fix_div_16_16_3 -----------------------------------------

fix __real_fix_mul_div(fix m0, fix m1, fix d);

fix __wrap_fix_mul_div(fix m0, fix m1, fix d) {
    if (d == 0) {
        return __real_fix_mul_div(m0, m1, d);
    }
    int64_t  mr = (int64_t)m0 * m1;
    uint64_t um = mr < 0 ? -(uint64_t)mr : (uint64_t)mr;
    uint32_t ud = d < 0 ? -(uint32_t)d : (uint32_t)d;
    uint32_t hi = (uint32_t)(um >> 32), lo = (uint32_t)um;
    if (hi >= ud) {
        return __real_fix_mul_div(m0, m1, d);  // |quotient| >= 2^32: overflow
    }
    uint32_t q = hi == 0 ? lo / ud : divlu(hi, lo, ud);
    if (q > 0x7FFFFFFFu) {
        return __real_fix_mul_div(m0, m1, d);  // overflow, or exactly -2^31
    }
    gOVResult = 0;
    return ((mr < 0) != (d < 0)) ? -(fix)q : (fix)q;
}


fix __real_fix_div_16_16_3(fix a, fix b);
// (a << 29) / b, truncated to 32 bits like the original's (fix) cast.
fix __wrap_fix_div_16_16_3(fix a, fix b) {
    uint32_t ua = a < 0 ? -(uint32_t)a : (uint32_t)a;
    uint32_t ub = b < 0 ? -(uint32_t)b : (uint32_t)b;
    if (b == 0 || (ua >> 3) >= ub) {
        return __real_fix_div_16_16_3(a, b);  // trap, or quotient >= 2^32
    }
    uint32_t q = divlu(ua >> 3, ua << 29, ub);
    return (fix)(((a ^ b) < 0) ? 0u - q : q);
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


// -- g3_vec_normalize -----------------------------------------------------

// The original (vector.c) calls g3_vec_mag() inside its own file, where
// --wrap does not reach, so get_pyr_vector() still paid for sqrtl(). Same
// body, with the exact integer magnitude.
void __wrap_g3_vec_normalize(g3s_vector* v) {
    fix m = __wrap_g3_vec_mag(v);
    v->gX = fix_div(v->gX, m);
    v->gY = fix_div(v->gY, m);
    v->gZ = fix_div(v->gZ, m);
}

// -- fix_sqrt -------------------------------------------------------------

fix __real_fix_sqrt(fix num);

// The original goes through double. For num >= 0, num / 65536 is exact in
// float's rounding of it, the same fsqrt.s follows, and the scale back and
// truncation agree: tested equal for all 2^31 non-negative inputs.
fix __wrap_fix_sqrt(fix num) {
    if (num < 0) {
        return __real_fix_sqrt(num);  // NaN: keep the original's conversion
    }
    float f = (float)num * (1.0f / 65536.0f);
    f       = __builtin_sqrtf(f);
    return (fix)(f * 65536.0f);
}
