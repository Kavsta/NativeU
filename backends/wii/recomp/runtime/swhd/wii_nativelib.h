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
