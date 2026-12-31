/* SPDX-License-Identifier: LicenseRef-TBD-by-USER
 *
 * The Wii native-function library's host bodies (translate/wii_nativelib.py places them in SWHD's generated code).
 * Each body does what the translation of the game's function does, in the same order of loads and stores and with
 * the same arithmetic (doubles, to_single at the same points, the same NaN-keeping and denormal-flushing
 * conversions), so the guest sees the same bytes and registers. What it leaves out is the translation's per-access
 * cost: a hardware check per access (with a call on its cold side, which forces float locals onto the host stack),
 * the window's address read again, the GQR test per psq access. In their place a body checks once, on entry, that
 * nothing it will touch is in the hardware block (and that GQR0 is plain floats for the psq rows); if not it returns 0
 * and the caller runs the game's code (s_X_game) instead. Written from the behaviour; nothing is copied.
 *
 * Run-time words (wii_nativelib.c): WII_NATIVE=0, WII_NATIVE_OFF=row,row, WII_NATIVE_<ROW>=0|1, WII_NATIVE_COUNT=1. */
#pragma once
#include "swhd_ppc.h"

/* ---- run-time row state (wii_nativelib.c) ---- */
extern volatile unsigned char wii_nl_state[];  /* 0 undecided, 1 on, 2 off */
extern volatile unsigned char wii_nl_count;
int wii_nl_on(int row);
void wii_nl_hit(int row);
void wii_nl_fallback(int row);
#define NL_FALLBACK(row) do { if (__builtin_expect(wii_nl_count, 0)) wii_nl_fallback(row); } while (0)

/* ---- guarded memory: one check per range, then plain accesses through a base held in a register ---- */
/* [a, a + n) is memory: no wrap, inside one 128 MiB block (so one is_hardware test covers it), not the hardware */
static inline int nl_range_ok(uint32_t a, uint64_t n) {
    if (n == 0) return 1;
    uint64_t end = (uint64_t)a + n - 1;
    return end <= 0xFFFFFFFFull && (a >> 27) == (uint32_t)(end >> 27) && !is_hardware(a);
}
static inline int nl_apart(uint32_t a, uint64_t an, uint32_t b, uint64_t bn) {  /* as memory sees them: the window */
    a &= 0x3fffffffu; b &= 0x3fffffffu;                                          /* masks 0x3fffffff (mirrors alias) */
    return (uint64_t)a + an <= b || (uint64_t)b + bn <= a;
}
static inline __attribute__((always_inline)) uint32_t nl_rd32(uint8_t* base, uint32_t a) {
    uint32_t v; memcpy(&v, base + (a & 0x3fffffffu), 4); return __builtin_bswap32(v);
}
static inline __attribute__((always_inline)) void nl_wr32(uint8_t* base, uint32_t a, uint32_t v) {
    v = __builtin_bswap32(v); memcpy(base + (a & 0x3fffffffu), &v, 4);
}
static inline __attribute__((always_inline)) uint64_t nl_rd64(uint8_t* base, uint32_t a) {
    uint64_t v; memcpy(&v, base + (a & 0x3fffffffu), 8); return __builtin_bswap64(v);
}
/* lfs: the float's bits kept even for a NaN (cpu.h single_to_double) */
static inline __attribute__((always_inline)) double nl_ldf(uint8_t* base, uint32_t a) { return single_to_double(nl_rd32(base, a)); }
/* stfs as SWHD writes it for a known single: a C cast */
static inline __attribute__((always_inline)) void nl_stf_cast(uint8_t* base, uint32_t a, double d) { nl_wr32(base, a, f32_as_u32((float)d)); }
/* stfs as stf32: a NaN's bits rearranged, as the processor does */
static inline __attribute__((always_inline)) void nl_stf(uint8_t* base, uint32_t a, double d) { nl_wr32(base, a, double_to_single(d)); }
/* psq_st of plain floats: denormals flushed */
static inline __attribute__((always_inline)) void nl_stf_flush(uint8_t* base, uint32_t a, double d) { nl_wr32(base, a, double_to_single_flushed(d)); }
/* GQR0 converts plain floats both ways (the type field < 4, as psq_load_l / psq_store_l test) */
static inline int nl_gqr0_floats(const Cpu* c) {
    uint32_t g = c->spr[912];
    return ((g >> 16) & 7) < 4 && (g & 7) < 4;
}

/* ---- WII_RECOMP_AX_FX_FAST=1 (Switch: NX_WII_AX_FX_FAST=1; kirbyaxframe): the reverb's samples in single precision ----
 * The reverb frame runs in the AX interrupt on the game's thread. Its per-sample loop (below) works in doubles with a
 * to_single after every operation, as the game's code does: each step is an operation, a conversion to float and one
 * back (three dependent instructions), and the three channels' chains wait on memory accesses the compiler cannot
 * move past each other. nl_reverb_frame_f32 does the same samples:
 *  - in float arithmetic. Every value the loop computes is a float (loads are singles, every result is rounded by
 *    to_single, the gains are singles or to_single results), and a +, - or * of two floats computed in double and then
 *    rounded to float equals the float operation (a product of two floats is exact in a double; for a sum 53 >= 2 * 24
 *    + 2 makes the double rounding innocuous, subnormal results included: sums near the bottom of the range are exact).
 *    NaNs: both widths pick and quiet the same operand, and a float NaN's bits survive the conversions both ways, so
 *    the stored bits and the registers left are the double loop's. Flushing (FZ / DAZ) treats both alike.
 *  - with the three channels as lanes of a vector (one operation for the three; lane 3 idle), and every load of a
 *    sample before any of its stores. That is the game's order of memory effects only when nothing a sample writes is
 *    something it reads: so every line, the three buffers, the send, the second bus and the zero constant must lie
 *    apart (as memory sees them: the mirrors masked), or it returns 0 with nothing written and the double loop runs.
 *    Measured [kirbyaxframe]: A57 model (llvm-mca) 838 -> 230 cycles a sample; M4 4.1 -> 1.25 us a frame.
 * Off unless the word is "1" (wii_nativelib.c reads it with the rows' words). Not where floats evaluate wider. */
extern volatile unsigned char wii_nl_ax_fx_fast;  /* 1 on; 2 check: both loops on every frame, compared (wii_nativelib.c) */
/* the check (word 2, dev runs): the spans' bytes before; the single-precision loop's bytes and state after; then the
 * double loop runs on the bytes as they were and its result is compared (NaN against NaN alike) */
void wii_nl_fx_save(const uint8_t* B, const uint64_t* lo, const uint64_t* hi, const uint8_t* ints, int n);
void wii_nl_fx_swap(uint8_t* B, const uint32_t* state, int words);
void wii_nl_fx_compare(const uint8_t* B, const uint32_t* state, int words);
#ifndef NL_REVERB_F32_HIT
#define NL_REVERB_F32_HIT() ((void)0)  /* tests count the frames the single-precision loop took */
#endif
#if defined(__FLT_EVAL_METHOD__) && __FLT_EVAL_METHOD__ != 0
#define NL_REVERB_F32 0
#else
#define NL_REVERB_F32 1
#endif
static inline __attribute__((always_inline)) float nl_ldp(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return u32_as_f32(__builtin_bswap32(v)); }
static inline __attribute__((always_inline)) uint32_t nl_rdp(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline __attribute__((always_inline)) void nl_wrp(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* three floats from big-endian words, as a vector (lanes 0-2; lane 3 zero), and back. GCC / Clang vector types:
 * NEON on the Switch and Apple, SSE on x86-64; IEEE single operations per lane, under the same FPCR / MXCSR. */
typedef float NlV4 __attribute__((vector_size(16)));
typedef uint32_t NlV4u __attribute__((vector_size(16)));
static inline __attribute__((always_inline)) NlV4u nl_v_swap(NlV4u u) {
    return (u >> 24) | ((u >> 8) & 0xff00u) | ((u << 8) & 0xff0000u) | (u << 24);
}
static inline __attribute__((always_inline)) NlV4 nl_v_splat(float f) { const NlV4 v = {f, f, f, f}; return v; }
static inline __attribute__((always_inline)) NlV4 nl_v_bits(uint32_t a, uint32_t b, uint32_t c) {
    const NlV4u u = {a, b, c, 0};
    return (NlV4)u;
}
static inline __attribute__((always_inline)) NlV4 nl_v_ld(const uint8_t* a, const uint8_t* b, const uint8_t* c) {
    uint32_t x, y, z;
    memcpy(&x, a, 4); memcpy(&y, b, 4); memcpy(&z, c, 4);
    const NlV4u u = {x, y, z, 0};
    return (NlV4)nl_v_swap(u);
}
static inline __attribute__((always_inline)) void nl_v_st(uint8_t* a, uint8_t* b, uint8_t* c, NlV4 v) {
    const NlV4u u = nl_v_swap((NlV4u)v);
    const uint32_t x = u[0], y = u[1], z = u[2];
    memcpy(a, &x, 4); memcpy(b, &y, 4); memcpy(c, &z, 4);
}
/* n spans [lo, hi) as memory sees them: none overlaps another (sorted in place, with their tags) */
static inline int nl_spans_apart(uint64_t* lo, uint64_t* hi, uint8_t* tag, int n) {
    for (int i = 1; i < n; i++) {
        const uint64_t l = lo[i], h = hi[i];
        const uint8_t g = tag[i];
        int j = i;
        while (j > 0 && lo[j - 1] > l) { lo[j] = lo[j - 1]; hi[j] = hi[j - 1]; tag[j] = tag[j - 1]; j--; }
        lo[j] = l; hi[j] = h; tag[j] = g;
    }
    for (int i = 1; i < n; i++)
        if (hi[i - 1] > lo[i]) return 0;
    return 1;
}
/* the reverb's 96 samples (nl_axfx_reverb_kernel's loop): the same arguments the loop uses, updated as it leaves them.
 * snd / bus: NULL when there is no send / second bus. Returns 0 (nothing done) when the spans are not apart. */
static inline int nl_reverb_frame_f32(uint8_t* B, uint32_t zero_at, double magic, double f4d, double f5d, double f6d, uint32_t st, uint32_t elen, uint32_t plen,
                                      const uint32_t clen[3], const uint32_t alen[2], const uint32_t llen[3],
                                      const uint32_t eb[3], const uint32_t pb[3], const uint32_t cb[3][3], const uint32_t ab[3][2],
                                      const uint32_t lb[3], uint32_t in[3], uint32_t* snd, uint32_t* bus, uint32_t* r3,
                                      uint32_t ei[3], uint32_t* pi, uint32_t ci[3], uint32_t ai[2], uint32_t li[3], uint32_t lp[3],
                                      double* f2_0, double* f2_1) {
    if (!NL_REVERB_F32) return 0;
    const uint32_t N = 96, BUF = 96 * 4;
    uint64_t lo[34], hi[34];
    uint8_t ints[34];  /* 1: int32 samples (the buffers), 0: floats (the lines, the zero) */
    int n = 0, is_buf = 0;
#define NL_SPAN(a, bytes) (lo[n] = (a) & 0x3fffffffu, hi[n] = lo[n] + (uint64_t)(bytes), ints[n] = (bytes) == BUF && is_buf, n++)
    for (int ch = 0; ch < 3; ch++) {
        NL_SPAN(eb[ch], 4ull * elen);
        if (plen) NL_SPAN(pb[ch], 4ull * plen);
        for (int k = 0; k < 3; k++) NL_SPAN(cb[ch][k], 4ull * clen[k]);
        for (int k = 0; k < 2; k++) NL_SPAN(ab[ch][k], 4ull * alen[k]);
        NL_SPAN(lb[ch], 4ull * llen[ch]);
        is_buf = 1;
        NL_SPAN(in[ch], BUF);
        if (snd) NL_SPAN(snd[ch], BUF);
        if (bus) NL_SPAN(bus[ch], BUF);
        is_buf = 0;
    }
    NL_SPAN(zero_at, 4);
#undef NL_SPAN
    if (!nl_spans_apart(lo, hi, ints, n)) return 0;
    NL_REVERB_F32_HIT();
    if (__builtin_expect(wii_nl_ax_fx_fast == 2, 0)) wii_nl_fx_save(B, lo, hi, ints, n);
    /* the constants as floats, from their bits (a signalling NaN kept, as single_to_double keeps it) */
    const float eg0 = nl_ldp(B + ((st + 0x20) & 0x3fffffffu)), eg1 = nl_ldp(B + ((st + 0x24) & 0x3fffffffu));
    const float eg2 = nl_ldp(B + ((st + 0x28) & 0x3fffffffu));
    const float cg[3] = {nl_ldp(B + ((st + 0x8C) & 0x3fffffffu)), nl_ldp(B + ((st + 0x90) & 0x3fffffffu)), nl_ldp(B + ((st + 0x94) & 0x3fffffffu))};
    const float f3 = nl_ldp(B + ((st + 0xF8) & 0x3fffffffu)), f1 = nl_ldp(B + ((st + 0x108) & 0x3fffffffu));
    const float og = nl_ldp(B + ((st + 0x140) & 0x3fffffffu)), bg = bus ? nl_ldp(B + ((st + 0x144) & 0x3fffffffu)) : 0.0f;
    const float zero = nl_ldp(B + (zero_at & 0x3fffffffu));  /* the loop reads it every sample; nothing writes it (apart) */
    const float f4 = (float)f4d, f5 = (float)f5d, f6 = (float)f6d;  /* to_single results: exact as floats */
    uint8_t *E[3], *P[3], *C[3][3], *A[3][2], *L[3], *I[3], *S[3], *O[3];
    for (int ch = 0; ch < 3; ch++) {
        E[ch] = B + (eb[ch] & 0x3fffffffu);
        P[ch] = B + (pb[ch] & 0x3fffffffu);
        for (int k = 0; k < 3; k++) C[ch][k] = B + (cb[ch][k] & 0x3fffffffu);
        for (int k = 0; k < 2; k++) A[ch][k] = B + (ab[ch][k] & 0x3fffffffu);
        L[ch] = B + (lb[ch] & 0x3fffffffu);
        I[ch] = B + (in[ch] & 0x3fffffffu);
        S[ch] = snd ? B + (snd[ch] & 0x3fffffffu) : NULL;
        O[ch] = bus ? B + (bus[ch] & 0x3fffffffu) : NULL;
    }
    uint32_t ix[3] = {ei[0], ei[1], ei[2]}, cx[3] = {ci[0], ci[1], ci[2]}, ax[2] = {ai[0], ai[1]}, lx[3] = {li[0], li[1], li[2]};
    uint32_t px = *pi;
    /* the three channels as lanes 0-2 of a vector (lane 3 idle, zeros): one vector operation does the three channels'
     * float operations, each lane rounded as its own scalar operation would be */
    const NlV4 vg0 = nl_v_splat(eg0), vg1 = nl_v_splat(eg1), vg2 = nl_v_splat(eg2), vf3 = nl_v_splat(f3), vf1 = nl_v_splat(f1);
    const NlV4 vf4 = nl_v_splat(f4), vf5 = nl_v_splat(f5), vzero = nl_v_splat(zero);
    const NlV4 vcg[3] = {nl_v_splat(cg[0]), nl_v_splat(cg[1]), nl_v_splat(cg[2])};
    NlV4 vlp = nl_v_bits(lp[0], lp[1], lp[2]);
    double r2_0 = *f2_0, r2_1 = *f2_1;
    for (uint32_t s = 0; s < N; s++) {
        /* every load of the sample */
        float x11[3];
        for (int ch = 0; ch < 3; ch++) {
            uint32_t x = nl_rdp(I[ch] + 4u * s);
            if (snd) x = nl_rdp(S[ch] + 4u * s) + x;
            x11[ch] = (float)(u64_as_f64(0x4330000000000000ull | (x ^ 0x80000000u)) - magic);
        }
        const NlV4 vx = {x11[0], x11[1], x11[2], 0.0f};
        const uint32_t e0 = 4u * ix[0], e1 = 4u * ix[1], e2 = 4u * ix[2];
        const NlV4 ve0 = nl_v_ld(E[0] + e0, E[1] + e0, E[2] + e0), ve1 = nl_v_ld(E[0] + e1, E[1] + e1, E[2] + e1);
        const NlV4 ve2 = nl_v_ld(E[0] + e2, E[1] + e2, E[2] + e2);
        const uint32_t p0 = 4u * px;
        const NlV4 vpd = plen ? nl_v_ld(P[0] + p0, P[1] + p0, P[2] + p0) : vx;
        NlV4 vcm[3];
        for (int k = 0; k < 3; k++) {
            const uint32_t o = 4u * cx[k];
            vcm[k] = nl_v_ld(C[0][k] + o, C[1][k] + o, C[2][k] + o);
        }
        const uint32_t a0o = 4u * ax[0], a1o = 4u * ax[1];
        const NlV4 va0 = nl_v_ld(A[0][0] + a0o, A[1][0] + a0o, A[2][0] + a0o), va1 = nl_v_ld(A[0][1] + a1o, A[1][1] + a1o, A[2][1] + a1o);
        const NlV4 vla = nl_v_ld(L[0] + 4u * lx[0], L[1] + 4u * lx[1], L[2] + 4u * lx[2]);
        float t[3];
        {
            /* the double loop's operations, operands in its order */
            NlV4 f8 = vg0 * ve0, f2 = vg1 * ve1, f7 = vg2 * ve2;
            nl_v_st(E[0] + e2, E[1] + e2, E[2] + e2, vx);
            f2 = f8 + f2;
            f2 = f7 + f2;
            if (plen) nl_v_st(P[0] + p0, P[1] + p0, P[2] + p0, vx);
            NlV4 f10 = vzero;
            for (int k = 0; k < 3; k++) {
                f8 = vcm[k];
                f7 = f8 * vcg[k];
                f10 = f10 + f8;
                f7 = vpd + f7;
                const uint32_t o = 4u * cx[k];
                nl_v_st(C[0][k] + o, C[1][k] + o, C[2][k] + o, f7);
            }
            f8 = va0;
            f7 = f8 * vf3;
            f7 = f10 + f7;
            nl_v_st(A[0][0] + a0o, A[1][0] + a0o, A[2][0] + a0o, f7);
            f7 = f7 * vf3;
            f8 = f8 - f7;
            NlV4 f9 = va1;
            f7 = f9 * vf3;
            f7 = f8 + f7;
            nl_v_st(A[0][1] + a1o, A[1][1] + a1o, A[2][1] + a1o, f7);
            f8 = f7 * vf3;
            f7 = vlp;
            f8 = f9 - f8;
            f7 = vf1 * f7;
            f8 = vf4 * f8;
            f9 = f8 + f7;
            vlp = f9;
            f8 = vla;
            f7 = f8 * vf3;
            f7 = f9 + f7;
            nl_v_st(L[0] + 4u * lx[0], L[1] + 4u * lx[1], L[2] + 4u * lx[2], f7);
            f7 = f7 * vf3;
            f7 = f8 - f7;
            f7 = f7 * vf5;
            f2 = f7 + f2;
            t[0] = f2[0]; t[1] = f2[1]; t[2] = f2[2];
        }
        /* mix and out */
        float f2 = t[1] + t[2], f7 = t[0] + t[2];
        float f9 = f2 * f6, f8 = f7 * f6;
        const float f13 = t[0] + t[1];
        f9 = t[0] + f9;
        f8 = t[1] + f8;
        f7 = f13 * f6;
        f7 = t[2] + f7;
        nl_wrp(I[0] + 4u * s, (uint32_t)ppc_fctiwz((double)(f9 * og)));
        nl_wrp(I[1] + 4u * s, (uint32_t)ppc_fctiwz((double)(f8 * og)));
        f2 = f7 * og;
        r2_1 = (double)f2;
        r2_0 = u64_as_f64(ppc_fctiwz((double)f2));
        nl_wrp(I[2] + 4u * s, (uint32_t)f64_as_u64(r2_0));
        if (bus) {
            nl_wrp(O[0] + 4u * s, (uint32_t)ppc_fctiwz((double)(f9 * bg)));
            nl_wrp(O[1] + 4u * s, (uint32_t)ppc_fctiwz((double)(f8 * bg)));
            f2 = f7 * bg;
            r2_1 = (double)f2;
            r2_0 = u64_as_f64(ppc_fctiwz((double)f2));
            nl_wrp(O[2] + 4u * s, (uint32_t)f64_as_u64(r2_0));
        }
        for (int k = 0; k < 3; k++) if (++ix[k] >= elen) ix[k] = 0;
        if (plen && ++px >= plen) px = 0;
        for (int k = 0; k < 3; k++) if (++cx[k] >= clen[k]) cx[k] = 0;
        for (int k = 0; k < 2; k++) if (++ax[k] >= alen[k]) ax[k] = 0;
        for (int ch = 0; ch < 3; ch++) if (++lx[ch] >= llen[ch]) lx[ch] = 0;
    }
    /* what the double loop leaves: pointers past the buffers, indices, lowpass values, f2 */
    for (int k = 0; k < 3; k++) {
        in[k] += BUF;
        if (snd) snd[k] += BUF;
        if (bus) bus[k] += BUF;
        ei[k] = ix[k]; ci[k] = cx[k]; li[k] = lx[k];
        lp[k] = f32_as_u32(vlp[k]);
    }
    ai[0] = ax[0]; ai[1] = ax[1];
    *pi = px;
    if (bus) *r3 += BUF;
    *f2_0 = r2_0; *f2_1 = r2_1;
    return 1;
}

/* ---- axfx_reverb_kernel: the RVL SDK AX effects reverb, one 3 ms frame (96 samples) of three channels ----
 * r3: the three aux buffers (int32 samples; read, then overwritten with the wet result), r4: the effect's state:
 *   +0x00 early line per channel, +0x0C/+0x10/+0x14 its three tap indices, +0x18 its length, +0x20..+0x28 tap gains;
 *   +0x2C predelay line per channel, +0x38 index, +0x3C length (0 = none);
 *   +0x44 three comb lines per channel (12 bytes a channel), +0x68..+0x70 indices, +0x74..+0x7C lengths, +0x8C..+0x94 gains;
 *   +0x98 two allpass lines per channel (8 bytes a channel), +0xB0/+0xB4 indices, +0xB8/+0xBC lengths;
 *   +0xC8 a last allpass line per channel, +0xD4 its index and +0xE0 its length per channel; +0xF8 allpass gain;
 *   +0xFC lowpass state per channel, +0x108 lowpass coefficient; +0x10C busy flags (set: clear bit 1 and do nothing);
 *   +0x12C, +0x134 mix gains; +0x138 a send (three buffers added to the input), +0x13C a second output bus
 *   (three buffers), +0x140 / +0x144 output gains.
 * The k_* are the small-data (r2) displacements of the constants the game's code reads (1.0, two gains, the
 * int-to-double magic, 0.0). */
static inline int nl_axfx_reverb_kernel(Cpu* c, int32_t k_one, int32_t k_k1, int32_t k_k2, int32_t k_magic, int32_t k_zero) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t r1 = c->r[R1], r2 = c->r[2], st = c->r[4], r3_in = c->r[3];
    if (!nl_range_ok(st, 0x148)) return 0;
    const uint32_t busy = nl_rd32(B, st + 0x10C);
    if (busy) {
        nl_wr32(B, r1 + 4, c->lr);
        nl_wr32(B, st + 0x10C, busy & 0xFFFFFFFDu);
        return 1;
    }
    /* everything the frame will touch, checked before anything is written */
    if (!nl_range_ok(r3_in, 12)) return 0;
    if (!nl_range_ok(r2 + (uint32_t)k_one, 4) || !nl_range_ok(r2 + (uint32_t)k_k1, 4) || !nl_range_ok(r2 + (uint32_t)k_k2, 4) ||
        !nl_range_ok(r2 + (uint32_t)k_magic, 8) || !nl_range_ok(r2 + (uint32_t)k_zero, 4)) return 0;
    const uint32_t N = 96, BUF = 96 * 4;
    uint32_t in[3], snd[3] = {0, 0, 0}, bus[3] = {0, 0, 0};
    const uint32_t send = nl_rd32(B, st + 0x138), outb = nl_rd32(B, st + 0x13C);
    for (int k = 0; k < 3; k++) in[k] = nl_rd32(B, r3_in + 4u * k);
    if (send) {
        if (!nl_range_ok(send, 12)) return 0;
        for (int k = 0; k < 3; k++) snd[k] = nl_rd32(B, send + 4u * k);
    }
    if (outb) {
        if (!nl_range_ok(outb, 12)) return 0;
        for (int k = 0; k < 3; k++) bus[k] = nl_rd32(B, outb + 4u * k);
    }
    for (int k = 0; k < 3; k++) {
        if (!nl_range_ok(in[k], BUF) || !nl_apart(in[k], BUF, st, 0x148)) return 0;
        if (send && (!nl_range_ok(snd[k], BUF) || !nl_apart(snd[k], BUF, st, 0x148))) return 0;
        if (outb && (!nl_range_ok(bus[k], BUF) || !nl_apart(bus[k], BUF, st, 0x148))) return 0;
    }
    /* lines: (base, length) and indices below their lengths (an index that starts below stays below) */
    const uint32_t elen = nl_rd32(B, st + 0x18), plen = nl_rd32(B, st + 0x3C);
    uint32_t ei[3], ci[3], ai[2], pi = nl_rd32(B, st + 0x38), li[3];
    uint32_t clen[3], alen[2], llen[3];
    uint32_t eb[3], pb[3], cb[3][3], ab[3][2], lb[3];
    for (int k = 0; k < 3; k++) {
        ei[k] = nl_rd32(B, st + 0x0C + 4u * k);
        ci[k] = nl_rd32(B, st + 0x68 + 4u * k);
        clen[k] = nl_rd32(B, st + 0x74 + 4u * k);
        li[k] = nl_rd32(B, st + 0xD4 + 4u * k);
        llen[k] = nl_rd32(B, st + 0xE0 + 4u * k);
        if (ei[k] >= elen || ci[k] >= clen[k] || li[k] >= llen[k]) return 0;
    }
    for (int k = 0; k < 2; k++) {
        ai[k] = nl_rd32(B, st + 0xB0 + 4u * k);
        alen[k] = nl_rd32(B, st + 0xB8 + 4u * k);
        if (ai[k] >= alen[k]) return 0;
    }
    if (plen && pi >= plen) return 0;
#define NL_LINE_OK(b, n) (nl_range_ok((b), 4ull * (n)) && nl_apart((b), 4ull * (n), st, 0x148))
    for (int ch = 0; ch < 3; ch++) {
        eb[ch] = nl_rd32(B, st + 4u * ch);
        pb[ch] = nl_rd32(B, st + 0x2C + 4u * ch);
        lb[ch] = nl_rd32(B, st + 0xC8 + 4u * ch);
        if (!NL_LINE_OK(eb[ch], elen) || (plen && !NL_LINE_OK(pb[ch], plen)) || !NL_LINE_OK(lb[ch], llen[ch])) return 0;
        for (int k = 0; k < 3; k++) {
            cb[ch][k] = nl_rd32(B, st + 0x44 + 12u * ch + 4u * k);
            if (!NL_LINE_OK(cb[ch][k], clen[k])) return 0;
        }
        for (int k = 0; k < 2; k++) {
            ab[ch][k] = nl_rd32(B, st + 0x98 + 8u * ch + 4u * k);
            if (!NL_LINE_OK(ab[ch][k], alen[k])) return 0;
        }
    }
#undef NL_LINE_OK
    /* the frame, as the game's code runs it */
    nl_wr32(B, r1 + 4, c->lr);
    const double one = nl_ldf(B, r2 + (uint32_t)k_one);
    const double f1 = nl_ldf(B, st + 0x108);            /* lowpass coefficient */
    const double f4 = to_single(one - f1);
    const double f5 = to_single(nl_ldf(B, r2 + (uint32_t)k_k1) * nl_ldf(B, st + 0x134));
    const double f3 = nl_ldf(B, st + 0xF8);             /* allpass gain */
    const double f6 = to_single(nl_ldf(B, r2 + (uint32_t)k_k2) * nl_ldf(B, st + 0x12C));
    const double magic = u64_as_f64(nl_rd64(B, r2 + (uint32_t)k_magic));
    const double eg0 = nl_ldf(B, st + 0x20), eg1 = nl_ldf(B, st + 0x24), eg2 = nl_ldf(B, st + 0x28);
    const double cg[3] = {nl_ldf(B, st + 0x8C), nl_ldf(B, st + 0x90), nl_ldf(B, st + 0x94)};
    const double og = nl_ldf(B, st + 0x140);
    const double bg = outb ? nl_ldf(B, st + 0x144) : 0.0;
    uint32_t lp[3] = {nl_rd32(B, st + 0xFC), nl_rd32(B, st + 0x100), nl_rd32(B, st + 0x104)};
    double f2_0 = c->f[2], f2_1 = c->p[2];
    uint32_t r3 = send ? snd[1] : r3_in;
    if (outb) r3 = bus[0];
    int fx_check = 0;
    if (wii_nl_ax_fx_fast == 2) {  /* the check: the single-precision loop on copies, then the double loop for real */
        uint32_t k_in[3] = {in[0], in[1], in[2]}, k_snd[3] = {snd[0], snd[1], snd[2]}, k_bus[3] = {bus[0], bus[1], bus[2]};
        uint32_t k[20] = {r3, ei[0], ei[1], ei[2], pi, ci[0], ci[1], ci[2], ai[0], ai[1], li[0], li[1], li[2], lp[0], lp[1], lp[2]};
        double k_f2_0 = f2_0, k_f2_1 = f2_1;
        fx_check = nl_reverb_frame_f32(B, r2 + (uint32_t)k_zero, magic, f4, f5, f6, st, elen, plen, clen, alen, llen, eb, pb, cb, ab, lb,
                                       k_in, send ? k_snd : NULL, outb ? k_bus : NULL, &k[0], &k[1], &k[4], &k[5], &k[8], &k[10], &k[13],
                                       &k_f2_0, &k_f2_1);
        memcpy(&k[16], &k_f2_0, 8); memcpy(&k[18], &k_f2_1, 8);
        if (fx_check) wii_nl_fx_swap(B, k, 20);
    } else
    if (wii_nl_ax_fx_fast && nl_reverb_frame_f32(B, r2 + (uint32_t)k_zero, magic, f4, f5, f6, st, elen, plen, clen, alen, llen, eb, pb, cb, ab, lb,
                                                 in, send ? snd : NULL, outb ? bus : NULL, &r3, ei, &pi, ci, ai, li, lp, &f2_0, &f2_1)) {
        goto nl_reverb_done;  /* WII_RECOMP_AX_FX_FAST: the samples done in single precision (the same bytes and registers) */
    }
    for (uint32_t s = 0; s < N; s++) {
        uint32_t tmp[3];
        for (int ch = 0; ch < 3; ch++) {
            uint32_t x = nl_rd32(B, in[ch]);
            if (send) { x = nl_rd32(B, snd[ch]) + x; snd[ch] += 4; }
            const double f11 = to_single(u64_as_f64(0x4330000000000000ull | (x ^ 0x80000000u)) - magic);
            /* early taps; the input goes in at the third */
            const uint32_t e = eb[ch];
            double f8 = nl_ldf(B, e + 4u * ei[0]);
            double f2 = nl_ldf(B, e + 4u * ei[1]);
            f8 = to_single(eg0 * f8);
            double f9 = nl_ldf(B, e + 4u * ei[2]);
            f2 = to_single(eg1 * f2);
            nl_stf(B, e + 4u * ei[2], f11);
            double f7 = to_single(eg2 * f9);
            f2 = to_single(f8 + f2);
            f2 = to_single(f7 + f2);
            /* predelay */
            if (plen) {
                const uint32_t p = pb[ch] + 4u * pi;
                f9 = nl_ldf(B, p);
                nl_stf(B, p, f11);
            } else {
                f9 = f11;
            }
            /* three combs */
            double f10 = nl_ldf(B, r2 + (uint32_t)k_zero);
            for (int k = 0; k < 3; k++) {
                const uint32_t a = cb[ch][k] + 4u * ci[k];
                f8 = nl_ldf(B, a);
                f7 = to_single(f8 * cg[k]);
                f10 = to_single(f10 + f8);
                f7 = to_single(f9 + f7);
                nl_stf_cast(B, a, f7);
            }
            /* two allpass */
            uint32_t a = ab[ch][0] + 4u * ai[0];
            f8 = nl_ldf(B, a);
            f7 = to_single(f8 * f3);
            f7 = to_single(f10 + f7);
            nl_stf_cast(B, a, f7);
            f7 = to_single(f7 * f3);
            f8 = to_single(f8 - f7);
            a = ab[ch][1] + 4u * ai[1];
            f9 = nl_ldf(B, a);
            f7 = to_single(f9 * f3);
            f7 = to_single(f8 + f7);
            nl_stf_cast(B, a, f7);
            f8 = to_single(f7 * f3);
            /* lowpass */
            f7 = single_to_double(lp[ch]);
            f8 = to_single(f9 - f8);
            f7 = to_single(f1 * f7);
            f8 = to_single(f4 * f8);
            f9 = to_single(f8 + f7);
            lp[ch] = f32_as_u32((float)f9);
            /* last allpass */
            a = lb[ch] + 4u * li[ch];
            f8 = nl_ldf(B, a);
            f7 = to_single(f8 * f3);
            f7 = to_single(f9 + f7);
            nl_stf_cast(B, a, f7);
            f7 = to_single(f7 * f3);
            if (++li[ch] >= llen[ch]) li[ch] = 0;
            f7 = to_single(f8 - f7);
            f7 = single_to_double(f32_as_u32((float)f7));
            f7 = to_single(f7 * f5);
            f2 = to_single(f7 + f2);
            tmp[ch] = f32_as_u32((float)f2);
        }
        /* mix and out */
        const double f10 = single_to_double(tmp[0]), f12 = single_to_double(tmp[1]), f11 = single_to_double(tmp[2]);
        double f2 = to_single(f12 + f11);
        double f7 = to_single(f10 + f11);
        double f9 = to_single(f2 * f6);
        double f8 = to_single(f7 * f6);
        const double f13 = to_single(f10 + f12);
        f9 = to_single(f10 + f9);
        f8 = to_single(f12 + f8);
        f7 = to_single(f13 * f6);
        f7 = to_single(f11 + f7);
        f2 = to_single(f9 * og);
        nl_wr32(B, in[0], (uint32_t)ppc_fctiwz(f2));
        f2 = to_single(f8 * og);
        nl_wr32(B, in[1], (uint32_t)ppc_fctiwz(f2));
        f2 = to_single(f7 * og);
        f2_1 = f2;
        f2_0 = u64_as_f64(ppc_fctiwz(f2));
        nl_wr32(B, in[2], (uint32_t)f64_as_u64(f2_0));
        in[0] += 4; in[1] += 4; in[2] += 4;
        if (outb) {
            f2 = to_single(f9 * bg);
            nl_wr32(B, bus[0], (uint32_t)ppc_fctiwz(f2));
            f2 = to_single(f8 * bg);
            nl_wr32(B, bus[1], (uint32_t)ppc_fctiwz(f2));
            f2 = to_single(f7 * bg);
            f2_1 = f2;
            f2_0 = u64_as_f64(ppc_fctiwz(f2));
            nl_wr32(B, bus[2], (uint32_t)f64_as_u64(f2_0));
            bus[0] += 4; bus[1] += 4; bus[2] += 4;
            r3 += 4;
        }
        for (int k = 0; k < 3; k++) if (++ei[k] >= elen) ei[k] = 0;
        if (plen && ++pi >= plen) pi = 0;
        for (int k = 0; k < 3; k++) if (++ci[k] >= clen[k]) ci[k] = 0;
        for (int k = 0; k < 2; k++) if (++ai[k] >= alen[k]) ai[k] = 0;
    }
    if (__builtin_expect(fx_check, 0)) {
        uint32_t k[20] = {r3, ei[0], ei[1], ei[2], pi, ci[0], ci[1], ci[2], ai[0], ai[1], li[0], li[1], li[2], lp[0], lp[1], lp[2]};
        memcpy(&k[16], &f2_0, 8); memcpy(&k[18], &f2_1, 8);
        wii_nl_fx_compare(B, k, 20);
    }
nl_reverb_done:
    /* the state's indices and lowpass values, as the game's code leaves them */
    for (int k = 0; k < 3; k++) {
        nl_wr32(B, st + 0x0C + 4u * k, ei[k]);
        nl_wr32(B, st + 0x68 + 4u * k, ci[k]);
        nl_wr32(B, st + 0xD4 + 4u * k, li[k]);
        nl_wr32(B, st + 0xFC + 4u * k, lp[k]);
    }
    for (int k = 0; k < 2; k++) nl_wr32(B, st + 0xB0 + 4u * k, ai[k]);
    if (plen) nl_wr32(B, st + 0x38, pi);
    /* the registers the translation writes back: r3 (the last buffer pointer it held), f1 (both halves), f2, ctr */
    c->r[3] = r3;
    c->f[1] = f1; c->p[1] = f1;
    c->f[2] = f2_0; c->p[2] = f2_1;
    c->ctr = 0;
    return 1;
}

/* ---- ps_mtx_concat: PSMTXConcat(a, b, ab): ab = a x b for 3x4 matrices of floats, paired singles ----
 * Loads and stores in the game's order (ab may be a or b). k_unit: the address of the (0, 0, 0, 1) row the code reads.
 * Writes back as the translation: f1 (a's second pair), f2, f14/f15/f31 second halves (the code saves and restores
 * only their first halves, as stfd/lfd do). */
static inline int nl_ps_mtx_concat(Cpu* c, uint32_t k_unit) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3], b = c->r[4], ab = c->r[5];
    if (!nl_gqr0_floats(c) || !nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;
#define NL_LD(p0, p1, ea) (p0 = nl_ldf(B, (ea)), p1 = nl_ldf(B, (ea) + 4))
#define NL_ST(p0, p1, ea) (nl_stf_flush(B, (ea), p0), nl_stf_flush(B, (ea) + 4, p1))
    double f0_0, f0_1, f1_0, f1_1, f2_0, f2_1, f3_0, f3_1, f4_0, f4_1, f5_0, f5_1, f6_0, f6_1, f7_0, f7_1, f8_0, f8_1;
    double f9_0, f9_1, f10_0, f10_1, f11_0, f11_1, f12_0, f12_1, f13_0, f13_1, f14_0, f14_1, f15_0, f15_1, f31_0, f31_1;
    double v0, v1;
    NL_LD(f0_0, f0_1, a);
    NL_LD(f6_0, f6_1, b);
    NL_LD(f7_0, f7_1, b + 8);
    NL_LD(f8_0, f8_1, b + 0x10);
    f12_0 = to_single(f6_0 * f0_0); f12_1 = to_single(f6_1 * f0_0);
    NL_LD(f2_0, f2_1, a + 0x10);
    f13_0 = to_single(f7_0 * f0_0); f13_1 = to_single(f7_1 * f0_0);
    NL_LD(f31_0, f31_1, k_unit);
    f14_0 = to_single(f6_0 * f2_0); f14_1 = to_single(f6_1 * f2_0);
    NL_LD(f9_0, f9_1, b + 0x18);
    f15_0 = to_single(f7_0 * f2_0); f15_1 = to_single(f7_1 * f2_0);
    NL_LD(f1_0, f1_1, a + 8);
    v0 = to_single(f8_0 * f0_1 + f12_0); v1 = to_single(f8_1 * f0_1 + f12_1); f12_0 = v0; f12_1 = v1;
    NL_LD(f3_0, f3_1, a + 0x18);
    v0 = to_single(f8_0 * f2_1 + f14_0); v1 = to_single(f8_1 * f2_1 + f14_1); f14_0 = v0; f14_1 = v1;
    NL_LD(f10_0, f10_1, b + 0x20);
    v0 = to_single(f9_0 * f0_1 + f13_0); v1 = to_single(f9_1 * f0_1 + f13_1); f13_0 = v0; f13_1 = v1;
    NL_LD(f11_0, f11_1, b + 0x28);
    v0 = to_single(f9_0 * f2_1 + f15_0); v1 = to_single(f9_1 * f2_1 + f15_1); f15_0 = v0; f15_1 = v1;
    NL_LD(f4_0, f4_1, a + 0x20);
    NL_LD(f5_0, f5_1, a + 0x28);
    v0 = to_single(f10_0 * f1_0 + f12_0); v1 = to_single(f10_1 * f1_0 + f12_1); f12_0 = v0; f12_1 = v1;
    v0 = to_single(f11_0 * f1_0 + f13_0); v1 = to_single(f11_1 * f1_0 + f13_1); f13_0 = v0; f13_1 = v1;
    v0 = to_single(f10_0 * f3_0 + f14_0); v1 = to_single(f10_1 * f3_0 + f14_1); f14_0 = v0; f14_1 = v1;
    v0 = to_single(f11_0 * f3_0 + f15_0); v1 = to_single(f11_1 * f3_0 + f15_1); f15_0 = v0; f15_1 = v1;
    NL_ST(f12_0, f12_1, ab);
    f2_0 = to_single(f6_0 * f4_0); f2_1 = to_single(f6_1 * f4_0);
    v0 = to_single(f31_0 * f1_1 + f13_0); v1 = to_single(f31_1 * f1_1 + f13_1); f13_0 = v0; f13_1 = v1;
    f0_0 = to_single(f7_0 * f4_0); f0_1 = to_single(f7_1 * f4_0);
    NL_ST(f14_0, f14_1, ab + 0x10);
    v0 = to_single(f31_0 * f3_1 + f15_0); v1 = to_single(f31_1 * f3_1 + f15_1); f15_0 = v0; f15_1 = v1;
    NL_ST(f13_0, f13_1, ab + 8);
    v0 = to_single(f8_0 * f4_1 + f2_0); v1 = to_single(f8_1 * f4_1 + f2_1); f2_0 = v0; f2_1 = v1;
    v0 = to_single(f9_0 * f4_1 + f0_0); v1 = to_single(f9_1 * f4_1 + f0_1); f0_0 = v0; f0_1 = v1;
    v0 = to_single(f10_0 * f5_0 + f2_0); v1 = to_single(f10_1 * f5_0 + f2_1); f2_0 = v0; f2_1 = v1;
    NL_ST(f15_0, f15_1, ab + 0x18);
    v0 = to_single(f11_0 * f5_0 + f0_0); v1 = to_single(f11_1 * f5_0 + f0_1); f0_0 = v0; f0_1 = v1;
    NL_ST(f2_0, f2_1, ab + 0x20);
    v0 = to_single(f31_0 * f5_1 + f0_0); v1 = to_single(f31_1 * f5_1 + f0_1); f0_0 = v0; f0_1 = v1;
    NL_ST(f0_0, f0_1, ab + 0x28);
#undef NL_LD
#undef NL_ST
    (void)f14_0; (void)f15_0; (void)f31_0;
    c->f[1] = f1_0; c->p[1] = f1_1;
    c->f[2] = f2_0; c->p[2] = f2_1;
    c->p[14] = f14_1; c->p[15] = f15_1; c->p[31] = f31_1;  /* first halves: saved and restored unchanged */
    return 1;
}

/* ---- ps_mtx_concat_v (batch nw4r1, kirbynw4r): the same PSMTXConcat, fewer operations a step ----
 * Bit-exact with nl_ps_mtx_concat above, on these grounds:
 *  - every load of a and b (and the unit row) comes before the first store, in the game's code too: so the 26 words
 *    can all be read first, and the twelve stores (to twelve apart words of ab) made after, whatever ab overlaps;
 *  - each output is a chain over its inputs of multiplies and adds only, and every input word reaches an output (a's
 *    row r: that row's outputs; b's words and the unit row: a column of every row). An inf or NaN never turns back
 *    into a finite value through x * y or x + y. So when all twelve outputs are finite, so were all 26 inputs and
 *    every value between; when one is not, the scalar body above runs instead (it reads the inputs again: nothing
 *    has been written yet). Below: all values finite;
 *  - the first step to_single(x * y) of two floats is the float product x * y (the exact double product, rounded
 *    once to a float, is the float multiply's result);
 *  - a later step to_single(x * y + acc), x, y floats: their product is exact in a double (24 + 24 bits, no
 *    overflow, no double denormal), so fma(x, y, acc) in double rounds the same sum once, as fmul (exact) then fadd
 *    do; then to float, and back to double for the next step (the scalar body's to_single);
 *  - a finite float converted to double is single_to_double's value, and a finite float's bits are what
 *    double_to_single_flushed stores of it (denormals flushed to a zero of their sign, as psq_st does).
 * Flush-to-zero modes act alike on both forms (no double denormal can arise; the float conversions are the same
 * instructions). The registers: f1 = a's second pair, f2 = ab's fifth pair, the second halves of f14 / f15 (ab's
 * third and fourth pairs) and f31 (the unit row's second word), as the scalar body.
 * [kirbynw4r, A57 model (llvm-mca, devkitA64 -O3 -mcpu=cortex-a57): this form ~110 cycles a call; a float64x2 NEON
 * form ~145 (the A57's vector float conversions take three issue cycles each); the scalar body more.]
 * Where fma is not a single instruction (not AArch64, no __FP_FAST_FMA) or NL_PS_SCALAR (the tests' other build): the
 * scalar body. */
#ifndef NL_PS_FAST_HIT
#define NL_PS_FAST_HIT() ((void)0)  /* tests count the calls the fused form took */
#endif
#if (defined(__aarch64__) || defined(__FP_FAST_FMA)) && !defined(NL_PS_SCALAR)
#define NL_PS_FUSED 1
/* the scalar body out of line: inputs with an inf or NaN (or a product that overflows) are rare */
static __attribute__((noinline, cold)) int nl_ps_mtx_concat_slow(Cpu* c, uint32_t k_unit) { return nl_ps_mtx_concat(c, k_unit); }
/* p: inside a range nl_range_ok passed, through the window (one 128 MiB block: its bytes are p[0..n) whatever the offset) */
static inline __attribute__((always_inline)) float nl_f_rd(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return u32_as_f32(__builtin_bswap32(v)); }
/* 1 for an all-ones exponent (inf, NaN) */
static inline __attribute__((always_inline)) uint32_t nl_f_bad(float f) { return ((f32_as_u32(f) & 0x7f800000u) + 0x00800000u) >> 31; }
/* psq_st of a finite float */
static inline __attribute__((always_inline)) void nl_f_st(uint8_t* p, float f) {
    uint32_t w = f32_as_u32(f);
    w = w & 0x7f800000u ? w : w & 0x80000000u;
    w = __builtin_bswap32(w);
    memcpy(p, &w, 4);
}
#endif
static inline int nl_ps_mtx_concat_v(Cpu* c, uint32_t k_unit) {
#ifdef NL_PS_FUSED
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3], b = c->r[4], ab = c->r[5];
    if (!nl_gqr0_floats(c) || !nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;
    const uint8_t* const pa = B + (a & 0x3fffffffu);
    const uint8_t* const pb = B + (b & 0x3fffffffu);
    uint8_t* const pd = B + (ab & 0x3fffffffu);
    const uint8_t* const pu = B + (k_unit & 0x3fffffffu);
    float bm[12], am[12], o[12];
    for (int i = 0; i < 12; i++) { bm[i] = nl_f_rd(pb + 4 * i); am[i] = nl_f_rd(pa + 4 * i); }
    const double u0 = nl_f_rd(pu), u1 = nl_f_rd(pu + 4);
    /* row r of ab, lane j of its two pairs: left = b0j a0 + b2j a1 + b4j a2, right = b1j a0 + b3j a1 + b5j a2 + uj a3
     * (bKj: b's pair K, lane j), to_single after each step, in the scalar body's order */
    for (int r = 0; r < 3; r++) {
        const float a0 = am[4 * r];
        const double a1 = am[4 * r + 1], a2 = am[4 * r + 2], a3 = am[4 * r + 3];
        for (int j = 0; j < 2; j++) {
            double l = bm[j] * a0, q = bm[2 + j] * a0;
            l = (float)__builtin_fma((double)bm[4 + j], a1, l);
            q = (float)__builtin_fma((double)bm[6 + j], a1, q);
            o[4 * r + j] = (float)__builtin_fma((double)bm[8 + j], a2, l);
            q = (float)__builtin_fma((double)bm[10 + j], a2, q);
            o[4 * r + 2 + j] = (float)__builtin_fma(j ? u1 : u0, a3, q);
        }
    }
    uint32_t bad = 0;
    for (int i = 0; i < 12; i++) bad |= nl_f_bad(o[i]);
    if (__builtin_expect(bad, 0)) return nl_ps_mtx_concat_slow(c, k_unit);
    NL_PS_FAST_HIT();
    for (int i = 0; i < 12; i++) nl_f_st(pd + 4 * i, o[i]);
    c->f[1] = am[2]; c->p[1] = am[3];
    c->f[2] = o[8]; c->p[2] = o[9];
    c->p[14] = o[5]; c->p[15] = o[7]; c->p[31] = u1;
    return 1;
#else
    return nl_ps_mtx_concat(c, k_unit);
#endif
}

/* ---- ps_mtx_copy: PSMTXCopy(src, dst), six pairs in the game's order (dst may overlap src) ----
 * A float loaded by psq_l and stored by psq_st comes back as its own bits (a NaN's included: single_to_double and
 * double_to_single keep them), except a denormal, which psq_st flushes to a zero of its sign: so each word is copied as
 * an integer, flushed when its exponent is 0. f1 / f2 are the second and third pairs, as the translation leaves them. */
static inline __attribute__((always_inline)) uint32_t nl_flush_word(uint32_t w) { return w & 0x7f800000u ? w : w & 0x80000000u; }
static inline int nl_ps_mtx_copy(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t s = c->r[3], d = c->r[4];
    if (!nl_gqr0_floats(c) || !nl_range_ok(s, 48) || !nl_range_ok(d, 48)) return 0;
    uint32_t w0 = 0, w1 = 0;
    for (uint32_t i = 0; i < 48; i += 8) {
        w0 = nl_rd32(B, s + i); w1 = nl_rd32(B, s + i + 4);
        nl_wr32(B, d + i, nl_flush_word(w0)); nl_wr32(B, d + i + 4, nl_flush_word(w1));
        if (i == 8) { c->f[1] = single_to_double(w0); c->p[1] = single_to_double(w1); }
        if (i == 16) { c->f[2] = single_to_double(w0); c->p[2] = single_to_double(w1); }
    }
    return 1;
}

/* ======== batches sdk1, sdk2: more of the RVL SDK MTX / VEC library (paired singles) ========
 * The rules of the two rows above: the translation's arithmetic in the translation's order (to_single after each
 * operation, every multiply-add's operand order, round25 on an fmuls operand, the same estimate helpers), a psq load as
 * two lfs values (W=1: the second half 1.0), a psq store with psq_st's denormal flush, loads and stores in the game's
 * order (an output may overlap an input), and in the register file only what the translation writes back: r3 when
 * the function returns a value, f1 and f2 (both halves), nothing else. Guard: GQR0 plain floats both ways and every
 * range memory, else the game's code. k_*: r2 displacements of constants the code loads from small data, read from
 * guest memory as the code reads them (no value is assumed). */
#define NL_PS_LD(p0, p1, ea) (p0 = nl_ldf(B, (ea)), p1 = nl_ldf(B, (ea) + 4))
#define NL_PS_LD1(p0, p1, ea) (p0 = nl_ldf(B, (ea)), p1 = 1.0)
#define NL_PS_ST(p0, p1, ea) (nl_stf_flush(B, (ea), p0), nl_stf_flush(B, (ea) + 4, p1))
#define NL_PS_ST1(p0, ea) nl_stf_flush(B, (ea), p0)
#define NL_SDA(k) (r2 + (uint32_t)(k))
#define NL_TS2(d0, d1, e0, e1) do { double v0_ = to_single(e0), v1_ = to_single(e1); d0 = v0_; d1 = v1_; } while (0)

/* ps_mtx_identity: PSMTXIdentity(r3 m). f0 = k_zero's float, f1 = k_one's */
static inline int nl_ps_mtx_identity(Cpu* c, int32_t k_zero, int32_t k_one) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t m = c->r[3], r2 = c->r[2];
    if (!nl_gqr0_floats(c) || !nl_range_ok(m, 48) || !nl_range_ok(NL_SDA(k_zero), 4) || !nl_range_ok(NL_SDA(k_one), 4)) return 0;
    const double z = nl_ldf(B, NL_SDA(k_zero)), o = nl_ldf(B, NL_SDA(k_one));
    NL_PS_ST(z, z, m + 8);
    const double f2_0 = o, f2_1 = z;  /* ps_merge10 f2, f1, f0 */
    const double f1_0 = z, f1_1 = o;  /* ps_merge01 f1, f0, f1 */
    NL_PS_ST(z, z, m + 0x18);
    NL_PS_ST(z, z, m + 0x20);
    NL_PS_ST(f1_0, f1_1, m + 0x10);
    NL_PS_ST(f2_0, f2_1, m);
    NL_PS_ST(f2_0, f2_1, m + 0x28);
    c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_1;
    return 1;
}

/* ps_vec_mag: PSVECMag(r3 v) -> f1. k_half (0.5) and k_three (3.0): one Newton step on frsqrte; a zero sum returns it */
static inline int nl_ps_vec_mag(Cpu* c, int32_t k_half, int32_t k_three) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t v = c->r[3], r2 = c->r[2];
    if (!nl_gqr0_floats(c) || !nl_range_ok(v, 12) || !nl_range_ok(NL_SDA(k_half), 4) || !nl_range_ok(NL_SDA(k_three), 4)) return 0;
    double f0_0, f0_1, f1_0, f1_1, f2_0, f4_0;
    NL_PS_LD(f0_0, f0_1, v);
    f4_0 = nl_ldf(B, NL_SDA(k_half));
    NL_TS2(f0_0, f0_1, f0_0 * f0_0, f0_1 * f0_1);
    f1_0 = f1_1 = nl_ldf(B, v + 8);
    f2_0 = to_single(f4_0 - f4_0);
    NL_TS2(f1_0, f1_1, f1_0 * f1_0 + f0_0, f1_1 * f1_1 + f0_1);
    f1_0 = to_single(f1_0 + f0_1); f1_1 = f0_1;  /* ps_sum0 f1, f1, f0, f0 */
    if (f1_0 == f2_0) { c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_0; return 1; }
    f0_0 = ppc_frsqrte(f1_0);
    const double f3_0 = nl_ldf(B, NL_SDA(k_three));
    f2_0 = to_single(f0_0 * round25(f0_0));
    f0_0 = to_single(f0_0 * f4_0);
    f2_0 = to_single(-(f2_0 * f1_0 - f3_0));
    f0_0 = to_single(f2_0 * f0_0);
    f1_0 = to_single(f1_0 * f0_0);
    c->f[1] = f1_0; c->p[1] = f1_0; c->f[2] = f2_0; c->p[2] = f2_0;
    return 1;
}

/* ps_vec_normalize: PSVECNormalize(r3 src, r4 dst). k_half, k_three as ps_vec_mag (no zero test) */
static inline int nl_ps_vec_normalize(Cpu* c, int32_t k_half, int32_t k_three) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t s = c->r[3], d = c->r[4], r2 = c->r[2];
    if (!nl_gqr0_floats(c) || !nl_range_ok(s, 12) || !nl_range_ok(d, 12) || !nl_range_ok(NL_SDA(k_half), 4) ||
        !nl_range_ok(NL_SDA(k_three), 4)) return 0;
    double f0_0, f1_0, f2_0, f2_1, f3_0, f3_1, f4_0, f5_0, f5_1, f6_0;
    NL_PS_LD(f2_0, f2_1, s);
    NL_PS_LD1(f3_0, f3_1, s + 8);
    NL_TS2(f5_0, f5_1, f2_0 * f2_0, f2_1 * f2_1);
    f0_0 = nl_ldf(B, NL_SDA(k_half));
    f1_0 = nl_ldf(B, NL_SDA(k_three));
    double f4_1;
    NL_TS2(f4_0, f4_1, f3_0 * f3_0 + f5_0, f3_1 * f3_1 + f5_1);
    (void)f4_1;
    f4_0 = to_single(f4_0 + f5_1);  /* ps_sum0 f4, f4, f3, f5: the second half (f3's) is not used again */
    f5_0 = ppc_frsqrte(f4_0);
    f6_0 = to_single(f5_0 * round25(f5_0));
    f0_0 = to_single(f5_0 * f0_0);
    f6_0 = to_single(-(f6_0 * f4_0 - f1_0));
    f5_0 = to_single(f6_0 * f0_0);
    NL_TS2(f2_0, f2_1, f2_0 * f5_0, f2_1 * f5_0);
    NL_TS2(f3_0, f3_1, f3_0 * f5_0, f3_1 * f5_0);
    NL_PS_ST(f2_0, f2_1, d);
    NL_PS_ST1(f3_0, d + 8);
    c->f[1] = f1_0; c->p[1] = f1_0; c->f[2] = f2_0; c->p[2] = f2_1;
    return 1;
}

/* ps_mtx_mult_vec: PSMTXMultVec(r3 m, r4 src, r5 dst): dst = m x (src, 1). dst may be src (or in m) */
static inline int nl_ps_mtx_mult_vec(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t m = c->r[3], s = c->r[4], d = c->r[5];
    if (!nl_gqr0_floats(c) || !nl_range_ok(m, 48) || !nl_range_ok(s, 12) || !nl_range_ok(d, 12)) return 0;
    double f0_0, f0_1, f1_0, f1_1, f2_0, f2_1, f3_0, f3_1, f4_0, f4_1, f5_0, f5_1, f8_0, f8_1, f9_0, f9_1, f10_0, f10_1;
    double f11_0, f11_1;
    NL_PS_LD(f0_0, f0_1, s);
    NL_PS_LD(f2_0, f2_1, m);
    NL_PS_LD1(f1_0, f1_1, s + 8);
    NL_TS2(f4_0, f4_1, f2_0 * f0_0, f2_1 * f0_1);
    NL_PS_LD(f3_0, f3_1, m + 8);
    NL_TS2(f5_0, f5_1, f3_0 * f1_0 + f4_0, f3_1 * f1_1 + f4_1);
    NL_PS_LD(f8_0, f8_1, m + 0x10);
    NL_PS_LD(f9_0, f9_1, m + 0x18);
    NL_TS2(f10_0, f10_1, f8_0 * f0_0, f8_1 * f0_1);
    NL_PS_ST1(to_single(f5_0 + f5_1), d);
    NL_TS2(f11_0, f11_1, f9_0 * f1_0 + f10_0, f9_1 * f1_1 + f10_1);
    NL_PS_LD(f2_0, f2_1, m + 0x20);
    const double f12_0 = to_single(f11_0 + f11_1);
    NL_PS_LD(f3_0, f3_1, m + 0x28);
    NL_TS2(f4_0, f4_1, f2_0 * f0_0, f2_1 * f0_1);
    NL_PS_ST1(f12_0, d + 4);
    NL_TS2(f5_0, f5_1, f3_0 * f1_0 + f4_0, f3_1 * f1_1 + f4_1);
    NL_PS_ST1(to_single(f5_0 + f5_1), d + 8);
    c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_1;
    return 1;
}

/* ps_vec_cross: PSVECCrossProduct(r3 a, r4 b, r5 out) */
static inline int nl_ps_vec_cross(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3], b = c->r[4], d = c->r[5];
    if (!nl_gqr0_floats(c) || !nl_range_ok(a, 12) || !nl_range_ok(b, 12) || !nl_range_ok(d, 12)) return 0;
    double f0_0, f0_1, f1_0, f1_1, f2_0, f3_0, f4_0, f4_1, f5_0, f5_1, f7_0, f7_1, f8_0, f8_1;
    NL_PS_LD(f1_0, f1_1, b);
    f2_0 = nl_ldf(B, a + 8);
    NL_PS_LD(f0_0, f0_1, a);
    const double f6_0 = f1_1, f6_1 = f1_0;  /* ps_merge10 f6, f1, f1 */
    f3_0 = nl_ldf(B, b + 8);
    NL_TS2(f4_0, f4_1, f1_0 * f2_0, f1_1 * f2_0);
    NL_TS2(f7_0, f7_1, f1_0 * f0_0, f1_1 * f0_0);
    NL_TS2(f5_0, f5_1, f0_0 * f3_0 - f4_0, f0_1 * f3_0 - f4_1);
    NL_TS2(f8_0, f8_1, f0_0 * f6_0 - f7_0, f0_1 * f6_1 - f7_1);
    (void)f8_0;
    NL_PS_ST1(f5_1, d);                  /* ps_merge11 f9, f5, f5; W=1 */
    NL_PS_ST(-f5_0, -f8_1, d + 4);       /* ps_merge01 f10, f5, f8; ps_neg */
    c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_0;
    return 1;
}

/* ps_mtx_trans_apply: PSMTXTransApply(r3 src, r4 dst, f1 x, f2 y, f3 z): dst = src with (x, y, z) added to its
 * last column. The floats are rounded to single first (frsp); f3's rounding stays in the function (not written back) */
static inline int nl_ps_mtx_trans_apply(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t s = c->r[3], d = c->r[4];
    if (!nl_gqr0_floats(c) || !nl_range_ok(s, 48) || !nl_range_ok(d, 48)) return 0;
    double f4_0, f4_1, f5_0, f5_1, f6_0, f6_1, f7_0, f7_1, f8_0, f8_1, f9_0, f9_1;
    NL_PS_LD(f4_0, f4_1, s);
    const double f1 = to_single(c->f[1]);
    NL_PS_LD(f5_0, f5_1, s + 8);
    const double f2 = to_single(c->f[2]);
    NL_PS_LD(f7_0, f7_1, s + 0x18);
    const double f3 = to_single(c->f[3]);
    NL_PS_LD(f8_0, f8_1, s + 0x28);
    NL_PS_ST(f4_0, f4_1, d);
    f5_1 = to_single(f1 + f5_1);  /* ps_sum1 f5, f1, f5, f5 */
    NL_PS_LD(f6_0, f6_1, s + 0x10);
    NL_PS_ST(f5_0, f5_1, d + 8);
    f7_1 = to_single(f2 + f7_1);
    NL_PS_LD(f9_0, f9_1, s + 0x20);
    NL_PS_ST(f6_0, f6_1, d + 0x10);
    f8_1 = to_single(f3 + f8_1);
    NL_PS_ST(f7_0, f7_1, d + 0x18);
    NL_PS_ST(f9_0, f9_1, d + 0x20);
    NL_PS_ST(f8_0, f8_1, d + 0x28);
    c->f[1] = f1; c->p[1] = f1; c->f[2] = f2; c->p[2] = f2;
    return 1;
}

/* ps_mtx_scale_apply: PSMTXScaleApply(r3 src, r4 dst, f1 x, f2 y, f3 z): rows scaled by x, y, z (frsp first) */
static inline int nl_ps_mtx_scale_apply(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t s = c->r[3], d = c->r[4];
    if (!nl_gqr0_floats(c) || !nl_range_ok(s, 48) || !nl_range_ok(d, 48)) return 0;
    double f2_0, f2_1, f4_0, f4_1, f5_0, f5_1, f6_0, f6_1, f7_0, f7_1, f8_0, f8_1;
    const double f1 = to_single(c->f[1]);
    NL_PS_LD(f4_0, f4_1, s);
    const double y = to_single(c->f[2]);
    NL_PS_LD(f5_0, f5_1, s + 8);
    const double f3 = to_single(c->f[3]);
    NL_TS2(f4_0, f4_1, f4_0 * f1, f4_1 * f1);
    NL_PS_LD(f6_0, f6_1, s + 0x10);
    NL_TS2(f5_0, f5_1, f5_0 * f1, f5_1 * f1);
    NL_PS_LD(f7_0, f7_1, s + 0x18);
    NL_TS2(f6_0, f6_1, f6_0 * y, f6_1 * y);
    NL_PS_LD(f8_0, f8_1, s + 0x20);
    NL_PS_ST(f4_0, f4_1, d);
    NL_TS2(f7_0, f7_1, f7_0 * y, f7_1 * y);
    NL_PS_LD(f2_0, f2_1, s + 0x28);
    NL_PS_ST(f5_0, f5_1, d + 8);
    NL_TS2(f8_0, f8_1, f8_0 * f3, f8_1 * f3);
    NL_PS_ST(f6_0, f6_1, d + 0x10);
    NL_TS2(f2_0, f2_1, f2_0 * f3, f2_1 * f3);
    NL_PS_ST(f7_0, f7_1, d + 0x18);
    NL_PS_ST(f8_0, f8_1, d + 0x20);
    NL_PS_ST(f2_0, f2_1, d + 0x28);
    c->f[1] = f1; c->p[1] = f1; c->f[2] = f2_0; c->p[2] = f2_1;
    return 1;
}

/* ps_mtx_inverse: PSMTXInverse(r3 src, r4 dst) -> r3 1, or 0 when the determinant is 0 (dst untouched). The cofactors
 * by ps_mul / ps_msub / ps_madd, 1 / det by fres and one Newton step, then 12 stores in the game's order. All loads
 * come before the first store. */
static inline int nl_ps_mtx_inverse(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t s = c->r[3], d = c->r[4];
    if (!nl_gqr0_floats(c) || !nl_range_ok(s, 48) || !nl_range_ok(d, 48)) return 0;
    double f0_0, f0_1, f1_0, f1_1, f2_0, f2_1, f3_0, f3_1, f4_0, f4_1, f5_0, f5_1, f6_0, f6_1, f7_0, f7_1;
    double f8_0, f8_1, f9_0, f9_1, f10_0, f10_1, f11_0, f11_1, f12_0, f12_1, f13_0, f13_1;
    NL_PS_LD1(f0_0, f0_1, s);
    NL_PS_LD(f1_0, f1_1, s + 4);
    NL_PS_LD1(f2_0, f2_1, s + 0x10);
    f6_0 = f1_1; f6_1 = f0_0;
    NL_PS_LD(f3_0, f3_1, s + 0x14);
    NL_PS_LD1(f4_0, f4_1, s + 0x20);
    f7_0 = f3_1; f7_1 = f2_0;
    NL_PS_LD(f5_0, f5_1, s + 0x24);
    NL_TS2(f11_0, f11_1, f3_0 * f6_0, f3_1 * f6_1);
    f8_0 = f5_1; f8_1 = f4_0;
    NL_TS2(f13_0, f13_1, f5_0 * f7_0, f5_1 * f7_1);
    NL_TS2(f11_0, f11_1, f1_0 * f7_0 - f11_0, f1_1 * f7_1 - f11_1);
    NL_TS2(f12_0, f12_1, f1_0 * f8_0, f1_1 * f8_1);
    NL_TS2(f13_0, f13_1, f3_0 * f8_0 - f13_0, f3_1 * f8_1 - f13_1);
    NL_TS2(f10_0, f10_1, f3_0 * f4_0, f3_1 * f4_1);
    NL_TS2(f12_0, f12_1, f5_0 * f6_0 - f12_0, f5_1 * f6_1 - f12_1);
    NL_TS2(f7_0, f7_1, f0_0 * f13_0, f0_1 * f13_1);
    NL_TS2(f9_0, f9_1, f0_0 * f5_0, f0_1 * f5_1);
    NL_TS2(f8_0, f8_1, f1_0 * f2_0, f1_1 * f2_1);
    NL_TS2(f7_0, f7_1, f2_0 * f12_0 + f7_0, f2_1 * f12_1 + f7_1);
    NL_TS2(f6_0, f6_1, f6_0 - f6_0, f6_1 - f6_1);
    NL_TS2(f10_0, f10_1, f2_0 * f5_0 - f10_0, f2_1 * f5_1 - f10_1);
    NL_TS2(f7_0, f7_1, f4_0 * f11_0 + f7_0, f4_1 * f11_1 + f7_1);
    NL_TS2(f9_0, f9_1, f1_0 * f4_0 - f9_0, f1_1 * f4_1 - f9_1);
    NL_TS2(f8_0, f8_1, f0_0 * f3_0 - f8_0, f0_1 * f3_1 - f8_1);
    if (f7_0 == f6_0) {  /* ps_cmpo0: a zero determinant */
        c->r[3] = 0;
        c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_1;
        return 1;
    }
    f0_0 = f0_1 = to_single(ppc_fres(f7_0));
    NL_TS2(f6_0, f6_1, f0_0 + f0_0, f0_1 + f0_1);
    NL_TS2(f5_0, f5_1, f7_0 * f0_0, f7_1 * f0_1);
    NL_TS2(f0_0, f0_1, -(f0_0 * f5_0 - f6_0), -(f0_1 * f5_1 - f6_1));
    f1_0 = f1_1 = nl_ldf(B, s + 0xC);
    NL_TS2(f13_0, f13_1, f13_0 * f0_0, f13_1 * f0_0);
    f2_0 = f2_1 = nl_ldf(B, s + 0x1C);
    NL_TS2(f12_0, f12_1, f12_0 * f0_0, f12_1 * f0_0);
    f3_0 = f3_1 = nl_ldf(B, s + 0x2C);
    NL_TS2(f11_0, f11_1, f11_0 * f0_0, f11_1 * f0_0);
    f5_0 = f13_0; f5_1 = f12_0;
    f4_0 = f13_1; f4_1 = f12_1;
    NL_TS2(f6_0, f6_1, f13_0 * f1_0, f13_1 * f1_1);
    NL_PS_ST(f5_0, f5_1, d);
    NL_PS_ST(f4_0, f4_1, d + 0x10);
    NL_TS2(f10_0, f10_1, f10_0 * f0_0, f10_1 * f0_0);
    NL_TS2(f9_0, f9_1, f9_0 * f0_0, f9_1 * f0_0);
    NL_TS2(f6_0, f6_1, f12_0 * f2_0 + f6_0, f12_1 * f2_1 + f6_1);
    NL_PS_ST1(f10_0, d + 0x20);
    NL_TS2(f8_0, f8_1, f8_0 * f0_0, f8_1 * f0_0);
    NL_TS2(f6_0, f6_1, -(f11_0 * f3_0 + f6_0), -(f11_1 * f3_1 + f6_1));
    NL_PS_ST1(f9_0, d + 0x24);
    NL_TS2(f7_0, f7_1, f10_0 * f1_0, f10_1 * f1_1);
    f5_0 = f11_0; f5_1 = f6_0;
    NL_PS_ST1(f8_0, d + 0x28);
    NL_TS2(f7_0, f7_1, f9_0 * f2_0 + f7_0, f9_1 * f2_1 + f7_1);
    f4_0 = f11_1; f4_1 = f6_1;
    NL_PS_ST(f5_0, f5_1, d + 8);
    NL_TS2(f7_0, f7_1, -(f8_0 * f3_0 + f7_0), -(f8_1 * f3_1 + f7_1));
    NL_PS_ST(f4_0, f4_1, d + 0x18);
    NL_PS_ST1(f7_0, d + 0x2C);
    c->r[3] = 1;
    c->f[1] = f1_0; c->p[1] = f1_1; c->f[2] = f2_0; c->p[2] = f2_1;
    return 1;
}
#undef NL_PS_LD
#undef NL_PS_LD1
#undef NL_PS_ST
#undef NL_PS_ST1
#undef NL_SDA
#undef NL_TS2

/* ======== RVL SDK GX: the register packers ========
 * The library keeps the graphics chip's registers in one state block (its address in small data: `k`, the r2
 * displacement the game's code reads it through) and sends each through the write-gather pipe. A body makes the same
 * stores to the block and the same pipe writes, in the same order; what it leaves out is the hardware check, the
 * pointer reload and the register-file traffic per access. Field offsets are named where they are used:
 *   +0x000 a draw is owed the flush primitive when this word is 0 (its low half: "a register was written since the
 *          last draw" is cleared, 1 = clean); +0x004 vertices of the flush primitive, +0x006 their size;
 *   +0x014/+0x018 vertex descriptor (CP 0x50/0x60); +0x01C/+0x03C/+0x05C vertex formats 0-7 (CP 0x70/0x80/0x90);
 *   +0x080/+0x084 matrix indices; +0x0A8.. channel colours and controls; +0x0C8/+0x0E8 texture coordinate generators;
 *   +0x108/+0x128 texture sizes for coordinates; +0x150 stage orders; +0x170 indirect order; +0x180/+0x1C0 TEV colour /
 *   alpha; +0x200 constant selectors and swap tables; +0x220 blend; +0x254 the counts; +0x520 normal kind (+0x524 NRM,
 *   +0x525 NBT on); +0x528 projection; +0x544 viewport; +0x564/+0x584 each map's size and format; +0x5A4 each stage's
 *   map; +0x5E4/+0x5E8 coordinates scaled by hand / stages with one; +0x5FB formats to send; +0x5FC what the next draw
 *   must send first.
 *
 * Registers at the return: r3, r4, f1, f2 (where a value would be returned) as the game's code leaves them, except
 * after gx_set_dirty_state; the other volatile ones (r0, r5-r12, ctr, ca, cr0/1/5-7, f0, f3-f13) are dead at a return
 * by the EABI, which the translation trusts too (its leaf functions keep them in locals), and are not written. */

/* The write-gather pipe. Rows send only through these: exactly the store the translation makes. */
static inline __attribute__((always_inline)) void wii_pipe_put8(uint32_t v) { wr8(0xCC008000u, v); }
static inline __attribute__((always_inline)) void wii_pipe_put16(uint32_t v) { wr16(0xCC008000u, v); }
static inline __attribute__((always_inline)) void wii_pipe_put32(uint32_t v) { wr32(0xCC008000u, v); }
static inline __attribute__((always_inline)) void nl_gx_bp(uint32_t v) { wii_pipe_put8(0x61); wii_pipe_put32(v); }
static inline __attribute__((always_inline)) void nl_gx_cp(uint32_t reg, uint32_t v) {
    wii_pipe_put8(8); wii_pipe_put8(reg); wii_pipe_put32(v);
}
static inline __attribute__((always_inline)) void nl_gx_xf(uint32_t reg, uint32_t v) {
    wii_pipe_put8(0x10); wii_pipe_put32(reg); wii_pipe_put32(v);
}

static inline __attribute__((always_inline)) uint32_t nl_rd16(uint8_t* base, uint32_t a) {
    uint16_t v; memcpy(&v, base + (a & 0x3fffffffu), 2); return __builtin_bswap16(v);
}
static inline __attribute__((always_inline)) void nl_wr16(uint8_t* base, uint32_t a, uint32_t v) {
    uint16_t s = __builtin_bswap16((uint16_t)v); memcpy(base + (a & 0x3fffffffu), &s, 2);
}
static inline __attribute__((always_inline)) uint32_t nl_rd8(uint8_t* base, uint32_t a) { return base[a & 0x3fffffffu]; }
static inline __attribute__((always_inline)) void nl_wr8(uint8_t* base, uint32_t a, uint32_t v) { base[a & 0x3fffffffu] = (uint8_t)v; }
/* PowerPC's bits mb..me (0 = the top one; mb > me wraps round), a field cut out, and one put into d */
static inline __attribute__((always_inline)) uint32_t nl_bits(unsigned mb, unsigned me) {
    const uint32_t x = 0xFFFFFFFFu >> mb, y = 0xFFFFFFFFu << (31 - me);
    return mb <= me ? x & y : x | y;
}
static inline __attribute__((always_inline)) uint32_t nl_ins(uint32_t d, uint32_t s, unsigned sh, unsigned mb, unsigned me) {
    const uint32_t m = nl_bits(mb, me);
    return (rotl32(s, sh) & m) | (d & ~m);
}
static inline __attribute__((always_inline)) uint32_t nl_clz(uint32_t v) { return v ? (uint32_t)__builtin_clz(v) : 32u; }

/* the state block's address, if it can be read and the whole block is memory */
#define NL_GX_BYTES 0x600u
static inline __attribute__((always_inline)) int nl_gx_state(const Cpu* c, uint8_t* B, int32_t k, uint32_t* gx) {
    const uint32_t at = c->r[2] + (uint32_t)k;
    if (!nl_range_ok(at, 4)) return 0;
    *gx = nl_rd32(B, at);
    return nl_range_ok(*gx, NL_GX_BYTES);
}
#define NL_GX(k) uint8_t* const B = GUEST_BASE; uint32_t gx; if (!nl_gx_state(c, B, (k), &gx)) return 0
/* a register went to the chip: the next draw needs the flush primitive */
#define NL_GX_SENT() nl_wr16(B, gx + 2, 0)

/* ---- NlPw (kirbynw4r): a row's pipe bytes through the linear window with one test ----
 * Every pipe store of a row is wr8/wr32 at the port, whose inline path (cpu.h pipe_append, WII_RECOMP_PIPE_INLINE)
 * tests the window (lin_end - lin_at >= n), stores the bytes at lin_at and moves lin_at: lin_at and lin_end are read
 * again after every guest store (a char store may alias them), and on the A57 each reload of lin_at waits on the
 * store just made. A row with p->w set instead writes at a cursor in a register and moves lin_at once at the end
 * (nl_pw_close). That is the same bytes at the same places and the same lin_at, when the window held room for every
 * byte the row can send at its start: nl_pw_open(bound) takes the cursor only then (else 0: the row's stores one by
 * one, the original path). Nothing in between may look at lin_at: no hardware access but the pipe's. A row that
 * makes a checked read which may reach the hardware (nl_pw_rd32) moves lin_at first and goes on one store at a time
 * (a hardware access may settle or close the window, gx_fifo.c). Bytes the commands thread may read: published at
 * the end, as WII_SWHD_FIFO_FAST's runs publish theirs. */
typedef struct { uint8_t* w; } NlPw;
#ifndef NL_PW_TAKEN
#define NL_PW_TAKEN() ((void)0)  /* tests count the calls that took the cursor */
#endif
static inline __attribute__((always_inline)) uint8_t* nl_pw_open(uintptr_t bound) {
#ifdef WII_RECOMP_PIPE_INLINE
    uint8_t* at = __atomic_load_n(&gx_pipe.lin_at, __ATOMIC_RELAXED);
    uint8_t* end = __atomic_load_n(&gx_pipe.lin_end, __ATOMIC_RELAXED);
    if ((uintptr_t)end - (uintptr_t)at < bound) return 0;
    NL_PW_TAKEN();
    return at;
#else
    (void)bound;
    return 0;
#endif
}
static inline __attribute__((always_inline)) void nl_pw_close(NlPw* p) {
#ifdef WII_RECOMP_PIPE_INLINE
    if (p->w) { __atomic_store_n(&gx_pipe.lin_at, p->w, __ATOMIC_RELAXED); p->w = 0; }
#else
    (void)p;
#endif
}
static inline __attribute__((always_inline)) void nl_pw8(NlPw* p, uint32_t v) {
    if (p->w) *p->w++ = (uint8_t)v; else wii_pipe_put8(v);
}
static inline __attribute__((always_inline)) void nl_pw32(NlPw* p, uint32_t v) {
    if (p->w) { const uint32_t s = __builtin_bswap32(v); memcpy(p->w, &s, 4); p->w += 4; } else wii_pipe_put32(v);
}
static inline __attribute__((always_inline)) void nl_pw_bp(NlPw* p, uint32_t v) { nl_pw8(p, 0x61); nl_pw32(p, v); }
static inline __attribute__((always_inline)) void nl_pw_cp(NlPw* p, uint32_t reg, uint32_t v) { nl_pw8(p, 8); nl_pw8(p, reg); nl_pw32(p, v); }
static inline __attribute__((always_inline)) void nl_pw_xf(NlPw* p, uint32_t reg, uint32_t v) { nl_pw8(p, 0x10); nl_pw32(p, reg); nl_pw32(p, v); }
/* a checked read (rd32: the hardware block goes to hw_read) */
static inline __attribute__((always_inline)) uint32_t nl_pw_rd32(NlPw* p, uint32_t a) {
    if (__builtin_expect(is_hardware(a), 0)) nl_pw_close(p);
    return rd32(a);
}
/* the most gx_set_dirty_state sends: texture coordinate scales 2 x 5 bytes for up to 7 indirect and 16 stages (230),
 * BP mask 5, vertex descriptor 21, formats 8 x 18 + 1, colours / counts / matrices 4 x 9 + 9 + 4 x 9 + 9 + 8 x 18,
 * matrix indices 30, viewport 29, projection 33: 727 bytes */
#define NL_GX_DIRTY_MAX 768u

/* ---- gx_set_dirty_state: __GXSetDirtyState, everything a draw must send first ---- */
/* one coordinate's size and wrap bits from a map's (BP 0x30 / 0x31 pairs). `map` may be any value the state holds: its
 * two loads keep the translation's checked form. */
static inline __attribute__((always_inline)) void nl_gx_su_ts(NlPw* p, uint8_t* B, uint32_t gx, uint32_t map, uint32_t coord) {
    const uint32_t t = gx + 4 * coord, m = gx + 4 * map;
    const uint32_t size = nl_pw_rd32(p, m + 0x564);
    uint32_t s = nl_ins(nl_rd32(B, t + 0x108), size & 0x3FF, 0, 16, 31);
    nl_wr32(B, t + 0x108, s);
    uint32_t v = nl_ins(nl_rd32(B, t + 0x128), (size >> 10) & 0x3FF, 0, 16, 31);
    nl_wr32(B, t + 0x128, v);
    const uint32_t wrap = nl_pw_rd32(p, m + 0x584);
    s = nl_ins(s, (wrap & 3) == 1, 16, 15, 15);
    nl_wr32(B, t + 0x108, s);
    v = nl_ins(v, ((wrap >> 2) & 3) == 1, 16, 15, 15);
    nl_wr32(B, t + 0x128, v);
    nl_pw_bp(p, s);
    nl_pw_bp(p, v);
    NL_GX_SENT();
}
static inline __attribute__((always_inline)) void nl_gx_su_tex_regs(NlPw* p, uint8_t* B, uint32_t gx) {
    if (nl_rd32(B, gx + 0x5E4) == 0xFF) return;
    const uint32_t counts = nl_rd32(B, gx + 0x254);
    const uint32_t stages = ((counts >> 10) & 15) + 1, indirect = (counts >> 16) & 7;
    uint32_t map = 0, coord = 0;
    for (uint32_t i = 0; i < indirect; i++) {
        if (i < 4) {  /* past the fourth the library's switch has no case: the last pair again */
            const uint32_t order = nl_rd32(B, gx + 0x170) >> (6 * i);
            map = order & 7;
            coord = (order >> 3) & 7;
        }
        if (!(nl_rd32(B, gx + 0x5E4) & (1u << coord))) nl_gx_su_ts(p, B, gx, map, coord);
    }
    for (uint32_t i = 0; i < stages; i++) {
        map = nl_rd32(B, gx + 0x5A4 + 4 * i) & ~0x100u;
        const uint32_t order = nl_rd32(B, gx + 0x150 + 4 * (i >> 1));
        coord = (i & 1 ? order >> 15 : order >> 3) & 7;
        if (map != 0xFF && !(nl_rd32(B, gx + 0x5E4) & (1u << coord)) && (nl_rd32(B, gx + 0x5E8) & (1u << i)))
            nl_gx_su_ts(p, B, gx, map, coord);
    }
}
static inline __attribute__((always_inline)) int nl_gx_dirty_state(Cpu* c, int32_t k, int32_t t_comp, int32_t t_nrm, int32_t t_tex, int32_t k_half, int32_t k_zofs,
                                                                int fast) {
    NL_GX(k);
    const uint32_t r2 = c->r[2], r13 = c->r[13];
    if (!nl_range_ok(r13 + (uint32_t)t_comp, 4) || !nl_range_ok(r13 + (uint32_t)t_nrm, 4) || !nl_range_ok(r13 + (uint32_t)t_tex, 4) ||
        !nl_range_ok(r2 + (uint32_t)k_half, 4) || !nl_range_ok(r2 + (uint32_t)k_zofs, 4) || !nl_gqr0_floats(c)) return 0;
    NlPw pw = {fast ? nl_pw_open(NL_GX_DIRTY_MAX) : 0}, *const p = &pw;
    const uint32_t dirty = nl_rd32(B, gx + 0x5FC);
    nl_wr32(B, c->r[R1] + 4, c->lr);
    if (dirty & 1) nl_gx_su_tex_regs(p, B, gx);
    /* bit 2 (0x2): __GXUpdateBPMask, an empty function in this SDK build (the shape checks it) */
    if (dirty & 4) {
        nl_pw_bp(p, nl_rd32(B, gx + 0x254));
        NL_GX_SENT();
    }
    if (dirty & 8) {  /* the vertex descriptor, and how many colours, normals and coordinates it has */
        const uint32_t lo = nl_rd32(B, gx + 0x14), hi = nl_rd32(B, gx + 0x18);
        nl_pw_cp(p, 0x50, lo);
        nl_pw_cp(p, 0x60, hi);
        const uint32_t normals = nl_rd8(B, gx + 0x525) ? 2 : nl_rd8(B, gx + 0x524) != 0;
        const uint32_t colors = (33 - nl_clz((lo >> 13) & 15)) >> 1, coords = 33 - nl_clz(hi & 0xFFFF);
        nl_pw_xf(p, 0x1008, ((coords << 3) & ~15u) | colors | (normals << 2));
        nl_wr16(B, gx + 2, 1);
    }
    if (dirty & 0x10) {  /* the vertex formats that changed */
        uint32_t left = nl_rd8(B, gx + 0x5FB), i = 0;
        do {
            if (left & 1) {
                nl_pw_cp(p, i | 0x70, nl_rd32(B, gx + 0x1C + 4 * i));
                nl_pw_cp(p, i | 0x80, nl_rd32(B, gx + 0x3C + 4 * i));
                nl_pw_cp(p, i | 0x90, nl_rd32(B, gx + 0x5C + 4 * i));
            }
            left >>= 1;
            i++;
        } while (left);
        nl_pw8(p, 0);
        nl_wr8(B, gx + 0x5FB, 0);
    }
    if ((dirty & 0x18) && nl_rd16(B, gx + 4)) {  /* the flush primitive's bytes a vertex */
        const uint32_t lo = nl_rd32(B, gx + 0x14), hi = nl_rd32(B, gx + 0x18), fmt = nl_rd32(B, gx + 0x1C);
        const uint32_t comp = r13 + (uint32_t)t_comp, nrm = r13 + (uint32_t)t_nrm, tex = r13 + (uint32_t)t_tex;
        uint32_t n = (uint32_t)__builtin_popcount(lo & 0x1FF);
        n += nl_rd8(B, comp + ((lo >> 9) & 3)) + nl_rd8(B, comp + ((lo >> 11) & 3)) * ((fmt >> 9) & 1 ? 3 : 1);
        n += nl_rd8(B, nrm + ((lo >> 13) & 3)) + nl_rd8(B, nrm + ((lo >> 15) & 3));
        for (unsigned s = 0; s < 16; s += 2) n += nl_rd8(B, tex + ((hi >> s) & 3));
        nl_wr16(B, gx + 6, n);
    }
    if (dirty & 0xFFFFFF00u) {
        for (uint32_t i = 0; i < 4; i++)  /* ambient and material colours */
            if (dirty & (0x100u << i)) nl_pw_xf(p, 0x100A + i, nl_rd32(B, gx + 0xA8 + 4 * i));
        if (dirty & 0x01000000u) nl_pw_xf(p, 0x1009, (nl_rd32(B, gx + 0x254) >> 4) & 7);
        for (uint32_t n = (dirty >> 12) & 15, i = 0; n; n >>= 1, i++)
            if (n & 1) nl_pw_xf(p, 0x100E + i, nl_rd32(B, gx + 0xB8 + 4 * i));
        if (dirty & 0x02000000u) nl_pw_xf(p, 0x103F, nl_rd32(B, gx + 0x254) & 15);
        for (uint32_t n = (dirty >> 16) & 0xFF, i = 0; n; n >>= 1, i++)
            if (n & 1) {
                nl_pw_xf(p, 0x1040 + i, nl_rd32(B, gx + 0xC8 + 4 * i));
                nl_pw_xf(p, 0x1050 + i, nl_rd32(B, gx + 0xE8 + 4 * i));
            }
        if (dirty & 0x04000000u) {  /* matrix indices, to both units that keep them */
            const uint32_t a = nl_rd32(B, gx + 0x80), b = nl_rd32(B, gx + 0x84);
            nl_pw_cp(p, 0x30, a);
            nl_pw_xf(p, 0x1018, a);
            nl_wr16(B, gx + 2, 1);
            nl_pw_cp(p, 0x40, b);
            nl_pw_xf(p, 0x1019, b);
        }
        if (dirty & 0x10000000u) {  /* the viewport: left, top, width, height, near, far, and the depth scale / offset */
            const double half = nl_ldf(B, r2 + (uint32_t)k_half), zofs = nl_ldf(B, gx + 0x55C), scale = nl_ldf(B, gx + 0x560);
            const double h = nl_ldf(B, gx + 0x550), w = nl_ldf(B, gx + 0x54C), left = nl_ldf(B, gx + 0x544), top = nl_ldf(B, gx + 0x548);
            const double minus_h = -h;
            const double sx = to_single(w * half), hy = to_single(h * half), sy = to_single(minus_h * half);
            const double zn = to_single(nl_ldf(B, gx + 0x554) * scale), zf = to_single(nl_ldf(B, gx + 0x558) * scale);
            const double origin = nl_ldf(B, r2 + (uint32_t)k_zofs);
            double y = to_single(top + hy), x = to_single(left + sx);
            const double sz = to_single(zf - zn);
            x = to_single(origin + x);
            y = to_single(origin + y);
            const double z = to_single(zf + zofs);
            nl_pw8(p, 0x10);
            nl_pw32(p, 0x0005101A);
            nl_pw32(p, f32_as_u32((float)sx));
            nl_pw32(p, f32_as_u32((float)sy));
            nl_pw32(p, f32_as_u32((float)sz));
            nl_pw32(p, f32_as_u32((float)x));
            nl_pw32(p, f32_as_u32((float)y));
            nl_pw32(p, f32_as_u32((float)z));
        }
        if (dirty & 0x08000000u) {  /* the projection: six floats as psq_st sends them, then its kind */
            nl_pw8(p, 0x10);
            nl_pw32(p, 0x00061020);
            for (uint32_t i = 0; i < 24; i += 4) nl_pw32(p, nl_flush_word(nl_rd32(B, gx + 0x52C + i)));
            nl_pw32(p, nl_rd32(B, gx + 0x528));
        }
        nl_wr16(B, gx + 2, 1);
    }
    nl_wr32(B, gx + 0x5FC, 0);
    nl_pw_close(p);
    return 1;
}
static inline int nl_gx_set_dirty_state(Cpu* c, int32_t k, int32_t t_comp, int32_t t_nrm, int32_t t_tex, int32_t k_half, int32_t k_zofs) {
    return nl_gx_dirty_state(c, k, t_comp, t_nrm, t_tex, k_half, k_zofs, 0);
}
/* gx_set_dirty_state_v (batch nw4r1, kirbynw4r): the same, its pipe bytes written through one window test (NlPw) */
static inline int nl_gx_set_dirty_state_v(Cpu* c, int32_t k, int32_t t_comp, int32_t t_nrm, int32_t t_tex, int32_t k_half, int32_t k_zofs) {
    return nl_gx_dirty_state(c, k, t_comp, t_nrm, t_tex, k_half, k_zofs, 1);
}

/* ---- gx_begin: GXBegin(r3 primitive, r4 format, r5 vertices), nothing dirty ---- */
static inline int nl_gx_begin(Cpu* c, int32_t k) {
    NL_GX(k);
    if (nl_rd32(B, gx + 0x5FC)) return 0;
    const uint32_t op = c->r[4] | c->r[3];
    if (!nl_rd32(B, gx)) {  /* a register was written since the last draw: the flush primitive, zeroes */
        const uint32_t n = nl_rd16(B, gx + 4), size = nl_rd16(B, gx + 6), bytes = n * size;
        if (bytes > 0x00FFFFFFu) return 0;
        nl_wr32(B, c->r[R1] + 4, c->lr);
        wii_pipe_put8(0x98);
        wii_pipe_put16(n);
        for (uint32_t i = (bytes + 3) >> 2; bytes && i; i--) wii_pipe_put32(0);
        nl_wr16(B, gx + 2, 1);
        c->r[4] = bytes ? 0 : size;
    } else {
        nl_wr32(B, c->r[R1] + 4, c->lr);
    }
    wii_pipe_put8(op);
    wii_pipe_put16(c->r[5]);
    c->r[3] = 0xCC010000u;
    return 1;
}

/* ---- gx_load_tex_obj_preloaded(r3 object, r4 region, r5 map): a texture without a palette (object +0x1F bit 1) ----
 * t0-t5: the r13 displacements of the six map -> BP register tables. ---- gx_load_tex_obj(r3 object, r4 map): the
 * same with the region the library's own callback gives (region_cb: its address; it reads the object and the state). */
static inline __attribute__((always_inline)) int nl_gx_tex_load(Cpu* c, uint8_t* B, uint32_t gx, uint32_t obj, uint32_t region, uint32_t map,
                                 const int32_t* t) {
    const uint32_t r13 = c->r[13];
    for (int i = 0; i < 6; i++) if (!nl_range_ok(r13 + (uint32_t)t[i], 8)) return 0;
#define NL_REG(i) (nl_rd8(B, r13 + (uint32_t)t[i] + map) << 24)
    const uint32_t mode0 = nl_ins(nl_rd32(B, obj), NL_REG(0), 0, 0, 7), mode1 = nl_ins(nl_rd32(B, obj + 4), NL_REG(1), 0, 0, 7);
    const uint32_t image0 = nl_ins(nl_rd32(B, obj + 8), NL_REG(2), 0, 0, 7), image3 = nl_ins(nl_rd32(B, obj + 12), NL_REG(5), 0, 0, 7);
    const uint32_t image1 = nl_ins(nl_rd32(B, region), NL_REG(3), 0, 0, 7), image2 = nl_ins(nl_rd32(B, region + 4), NL_REG(4), 0, 0, 7);
#undef NL_REG
    nl_wr32(B, c->r[R1] + 4, c->lr);
    nl_gx_bp(mode0);
    nl_gx_bp(mode1);
    nl_gx_bp(image0);
    nl_gx_bp(image1);
    nl_gx_bp(image2);
    wii_pipe_put8(0x61);
    nl_wr32(B, obj, mode0);
    nl_wr32(B, obj + 4, mode1);
    nl_wr32(B, obj + 8, image0);
    nl_wr32(B, region, image1);
    nl_wr32(B, region + 4, image2);
    nl_wr32(B, obj + 12, image3);
    wii_pipe_put32(image3);
    const uint32_t size = nl_rd32(B, obj + 8), mode = nl_rd32(B, obj);  /* read again, as the game's code does */
    nl_wr32(B, gx + 0x564 + 4 * map, size);
    nl_wr32(B, gx + 0x584 + 4 * map, mode);
    const uint32_t dirty = nl_rd32(B, gx + 0x5FC) | 1;
    nl_wr32(B, gx + 0x5FC, dirty);
    NL_GX_SENT();
    c->r[3] = dirty;
    c->r[4] = gx + 4 * map;
    return 1;
}
static inline int nl_gx_load_tex_obj_preloaded(Cpu* c, int32_t k, int32_t t0, int32_t t1, int32_t t2, int32_t t3, int32_t t4, int32_t t5) {
    NL_GX(k);
    const uint32_t obj = c->r[3], region = c->r[4], map = c->r[5];
    if (map > 7 || !nl_range_ok(obj, 0x20) || !nl_range_ok(region, 8) || !(nl_rd8(B, obj + 0x1F) & 2)) return 0;
    const int32_t t[6] = {t0, t1, t2, t3, t4, t5};
    return nl_gx_tex_load(c, B, gx, obj, region, map, t);
}
static inline int nl_gx_load_tex_obj(Cpu* c, int32_t k, uint32_t region_cb, int32_t t0, int32_t t1, int32_t t2, int32_t t3, int32_t t4, int32_t t5) {
    NL_GX(k);
    const uint32_t obj = c->r[3], map = c->r[4];
    if (map > 7 || nl_rd32(B, gx + 0x518) != region_cb || !nl_range_ok(obj, 0x20)) return 0;
    const uint32_t flags = nl_rd8(B, obj + 0x1F), fmt = nl_rd32(B, obj + 0x14);
    if (!(flags & 2)) return 0;
    const uint32_t bank = fmt - 8 <= 2 ? 0x258 : fmt == 6 ? (flags & 1 ? 0x358 : 0x2D8) : (flags & 1 ? 0x2D8 : 0x258);
    const int32_t t[6] = {t0, t1, t2, t3, t4, t5};
    return nl_gx_tex_load(c, B, gx, obj, gx + bank + 16 * map, map, t);
}

/* ---- gx_load_pos_mtx_imm(r3 matrix, r4 slot), gx_load_tex_mtx_imm(r3 matrix, r4 slot, r5 kind): the words as
 * psq_l / psq_st pass them through (every bit kept, denormals flushed) ---- */
static inline int nl_gx_load_pos_mtx_imm(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t m = c->r[3];
    if (!nl_gqr0_floats(c) || !nl_range_ok(m, 48)) return 0;
    wii_pipe_put8(0x10);
    wii_pipe_put32((c->r[4] << 2) | 0x000B0000u);
    for (uint32_t i = 0; i < 48; i += 4) wii_pipe_put32(nl_flush_word(nl_rd32(B, m + i)));
    c->r[4] = 0xCC008000u;
    c->f[1] = nl_ldf(B, m + 0x20); c->p[1] = nl_ldf(B, m + 0x24);
    c->f[2] = nl_ldf(B, m + 0x18); c->p[2] = nl_ldf(B, m + 0x1C);
    return 1;
}
static inline int nl_gx_load_tex_mtx_imm(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t m = c->r[3], slot = c->r[4], kind = c->r[5], bytes = kind ? 32 : 48;
    if (!nl_gqr0_floats(c) || !nl_range_ok(m, bytes)) return 0;
    const uint32_t at = slot < 0x40 ? slot << 2 : ((slot - 0x40) << 2) + 0x500;
    wii_pipe_put8(0x10);
    wii_pipe_put32(at | ((kind == 1 ? 7u : 11u) << 16));  /* the length says 12 for any kind but 1 */
    for (uint32_t i = 0; i < bytes; i += 4) wii_pipe_put32(nl_flush_word(nl_rd32(B, m + i)));
    c->r[4] = 0xCC008000u;
    const uint32_t one = kind ? 0x10 : 0x20, two = kind ? 8 : 0x18;
    c->f[1] = nl_ldf(B, m + one); c->p[1] = nl_ldf(B, m + one + 4);
    c->f[2] = nl_ldf(B, m + two); c->p[2] = nl_ldf(B, m + two + 4);
    return 1;
}

/* ---- gx_init_tex_obj(r3 object, r4 image, r5 width, r6 height, r7 format, r8 / r9 wraps, r10 mipmaps) ----
 * self: the function's address, t_size: its switch's table (format -> the block size's case, as code addresses) ---- */
static inline int nl_gx_init_tex_obj(Cpu* c, uint32_t self, uint32_t t_size, int32_t k_magic, int32_t k_scale) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t r2 = c->r[2], obj = c->r[3], image = c->r[4], w = c->r[5], h = c->r[6], fmt = c->r[7], mip = c->r[10];
    if (!nl_range_ok(obj, 0x20) || !nl_range_ok(r2 + (uint32_t)k_magic, 8) || !nl_range_ok(r2 + (uint32_t)k_scale, 4) ||
        !nl_range_ok(t_size, 60)) return 0;
    uint32_t block, sx, sy;  /* the block kind and its log2 width and height */
    switch ((fmt & 15) > 14 ? 0x1A8u : nl_rd32(B, t_size + 4 * (fmt & 15)) - self) {
    case 0x144: block = 1; sx = 3; sy = 3; break;
    case 0x158: block = 2; sx = 3; sy = 2; break;
    case 0x16C: block = 2; sx = 2; sy = 2; break;
    case 0x180: block = 3; sx = 2; sy = 2; break;
    case 0x194: block = 0; sx = 3; sy = 3; break;
    case 0x1A8: block = 2; sx = 2; sy = 2; break;
    default: return 0;
    }
    nl_wr32(B, c->r[R1] + 4, c->lr);
    memset(B + (obj & 0x3fffffffu), 0, 0x20);
    uint32_t mode0 = nl_ins(nl_ins(0, c->r[8], 0, 30, 31), c->r[9], 2, 28, 29) | 0x10;
    uint32_t flags = 2;
    if (mip) {
        flags = 3;
        mode0 = nl_ins(mode0, fmt - 8 <= 2 ? 5 : 6, 5, 24, 26);
        const uint32_t top = 31 - nl_clz(w > h ? w : h);
        const double bias = u64_as_f64(nl_rd64(B, r2 + (uint32_t)k_magic));
        const double levels = to_single(u64_as_f64(0x4330000000000000ull | top) - bias);
        const uint32_t lod = (uint32_t)ppc_fctiwz(to_single(nl_ldf(B, r2 + (uint32_t)k_scale) * levels));
        nl_wr32(B, obj + 4, nl_ins(0, lod, 8, 16, 23));
        c->f[1] = levels; c->p[1] = levels;
        c->f[2] = bias;
    } else {
        mode0 = nl_ins(mode0, 4, 5, 24, 26);
    }
    nl_wr32(B, obj, mode0);
    nl_wr32(B, obj + 0x14, fmt);
    nl_wr32(B, obj + 8, nl_ins(nl_ins(nl_ins(0, w - 1, 0, 22, 31), h - 1, 10, 12, 21), fmt, 20, 8, 11));
    nl_wr32(B, obj + 12, nl_ins(0, image, 27, 8, 31));
    nl_wr8(B, obj + 0x1E, block);
    nl_wr8(B, obj + 0x1F, flags);
    const uint32_t bw = (uint32_t)((int32_t)(w + (1u << sx) - 1) >> sx), bh = (uint32_t)((int32_t)(h + (1u << sy) - 1) >> sy);
    nl_wr16(B, obj + 0x1C, (bw * bh) & 0x7FFF);
    c->r[3] = h + (1u << sy);
    c->r[4] = bw;
    return 1;
}

/* ---- gx_init_tex_obj_lod(r3 object, r4 min filter, f1 / f2 LODs, f3 bias, r5 mag filter, r6 bias clamp, r7 edge LOD,
 * r8 anisotropy) ---- */
static inline int nl_gx_init_tex_obj_lod(Cpu* c, int32_t k_bmin, int32_t k_bmax, int32_t k_btop, int32_t k_bmul, int32_t k_zero,
                                         int32_t k_lmax, int32_t k_lmul, int32_t t_filt) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t r2 = c->r[2], obj = c->r[3], filt = c->r[13] + (uint32_t)t_filt;
    if (c->r[4] > 7 || !nl_range_ok(obj, 8) || !nl_range_ok(filt, 8) || !nl_range_ok(r2 + (uint32_t)k_bmin, 4) ||
        !nl_range_ok(r2 + (uint32_t)k_bmax, 4) || !nl_range_ok(r2 + (uint32_t)k_btop, 4) || !nl_range_ok(r2 + (uint32_t)k_bmul, 4) ||
        !nl_range_ok(r2 + (uint32_t)k_zero, 4) || !nl_range_ok(r2 + (uint32_t)k_lmax, 4) || !nl_range_ok(r2 + (uint32_t)k_lmul, 4)) return 0;
#define NL_K(d) nl_ldf(B, r2 + (uint32_t)(d))
    double bias = c->f[3];
    if (bias < NL_K(k_bmin)) bias = NL_K(k_bmin);
    else if (bias >= NL_K(k_bmax)) bias = NL_K(k_btop);
    const uint32_t q = (uint32_t)ppc_fctiwz(to_single(NL_K(k_bmul) * bias));
    uint32_t v = nl_ins(nl_ins(nl_rd32(B, obj), q, 9, 15, 22), c->r[5] == 1, 4, 27, 27);
    nl_wr32(B, obj, v);
    v = nl_ins(nl_ins(v, nl_rd8(B, filt + c->r[4]), 5, 24, 26), c->r[7] == 0, 8, 23, 23);
    v = nl_ins(nl_ins(v & 0xFFF9FFFFu, c->r[8], 19, 11, 12), c->r[6], 21, 10, 10);
    nl_wr32(B, obj, v);
    const double zero = NL_K(k_zero), top = NL_K(k_lmax), mul = NL_K(k_lmul);
    double lo = c->f[1], hi = c->f[2];
    if (lo < zero) lo = zero; else if (lo > top) lo = top;
    if (hi < zero) hi = zero; else if (hi > top) hi = top;
#undef NL_K
    lo = to_single(mul * lo);
    const uint64_t lo_i = ppc_fctiwz(lo);
    const uint32_t hi_i = (uint32_t)ppc_fctiwz(to_single(mul * hi));
    nl_wr32(B, obj + 4, nl_ins(nl_ins(nl_rd32(B, obj + 4), (uint32_t)lo_i, 0, 24, 31), hi_i, 8, 16, 23));
    c->r[4] = hi_i;
    c->f[1] = u64_as_f64(lo_i); c->p[1] = lo;
    c->f[2] = hi;
    return 1;
}

/* ---- the switches: `self` is the function's address, `t_case` its table (guest memory: code addresses). An entry
 * outside the cases the shape covers hands the call back. ---- */
/* gx_set_vtx_desc(r3 attribute, r4 how) */
static inline int nl_gx_set_vtx_desc(Cpu* c, int32_t k, uint32_t self, uint32_t t_case) {
    NL_GX(k);
    const uint32_t attr = c->r[3], how = c->r[4];
    uint32_t r3 = attr;
    if (attr <= 25) {
        if (!nl_range_ok(t_case + 4 * attr, 4)) return 0;
        uint32_t field = 0x14, sh, bits = 1;
        switch (nl_rd32(B, t_case + 4 * attr) - self) {
        case 0x020: sh = 0; break;  /* the nine matrix indices: one bit each */
        case 0x034: sh = 1; break;
        case 0x048: sh = 2; break;
        case 0x05C: sh = 3; break;
        case 0x070: sh = 4; break;
        case 0x084: sh = 5; break;
        case 0x098: sh = 6; break;
        case 0x0AC: sh = 7; break;
        case 0x0C0: sh = 8; break;
        case 0x0D4: sh = 9; bits = 3; break;   /* position */
        case 0x0E8: sh = 32; field = 0x524; break;  /* normal */
        case 0x11C: sh = 32; field = 0x525; break;  /* normal, binormal, tangent */
        case 0x150: sh = 13; bits = 3; break;  /* colours */
        case 0x164: sh = 15; bits = 3; break;
        case 0x178: field = 0x18; sh = 0; bits = 3; break;  /* coordinates 0-7 */
        case 0x18C: field = 0x18; sh = 2; bits = 3; break;
        case 0x1A0: field = 0x18; sh = 4; bits = 3; break;
        case 0x1B4: field = 0x18; sh = 6; bits = 3; break;
        case 0x1C8: field = 0x18; sh = 8; bits = 3; break;
        case 0x1DC: field = 0x18; sh = 10; bits = 3; break;
        case 0x1F0: field = 0x18; sh = 12; bits = 3; break;
        case 0x204: field = 0x18; sh = 14; bits = 3; break;
        case 0x214: goto common;
        default: return 0;
        }
        r3 = gx;
        if (sh < 32) {
            const uint32_t m = bits << sh;
            nl_wr32(B, gx + field, ((how << sh) & m) | (nl_rd32(B, gx + field) & ~m));
        } else if (how) {  /* one kind of normal turns the other off */
            nl_wr8(B, gx + field, 1);
            nl_wr8(B, gx + (field ^ 1), 0);
            nl_wr32(B, gx + 0x520, how);
            r3 = 1;
        } else {
            nl_wr8(B, gx + field, 0);
        }
    }
common:;
    uint32_t lo = nl_rd32(B, gx + 0x14);
    if (nl_rd8(B, gx + 0x524) || nl_rd8(B, gx + 0x525)) {
        lo = nl_ins(lo, nl_rd32(B, gx + 0x520), 11, 19, 20);
        r3 = lo;
    } else {
        lo &= ~0x1800u;
    }
    nl_wr32(B, gx + 0x14, lo);
    nl_wr32(B, gx + 0x5FC, nl_rd32(B, gx + 0x5FC) | 8);
    c->r[3] = r3;
    c->r[4] = gx;
    return 1;
}
/* gx_set_vtx_attr_fmt(r3 format, r4 attribute, r5 count, r6 type, r7 fraction) */
static inline int nl_gx_set_vtx_attr_fmt(Cpu* c, int32_t k, uint32_t self, uint32_t t_case) {
    NL_GX(k);
    const uint32_t fmt = c->r[3], which = c->r[4] - 9, cnt = c->r[5], type = c->r[6], frac = c->r[7];
    if (fmt > 7) return 0;
    if (which <= 16) {
        if (!nl_range_ok(t_case + 4 * which, 4)) return 0;
        const uint32_t a = gx + 0x1C + 4 * fmt, b = a + 0x20, d = b + 0x20;
#define NL_PUT(at, e) do { uint32_t v = nl_rd32(B, (at)); v = (e); nl_wr32(B, (at), v); } while (0)
        switch (nl_rd32(B, t_case + 4 * which) - self) {
        case 0x030: NL_PUT(a, nl_ins(nl_ins(nl_ins(v, cnt, 0, 31, 31), type, 1, 28, 30), frac, 4, 23, 27)); break;
        case 0x048:  /* normals: count 2 is "NBT with an index each" */
            NL_PUT(a, nl_ins(v, type, 10, 19, 21));
            NL_PUT(a, cnt == 2 ? v | 0x80000200u : nl_ins(v, cnt, 9, 22, 22) & 0x7FFFFFFFu);
            break;
        case 0x084: NL_PUT(a, nl_ins(nl_ins(v, cnt, 13, 18, 18), type, 14, 15, 17)); break;
        case 0x098: NL_PUT(a, nl_ins(nl_ins(v, cnt, 17, 14, 14), type, 18, 11, 13)); break;
        case 0x0AC: NL_PUT(a, nl_ins(nl_ins(nl_ins(v, cnt, 21, 10, 10), type, 22, 7, 9), frac, 25, 2, 6)); break;
        case 0x0C4: NL_PUT(b, nl_ins(nl_ins(nl_ins(v, cnt, 0, 31, 31), type, 1, 28, 30), frac, 4, 23, 27)); break;
        case 0x0DC: NL_PUT(b, nl_ins(nl_ins(nl_ins(v, cnt, 9, 22, 22), type, 10, 19, 21), frac, 13, 14, 18)); break;
        case 0x0F4: NL_PUT(b, nl_ins(nl_ins(nl_ins(v, cnt, 18, 13, 13), type, 19, 10, 12), frac, 22, 5, 9)); break;
        case 0x10C:
            NL_PUT(b, nl_ins(nl_ins(v, cnt, 27, 4, 4), type, 28, 1, 3));
            NL_PUT(d, nl_ins(v, frac, 0, 27, 31));
            break;
        case 0x12C: NL_PUT(d, nl_ins(nl_ins(nl_ins(v, cnt, 5, 26, 26), type, 6, 23, 25), frac, 9, 18, 22)); break;
        case 0x144: NL_PUT(d, nl_ins(nl_ins(nl_ins(v, cnt, 14, 17, 17), type, 15, 14, 16), frac, 18, 9, 13)); break;
        case 0x15C: NL_PUT(d, nl_ins(nl_ins(nl_ins(v, cnt, 23, 8, 8), type, 24, 5, 7), frac, 27, 0, 4)); break;
        case 0x170: break;
        default: return 0;
        }
#undef NL_PUT
    }
    const uint32_t dirty = nl_rd32(B, gx + 0x5FC), formats = nl_rd8(B, gx + 0x5FB);
    nl_wr32(B, gx + 0x5FC, dirty | 0x10);
    nl_wr8(B, gx + 0x5FB, formats | (1u << fmt));
    c->r[3] = formats;
    c->r[4] = dirty;
    return 1;
}
/* gx_set_tex_coord_gen(r3 coordinate, r4 function, r5 source, r6 matrix, r7 normalise, r8 second matrix) */
static inline int nl_gx_set_tex_coord_gen(Cpu* c, int32_t k, uint32_t self, uint32_t t_case) {
    NL_GX(k);
    const uint32_t coord = c->r[3], func = c->r[4], src = c->r[5], mtx = c->r[6];
    if (coord > 7) return 0;
    uint32_t row = 5, form = 0;
    if (src <= 20) {
        if (!nl_range_ok(t_case + 4 * src, 4)) return 0;
        switch (nl_rd32(B, t_case + 4 * src) - self) {
        case 0x02C: row = 0; form = 1; break;
        case 0x038: row = 1; form = 1; break;
        case 0x044: row = 3; form = 1; break;
        case 0x050: row = 4; form = 1; break;
        case 0x05C: case 0x064: row = 2; break;
        case 0x06C: row = 5; break;
        case 0x074: row = 6; break;
        case 0x07C: row = 7; break;
        case 0x084: row = 8; break;
        case 0x08C: row = 9; break;
        case 0x094: row = 10; break;
        case 0x09C: row = 11; break;
        case 0x0A4: row = 12; break;
        case 0x0A8: break;
        default: return 0;
        }
    }
    uint32_t gen = 0;
    if (func - 2 <= 7) gen = nl_ins(nl_ins((form << 2) | 0x10 | (row << 7), src - 12, 12, 17, 19), func - 2, 15, 14, 16);
    else if (func == 1) gen = (form << 2) | (row << 7);
    else if (func == 0) gen = 2 | (form << 2) | (row << 7);
    else if (func == 10) gen = (form << 2) | (src == 19 ? 0x20 : 0x30) | (2 << 7);
    nl_wr32(B, gx + 0xC8 + 4 * coord, gen);
    const uint32_t dirty = nl_rd32(B, gx + 0x5FC) | (0x10000u << coord);
    nl_wr32(B, gx + 0x5FC, dirty);
    const uint32_t post = nl_ins(nl_ins(0, c->r[8] - 0x40, 0, 26, 31), c->r[7], 8, 23, 23);
    nl_wr32(B, gx + 0xE8 + 4 * coord, post);
    const uint32_t at = gx + (coord < 4 ? 0x80 : 0x84), sh = coord < 4 ? 6 * coord + 6 : 6 * (coord - 4), m = 0x3Fu << sh;
    nl_wr32(B, at, ((mtx << sh) & m) | (nl_rd32(B, at) & ~m));
    nl_wr32(B, gx + 0x5FC, dirty | 0x04000000u);
    c->r[4] = post;
    return 1;
}

/* ---- the TEV stage packers: one register of the state block changed and sent ---- */
/* gx_set_tev_order(r3 stage, r4 coordinate, r5 map, r6 colour); t_chan: colour -> its code */
static inline int nl_gx_set_tev_order(Cpu* c, int32_t k, uint32_t t_chan) {
    NL_GX(k);
    const uint32_t stage = c->r[3], map = c->r[5];
    uint32_t coord = c->r[4];
    if (stage > 15) return 0;
    const uint32_t at = gx + 0x150 + 4 * (stage >> 1), m = map & ~0x100u, m3 = m >= 8 ? 0 : m, bit = 1u << stage;
    const uint32_t chan = c->r[6];
    if (chan != 0xFF && !nl_range_ok(t_chan + 4 * chan, 4)) return 0;
    const uint32_t color = chan == 0xFF ? 7 : nl_rd32(B, t_chan + 4 * chan), on = map != 0xFF && !(map & 0x100);
    nl_wr32(B, gx + 0x5A4 + 4 * stage, map);
    const uint32_t scaled = nl_rd32(B, gx + 0x5E8);
    if ((int32_t)coord >= 8) {
        nl_wr32(B, gx + 0x5E8, scaled & ~bit);
        coord = 0;
    } else {
        nl_wr32(B, gx + 0x5E8, scaled | bit);
    }
    uint32_t v = nl_rd32(B, at);
    if (stage & 1) v = nl_ins(nl_ins(nl_ins(nl_ins(v, m3, 12, 17, 19), coord, 15, 14, 16), color, 19, 10, 12), on, 18, 13, 13);
    else v = nl_ins(nl_ins(nl_ins(nl_ins(v, m3, 0, 29, 31), coord, 3, 26, 28), color, 7, 22, 24), on, 6, 25, 25);
    nl_wr32(B, at, v);
    nl_gx_bp(v);
    NL_GX_SENT();
    nl_wr32(B, gx + 0x5FC, nl_rd32(B, gx + 0x5FC) | 1);
    c->r[3] = v;
    c->r[4] = 0xCC010000u;
    return 1;
}
/* gx_set_tev_color_s10(r3 register, r4 four signed 10-bit values): the second word three times, as the library does */
static inline int nl_gx_set_tev_color_s10(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t reg = c->r[3] << 1, at = c->r[4];
    if (!nl_range_ok(at, 8)) return 0;
    const uint32_t rg = nl_rd32(B, at), ba = nl_rd32(B, at + 4);
    const uint32_t ra = nl_ins(nl_ins((reg + 0xE0) << 24, rg, 16, 21, 31), ba, 12, 9, 19);
    const uint32_t bg = nl_ins(nl_ins((reg + 0xE1) << 24, ba, 16, 21, 31), rg, 12, 9, 19);
    nl_gx_bp(ra);
    nl_gx_bp(bg);
    nl_gx_bp(bg);
    nl_gx_bp(bg);
    NL_GX_SENT();
    c->r[3] = gx;
    c->r[4] = 0x61;
    return 1;
}
/* gx_set_tev_color / gx_set_tev_kcolor (r3 register, r4 RGBA8) */
static inline __attribute__((always_inline)) int nl_gx_tev_rgba(Cpu* c, int32_t k, int konst) {
    NL_GX(k);
    const uint32_t reg = c->r[3] << 1, at = c->r[4];
    if (!nl_range_ok(at, 4)) return 0;
    const uint32_t rgba = nl_rd32(B, at);
    uint32_t ra = nl_ins(nl_ins((reg + 0xE0) << 24, rgba, 8, 24, 31), rgba, 12, 12, 19);
    uint32_t bg = nl_ins(nl_ins((reg + 0xE1) << 24, rgba, 24, 24, 31), rgba, 28, 12, 19);
    if (konst) { ra = nl_ins(ra, 8, 20, 8, 11); bg = nl_ins(bg, 8, 20, 8, 11); }
    nl_gx_bp(ra);
    nl_gx_bp(bg);
    if (!konst) { nl_gx_bp(bg); nl_gx_bp(bg); }
    NL_GX_SENT();
    c->r[3] = gx;
    c->r[4] = 0xCC010000u;
    return 1;
}
static inline int nl_gx_set_tev_color(Cpu* c, int32_t k) { return nl_gx_tev_rgba(c, k, 0); }
static inline int nl_gx_set_tev_kcolor(Cpu* c, int32_t k) { return nl_gx_tev_rgba(c, k, 1); }
/* gx_set_tev_indirect(r3 stage, r4 indirect stage, r5 format, r6 bias, r7 matrix, r8 / r9 wraps, r10 add, and on the
 * stack the LOD flag (a byte) and the alpha), gx_set_tev_direct(r3 stage): all of them 0 */
static inline int nl_gx_set_tev_indirect(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t sp = c->r[R1], id = c->r[3] + 0x10;
    uint32_t v = nl_ins(nl_ins(nl_ins(0, c->r[4], 0, 30, 31), c->r[5], 2, 28, 29), c->r[6], 4, 25, 27);
    v = nl_ins(nl_ins(v, nl_rd32(B, sp + 12), 7, 23, 24), c->r[7], 9, 19, 22);
    v = nl_ins(nl_ins(v, c->r[8], 13, 16, 18), c->r[9], 16, 13, 15);
    v = nl_ins(nl_ins(nl_ins(v, nl_rd8(B, sp + 11), 19, 12, 12), c->r[10], 20, 11, 11), id, 24, 0, 7);
    nl_gx_bp(v);
    NL_GX_SENT();
    c->r[3] = gx;
    c->r[4] = id;
    return 1;
}
static inline int nl_gx_set_tev_direct(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t id = c->r[3] + 0x10;
    nl_wr32(B, c->r[R1] + 4, c->lr);
    nl_gx_bp(id << 24);
    NL_GX_SENT();
    c->r[3] = gx;
    c->r[4] = id;
    return 1;
}
/* gx_set_tev_swap_mode_table(r3 table, r4-r7 the four channels) */
static inline int nl_gx_set_tev_swap_mode_table(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t table = c->r[3], at = gx + 0x200 + 8 * table;
    if (table > 3) return 0;
    const uint32_t rg = nl_ins(nl_ins(nl_rd32(B, at), c->r[4], 0, 30, 31), c->r[5], 2, 28, 29);
    nl_wr32(B, at, rg);
    nl_gx_bp(rg);
    const uint32_t ba = nl_ins(nl_ins(nl_rd32(B, at + 4), c->r[6], 0, 30, 31), c->r[7], 2, 28, 29);
    nl_wr32(B, at + 4, ba);
    nl_gx_bp(ba);
    NL_GX_SENT();
    c->r[3] = ba;
    c->r[4] = 8 * table + 4;
    return 1;
}
/* gx_set_tev_color_in / _alpha_in (r3 stage, r4-r7 the inputs) */
static inline int nl_gx_set_tev_color_in(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t at = gx + 0x180 + 4 * c->r[3];
    if (c->r[3] > 15) return 0;
    const uint32_t v = nl_ins(nl_ins(nl_ins(nl_ins(nl_rd32(B, at), c->r[4], 12, 16, 19), c->r[5], 8, 20, 23), c->r[6], 4, 24, 27),
                              c->r[7], 0, 28, 31);
    nl_gx_bp(v);
    nl_wr32(B, at, v);
    NL_GX_SENT();
    c->r[3] = 0xCC010000u;
    return 1;
}
static inline int nl_gx_set_tev_alpha_in(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t at = gx + 0x1C0 + 4 * c->r[3];
    if (c->r[3] > 15) return 0;
    const uint32_t v = nl_ins(nl_ins(nl_ins(nl_ins(nl_rd32(B, at), c->r[4], 13, 16, 18), c->r[5], 10, 19, 21), c->r[6], 7, 22, 24),
                              c->r[7], 4, 25, 27);
    nl_gx_bp(v);
    nl_wr32(B, at, v);
    NL_GX_SENT();
    c->r[3] = 0xCC010000u;
    return 1;
}
/* gx_set_tev_color_op / _alpha_op (r3 stage, r4 operation, r5 bias, r6 scale, r7 clamp, r8 output) */
static inline __attribute__((always_inline)) int nl_gx_tev_op(Cpu* c, int32_t k, uint32_t first) {
    NL_GX(k);
    const uint32_t at = gx + first + 4 * c->r[3], op = c->r[4];
    if (c->r[3] > 15) return 0;
    uint32_t v = nl_ins(nl_rd32(B, at), op, 18, 13, 13);
    if ((int32_t)op <= 1) v = nl_ins(nl_ins(v, c->r[6], 20, 10, 11), c->r[5], 16, 14, 15);
    else v = nl_ins(v, op, 19, 10, 11) | 0x30000u;  /* the comparisons */
    v = nl_ins(nl_ins(v, c->r[7], 19, 12, 12), c->r[8], 22, 8, 9);
    nl_gx_bp(v);
    nl_wr32(B, at, v);
    NL_GX_SENT();
    c->r[3] = 0xCC010000u;
    return 1;
}
static inline int nl_gx_set_tev_color_op(Cpu* c, int32_t k) { return nl_gx_tev_op(c, k, 0x180); }
static inline int nl_gx_set_tev_alpha_op(Cpu* c, int32_t k) { return nl_gx_tev_op(c, k, 0x1C0); }
/* gx_set_tev_kcolor_sel / _kalpha_sel (r3 stage, r4 selection): two stages a register */
static inline __attribute__((always_inline)) int nl_gx_tev_ksel(Cpu* c, int32_t k, unsigned odd, unsigned even) {
    NL_GX(k);
    const uint32_t stage = c->r[3], at = gx + 0x200 + 4 * (stage >> 1), sh = stage & 1 ? odd : even, m = 0x1Fu << sh;
    if (stage > 15) return 0;
    const uint32_t v = ((c->r[4] << sh) & m) | (nl_rd32(B, at) & ~m);
    nl_wr32(B, at, v);
    nl_gx_bp(v);
    NL_GX_SENT();
    c->r[3] = v;
    c->r[4] = 0xCC010000u;
    return 1;
}
static inline int nl_gx_set_tev_kcolor_sel(Cpu* c, int32_t k) { return nl_gx_tev_ksel(c, k, 14, 4); }
static inline int nl_gx_set_tev_kalpha_sel(Cpu* c, int32_t k) { return nl_gx_tev_ksel(c, k, 19, 9); }
/* gx_set_tev_swap_mode(r3 stage, r4 raster table, r5 texture table) */
static inline int nl_gx_set_tev_swap_mode(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t at = gx + 0x1C0 + 4 * c->r[3];
    if (c->r[3] > 15) return 0;
    const uint32_t v = nl_ins(nl_ins(nl_rd32(B, at), c->r[4], 0, 30, 31), c->r[5], 2, 28, 29);
    nl_wr32(B, at, v);
    nl_gx_bp(v);
    NL_GX_SENT();
    c->r[3] = v;
    return 1;
}
/* gx_set_alpha_compare(r3, r4 first test, r5 how they join, r6, r7 second test) */
static inline int nl_gx_set_alpha_compare(Cpu* c, int32_t k) {
    NL_GX(k);
    uint32_t v = nl_ins(nl_ins(0xF3000000u, c->r[4], 0, 24, 31), c->r[7], 8, 16, 23);
    v = nl_ins(nl_ins(nl_ins(v, c->r[3], 16, 13, 15), c->r[6], 19, 10, 12), c->r[5], 22, 8, 9);
    nl_gx_bp(v);
    NL_GX_SENT();
    c->r[4] = gx;
    return 1;
}
/* gx_set_blend_mode(r3 kind, r4 source, r5 destination, r6 logic operation) */
static inline int nl_gx_set_blend_mode(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t kind = c->r[3];
    uint32_t v = nl_ins(nl_ins(nl_ins(nl_rd32(B, gx + 0x220), kind == 3, 11, 20, 20), kind, 0, 31, 31), kind == 2, 1, 30, 30);
    v = nl_ins(nl_ins(nl_ins(v, c->r[6], 12, 16, 19), c->r[4], 8, 21, 23), c->r[5], 5, 24, 26);
    nl_gx_bp(v);
    nl_wr32(B, gx + 0x220, v);
    NL_GX_SENT();
    return 1;
}
/* gx_set_chan_ctrl(r3 channel, r4 lit, r5 / r6 ambient and material sources, r7 lights, r8 diffuse, r9 attenuation) */
static inline int nl_gx_set_chan_ctrl(Cpu* c, int32_t k) {
    NL_GX(k);
    const uint32_t chan = c->r[3], lights = c->r[7], atten = c->r[9], ch = chan & 3;
    uint32_t v = nl_ins(nl_ins(nl_ins(0, c->r[4], 1, 30, 30), c->r[6], 0, 31, 31), c->r[5], 6, 25, 25);
    v = nl_ins(nl_ins(v, atten ? c->r[8] : 0, 7, 23, 24), atten != 2, 9, 22, 22);
    v = nl_ins(nl_ins(nl_ins(v, atten != 0, 10, 21, 21), lights, 2, 26, 29), lights, 7, 17, 20);
    nl_wr32(B, gx + 0xB8 + 4 * ch, v);
    uint32_t dirty = nl_rd32(B, gx + 0x5FC);
    c->r[4] = dirty;
    dirty |= 0x1000u << ch;
    if (chan == 4 || chan == 5) {  /* colour and alpha together */
        nl_wr32(B, gx + 0xC0 + 4 * (chan - 4), v);
        dirty |= chan == 4 ? 0x5000 : 0xA000;
    }
    nl_wr32(B, gx + 0x5FC, dirty);
    return 1;
}
/* gx_set_array(r3 attribute, r4 address, r5 stride): NBT's array is the normals' */
static inline int nl_gx_set_array(Cpu* c) {
    const uint32_t array = (c->r[3] == 25 ? 10 : c->r[3]) - 9, at = c->r[4] & 0x3FFFFFFFu;
    nl_gx_cp(array | 0xA0, at);
    nl_gx_cp(array | 0xB0, c->r[5]);
    c->r[3] = at;
    return 1;
}
/* gx_clear_vtx_desc() */
static inline int nl_gx_clear_vtx_desc(Cpu* c, int32_t k) {
    NL_GX(k);
    nl_wr32(B, gx + 0x14, 0x200);
    nl_wr32(B, gx + 0x18, 0);
    nl_wr8(B, gx + 0x524, 0);
    nl_wr8(B, gx + 0x525, 0);
    nl_wr32(B, gx + 0x5FC, nl_rd32(B, gx + 0x5FC) | 8);
    c->r[3] = 0x200;
    c->r[4] = 0;
    return 1;
}

/* ---- C library and AX delay rows (batch mem1) ----
 * The compiler's runtime library (memcpy / memmove in one, memset, strcmp, strncmp, strlen) and the RVL SDK's AX delay
 * effect. Results, the registers the translation writes back (r3, r4, f1, f2, ctr, ca, the stack word of a saved lr)
 * and the bytes are the game's. A body takes only ranges that lie whole in MEM1 or MEM2: hardware, the locked cache, the
 * guard pages past the memories and anything that would run into them go to the game's code. A store into a page the
 * runtime watches (memory_watch.c) faults and is done again after the page is opened, whichever code makes it, so the
 * host's block copies are as good as the translation's stores there.
 * The game's loops look for interrupts at every turn, a body only at its entry: it takes NL_MEM_MAX bytes at most. */
#define NL_MEM_MAX 0x10000u
/* how many bytes from a on are memory of the same part (0: a is not in MEM1 or MEM2) */
static inline __attribute__((always_inline)) uint32_t nl_ram_left(uint32_t a) {
    a &= 0x3fffffffu;
    if (a < MEM1_SIZE) return MEM1_SIZE - a;
    return a - MEM2_START < MEM2_SIZE ? MEM2_START + MEM2_SIZE - a : 0;
}
static inline __attribute__((always_inline)) uint64_t nl_get64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline __attribute__((always_inline)) void nl_put64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
typedef uint8_t NlV16 __attribute__((vector_size(16)));
/* memmove: up to 64 bytes in place (everything loaded before the first store) */
static inline void nl_move(uint8_t* d, const uint8_t* s, uint32_t n) {
    if (n > 64) { memmove(d, s, n); return; }
    if (n >= 16) {
        NlV16 a, b, y, z;
        const uint32_t mid = n > 32 ? 16 : 0;  /* 33..64: 16 at each end and 16 inside each of them */
        memcpy(&a, s, 16); memcpy(&b, s + mid, 16); memcpy(&y, s + n - 16 - mid, 16); memcpy(&z, s + n - 16, 16);
        memcpy(d, &a, 16); memcpy(d + mid, &b, 16); memcpy(d + n - 16 - mid, &y, 16); memcpy(d + n - 16, &z, 16);
    } else if (n >= 8) {
        const uint64_t a = nl_get64(s), z = nl_get64(s + n - 8);
        nl_put64(d, a); nl_put64(d + n - 8, z);
    } else if (n >= 4) {
        uint32_t a, z;
        memcpy(&a, s, 4); memcpy(&z, s + n - 4, 4);
        memcpy(d, &a, 4); memcpy(d + n - 4, &z, 4);
    } else if (n) {
        const uint8_t a = s[0], m = s[n >> 1], z = s[n - 1];
        d[0] = a; d[n >> 1] = m; d[n - 1] = z;
    }
}
/* c_memmove(r3 to, r4 from, r5 bytes): upwards when `from` is the higher address, else downwards, so overlaps come out
 * right as long as the two addresses are in the same mirror (else the order is the addresses', not the memory's: the
 * game's code). What it leaves: r3 kept; r4 past the source (upwards, by the size and alignment it chose its loop by);
 * f1 / f2 the first two doubles of the last 32-byte block; ctr 0. */
static inline int nl_c_memmove(Cpu* c) {
    const uint32_t d = c->r[3], s = c->r[4], n = c->r[5];
    if (n == 0 || s == d) return 1;
    if (n > NL_MEM_MAX || nl_ram_left(d) < n || nl_ram_left(s) < n) return 0;
    if (((s ^ d) >> 30) && !nl_apart(s, n, d, n)) return 0;
    uint8_t* const B = GUEST_BASE;
    nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n);
    const uint32_t doubles = n >= 128 && ((s ^ d) & 7) == 0;
    if (s > d) {
        if (doubles) {
            const uint32_t head = d & 7 ? 8 - (d & 7) : 0, last = head + ((n - head) & ~31u) - 32;
            c->f[1] = u64_as_f64(nl_rd64(B, d + last));
            c->f[2] = u64_as_f64(nl_rd64(B, d + last + 8));
            c->r[4] = s + n - (((n - head) & 31) != 0);
        } else if (n > 20 && n < 128 && ((s ^ d) & 3) == 0) {
            const uint32_t head = 4 - (s & 3);
            c->r[4] = s + n - (((n - head) & 15) != 0);
        }
    } else if (doubles) {
        const uint32_t last = (n - ((d + n) & 7)) & 31;  /* the lowest block, stored last */
        c->f[1] = u64_as_f64(nl_rd64(B, d + last + 24));
        c->f[2] = u64_as_f64(nl_rd64(B, d + last + 16));
    }
    c->ctr = 0;
    return 1;
}
/* c_memset(r3 to, r4 byte, r5 bytes): r3 kept; r4 the byte doubled when the word loops made it so. The game's code keeps
 * lr and r31 on the stack: a fill over them is its own. */
static inline int nl_c_memset(Cpu* c) {
    const uint32_t d = c->r[3], v = c->r[4] & 0xFF, n = c->r[5], r1 = c->r[R1];
    if (n > NL_MEM_MAX || (n && (nl_ram_left(d) < n || !nl_apart(d, n, r1 - 16, 24)))) return 0;
    uint8_t* const B = GUEST_BASE;
    uint8_t* const p = B + (d & 0x3fffffffu);
    nl_wr32(B, r1 + 4, c->lr);
    c->r[0] = c->lr;
    if (n == 0) return 1;
    if (n > 64) memset(p, (int)v, n);
    else {
        const uint64_t w = v * 0x0101010101010101ull;
        if (n >= 16) {
            NlV16 x;
            nl_put64((uint8_t*)&x, w); nl_put64((uint8_t*)&x + 8, w);
            const uint32_t mid = n > 32 ? 16 : 0;
            memcpy(p, &x, 16); memcpy(p + mid, &x, 16); memcpy(p + n - 16 - mid, &x, 16); memcpy(p + n - 16, &x, 16);
        } else if (n >= 8) { nl_put64(p, w); nl_put64(p + n - 8, w); }
        else if (n >= 4) { memcpy(p, &w, 4); memcpy(p + n - 4, &w, 4); }
        else { p[0] = (uint8_t)v; p[n >> 1] = (uint8_t)v; p[n - 1] = (uint8_t)v; }
    }
    if (n >= 32 && v) c->r[4] = v | v << 8;
    c->ca = 1;
    return 1;
}
/* Strings, eight bytes at a time: a block is read only inside the 4 KiB page of a byte the game's code reads too, so
 * no page is touched that it leaves alone (a held page would be filled early). In a little-endian load the first
 * byte is the lowest: the lowest set bit of `differs | is zero` is in the first byte that ends the comparison. */
static inline __attribute__((always_inline)) int nl_in_page(uint32_t a) { return (a & 0xFFFu) <= 0xFF8u; }
static inline __attribute__((always_inline)) uint64_t nl_zero_bytes(uint64_t x) {
    return (x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull;
}
/* the index of the first byte that differs or ends both strings, or `most` when none does before it; -1: not within
 * the memory (or NL_MEM_MAX) */
static inline int64_t nl_str_stop(uint8_t* B, uint32_t a, uint32_t b, uint32_t most) {
    const uint32_t la = nl_ram_left(a), lb = nl_ram_left(b);
    uint32_t left = la < lb ? la : lb, i = 0;
    if (left > NL_MEM_MAX) left = NL_MEM_MAX;
    const uint8_t* const pa = B + (a & 0x3fffffffu);
    const uint8_t* const pb = B + (b & 0x3fffffffu);
    while (i < most) {
        if (i + 8 <= left && nl_in_page(a + i) && nl_in_page(b + i)) {
            const uint64_t x = nl_get64(pa + i), y = nl_get64(pb + i), stop = (x ^ y) | nl_zero_bytes(x);
            if (stop) { i += (uint32_t)__builtin_ctzll(stop) >> 3; return i < most ? i : most; }
            i += 8;
        } else {
            if (i >= left) return -1;
            if (pa[i] != pb[i] || !pa[i]) return i;
            i++;
        }
    }
    return most;
}
/* c_strcmp(r3, r4): the difference of the first bytes that differ, else 0; r4 at the byte that ended it. When the two
 * share an alignment other than 0 and the first bytes agree, ctr counts the bytes left to the first word. */
static inline int nl_c_strcmp(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3], b = c->r[4], lead = 3 - (a & 3);
    if (!nl_ram_left(a) || !nl_ram_left(b)) return 0;
    const uint32_t first = nl_rd8(B, a);
    if (first != nl_rd8(B, b)) { c->r[3] = first - nl_rd8(B, b); return 1; }  /* the usual end */
    const int64_t at = nl_str_stop(B, a, b, 0xFFFFFFFFu);
    if (at < 0) return 0;
    const uint32_t i = (uint32_t)at;
    if (((a ^ b) & 3) == 0 && lead != 3 && first) {
        c->ca = 1;
        c->ctr = i <= lead ? lead - (i - 1) : 0;
    }
    c->r[3] = nl_rd8(B, a + i) - nl_rd8(B, b + i);
    c->r[4] = b + i;
    return 1;
}
/* c_strncmp(r3, r4, r5 most): r4 at the last byte compared */
static inline int nl_c_strncmp(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3], b = c->r[4], n = c->r[5];
    const int64_t at = nl_str_stop(B, a, b, n);
    if (at < 0) return 0;
    const uint32_t i = (uint32_t)at;
    c->ca = !(n == 0xFFFFFFFFu && i == 0);
    c->r[3] = i == n ? 0 : nl_rd8(B, a + i) - nl_rd8(B, b + i);
    c->r[4] = i == n ? b + n - 1 : b + i;
    return 1;
}
/* c_strlen(r3): r4 at the end */
static inline int nl_c_strlen(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t a = c->r[3];
    const uint8_t* const p = B + (a & 0x3fffffffu);
    uint32_t left = nl_ram_left(a), i = 0;
    if (left > NL_MEM_MAX) left = NL_MEM_MAX;
    for (;;) {
        if (i + 8 <= left && nl_in_page(a + i)) {
            const uint64_t stop = nl_zero_bytes(nl_get64(p + i));
            if (stop) { i += (uint32_t)__builtin_ctzll(stop) >> 3; break; }
            i += 8;
        } else {
            if (i >= left) return 0;
            if (!p[i]) break;
            i++;
        }
    }
    c->r[3] = i;
    c->r[4] = a + i;
    return 1;
}
/* axfx_delay_kernel(r3 the three aux buffers, r4 the effect's state), one 3 ms frame of integers. The state:
 *   +0x00 a line per channel, +0x0C their index, +0x10 their length, +0x18 feedback; +0x1C..+0x24 the lowpass's last
 *   value per channel, +0x28 its coefficient (of 128); +0x2C output gain, +0x30 the second output's; +0x34 busy (set:
 *   clear bit 1 and do nothing); +0x48 a send (three buffers added to the input), +0x4C a second output bus. */
static inline int nl_axfx_delay_kernel(Cpu* c) {
    uint8_t* const B = GUEST_BASE;
    const uint32_t r1 = c->r[R1], r3 = c->r[3], st = c->r[4], SIZE = 0x50, BUF = 96 * 4;
#define NL_DL_OK(a, n) (nl_ram_left(a) >= (n) && nl_apart((a), (n), st, SIZE) && nl_apart((a), (n), r1 - 0x40, 0x48))
    if (nl_ram_left(st) < SIZE || !nl_apart(st, SIZE, r1 - 0x40, 0x48)) return 0;
    const uint32_t busy = nl_rd32(B, st + 0x34);
    if (busy) {
        nl_wr32(B, r1 + 4, c->lr);
        nl_wr32(B, st + 0x34, busy & 0xFFFFFFFDu);
        return 1;
    }
    const uint32_t send = nl_rd32(B, st + 0x48), outb = nl_rd32(B, st + 0x4C);
    if (!NL_DL_OK(r3, 12) || (send && !NL_DL_OK(send, 12)) || (outb && !NL_DL_OK(outb, 12))) return 0;
    const uint32_t len = nl_rd32(B, st + 0x10);
    uint32_t at = nl_rd32(B, st + 0x0C);
    if (at >= len || len > 0x1000000u) return 0;
    uint32_t line[3], in[3], snd[3] = {0, 0, 0}, bus[3] = {0, 0, 0}, low[3];
    for (int k = 0; k < 3; k++) {
        line[k] = nl_rd32(B, st + 4u * k);
        in[k] = nl_rd32(B, r3 + 4u * k);
        low[k] = nl_rd32(B, st + 0x1C + 4u * k);
        if (send) snd[k] = nl_rd32(B, send + 4u * k);
        if (outb) bus[k] = nl_rd32(B, outb + 4u * k);
        if (!NL_DL_OK(line[k], 4 * len) || !NL_DL_OK(in[k], BUF)) return 0;
        if ((send && !NL_DL_OK(snd[k], BUF)) || (outb && !NL_DL_OK(bus[k], BUF))) return 0;
    }
#undef NL_DL_OK
    const uint32_t feed = nl_rd32(B, st + 0x18), old = nl_rd32(B, st + 0x28), fresh = 0x80 - old;
    const uint32_t gain = nl_rd32(B, st + 0x2C), gain2 = nl_rd32(B, st + 0x30);
    nl_wr32(B, r1 + 4, c->lr);
#define NL_SAR7(v) ((uint32_t)((int32_t)(v) >> 7))
    uint32_t wet[3];
    for (uint32_t i = 0; i < BUF; i += 4) {
        uint32_t x[3];
        for (int k = 0; k < 3; k++) {  /* everything a sample reads, before anything it stores (buffers may overlap) */
            wet[k] = nl_rd32(B, line[k] + 4 * at);
            x[k] = nl_rd32(B, in[k] + i) + (send ? nl_rd32(B, snd[k] + i) : 0);
        }
        for (int k = 0; k < 3; k++) {
            low[k] = NL_SAR7(fresh * x[k] + old * low[k]);
            nl_wr32(B, line[k] + 4 * at, low[k] + NL_SAR7(wet[k] * feed));
        }
        if (++at >= len) at = 0;
        for (int k = 0; k < 3; k++) nl_wr32(B, in[k] + i, NL_SAR7(wet[k] * gain));
        if (outb) for (int k = 0; k < 3; k++) nl_wr32(B, bus[k] + i, NL_SAR7(wet[k] * gain2));
    }
#undef NL_SAR7
    for (int k = 0; k < 3; k++) nl_wr32(B, st + 0x1C + 4u * k, low[k]);
    nl_wr32(B, st + 0x0C, at);
    const uint32_t last = wet[2] * (outb ? gain2 : gain);
    c->ca = (int32_t)last < 0 && (last & 0x7F);
    c->ctr = 0;
    if (send) c->r[3] = snd[0] + BUF;
    return 1;
}

/* ======== batch spline1 (kirbyyarnnative): a game engine's planar cubic B-spline point ========
 * bspline2_eval(r3 curve, r4 span, r5 weights word or 0, r6 out; f1 = t): out = the sum of four control points (x, y:
 * the first two floats of 20-byte rows at curve + 4's pointer, rows span - 3 .. span) times the four cubic basis
 * values of t over the knots at curve + 8's pointer; t lies in the span [knot[span], knot[span + 1]). Not SDK code: a
 * title's own (its profile names where), found by shape like any row.
 *
 * What the game's code does (and the translation of it, which is what "the same" is measured against): it calls four
 * basis functions, one per control point. Each is the whole Cox - de Boor recursion written out: 14 terms, a term being
 *     if (zero == value) skip;  d = to_single(t - knot) or to_single(knot - t);  if (zero == d) skip;
 *     acc = to_single(to_single(d * value) * recip + acc)
 * with recip = one Newton step, in paired singles, on fres of a knot difference: e = to_single(fres(den)),
 * to_single(-(den * to_single(e * e) - to_single(e + e))). The values of level 0 are constants loaded from small data
 * (0.0, and 1.0 for the one span that holds t), every acc starts at that 0.0, and the two terms of a value are always
 * the left one (t - knot) then the right one (knot - t). Then four scalings and three sums of 2-vectors through its
 * frame, and a copy to out.
 *
 * The body below gives the same bytes and registers with far less work:
 *  - with the constants 0.0 and 1.0 (read from guest memory at every call: any other bits hand the call back) a term
 *    whose value is the constant 0.0 is skipped before it loads anything, so of the 56 terms only 16 can run, on 9
 *    values (2 of level 1, 3 of level 2, the 4 results) and 6 knots (span - 2 .. span + 3);
 *  - a value that two of the four functions compute is the same expression of the same inputs in both (the same
 *    distance, knot difference, lower value, and 0.0 to start from), so it is computed once; so is each of the 6
 *    reciprocals (a function of its knot difference alone) and each of the 6 distances;
 *  - in float arithmetic where that is the same number. Every input is a float (t is checked: a double that is not a
 *    float hands the call back). For +, -, * and / of two floats, the double result rounded to float is the float
 *    operation's result (a product of two floats is exact in a double; for the others 53 >= 2 * 24 + 2 bits make the
 *    second rounding harmless), so those are float operations here: fres is
 *    (float)(1.0 / den) in the translation (swhd_ppc.h ppc_fres: the host's division, not the processor's table), a
 *    float division. The two multiply-add shapes are NOT float operations (the sum of an exact product and a third
 *    number is rounded to double first): they stay double, product then sum, as the translation has them;
 *  - flush-to-zero (the game's non-IEEE mode, FPCR.FZ on this host): a float operation and the translation's double
 *    operation + conversion flush the same results (tiny float sums and differences are exact; products are exact in
 *    the double; a quotient is never within a double's rounding of the smallest normal float), and a denormal input
 *    counts as zero in both (the translation's load converts it, an operation here reads it);
 *  - NaN payloads are the host compiler's choice in the translation and here alike, so no NaN may reach anything the
 *    guest can see: when out's two floats are finite, so is everything else the body stores (the four weights: a
 *    weight that is not finite makes both its products inf or NaN, and those stay through the sums; the products and
 *    sums likewise). Otherwise nothing has been stored yet and the call is handed back.
 * Memory: the game's code stores its frame (0x80 bytes below r1, and its return address at r1 + 4) before and between
 * its loads, and out after the last load. So the frame must lie apart from everything the body reads and from out
 * (else: handed back); out may overlap the inputs. The frame's bytes are written as the game's code leaves them
 * (back chain, saved r25-r31, f31 as a double and as a pair through GQR0, the weights, the seven 2-vectors), so guest
 * memory is the same byte for byte, the dead frame included.
 * Registers: what a return leaves live: r3 = out and r4 (the last call's arguments), f1 = f2 = out's x (both halves),
 * f31's second half as the pair's store and load leave it (a float, denormals flushed); r25-r31, f31's first half and
 * lr come back as they were. Of the dead ones r0, r5 and r11 get the processor's values (a translation that keeps
 * every register in Cpu has them: checked there); r6-r10, r12, cr0, cr1, f0 and f3-f13 are left alone (a translation
 * leaves its own leftovers there, not the processor's values).
 * Rounding: only round-to-nearest (FPCR.RMode 0; the game's usual mode) is taken. Under the directed modes a compiler
 * may move the negation of the reciprocal's step across the rounding (-(float)x for (float)(-x): another result when
 * rounding up or down), in the translation or here, as it likes: nothing to rely on, so such a call is handed back.
 * The weights word (r5 != 0: the game keeps the four weights of a point it has computed before, packed into 10 + 11
 * + 11 bits of a word; in a level most calls come with one): filled (not 0xFFFFFFFF), the game's code does not call
 * the basis functions but a small unpacker: w0 = (word >> 22) * ka, w1 = ((word >> 11) & 0x7FF) * kb, w2 = (word &
 * 0x7FF) * kb (ka, kb: small-data floats, read at every call; the integers through the 2^52 double at another small
 * data place, which must be that), w3 = 1.0 - (w2 + (w0 + w1)), or 0.0 when that is below 0.0. The body does the same
 * in float (the integers are below 2^11: exact) and writes the unpacker's own dead frame too (0x20 bytes below the
 * function's: a back chain and the three integers beside the double's high word), so in this path everything read
 * must lie apart from those bytes as well. Not yet filled (0xFFFFFFFF): the game's code computes the weights, packs
 * them and stores the word: handed back (once per point).
 * Handed back to the game's code besides: a quantised
 * GQR0, span - 3 over 2^24 (no index arithmetic wraps below that), anything in the hardware block.
 * Hosts: AArch64 (the reasoning above is for its FPCR; elsewhere the game's code). */
#ifndef NL_BSPLINE_HIT
#define NL_BSPLINE_HIT() ((void)0)  /* tests count the calls the body took */
#endif
#if defined(__aarch64__) && !defined(NL_BSPLINE_OFF) && (!defined(__FLT_EVAL_METHOD__) || __FLT_EVAL_METHOD__ == 0)
#define NL_BSPLINE 1
#else
#define NL_BSPLINE 0
#endif
static inline __attribute__((always_inline)) float nl_bs_ld(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return u32_as_f32(__builtin_bswap32(v)); }
static inline __attribute__((always_inline)) void nl_bs_st(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline __attribute__((always_inline)) void nl_bs_stf(uint8_t* p, float f) { nl_bs_st(p, f32_as_u32(f)); }
/* 1 for an all-ones exponent (inf, NaN) */
#if defined(__aarch64__)
static inline __attribute__((always_inline)) int nl_bs_nearest(void) { uint64_t v; __asm__ volatile("mrs %0, fpcr" : "=r"(v)); return (v & (3ull << 22)) == 0; }
#else
static inline __attribute__((always_inline)) int nl_bs_nearest(void) { return 0; }
#endif
static inline __attribute__((always_inline)) uint32_t nl_bs_bad(float f) { return ((f32_as_u32(f) & 0x7f800000u) + 0x00800000u) >> 31; }
/* the game's reciprocal of a knot difference: fres, then one Newton step (the multiply-subtract in double) */
static inline __attribute__((always_inline)) float nl_bs_recip(float den) {
    const float e = 1.0f / den;
    const float two = e + e, sq = e * e;
    return (float)(-((double)den * (double)sq - (double)two));
}
/* one term: acc, or acc + (d * value) * recip (the multiply-add in double) */
static inline __attribute__((always_inline)) float nl_bs_term(float acc, float value, float d, float recip) {
    if (value == 0.0f || d == 0.0f) return acc;
    const float num = d * value;
    return (float)((double)num * (double)recip + (double)acc);
}
#define NL_BS_SDA(k) (r2 + (uint32_t)(k))
/* z0, o0 .. z3, o3: the four basis functions' 0.0 and 1.0; u[5]: the unpacker's 2^52 double, ka, kb, 1.0, 0.0 (r2 displacements) */
static inline int nl_bspline2_eval(Cpu* c, int32_t z0, int32_t o0, int32_t z1, int32_t o1, int32_t z2, int32_t o2, int32_t z3, int32_t o3, const int32_t* u) __attribute__((always_inline));
static inline int nl_bspline2_eval(Cpu* c, int32_t z0, int32_t o0, int32_t z1, int32_t o1, int32_t z2, int32_t o2, int32_t z3, int32_t o3, const int32_t* u) {
#if NL_BSPLINE
    /* the four basis functions load one 0.0 and one 1.0 (translation-time constants: this folds away) */
    if (z0 != z1 || z0 != z2 || z0 != z3 || o0 != o1 || o0 != o2 || o0 != o3 || z0 == o0) return 0;
    uint8_t* const B = GUEST_BASE;
    const uint32_t curve = c->r[3], span = c->r[4], out = c->r[6], sp = c->r[1], r2 = c->r[2];
    const uint32_t fr = sp - 0x80u;
    const double t = c->f[1];
    const float tf = (float)t;
    if (f64_as_u64((double)tf) != f64_as_u64(t) || span - 3u > 0x00FFFFFFu || !nl_gqr0_floats(c)) return 0;
    if (!nl_bs_nearest()) return 0;
    const uint32_t wp = c->r[5];
    if (!nl_range_ok(fr, 0x88) || !nl_range_ok(curve + 4, 8) || !nl_range_ok(out, 8) || !nl_range_ok(NL_BS_SDA(z0), 4) ||
        !nl_range_ok(NL_BS_SDA(o0), 4)) return 0;
    if (!nl_apart(fr, 0x88, curve + 4, 8) || !nl_apart(fr, 0x88, out, 8) || !nl_apart(fr, 0x88, NL_BS_SDA(z0), 4) ||
        !nl_apart(fr, 0x88, NL_BS_SDA(o0), 4)) return 0;
    if (nl_rd32(B, NL_BS_SDA(z0)) != 0 || nl_rd32(B, NL_BS_SDA(o0)) != 0x3F800000u) return 0;
    uint32_t word = 0;
    float ka = 0, kb = 0;
    if (wp) {  /* the weights word: its path's own reads, apart from both frames */
        const uint32_t lo = fr - 0x20u, km = NL_BS_SDA(u[0]), kaa = NL_BS_SDA(u[1]), kba = NL_BS_SDA(u[2]);
        if (u[3] != o0 || u[4] != z0) return 0;
        if (!nl_range_ok(lo, 0xA8) || !nl_range_ok(wp, 4) || !nl_range_ok(km, 8) || !nl_range_ok(kaa, 4) || !nl_range_ok(kba, 4)) return 0;
        if (!nl_apart(lo, 0xA8, wp, 4) || !nl_apart(lo, 0xA8, km, 8) || !nl_apart(lo, 0xA8, kaa, 4) || !nl_apart(lo, 0xA8, kba, 4)) return 0;
        if (!nl_apart(lo, 0x20, curve + 4, 8) || !nl_apart(lo, 0x20, out, 8) || !nl_apart(lo, 0x20, NL_BS_SDA(z0), 4) ||
            !nl_apart(lo, 0x20, NL_BS_SDA(o0), 4)) return 0;
        word = nl_rd32(B, wp);
        if (word == 0xFFFFFFFFu) return 0;                    /* not filled: the game's code computes and packs */
        if (nl_rd32(B, km) != 0x43300000u || nl_rd32(B, km + 4) != 0) return 0;
        ka = nl_bs_ld(B + (kaa & 0x3fffffffu)); kb = nl_bs_ld(B + (kba & 0x3fffffffu));
    }
    const uint32_t cp = nl_rd32(B, curve + 4) + (span - 3u) * 20u;    /* rows span - 3 .. span */
    const uint32_t kn = nl_rd32(B, curve + 8) + ((span - 2u) << 2);   /* knots span - 2 .. span + 3 */
    if (!nl_range_ok(cp, 68) || !nl_range_ok(kn, 24) || !nl_apart(fr, 0x88, cp, 68) || !nl_apart(fr, 0x88, kn, 24)) return 0;
    if (wp && !nl_apart(fr - 0x20u, 0x20, cp, 68)) return 0;
    const uint8_t* const pk = B + (kn & 0x3fffffffu);
    const uint8_t* const pc = B + (cp & 0x3fffffffu);
    const float km2 = nl_bs_ld(pk), km1 = nl_bs_ld(pk + 4), k0 = nl_bs_ld(pk + 8), k1 = nl_bs_ld(pk + 12), k2 = nl_bs_ld(pk + 16),
                k3 = nl_bs_ld(pk + 20);
    /* the distances: left (t - knot), right (knot - t) */
    const float l0 = tf - k0, l1 = tf - km1, l2 = tf - km2;
    const float r1 = k1 - tf, r2d = k2 - tf, r3 = k3 - tf;
    /* the reciprocals of the knot differences, by level */
    const float q10 = nl_bs_recip(k1 - k0);
    const float q1m1 = nl_bs_recip(k1 - km1), q20 = nl_bs_recip(k2 - k0);
    const float q1m2 = nl_bs_recip(k1 - km2), q2m1 = nl_bs_recip(k2 - km1), q30 = nl_bs_recip(k3 - k0);
    const float zero = 0.0f, one = 1.0f;
    float w0, w1, w2, w3;
    const uint32_t ia = word >> 22, ib = (word >> 11) & 0x7ffu, ic = word & 0x7ffu;
    if (wp) {
        w0 = ka * (float)ia; w1 = kb * (float)ib; w2 = kb * (float)ic;
        const float sum = w2 + (w0 + w1);
        w3 = one - sum;
        if (w3 < zero) w3 = zero;
    } else {
    /* level 1: N(span - 1), N(span) */
    const float n1a = nl_bs_term(zero, one, r1, q10);
    const float n1b = nl_bs_term(zero, one, l0, q10);
    /* level 2: N(span - 2), N(span - 1), N(span) */
    const float n2a = nl_bs_term(zero, n1a, r1, q1m1);
    const float n2b = nl_bs_term(nl_bs_term(zero, n1a, l1, q1m1), n1b, r2d, q20);
    const float n2c = nl_bs_term(zero, n1b, l0, q20);
    /* level 3: the weights of rows span - 3 .. span */
    w0 = nl_bs_term(zero, n2a, r1, q1m2);
    w1 = nl_bs_term(nl_bs_term(zero, n2a, l2, q1m2), n2b, r2d, q2m1);
    w2 = nl_bs_term(nl_bs_term(zero, n2b, l1, q2m1), n2c, r3, q30);
    w3 = nl_bs_term(zero, n2c, l0, q30);
    }
    /* the points scaled (row span first, as the game's code goes), then summed from row span - 3 up */
    const float a3x = nl_bs_ld(pc + 60) * w3, a3y = nl_bs_ld(pc + 64) * w3;
    const float a2x = nl_bs_ld(pc + 40) * w2, a2y = nl_bs_ld(pc + 44) * w2;
    const float a1x = nl_bs_ld(pc + 20) * w1, a1y = nl_bs_ld(pc + 24) * w1;
    const float a0x = nl_bs_ld(pc) * w0, a0y = nl_bs_ld(pc + 4) * w0;
    const float s1x = a0x + a1x, s1y = a0y + a1y;
    const float s2x = s1x + a2x, s2y = s1y + a2y;
    const float s3x = s2x + a3x, s3y = s2y + a3y;
    if (__builtin_expect(nl_bs_bad(s3x) | nl_bs_bad(s3y), 0)) return 0;
    NL_BSPLINE_HIT();
    /* the frame as the game's code leaves it */
    uint8_t* const pf = B + (fr & 0x3fffffffu);
    const uint32_t f31b = double_to_single_flushed(c->p[31]);
    if (wp) {  /* the unpacker's frame */
        nl_bs_st(pf - 0x20, fr);
        nl_bs_st(pf - 0x18, 0x43300000u); nl_bs_st(pf - 0x14, ia);
        nl_bs_st(pf - 0x10, 0x43300000u); nl_bs_st(pf - 0x0C, ib);
        nl_bs_st(pf - 0x08, 0x43300000u); nl_bs_st(pf - 0x04, ic);
    }
    nl_bs_st(pf, sp);
    nl_bs_st(pf + 0x84, c->lr);
    { const uint64_t v = __builtin_bswap64(f64_as_u64(c->f[31])); memcpy(pf + 0x70, &v, 8); }
    nl_bs_st(pf + 0x78, double_to_single_flushed(c->f[31])); nl_bs_st(pf + 0x7C, f31b);
    for (int i = 0; i < 7; i++) nl_bs_st(pf + 0x54 + 4 * i, c->r[25 + i]);
    nl_bs_stf(pf + 0x14, w0); nl_bs_stf(pf + 0x10, w1); nl_bs_stf(pf + 0x0C, w2); nl_bs_stf(pf + 0x08, w3);
    nl_bs_stf(pf + 0x18, a3x); nl_bs_stf(pf + 0x1C, a3y);
    nl_bs_stf(pf + 0x20, a2x); nl_bs_stf(pf + 0x24, a2y);
    nl_bs_stf(pf + 0x28, a1x); nl_bs_stf(pf + 0x2C, a1y);
    nl_bs_stf(pf + 0x30, a0x); nl_bs_stf(pf + 0x34, a0y);
    nl_bs_stf(pf + 0x38, s1x); nl_bs_stf(pf + 0x3C, s1y);
    nl_bs_stf(pf + 0x40, s2x); nl_bs_stf(pf + 0x44, s2y);
    nl_bs_stf(pf + 0x48, s3x); nl_bs_stf(pf + 0x4C, s3y);
    /* out, after every load */
    uint8_t* const po = B + (out & 0x3fffffffu);
    nl_bs_stf(po, s3x); nl_bs_stf(po + 4, s3y);
    const double x = (double)s3x;
    c->r[3] = out; c->r[4] = fr + 0x48u;
    c->f[1] = x; c->p[1] = x; c->f[2] = x; c->p[2] = x;
    c->p[31] = single_to_double(f31b);
    c->r[0] = c->lr; c->r[5] = fr + 0x18u; c->r[11] = fr + 0x70u;       /* dead: the processor's values */
    return 1;
#else
    (void)c; (void)z0; (void)o0; (void)z1; (void)o1; (void)z2; (void)o2; (void)z3; (void)o3; (void)u;
    return 0;
#endif
}
/* WII_NATIVE_BSPLINE_CHECK=1 (dev runs; wii_nativelib.c): every call of the row in the real game both ways, the
 * game's code and the body, from the same registers and memory, in turn first; what a return leaves live is compared
 * (r1-r4, r13-r31, lr, f1, f2, f14-f31 in both halves, the two frames' 0xA8 bytes from r1 - 0xA0, out's 8) and each way's time summed
 * (the host's counter: a mean over many calls, not one call's time). The game's code's result is the one kept. A call
 * with an interrupt waiting, or whose frame or out is not plain memory, runs the game's code only.
 * An interrupt taken inside the game's code's run (its entry checks are the only places: the body has none) leaves
 * the handler's frames in the dead stack below the stack pointer of that moment, in bytes the function never stores
 * or stores before the handler ran, and a handler may wake another thread that changes the curve. So a run during
 * which the translator's poll was answered (swhd_polls, swhd_glue_title.h) is counted as interrupted, not compared.
 * A call with a weights word not yet filled runs the game's code only (counted as handed back: the body would).
 * (Found on the rig: 808 of 463,398 compared calls "differed" before this: saved registers of a handler's frame
 * where the unpacker's integers or nothing should be.) */
extern volatile unsigned char wii_nl_bs_check;
void wii_nl_bs_note(int what, uint64_t game_ticks, uint64_t row_ticks, uint32_t span, double t);  /* what: 0 alike, 1 registers differ, 2 memory differs, 3 handed back, 4 not checked, 5 interrupted (counted with 4) */
extern unsigned long swhd_polls;  /* polls answered: the glue's count (wii_nativelib.c has a weak one for programs without the glue) */
void wii_nl_bs_detail(int where, uint32_t game, uint32_t body, uint32_t word);  /* a difference's first place: a register's index in what is compared, or 0x1000 + the byte from the frame - 0x20 */
#if NL_BSPLINE
typedef struct { uint32_t r[23], lr; double f[22], p[22]; uint8_t mem[0xB0]; } NlBsSeen;
/* the host's counter: the physical one on the Switch (the one its kernel lets a program read, libnx armGetSystemTick;
 * the virtual one stopped the rig there), the virtual one elsewhere (macOS) */
#ifdef __SWITCH__
static inline uint64_t nl_bs_ticks(void) { uint64_t v; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v)); return v; }
#else
static inline uint64_t nl_bs_ticks(void) { uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
#endif
static inline uint32_t nl_bs_ld32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline int nl_bs_polled(unsigned long before) { return swhd_polls != before; }
static void nl_bs_seen(const Cpu* c, const uint8_t* pf, const uint8_t* po, NlBsSeen* s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 4; i++) s->r[i] = c->r[1 + i];
    for (int i = 0; i < 19; i++) s->r[4 + i] = c->r[13 + i];
    s->lr = c->lr;
    s->f[0] = c->f[1]; s->p[0] = c->p[1]; s->f[1] = c->f[2]; s->p[1] = c->p[2];
    for (int i = 0; i < 18; i++) { s->f[2 + i] = c->f[14 + i]; s->p[2 + i] = c->p[14 + i]; }
    memcpy(s->mem, pf, 0xA8); memcpy(s->mem + 0xA8, po, 8);
}
/* the registers a call may change, put back (not the whole Cpu: preempt is another thread's to set) */
typedef struct { uint32_t r[32], lr, ctr, ca, so, ov, pc; double f[32], p[32]; uint8_t crb[32], cr[8]; } NlBsRegs;
static void nl_bs_get(const Cpu* c, NlBsRegs* k) {
    memcpy(k->r, c->r, sizeof k->r); memcpy(k->f, c->f, sizeof k->f); memcpy(k->p, c->p, sizeof k->p);
    memcpy(k->crb, c->crb, sizeof k->crb); memcpy(k->cr, c->cr, sizeof k->cr);
    k->lr = c->lr; k->ctr = c->ctr; k->ca = c->ca; k->so = c->so; k->ov = c->ov; k->pc = c->pc;
}
static void nl_bs_put(Cpu* c, const NlBsRegs* k) {
    memcpy(c->r, k->r, sizeof k->r); memcpy(c->f, k->f, sizeof k->f); memcpy(c->p, k->p, sizeof k->p);
    memcpy(c->crb, k->crb, sizeof k->crb); memcpy(c->cr, k->cr, sizeof k->cr);
    c->lr = k->lr; c->ctr = k->ctr; c->ca = k->ca; c->so = k->so; c->ov = k->ov; c->pc = k->pc;
}
static __attribute__((noinline)) void nl_bspline2_checked(Cpu* c, const int32_t* k, void (*game)(Cpu* __restrict)) {  /* k: z0, o0 .. z3, o3, u[5] */
    static unsigned turn;
    const uint32_t fr = c->r[1] - 0xA0u, out = c->r[6], span = c->r[4];  /* from the unpacker's frame up */
    const double t = c->f[1];
    if (c->preempt || !nl_range_ok(fr, 0xA8) || !nl_range_ok(out, 8)) { game(c); wii_nl_bs_note(4, 0, 0, span, t); return; }
    uint8_t* const pf = GUEST_BASE + (fr & 0x3fffffffu);
    uint8_t* const po = GUEST_BASE + (out & 0x3fffffffu);
    NlBsRegs in, after;
    NlBsSeen a, b;
    uint8_t f0[0xA8], o0[8], f1[0xA8], o1[8];
    nl_bs_get(c, &in); memcpy(f0, pf, 0xA8); memcpy(o0, po, 8);
    const uint32_t wp = c->r[5];
    const int filled = wp && nl_range_ok(wp, 4) && nl_rd32(GUEST_BASE, wp) != 0xFFFFFFFFu;
    /* a weights word not yet filled: the game's code fills it (the body hands such a call back); run after it, the
     * body would find the word filled and take the packed weights (found on the rig: 11,540 "differences") */
    if (wp && !filled) { game(c); wii_nl_bs_note(3, 0, 0, span, t); return; }
    uint64_t tg, tr, at;
    const int row_first = (int)(turn++ & 1);
    const unsigned long polls = swhd_polls;
    if (row_first) {
        at = nl_bs_ticks();
        const int took = nl_bspline2_eval(c, k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k + 8);
        tr = nl_bs_ticks() - at;
        if (!took) { game(c); wii_nl_bs_note(3, 0, 0, span, t); return; }   /* (a body handing back has stored nothing) */
        nl_bs_seen(c, pf, po, &b);
        nl_bs_put(c, &in); memcpy(po, o0, 8); memcpy(pf, f0, 0xA8);
        at = nl_bs_ticks();
        game(c);
        tg = nl_bs_ticks() - at;
        if (nl_bs_polled(polls)) { wii_nl_bs_note(5, 0, 0, span, t); return; }
        nl_bs_seen(c, pf, po, &a);
    } else {
        at = nl_bs_ticks();
        game(c);
        tg = nl_bs_ticks() - at;
        if (nl_bs_polled(polls)) { wii_nl_bs_note(5, 0, 0, span, t); return; }
        nl_bs_seen(c, pf, po, &a);
        nl_bs_get(c, &after); memcpy(f1, pf, 0xA8); memcpy(o1, po, 8);
        nl_bs_put(c, &in); memcpy(po, o0, 8); memcpy(pf, f0, 0xA8);
        at = nl_bs_ticks();
        const int took = nl_bspline2_eval(c, k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k + 8);
        tr = nl_bs_ticks() - at;
        if (took) nl_bs_seen(c, pf, po, &b);
        nl_bs_put(c, &after); memcpy(pf, f1, 0xA8); memcpy(po, o1, 8);       /* the game's code's result stays */
        if (!took) { wii_nl_bs_note(3, 0, 0, span, t); return; }
    }
    const int regs = memcmp(&a, &b, (size_t)(a.mem - (const uint8_t*)&a)) != 0, bytes = memcmp(a.mem, b.mem, sizeof a.mem) != 0;
    if (regs) {
        const uint32_t* const x = (const uint32_t*)&a; const uint32_t* const y = (const uint32_t*)&b;
        for (uint32_t i = 0; i < (uint32_t)(a.mem - (const uint8_t*)&a) / 4; i++) if (x[i] != y[i]) { wii_nl_bs_detail((int)i, x[i], y[i], filled ? nl_rd32(GUEST_BASE, wp) : 0xFFFFFFFFu); break; }
    } else if (bytes) {
        for (uint32_t i = 0; i < sizeof a.mem; i += 4) if (memcmp(a.mem + i, b.mem + i, 4)) { wii_nl_bs_detail(0x1000 + (int)i, nl_bs_ld32(a.mem + i), nl_bs_ld32(b.mem + i), filled ? nl_rd32(GUEST_BASE, wp) : 0xFFFFFFFFu); break; }
    }
    wii_nl_bs_note(regs ? 1 : bytes ? 2 : 0, tg, tr, span, t);
}
#else
static inline void nl_bspline2_checked(Cpu* c, const int32_t* k, void (*game)(Cpu* __restrict)) { (void)k; game(c); }
#endif
#undef NL_BS_SDA

/* ======== batch yarn2 (kirbyyarnfull): a game engine's adaptive subdivision of a strand ========
 * yarn_subdiv(r3 obj, r4 A, r5 B, r6 span, r7 slot; f1 tA, f2 tB, f3 w): the points A and B (two floats each) are the
 * strand at the parameters tA and tB. Not SDK code: a title's own (its profile names where), found by shape.
 *
 * What the game's code does (and the translation of it, which is what "the same" is measured against), one call:
 *  - a frame of 0x70 bytes: the back chain, the return address in the caller's frame (r1 + 4), f28-f31 as doubles
 *    (+0x30 .. +0x60) and as pairs through GQR0 (+0x38 .. +0x68: denormals flushed), r27-r31 (+0x1C .. +0x2C);
 *  - tA == tB: return. Else dy = single(A.y - B.y), dx = single(A.x - B.x) (stored as floats at +0xC / +8) and
 *    len2 = single(dx * dx + single(dy * dy)) (the multiply-add as a double product then sum);
 *  - len2 <= obj + 0xDC (NaN: not <=), or the depth word obj + 0xE0 >= 10: EMIT: B's two words copied (as words) to
 *    the staging slot's point buffer at its count (stage + 4 * slot: the count, + 0xC: the buffer), the count + 1; and
 *    when depth < the byte obj + 0x10 (n): obj + 0xE4 += table[n - depth] - 1 (the weights cache's slots of the
 *    subtree not made);
 *  - else SPLIT: the mid point at +0x10 is set to the 0.0 word, mid = single(0.5 * single(tA + tB)); when depth < n
 *    the weights word for it: obj + 0xC's array (0: none) at (byte obj + 0x11) * (span - 3) + obj + 0xE4, and
 *    obj + 0xE4 + 1. Then the mid point by one of three evaluators, by bit 1 of the halfword obj + 0x14 and w: set and
 *    w == 0.0: the spline point (bspline2_eval's row); set and w != 0.0: ev_a; clear: ev_b (out = r1 + 0x10, f1 = mid,
 *    r3 obj, r4 span, r5 the weights word's pointer). depth + 1, the same for (A, mid; tA, mid) and (mid, B; mid,
 *    tB), depth - 1. r27-r31, f28-f31 and the return address come back from the frame.
 *
 * The body is that recursion in host code: one host call per node, its frame's bytes written by the body (the dead
 * ones too), every guest load and store the game's code makes made in the game's order (so memory that lies over
 * other memory, a point over the frame, the obj over the stack, works out as it does in the game), the same double
 * arithmetic with to_single at the same points (bit-exact by construction; -ffp-contract=off), and the evaluators
 * called with the registers the game's code has at those calls. What it leaves out: the translation's register file
 * traffic at the two recursive calls (every argument, f28-f31 both halves, r0, r3-r7 written back and read again),
 * its entry polls, its stack accessors' checks (one check of the whole stack reach on entry), and the call of the
 * spline row's wrapper (its body is called directly; a call it hands back goes to the wrapper, the game's code).
 * The evaluators see what they read of the registers as the game's code has them: the arguments (r1, r3-r6, f1, f2),
 * r27-r31 and f28-f31 both halves (they save them, so those reach memory), the return address; for the dead ones the
 * processor's values where the body has them at hand (r0, r7, r11, f0-f6). A translation's own leftovers in dead
 * registers (r8-r10, r12, the second halves of f1-f6, cr0/cr1) may differ: a function the compiler made never reads
 * a register it did not write or was not passed.
 * Registers at the return: r1, lr, r27-r31, f28-f31 (both halves) read back from the frame as the game's epilogue
 * does; r3 and r4 as the last instruction leaves them (dead, a void function, but the translation writes them back:
 * the depth word read after the children and the last child's r4; obj and the count, n, or table + slots in a leaf).
 * The translation's callee-saved locals are trusted across a call (WII_SWHD_WB_SAVED, the Switch build), as here.
 * Handed back to the game's code (nothing stored yet): GQR0 not plain floats (the pairs), tA or tB not a number of
 * magnitude <= 2^126 (so no mid point is ever a NaN: the operand order of a sum of two NaNs is the compiler's), the
 * 0.5 not exactly 0.5 (it is read again at every split, as the game's code does: a point buffer that runs over it
 * changes it for both; a NaN there then, the one case left to the compiler's operand order), the stack reach (NL_SD_DEPTH frames below r1, the return address above), obj's 0xE8 bytes,
 * A, B, the staging slot's two words or the two small-data constants not plain memory. A subtree deeper than
 * NL_SD_DEPTH host frames is called as the function (the row: its own checks). A point buffer or table address
 * that is not plain memory goes through the checked accessors.
 * Polls: the body makes none of its own; the evaluators it calls through their wrappers poll at entry. With the
 * spline row on, its body is called directly (no wrapper, no poll): a strand of spline points (up to ~1000 calls,
 * well under a millisecond) answers interrupts at its end, where the game's code polls at every node.
 * Hosts: AArch64 with plain float evaluation (the reasoning of the spline row's body, which it calls). */
extern volatile unsigned char wii_nl_sd_check;
void wii_nl_sd_note(int what, uint64_t game_ticks, uint64_t row_ticks);  /* what: as wii_nl_bs_note's */
void wii_nl_sd_detail(int where, uint32_t game, uint32_t body);          /* a register's index, or 0x1000 + a region's byte */
#ifndef NL_SUBDIV_HIT
#define NL_SUBDIV_HIT() ((void)0)  /* tests count the outermost calls the body took */
#endif
#ifndef NL_SUBDIV_AGAIN
#define NL_SUBDIV_AGAIN() ((void)0)  /* tests count the subtrees handed to the function past the host frames */
#endif
#if defined(__aarch64__) && !defined(NL_SUBDIV_OFF) && (!defined(__FLT_EVAL_METHOD__) || __FLT_EVAL_METHOD__ == 0)
#define NL_SUBDIV 1
#else
#define NL_SUBDIV 0
#endif
typedef struct {
    int32_t zero, half;            /* r2 displacements: the 0.0 word, the 0.5 */
    uint32_t self, stage, table;   /* the function's address, the staging array, the skip table */
    int bs_id;                     /* the spline row's id (its run-time word), -1: not placed in this translation */
    const int32_t* bs;             /* its 13 constants: nl_bspline2_eval's z0, o0 .. z3, o3, u[5] */
    void (*ev_a)(Cpu* __restrict);   /* the three evaluators the game's code calls (ev_s: the spline row's wrapper) */
    void (*ev_s)(Cpu* __restrict);
    void (*ev_b)(Cpu* __restrict);
    void (*again)(Cpu* __restrict);  /* the function itself (the row) */
} NlSdK;
#define NL_SD_FRAME 0x70u
#ifndef NL_SD_DEPTH
#define NL_SD_DEPTH 16  /* host frames; the stack reach checked on entry (check_wii_nativelib.py: fewer, so it is passed) */
#endif
/* the return addresses the calls leave (the bl at word i: self + 4 * i + 4) */
#define NL_SD_LR_A 0x1A4u
#define NL_SD_LR_S 0x1BCu
#define NL_SD_LR_B 0x1D4u
#define NL_SD_LR_1 0x204u
#define NL_SD_LR_2 0x228u
typedef struct { uint32_t r[5]; double f[4][2]; } NlSdRegs;  /* r27-r31, f28-f31 (both halves) */
typedef struct { Cpu* c; uint8_t* B; const NlSdK* k; uint32_t obj, span, slot, r2; int bs_on; } NlSd;
static inline __attribute__((always_inline)) uint32_t nl_sd_rd(uint8_t* B, uint32_t a) { return nl_range_ok(a, 4) ? nl_rd32(B, a) : ld32(a); }
static inline __attribute__((always_inline)) void nl_sd_wr(uint8_t* B, uint32_t a, uint32_t v) { if (nl_range_ok(a, 4)) nl_wr32(B, a, v); else st32(a, v); }
static inline __attribute__((always_inline)) void nl_sd_get(const Cpu* c, NlSdRegs* g) {
    for (int i = 0; i < 5; i++) g->r[i] = c->r[27 + i];
    for (int i = 0; i < 4; i++) { g->f[i][0] = c->f[28 + i]; g->f[i][1] = c->p[28 + i]; }
}
static inline __attribute__((always_inline)) void nl_sd_put(Cpu* c, const NlSdRegs* g) {
    for (int i = 0; i < 5; i++) c->r[27 + i] = g->r[i];
    for (int i = 0; i < 4; i++) { c->f[28 + i] = g->f[i][0]; c->p[28 + i] = g->f[i][1]; }
}
static void nl_sd_node(NlSd* s, uint32_t sp0, uint32_t lr, uint32_t A, uint32_t Bp, double tA, double tB, double w,
                       const NlSdRegs* in, uint32_t out[2], int depth);
/* a recursive call: the next host frame, or past NL_SD_DEPTH the function with the registers the game's code sets */
static void nl_sd_call(NlSd* s, uint32_t sp, uint32_t lr, uint32_t A, uint32_t Bp, double t1, double t2, double w,
                       const NlSdRegs* me, uint32_t out[2], int depth, uint32_t r0) {
    if (depth < NL_SD_DEPTH) { nl_sd_node(s, sp, lr, A, Bp, t1, t2, w, me, out, depth); return; }
    Cpu* const c = s->c;
    NL_SUBDIV_AGAIN();
    nl_sd_put(c, me);
    c->r[0] = r0; c->r[1] = sp; c->r[3] = s->obj; c->r[4] = A; c->r[5] = Bp; c->r[6] = s->span; c->r[7] = s->slot;
    c->f[1] = t1; c->f[2] = t2; c->f[3] = w; c->lr = lr;
    s->k->again(c);
    out[0] = c->r[3]; out[1] = c->r[4];
}
static void nl_sd_node(NlSd* s, uint32_t sp0, uint32_t lr, uint32_t A, uint32_t Bp, double tA, double tB, double w,
                       const NlSdRegs* in, uint32_t out[2], int depth) {
    Cpu* const c = s->c;
    uint8_t* const B = s->B;
    const NlSdK* const k = s->k;
    const uint32_t obj = s->obj, sp = sp0 - NL_SD_FRAME;
    uint8_t* const pf = B + (sp & 0x3fffffffu);
    uint8_t* const po = B + (obj & 0x3fffffffu);
    /* the prologue: back chain, return address, f31 .. f28 (double, pair), r27-r31 */
    nl_bs_st(pf, sp0);
    nl_bs_st(pf + 0x74, lr);
    for (int i = 3; i >= 0; i--) {
        const uint64_t v = __builtin_bswap64(f64_as_u64(in->f[i][0]));
        memcpy(pf + 0x30 + 0x10 * i, &v, 8);
        nl_bs_st(pf + 0x38 + 0x10 * i, double_to_single_flushed(in->f[i][0]));
        nl_bs_st(pf + 0x3C + 0x10 * i, double_to_single_flushed(in->f[i][1]));
    }
    for (int i = 0; i < 5; i++) nl_bs_st(pf + 0x1C + 4 * i, in->r[i]);
    /* what the node keeps in r27-r31, f28-f31 (fmr: the first halves) */
    NlSdRegs me = {{obj, A, Bp, s->span, s->slot}, {{tA, in->f[0][1]}, {tB, in->f[1][1]}, {w, in->f[2][1]}, {in->f[3][0], in->f[3][1]}}};
    if (tA == tB) { out[0] = obj; out[1] = A; return; }
    const double ay = ppc_lfs_value(nl_rd32(B, A + 4)), by = ppc_lfs_value(nl_rd32(B, Bp + 4)), ax = ppc_lfs_value(nl_rd32(B, A));
    double f4 = to_single(ay - by);
    const double bx = ppc_lfs_value(nl_rd32(B, Bp));
    const double tol = ppc_lfs_value(nl_rd32(B, obj + 0xDC));
    const double f5 = to_single(ax - bx);
    nl_bs_st(pf + 0x0C, f32_as_u32((float)f4));
    f4 = to_single(f4 * f4);
    nl_bs_st(pf + 0x08, f32_as_u32((float)f5));
    f4 = to_single(f5 * f5 + f4);
    int32_t d = 0;
    if (!(f4 < tol || f4 == tol)) {
        d = (int32_t)nl_rd32(B, obj + 0xE0);
        if (d < 10) goto split;
    }
    {   /* emit B */
        const uint32_t at = k->stage + (s->slot << 2);
        const uint32_t wx = nl_rd32(B, Bp), cnt = nl_rd32(B, at), ptr = nl_rd32(B, at + 12u), ea = ptr + (cnt << 3);
        nl_sd_wr(B, ea, wx);
        nl_sd_wr(B, ea + 4u, nl_rd32(B, Bp + 4));
        nl_wr32(B, at, nl_rd32(B, at) + 1u);
        const uint32_t n = po[0x10];
        const int32_t e0 = (int32_t)nl_rd32(B, obj + 0xE0);
        if (!(e0 < (int32_t)n)) { out[0] = obj; out[1] = n; return; }
        const uint32_t e4 = nl_rd32(B, obj + 0xE4);
        const uint32_t tv = nl_sd_rd(B, k->table + ((n - (uint32_t)e0) << 2));
        nl_wr32(B, obj + 0xE4, tv + e4 - 1u);
        out[0] = obj; out[1] = tv + e4;
        return;
    }
split: {
    const uint32_t wz = nl_rd32(B, s->r2 + (uint32_t)k->zero);
    const double sum = to_single(tA + tB);
    nl_bs_st(pf + 0x10, wz);
    const double kh = ppc_lfs_value(nl_rd32(B, s->r2 + (uint32_t)k->half));  /* (0.5 at the outermost call; a point stored over it since: as the game) */
    nl_bs_st(pf + 0x14, wz);
    const double mid = to_single(kh * sum);
    uint32_t r5 = 0, r7 = s->slot;
    const uint32_t n = po[0x10];
    if (d < (int32_t)n) {
        r7 = nl_rd32(B, obj + 0x0C);
        r5 = nl_rd32(B, obj + 0xE4);
        r5 = r7 ? r7 + ((r5 + (uint32_t)po[0x11] * (s->span - 3u)) << 2) : 0;
        nl_wr32(B, obj + 0xE4, nl_rd32(B, obj + 0xE4) + 1u);
    }
    const uint32_t flags = (((uint32_t)po[0x14] << 8) | po[0x15]) & 2u;
    me.f[3][0] = me.f[3][1] = mid;
    /* the registers as the game's code has them at the evaluator's call */
    nl_sd_put(c, &me);
    c->r[0] = flags; c->r[1] = sp; c->r[3] = obj; c->r[4] = s->span; c->r[5] = r5; c->r[6] = sp + 0x10u; c->r[7] = r7;
    c->r[11] = sp + 0x30u;
    c->f[0] = c->p[0] = ppc_lfs_value(wz);
    c->f[1] = mid; c->p[1] = kh;
    c->f[2] = c->p[2] = sum;
    c->f[3] = w;
    c->f[4] = c->p[4] = f4; c->f[5] = c->p[5] = f5; c->f[6] = c->p[6] = ax;
    if (!flags) {
        c->lr = k->self + NL_SD_LR_B;
        k->ev_b(c);
    } else {
        const double z = ppc_lfs_value(nl_rd32(B, s->r2 + (uint32_t)k->zero));
        c->f[0] = c->p[0] = z;
        if (z == w) {
            c->lr = k->self + NL_SD_LR_S;
            if (s->bs_on && nl_bspline2_eval(c, k->bs[0], k->bs[1], k->bs[2], k->bs[3], k->bs[4], k->bs[5], k->bs[6], k->bs[7], k->bs + 8)) {
                if (__builtin_expect(wii_nl_count, 0)) wii_nl_hit(k->bs_id);
            } else
                k->ev_s(c);  /* the spline row's wrapper: its word, its check, its body or the game's code */
        } else {
            c->f[2] = w;
            c->lr = k->self + NL_SD_LR_A;
            k->ev_a(c);
        }
    }
    const uint32_t e0 = nl_rd32(B, obj + 0xE0);
    nl_wr32(B, obj + 0xE0, e0 + 1u);
    uint32_t o[2];
    nl_sd_call(s, sp, k->self + NL_SD_LR_1, A, sp + 0x10u, tA, mid, w, &me, o, depth + 1, e0 + 1u);
    nl_sd_call(s, sp, k->self + NL_SD_LR_2, sp + 0x10u, Bp, mid, tB, w, &me, o, depth + 1, e0 + 1u);
    const uint32_t e0b = nl_rd32(B, obj + 0xE0);
    nl_wr32(B, obj + 0xE0, e0b - 1u);
    out[0] = e0b; out[1] = o[1];
    }
}
static inline int nl_yarn_subdiv(Cpu* c, const NlSdK* k) {
#if NL_SUBDIV
    uint8_t* const B = GUEST_BASE;
    const uint32_t sp0 = c->r[1], obj = c->r[3], A = c->r[4], Bp = c->r[5], r2 = c->r[2];
    const double tA = c->f[1], tB = c->f[2];
    if (!nl_gqr0_floats(c)) return 0;
    if (!(__builtin_fabs(tA) <= 0x1p126) || !(__builtin_fabs(tB) <= 0x1p126)) return 0;
    const uint32_t at = k->stage + (c->r[7] << 2), kz = r2 + (uint32_t)k->zero, kh = r2 + (uint32_t)k->half;
    if (!nl_range_ok(sp0 - NL_SD_DEPTH * NL_SD_FRAME, NL_SD_DEPTH * NL_SD_FRAME + 8u) || !nl_range_ok(obj, 0xE8) ||
        !nl_range_ok(A, 8) || !nl_range_ok(Bp, 8) || !nl_range_ok(at, 16) || !nl_range_ok(kz, 4) || !nl_range_ok(kh, 4)) return 0;
    if (nl_rd32(B, kh) != 0x3F000000u) return 0;
    NlSd s = {c, B, k, obj, c->r[6], c->r[7], r2, 0};
    s.bs_on = k->bs_id >= 0 && !wii_nl_bs_check && (wii_nl_state[k->bs_id] == 1 || (wii_nl_state[k->bs_id] == 0 && wii_nl_on(k->bs_id)));
    NlSdRegs in;
    nl_sd_get(c, &in);
    uint32_t out[2];
    NL_SUBDIV_HIT();
    nl_sd_node(&s, sp0, c->lr, A, Bp, tA, tB, c->f[3], &in, out, 0);
    /* the epilogue: read back from the frame */
    const uint8_t* const pf = B + ((sp0 - NL_SD_FRAME) & 0x3fffffffu);
    for (int i = 0; i < 4; i++) {
        uint32_t lo; memcpy(&lo, pf + 0x3C + 0x10 * i, 4);
        uint64_t v; memcpy(&v, pf + 0x30 + 0x10 * i, 8);
        c->p[28 + i] = ppc_lfs_value(__builtin_bswap32(lo));
        c->f[28 + i] = u64_as_f64(__builtin_bswap64(v));
    }
    for (int i = 0; i < 5; i++) { uint32_t v; memcpy(&v, pf + 0x1C + 4 * i, 4); c->r[27 + i] = __builtin_bswap32(v); }
    { uint32_t v; memcpy(&v, pf + 0x74, 4); c->lr = __builtin_bswap32(v); }
    c->r[1] = sp0; c->r[3] = out[0]; c->r[4] = out[1];
    return 1;
#else
    (void)c; (void)k;
    return 0;
#endif
}
/* WII_NATIVE_SUBDIV_CHECK=1 (dev runs; wii_nativelib.c): every outermost call of the row in the real game both ways,
 * the game's code (its subtrees too: their calls of the row, made while a check runs, go to the game's code) and the
 * body, from the same registers and memory, in turn first. Memory saved, put back and compared: the stack from r1 -
 * 0x1000 to the return address at r1 + 4 (every frame of the recursion and the evaluators' frames below), obj's 0x100
 * bytes, the staging slot's two words, its point buffer from the count on (1025 points), and the weights words from
 * the call's first slot (0x4000 bytes from 0x40 below it). Registers: what a return leaves live (r1-r4, r13-r31, lr,
 * f14-f31 both halves). The game's code's result is the one kept. Not compared: a call with an interrupt waiting,
 * with any of those not plain memory, or during which a poll was answered (swhd_polls: the evaluators poll at their
 * entries, the handler's frames land in the dead stack), or that the body hands back (counted as handed back). */
#if NL_SUBDIV
typedef struct { uint32_t r[23], lr; double f[18], p[18]; } NlSdSeen;
typedef struct { uint32_t r[32], lr, ctr, ca, so, ov, pc; double f[32], p[32]; uint8_t crb[32], cr[8]; } NlSdAll;
static void nl_sd_all_get(const Cpu* c, NlSdAll* k) {
    memcpy(k->r, c->r, sizeof k->r); memcpy(k->f, c->f, sizeof k->f); memcpy(k->p, c->p, sizeof k->p);
    memcpy(k->crb, c->crb, sizeof k->crb); memcpy(k->cr, c->cr, sizeof k->cr);
    k->lr = c->lr; k->ctr = c->ctr; k->ca = c->ca; k->so = c->so; k->ov = c->ov; k->pc = c->pc;
}
static void nl_sd_all_put(Cpu* c, const NlSdAll* k) {  /* (not the whole Cpu: preempt is another thread's to set) */
    memcpy(c->r, k->r, sizeof k->r); memcpy(c->f, k->f, sizeof k->f); memcpy(c->p, k->p, sizeof k->p);
    memcpy(c->crb, k->crb, sizeof k->crb); memcpy(c->cr, k->cr, sizeof k->cr);
    c->lr = k->lr; c->ctr = k->ctr; c->ca = k->ca; c->so = k->so; c->ov = k->ov; c->pc = k->pc;
}
#define NL_SD_REGIONS 5
#define NL_SD_BYTES 0x7200u
#ifdef __SWITCH__
static inline uint64_t nl_sd_ticks(void) { uint64_t v; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v)); return v; }
#else
static inline uint64_t nl_sd_ticks(void) { uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
#endif
static void nl_sd_seen(const Cpu* c, NlSdSeen* s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 4; i++) s->r[i] = c->r[1 + i];
    for (int i = 13; i < 32; i++) s->r[i - 9] = c->r[i];
    s->lr = c->lr;
    for (int i = 14; i < 32; i++) { s->f[i - 14] = c->f[i]; s->p[i - 14] = c->p[i]; }
}
typedef struct { uint32_t at[NL_SD_REGIONS], n[NL_SD_REGIONS]; } NlSdSpans;
static void nl_sd_copy_out(const NlSdSpans* m, uint8_t* to) {
    for (int i = 0; i < NL_SD_REGIONS; i++) { memcpy(to, GUEST_BASE + (m->at[i] & 0x3fffffffu), m->n[i]); to += m->n[i]; }
}
static void nl_sd_copy_in(const NlSdSpans* m, const uint8_t* from) {  /* put back (last first: an overlap gets the first span's bytes, all the same ones) */
    size_t off = 0;
    for (int i = 0; i < NL_SD_REGIONS; i++) off += m->n[i];
    for (int i = NL_SD_REGIONS - 1; i >= 0; i--) { off -= m->n[i]; memcpy(GUEST_BASE + (m->at[i] & 0x3fffffffu), from + off, m->n[i]); }
}
static __attribute__((noinline)) void nl_yarn_subdiv_checked(Cpu* c, const NlSdK* k, void (*game)(Cpu* __restrict)) {
    static unsigned turn;
    static int busy;  /* a check running: a call meanwhile (the game's code's subtrees, another thread) is the game's code's */
    static uint8_t before[NL_SD_BYTES], ga[NL_SD_BYTES], ha[NL_SD_BYTES];
    uint8_t* const B = GUEST_BASE;
    const uint32_t sp = c->r[1], obj = c->r[3], at = k->stage + (c->r[7] << 2);
    NlSdSpans m = {{sp - 0x1000u, obj, at, 0, 0}, {0x1008u, 0x100u, 0x10u, 0x2008u, 0x4000u}};
    if (busy) { game(c); return; }
    int plain = !c->preempt && nl_range_ok(m.at[0], m.n[0]) && nl_range_ok(obj, 0x100) && nl_range_ok(at, 16);
    if (plain) {
        m.at[3] = nl_rd32(B, at + 12u) + (nl_rd32(B, at) << 3);
        const uint32_t wb = nl_rd32(B, obj + 0x0C);
        if (wb) m.at[4] = wb + ((nl_rd32(B, obj + 0xE4) + (uint32_t)B[(obj + 0x11) & 0x3fffffffu] * (c->r[6] - 3u)) << 2) - 0x40u;
        else m.n[4] = 0;
        plain = nl_range_ok(m.at[3], m.n[3]) && nl_range_ok(m.at[4], m.n[4]);
    }
    if (!plain) { game(c); wii_nl_sd_note(4, 0, 0); return; }
    busy = 1;
    NlSdAll in, after;
    NlSdSeen a, b;
    nl_sd_all_get(c, &in);
    nl_sd_copy_out(&m, before);
    const unsigned long polls = swhd_polls;
    uint64_t tg = 0, tr = 0, t0;
    if (turn++ & 1) {
        t0 = nl_sd_ticks();
        const int took = nl_yarn_subdiv(c, k);
        tr = nl_sd_ticks() - t0;
        if (!took) { game(c); busy = 0; wii_nl_sd_note(3, 0, 0); return; }  /* (a body handing back has stored nothing) */
        if (swhd_polls != polls) { busy = 0; wii_nl_sd_note(5, 0, 0); return; }  /* a poll answered: the body's run (an exact one) stays, with what the handler did */
        nl_sd_seen(c, &b); nl_sd_copy_out(&m, ha);
        nl_sd_all_put(c, &in); nl_sd_copy_in(&m, before);
        t0 = nl_sd_ticks();
        game(c);
        tg = nl_sd_ticks() - t0;
        nl_sd_seen(c, &a); nl_sd_copy_out(&m, ga);
    } else {
        t0 = nl_sd_ticks();
        game(c);
        tg = nl_sd_ticks() - t0;
        if (swhd_polls != polls) { busy = 0; wii_nl_sd_note(5, 0, 0); return; }  /* a poll answered: the game's run stays, with what the handler did */
        nl_sd_seen(c, &a); nl_sd_copy_out(&m, ga); nl_sd_all_get(c, &after);
        nl_sd_all_put(c, &in); nl_sd_copy_in(&m, before);
        t0 = nl_sd_ticks();
        const int took = nl_yarn_subdiv(c, k);
        tr = nl_sd_ticks() - t0;
        if (took) { nl_sd_seen(c, &b); nl_sd_copy_out(&m, ha); }
        nl_sd_all_put(c, &after); nl_sd_copy_in(&m, ga);                      /* the game's code's result stays */
        if (!took) { busy = 0; wii_nl_sd_note(3, 0, 0); return; }
    }
    busy = 0;
    if (swhd_polls != polls) { wii_nl_sd_note(5, 0, 0); return; }  /* (a poll in the second run: rolled back with it; the first run's state stays) */
    size_t bytes = 0;
    for (int i = 0; i < NL_SD_REGIONS; i++) bytes += m.n[i];
    const int regs = memcmp(&a, &b, sizeof a) != 0, mem = memcmp(ga, ha, bytes) != 0;
    if (regs) {
        const uint32_t* const x = (const uint32_t*)&a; const uint32_t* const y = (const uint32_t*)&b;
        for (uint32_t i = 0; i < sizeof a / 4; i++) if (x[i] != y[i]) { wii_nl_sd_detail((int)i, x[i], y[i]); break; }
    } else if (mem) {
        for (uint32_t i = 0; i + 4 <= bytes; i += 4) if (memcmp(ga + i, ha + i, 4)) {
            uint32_t g, h; memcpy(&g, ga + i, 4); memcpy(&h, ha + i, 4);
            wii_nl_sd_detail(0x1000 + (int)i, __builtin_bswap32(g), __builtin_bswap32(h)); break;
        }
    }
    wii_nl_sd_note(regs ? 1 : mem ? 2 : 0, tg, tr);
}
#else
static inline void nl_yarn_subdiv_checked(Cpu* c, const NlSdK* k, void (*game)(Cpu* __restrict)) { (void)k; game(c); }
#endif
