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
// (base/p7) whole-program kernels (WholeCtx): yso_one() = 1.0f bits (a fetch's destination select 5); yso_fetch = one
// uniform-block fetch for 4 lanes (indices clamped to [0, last] as the engines, a clamp of a lane below `valid` counted
// in oob; the 4 words of each lane's vector transposed into out[0..3]: the block is readable whole, checked by the
// engine); yso_stream = one stream-out component of 4 lanes (lanes lane0 + j below room; at + 4 past the stride: none).
#pragma once
#include <cstddef>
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
static inline yso_v yso_one() { return vdupq_n_u32(0x3F800000u); }
static inline void yso_fetch(const uint8_t* base, uint32_t last, yso_v idx, uint32_t valid, uint32_t& oob, yso_v out[4]) {
    uint32_t ix[4];
    vst1q_u32(ix, idx);
    uint32x4_t v[4];
    for (uint32_t j = 0; j < 4; j++) {
        int32_t i = int32_t(ix[j]);
        if (i < 0 || uint32_t(i) > last) {
            i = i < 0 ? 0 : int32_t(last);
            oob += j < valid;
        }
        v[j] = vld1q_u32(reinterpret_cast<const uint32_t*>(base + size_t(uint32_t(i)) * 16));
    }
    const uint32x4_t t0 = vtrn1q_u32(v[0], v[1]), t1 = vtrn2q_u32(v[0], v[1]);
    const uint32x4_t t2 = vtrn1q_u32(v[2], v[3]), t3 = vtrn2q_u32(v[2], v[3]);
    out[0] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
    out[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
    out[2] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));
    out[3] = vreinterpretq_u32_u64(vtrn2q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));
}
static inline void yso_stream(uint8_t* dst, uint64_t at, uint32_t stride, uint32_t room, uint32_t lane0, yso_v v) {
    if (!dst || at + 4 > stride || lane0 >= room) return;
    uint32_t w[4];
    vst1q_u32(w, v);
    const uint32_t m = room - lane0 < 4 ? room - lane0 : 4;
    for (uint32_t j = 0; j < m; j++) memcpy(dst + size_t(lane0 + j) * stride + at, &w[j], 4);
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
static inline yso_v yso_one() { return yso_dup(0x3F800000u); }
static inline void yso_fetch(const uint8_t* base, uint32_t last, yso_v idx, uint32_t valid, uint32_t& oob, yso_v out[4]) {
    for (uint32_t j = 0; j < 4; j++) {
        int32_t i = int32_t(idx.w[j]);
        if (i < 0 || uint32_t(i) > last) {
            i = i < 0 ? 0 : int32_t(last);
            oob += j < valid;
        }
        for (int c = 0; c < 4; c++) memcpy(&out[c].w[j], base + size_t(uint32_t(i)) * 16 + 4 * c, 4);
    }
}
static inline void yso_stream(uint8_t* dst, uint64_t at, uint32_t stride, uint32_t room, uint32_t lane0, yso_v v) {
    if (!dst || at + 4 > stride || lane0 >= room) return;
    const uint32_t m = room - lane0 < 4 ? room - lane0 : 4;
    for (uint32_t j = 0; j < m; j++) memcpy(dst + size_t(lane0 + j) * stride + at, &v.w[j], 4);
}
}  // namespace yexp_so_aot
#endif
