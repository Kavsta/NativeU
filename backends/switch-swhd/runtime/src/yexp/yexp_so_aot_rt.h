// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// The operations the compiled-ahead stream-out kernels are made of (yexp_so_cpu.h, emit_aot_file), on 4 lanes at a
// time (yso_v). Each is the reference interpreter's operation on 32-bit words (run_reference), one rounding per float
// operation.
//
// Operand order: when both operands of an add / multiply are NaN, the result is the first one's (quietened) on ARM.
// A C compiler may swap the operands of a commutative float operation (clang's InstCombine and GCC's canonical forms
// do, by operand "complexity"), which changes the NaN that comes out; with values kept in registers across many
// operations the generated code met that where the interpreters, which reload every operand from memory, do not.
// On aarch64 the float add / multiply are therefore inline assembly (fixed order, never contracted to a fused
// multiply-add, never folded); compares, selects and integer operations are intrinsics (order-independent).
// Elsewhere (not a target: hosts other than ARM64) plain C, which can differ from the reference in NaN payloads only.
#pragma once
#include <cstdint>
#include <cstring>

#include "yexp_so_cpu.h"

#if defined(__aarch64__)
#include <arm_neon.h>
namespace yexp_so_aot {
typedef uint32x4_t yso_v;
static inline yso_v yso_ld(const uint32_t* p) { return vld1q_u32(p); }
static inline void yso_st(uint32_t* p, yso_v v) { vst1q_u32(p, v); }
static inline yso_v yso_dup(uint32_t x) { return vdupq_n_u32(x); }
static inline yso_v yso_add(yso_v a, yso_v b) {
    yso_v r;
    __asm__("fadd %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
static inline yso_v yso_mul(yso_v a, yso_v b) {  // *_IEEE
    yso_v r;
    __asm__("fmul %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
// the legacy multiply: 0 * anything = +0 (a or b +-0: the product is masked to +0)
static inline yso_v yso_mulz(yso_v a, yso_v b) {
    const yso_v m = vdupq_n_u32(0x7FFFFFFFu);
    return vandq_u32(yso_mul(a, b), vandq_u32(vtstq_u32(a, m), vtstq_u32(b, m)));
}
static inline yso_v yso_max(yso_v a, yso_v b) {  // a >= b ? a : b (NaN: b)
    return vbslq_u32(vcgeq_f32(vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b)), a, b);
}
static inline yso_v yso_min(yso_v a, yso_v b) {  // a < b ? a : b (NaN: b)
    return vbslq_u32(vcltq_f32(vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b)), a, b);
}
static inline yso_v yso_cnde(yso_v a, yso_v b, yso_v c) { return vbslq_u32(vceqzq_u32(a), b, c); }
static inline yso_v yso_iadd(yso_v a, yso_v b) { return vaddq_u32(a, b); }
static inline yso_v yso_isub(yso_v a, yso_v b) { return vsubq_u32(a, b); }
static inline yso_v yso_imul(yso_v a, yso_v b) { return vmulq_u32(a, b); }  // (low word)
static inline yso_v yso_abs(yso_v a) { return vandq_u32(a, vdupq_n_u32(0x7FFFFFFFu)); }
static inline yso_v yso_neg(yso_v a) { return veorq_u32(a, vdupq_n_u32(0x80000000u)); }
static inline yso_v yso_omod1(yso_v v) { return yso_mul(v, vdupq_n_u32(0x40000000u)); }  // * 2
static inline yso_v yso_omod2(yso_v v) { return yso_mul(v, vdupq_n_u32(0x40800000u)); }  // * 4
static inline yso_v yso_omod3(yso_v v) { return yso_mul(v, vdupq_n_u32(0x3F000000u)); }  // * 0.5
static inline yso_v yso_clamp(yso_v v) {  // v > 0 ? (v < 1 ? v : 1) : 0 (NaN: 0)
    const float32x4_t f = vreinterpretq_f32_u32(v);
    const yso_v below1 = vbslq_u32(vcltq_f32(f, vdupq_n_f32(1.0f)), v, vdupq_n_u32(0x3F800000u));
    return vandq_u32(vcgtq_f32(f, vdupq_n_f32(0.0f)), below1);
}
}  // namespace yexp_so_aot
#else
namespace yexp_so_aot {
struct yso_v { uint32_t w[4]; };
static inline float yso_f(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
static inline uint32_t yso_u(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
#define YSO_MAP2(name, expr)                          \
    static inline yso_v name(yso_v a, yso_v b) {      \
        yso_v r;                                      \
        for (int i = 0; i < 4; i++) {                 \
            const uint32_t x = a.w[i], y = b.w[i];    \
            r.w[i] = (expr);                          \
        }                                             \
        return r;                                     \
    }
static inline yso_v yso_ld(const uint32_t* p) { yso_v v; memcpy(v.w, p, 16); return v; }
static inline void yso_st(uint32_t* p, yso_v v) { memcpy(p, v.w, 16); }
static inline yso_v yso_dup(uint32_t x) { return {{x, x, x, x}}; }
YSO_MAP2(yso_add, yso_u(yso_f(x) + yso_f(y)))
YSO_MAP2(yso_mul, yso_u(yso_f(x) * yso_f(y)))
YSO_MAP2(yso_mulz, yso_u(yso_f(x) * yso_f(y)) & (0u - (uint32_t((x & 0x7FFFFFFFu) != 0) & uint32_t((y & 0x7FFFFFFFu) != 0))))
YSO_MAP2(yso_max, yso_f(x) >= yso_f(y) ? x : y)
YSO_MAP2(yso_min, yso_f(x) < yso_f(y) ? x : y)
YSO_MAP2(yso_iadd, x + y)
YSO_MAP2(yso_isub, x - y)
YSO_MAP2(yso_imul, x * y)
#undef YSO_MAP2
static inline yso_v yso_cnde(yso_v a, yso_v b, yso_v c) {
    yso_v r;
    for (int i = 0; i < 4; i++) r.w[i] = a.w[i] == 0 ? b.w[i] : c.w[i];
    return r;
}
static inline yso_v yso_abs(yso_v a) { for (auto& x : a.w) x &= 0x7FFFFFFFu; return a; }
static inline yso_v yso_neg(yso_v a) { for (auto& x : a.w) x ^= 0x80000000u; return a; }
static inline yso_v yso_omod1(yso_v v) { return yso_mul(v, yso_dup(0x40000000u)); }
static inline yso_v yso_omod2(yso_v v) { return yso_mul(v, yso_dup(0x40800000u)); }
static inline yso_v yso_omod3(yso_v v) { return yso_mul(v, yso_dup(0x3F000000u)); }
static inline yso_v yso_clamp(yso_v v) {
    for (auto& x : v.w) {
        const float f = yso_f(x);
        x = f > 0.0f ? (f < 1.0f ? x : 0x3F800000u) : 0u;
    }
    return v;
}
}  // namespace yexp_so_aot
#endif
