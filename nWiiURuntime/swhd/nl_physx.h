/* SPDX-License-Identifier: MPL-2.0
 * (asa-60) Native rows for the PhysX 2.8 low-level rigid-body solver (tools/recomp/nativelib.py physx_*): the
 * PxcMatrix33 vector transform and the solver core's per-row loops solveAngular / solveLinear
 * (PxsSolverCoreGeneralCache). Unity 4 links this code byte for byte into its Wii U player, so the rows are found by
 * code shape in any Unity 4 Wii U title (ASA: HW sampler 12-31, these three = 8.4 ms of a 38.2 ms main thread).
 *
 * Exactness: the same operations in the same order as the game's code, in float: lfs = the word's bits, fmuls / fadds /
 * fsubs = float ops (bit-identical to the translation's double op rounded to single: a double holds the exact
 * product of two singles and rounds a sum of two singles innocuously), fmadds / fnmsubs = fmaf (one rounding, the
 * PowerPC's own fused single; the negating fnmsubs = -ppc_f32_rounded(fmaf(..)): without the barrier clang and GCC fold
 * the negation into fmsub / fnmadd, +0 where the PowerPC gives -0 on an exact-zero result; the translation's double multiply-add rounded again to single differs from it by one
 * unit in the last place in rare double-rounding cases; check_physx.py compares against the translation with its
 * fused singles rounded once, word for word). NaN payloads may differ when two NaNs meet (the
 * translation's choice is the host compiler's operand order too). tools/recomp/check_physx.py runs both on random
 * rows (NaN / inf / denormal operands, aliased bodies) and compares guest memory and registers; test_physx_rows.py
 * checks this file against an independent model of the solver on synthetic rows. What goes: the double <-> single
 * conversions of every op, the calls of transform (register write-back + reload, a stack frame, f29-f31 saves), the
 * stack round trips of the transform's in/out vectors, the preemption checks at the inlined transforms' entries
 * (solveAngular now yields only at its own entry; a call is at most 256 rows), the isync of each epilogue, and volatile loads (loads here
 * are plain: the solver's rows and bodies belong to the one thread running the island; stores keep ppc.h's st32,
 * so write-watch builds still see them, and stay in the game's program order).
 *
 * Layout used (from the code, PhysX 2.8 names): a row is 0xEC bytes; + 1 u8 = last row index (in row 0), + 2 u8 flags
 * (bit 4: body A is dynamic, bit 5: body B), + 4 body A, + 8 body B (PxsSolverBodyAtom: + 0 linear velocity,
 * + 0x10 angular velocity, + 0x2C inverse mass, + 0x3C inverse inertia 3x3), + 0x7C..0xE8 the row's axes, factors and
 * accumulated impulse limits. Constants: 0x101B1630 (float, compared with the impulse delta) and 0x101B1638
 * (the 2^52 + 2^31 double of the int -> float idiom), read from guest memory as the game's code does.
 */
#ifndef NL_PHYSX_H_
#define NL_PHYSX_H_

static inline __attribute__((always_inline)) uint32_t nlp_ld32(uint32_t ea) {
    uint32_t v;
    memcpy(&v, ppc_ptr(ea), 4);
    return __builtin_bswap32(v);
}
static inline __attribute__((always_inline)) uint64_t nlp_ld64(uint32_t ea) {
    uint64_t v;
    memcpy(&v, ppc_ptr(ea), 8);
    return __builtin_bswap64(v);
}
/* lfs into a float (the word's bits; a NaN keeps its payload until an operation quiets it) */
static inline __attribute__((always_inline)) float nlp_lf(uint32_t ea) { return u32_as_f32(snan_chk32(nlp_ld32(ea), ea, 0)); }
/* stfs of a single result */
static inline __attribute__((always_inline)) void nlp_stf(uint32_t ea, float v) { st32(ea, f32_as_u32(v)); }
/* the int -> float idiom's constant (2^52 + 2^31 in the game) */
static inline __attribute__((always_inline)) double nlp_magic(void) { return u64_as_f64(nlp_ld64(0x101B1638u)); }
/* the int -> double idiom: (0x43300000 : bit ^ 0x80000000) - [0x101B1638] */
static inline __attribute__((always_inline)) double nlp_bit_to_f(uint32_t bit, double magic) {
    return u64_as_f64(((uint64_t)0x43300000u << 32) | (bit ^ 0x80000000u)) - magic;
}

/* PxcMatrix33::transform(const PxcVector& v) const, result into o[3] (the game's code: all loads, then the stores) */
static inline __attribute__((always_inline)) void nlp_m33_transform(uint32_t m, float x, float y, float z, float o[3]) {
    float f10 = nlp_lf(m + 0x4u), f9 = nlp_lf(m + 0x0u);
    f10 = (f10 * x);
    float f11 = nlp_lf(m + 0x8u);
    f9 = (f9 * x);
    float f13 = nlp_lf(m + 0x10u), f0 = nlp_lf(m + 0x14u), f12 = nlp_lf(m + 0xCu);
    f11 = (f11 * x);
    const float f7 = fmaf(f13, y, f10);
    f12 = fmaf(f12, y, f9);
    f9 = nlp_lf(m + 0x18u);
    const float f8 = fmaf(f0, y, f11);
    f0 = nlp_lf(m + 0x20u);
    o[0] = fmaf(f9, z, f12);
    f12 = nlp_lf(m + 0x1Cu);
    o[2] = fmaf(f0, z, f8);
    o[1] = fmaf(f12, z, f7);
}

/* the row body: transform(r3 = matrix, r5 = vector) into r4 (r4 != 0; the caller sends r4 == 0 to the game's code,
 * which allocates the result). Registers as the game's code leaves them that callers may read: r3, r4 unchanged. */
static inline __attribute__((always_inline)) void nlp_transform_row(Cpu* c) {
    const uint32_t m = c->r[3], v = c->r[5], out = c->r[4];
    const float x = nlp_lf(v), y = nlp_lf(v + 4u), z = nlp_lf(v + 8u);
    float o[3];
    nlp_m33_transform(m, x, y, z, o);
    st32(out + 4u, f32_as_u32(o[1]));
    st32(out + 0u, f32_as_u32(o[0]));
    st32(out + 8u, f32_as_u32(o[2]));
}

/* the impulse clamp shared by both loops (wmax = the row's + 0xE0 word, loaded before the + 0xD8 store as in the
 * game's code): the new accumulated impulse into + 0xDC, the delta in *delta; returns 1 when the delta equals [0x101B1630] (no velocity change: the row is skipped) */
static inline __attribute__((always_inline)) int nlp_clamp(uint32_t row, uint32_t wmax, float acc_old, float sum,
                                                           float delta_in, float* delta) {
    const float fmax = u32_as_f32(wmax);
    if (sum > fmax) {
        *delta = (fmax - acc_old);
        const float k = nlp_lf(0x101B1630u);
        st32(row + 0xDCu, wmax);
        return *delta == k;
    }
    const uint32_t wmin = nlp_ld32(row + 0xE4u);
    const float fmin = u32_as_f32(wmin);
    if (sum < fmin) {
        *delta = (fmin - acc_old);
        const float k = nlp_lf(0x101B1630u);
        st32(row + 0xDCu, wmin);
        return *delta == k;
    }
    *delta = delta_in;
    const float k = nlp_lf(0x101B1630u);
    st32(row + 0xDCu, f32_as_u32(sum));
    return delta_in == k;
}

/* solveAngular(PxU8* rows, PxsSolverCoreGeneralCache&): returns (last + 1) * 0xEC in r3 */
static inline __attribute__((always_inline)) void nlp_solve_angular(Cpu* c) {
    const uint32_t base = c->r[3];
    const uint32_t last = ld8(base + 1u);
    for (uint32_t i = 0;; i++) {
        const uint32_t row = base + i * 0xECu;
        float f9 = nlp_lf(row + 0x90u);
        const uint32_t b = nlp_ld32(row + 8u), a = nlp_ld32(row + 4u);
        float f8 = nlp_lf(b + 0x14u), f12 = nlp_lf(a + 0x14u);
        f9 = (f9 * f8);
        f8 = nlp_lf(a + 0x18u);
        const float f6 = nlp_lf(row + 0x80u), f5 = nlp_lf(row + 0x84u);
        float f0 = nlp_lf(a + 0x10u);
        float f10 = (f6 * f12);
        float f7 = nlp_lf(b + 0x10u);
        const float f11 = nlp_lf(row + 0x7Cu);
        float f13 = nlp_lf(row + 0x8Cu);
        f0 = fmaf(f11, f0, f10);
        f12 = nlp_lf(row + 0x94u);
        f9 = fmaf(f13, f7, f9);
        f13 = nlp_lf(b + 0x18u);
        f10 = fmaf(f5, f8, f0);
        f9 = fmaf(f12, f13, f9);
        f7 = nlp_lf(row + 0xE8u);
        f0 = (f10 - f9);
        f8 = nlp_lf(row + 0x98u);
        f7 = (f7 - f0);
        f0 = nlp_lf(row + 0x88u);
        f9 = nlp_lf(row + 0xA8u);
        f12 = (f7 * f8);
        f7 = nlp_lf(row + 0xB8u);
        f13 = nlp_lf(row + 0xDCu);
        f10 = -ppc_f32_rounded(fmaf(f0, f9, -f12));
        f9 = nlp_lf(row + 0xD8u);
        f0 = -ppc_f32_rounded(fmaf(f13, f7, -f10));
        f8 = nlp_lf(row + 0xC8u);
        f10 = -ppc_f32_rounded(fmaf(f9, f7, -f12));
        const float f31 = (f8 * f0);
        f12 = (f13 + f31);
        const uint32_t wmax = nlp_ld32(row + 0xE0u);
        f10 = fmaf(f8, f10, f9);
        st32(row + 0xD8u, f32_as_u32(f10));
        float delta;
        if (nlp_clamp(row, wmax, f13, f12, f31, &delta)) {
            if (i >= last) break;
            continue;
        }
        /* body A: angular velocity += invInertiaA * (axis * delta * dynamicA) */
        const uint32_t flags = ld8(row + 2u);
        float s = (float)(nlp_bit_to_f((flags >> 4) & 1u, nlp_magic()));
        float k = (delta * s);
        float o[3];
        nlp_m33_transform(a + 0x3Cu, (f11 * k), (f6 * k), (f5 * k), o);
        const uint32_t a2 = nlp_ld32(row + 4u);
        const float av0 = nlp_lf(a2 + 0x10u);
        const uint32_t flags2 = ld8(row + 2u);
        const double magic2 = nlp_magic();
        const float aw0 = (av0 + o[0]);
        const float av2 = nlp_lf(a2 + 0x18u), av1 = nlp_lf(a2 + 0x14u);
        nlp_stf(a2 + 0x10u, aw0);
        const float aw1 = (av1 + o[1]);
        nlp_stf(a2 + 0x14u, aw1);
        s = (float)(nlp_bit_to_f((flags2 >> 5) & 1u, magic2));
        const float aw2 = (av2 + o[2]);
        const uint32_t b2 = nlp_ld32(row + 8u);
        k = (delta * s);
        nlp_stf(a2 + 0x18u, aw2);
        /* body B: angular velocity -= invInertiaB * (axisB * delta * dynamicB) */
        const float bx = (nlp_lf(row + 0x8Cu) * k);
        const float by = (nlp_lf(row + 0x90u) * k);
        const float bz = (nlp_lf(row + 0x94u) * k);
        nlp_m33_transform(b2 + 0x3Cu, bx, by, bz, o);
        const uint32_t b3 = nlp_ld32(row + 8u);
        const float bv0 = nlp_lf(b3 + 0x10u);
        const float bw0 = (bv0 - o[0]);
        const float bv1 = nlp_lf(b3 + 0x14u);
        nlp_stf(b3 + 0x10u, bw0);
        const float bw1 = (bv1 - o[1]);
        nlp_stf(b3 + 0x14u, bw1);
        const float bv2 = nlp_lf(b3 + 0x18u);
        nlp_stf(b3 + 0x18u, (bv2 - o[2]));
        if (i >= last) break;
    }
    c->r[3] = last * 0xECu + 0xECu;
}

/* solveLinear(PxU8* rows, PxsSolverCoreGeneralCache&): returns (last + 1) * 0xEC in r3 */
static inline __attribute__((always_inline)) void nlp_solve_linear(Cpu* c) {
    const uint32_t base = c->r[3];
    const uint32_t last = ld8(base + 1u);
    for (uint32_t i = 0;; i++) {
        const uint32_t row = base + i * 0xECu;
        const uint32_t b = nlp_ld32(row + 8u), a = nlp_ld32(row + 4u);
        float f0 = nlp_lf(b + 4u);
        const float f8 = nlp_lf(row + 0x90u), f9 = nlp_lf(row + 0x8Cu), f30 = nlp_lf(a + 4u);
        f0 = (f8 * f0);
        float f13 = nlp_lf(b + 0u);
        const float f3 = nlp_lf(a + 0u);
        float f28 = fmaf(f9, f13, f0);
        f13 = nlp_lf(row + 0xB0u);
        f0 = nlp_lf(b + 0x14u);
        float f12 = nlp_lf(row + 0xA0u);
        const float f2 = nlp_lf(a + 0x10u);
        float f10 = nlp_lf(b + 8u);
        const float f1 = nlp_lf(a + 0x14u);
        f0 = (f13 * f0);
        const float f5 = nlp_lf(row + 0x80u), f4 = nlp_lf(row + 0x84u);
        float f7 = (f12 * f1);
        f13 = nlp_lf(row + 0xB4u);
        f12 = nlp_lf(b + 0x10u);
        float f11 = (f5 * f30);
        float f31 = nlp_lf(row + 0x9Cu);
        const float f6 = nlp_lf(row + 0x7Cu);
        float f27 = fmaf(f31, f2, f7);
        f31 = nlp_lf(a + 0x18u);
        const float f26 = fmaf(f6, f3, f11);
        float f29 = nlp_lf(row + 0xA4u);
        f11 = nlp_lf(row + 0xACu);
        f27 = fmaf(f29, f31, f27);
        f7 = nlp_lf(row + 0x94u);
        f12 = fmaf(f11, f12, f0);
        f29 = nlp_lf(a + 8u);
        f11 = fmaf(f7, f10, f28);
        f0 = nlp_lf(b + 0x18u);
        f10 = fmaf(f4, f29, f26);
        f12 = fmaf(f13, f0, f12);
        f10 = (f10 + f27);
        f11 = (f11 + f12);
        f0 = nlp_lf(row + 0xE8u);
        f11 = (f10 - f11);
        f12 = nlp_lf(row + 0x98u);
        f11 = (f0 - f11);
        f0 = nlp_lf(row + 0xA8u);
        f13 = nlp_lf(row + 0x88u);
        f27 = (f11 * f12);
        f11 = nlp_lf(row + 0xB8u);
        f28 = nlp_lf(row + 0xDCu);
        f0 = -ppc_f32_rounded(fmaf(f13, f0, -f27));
        f10 = nlp_lf(row + 0xD8u);
        f0 = -ppc_f32_rounded(fmaf(f28, f11, -f0));
        f12 = nlp_lf(row + 0xC8u);
        f11 = -ppc_f32_rounded(fmaf(f10, f11, -f27));
        f27 = (f12 * f0);
        f0 = (f28 + f27);
        const uint32_t wmax = nlp_ld32(row + 0xE0u);
        f12 = fmaf(f12, f11, f10);
        st32(row + 0xD8u, f32_as_u32(f12));
        float delta;
        if (nlp_clamp(row, wmax, f28, f0, f27, &delta)) {
            if (i >= last) break;
            continue;
        }
        const uint32_t flags = ld8(row + 2u);
        const double magic = nlp_magic();
        const float sa = (float)(nlp_bit_to_f((flags >> 4) & 1u, magic));
        const float ka = (delta * sa);
        const float ma = nlp_lf(a + 0x2Cu);
        const float ja = (ka * ma);
        /* body A linear velocity += axis * delta * invMassA, angular += angular axis * delta */
        const float l0 = fmaf(f6, ja, f3), l1 = fmaf(f5, ja, f30), l2 = fmaf(f4, ja, f29);
        st32(a + 0u, f32_as_u32(l0));
        st32(a + 4u, f32_as_u32(l1));
        st32(a + 8u, f32_as_u32(l2));
        const float g0 = nlp_lf(row + 0xBCu), g1 = nlp_lf(row + 0xC0u);
        const float t0 = (g0 * ka);
        const float g2 = nlp_lf(row + 0xC4u);
        const float w1 = fmaf(g1, ka, f1);
        const float t2 = (g2 * ka);
        const double magic2 = nlp_magic();
        const float w0 = (f2 + t0);
        const float sb = (float)(nlp_bit_to_f((flags >> 5) & 1u, magic2));
        const float w2 = (f31 + t2);
        st32(a + 0x10u, f32_as_u32(w0));
        st32(a + 0x14u, f32_as_u32(w1));
        st32(a + 0x18u, f32_as_u32(w2));
        /* body B */
        const float kb = (delta * sb);
        const float mb = nlp_lf(b + 0x2Cu);
        const float v0 = nlp_lf(b + 0u);
        const float jb = (kb * mb);
        const float v1 = nlp_lf(b + 4u);
        const float n0 = -ppc_f32_rounded(fmaf(f9, jb, -v0));
        const float v2 = nlp_lf(b + 8u);
        const float n1 = -ppc_f32_rounded(fmaf(f8, jb, -v1));
        const float n2 = -ppc_f32_rounded(fmaf(f7, jb, -v2));
        st32(b + 0u, f32_as_u32(n0));
        st32(b + 4u, f32_as_u32(n1));
        st32(b + 8u, f32_as_u32(n2));
        const float h0 = nlp_lf(row + 0xCCu), h1 = nlp_lf(row + 0xD0u);
        const float u0 = (h0 * kb);
        const float y0 = nlp_lf(b + 0x10u);
        const float u1 = (h1 * kb);
        const float h2 = nlp_lf(row + 0xD4u);
        const float z0 = (y0 - u0);
        const float y1 = nlp_lf(b + 0x14u);
        const float u2 = (h2 * kb);
        const float y2 = nlp_lf(b + 0x18u);
        const float z1 = (y1 - u1);
        const float z2 = (y2 - u2);
        st32(b + 0x10u, f32_as_u32(z0));
        st32(b + 0x14u, f32_as_u32(z1));
        st32(b + 0x18u, f32_as_u32(z2));
        if (i >= last) break;
    }
    c->r[3] = last * 0xECu + 0xECu;
}

#endif
