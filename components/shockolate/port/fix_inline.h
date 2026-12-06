// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Force-included (-include) in the engine's sources, except
// Libraries/FIX/Source/fix.c, which has the out-of-line definitions.
// fix_mul() and fix_mul_asm_safe() are one multiply each, but the engine
// calls them out of line. These are the same expressions as in fix.c, as
// GNU extern inline definitions: used only for inlining; a call that is not
// inlined, or the address, still goes to fix.c's function.
#ifndef SHOCK_FIX_INLINE_H
#define SHOCK_FIX_INLINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern inline __attribute__((gnu_inline, always_inline)) int32_t fix_mul(int32_t a, int32_t b) {
    return (int32_t)(((int64_t)(a) * (int64_t)(b)) >> 16);
}

extern inline __attribute__((gnu_inline, always_inline)) int32_t fix_mul_asm_safe(int32_t a, int32_t b) {
    int64_t intermediate = (int64_t)(a) * (int64_t)(b);
    int32_t d2           = intermediate & 0xFFFFFFFF;
    int32_t result       = (int32_t)(intermediate >> 16);
    if (result == -1 && d2 != -1) {
        return 0;
    }
    return result;
}

#ifdef __cplusplus
}
#endif

#endif
