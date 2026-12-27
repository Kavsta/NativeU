#include "runtime/leaf_hooks.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>

namespace nwii::runtime::leaf {
namespace {
constexpr uint32_t kXerCa = uint32_t{1} << 29;
// Caps that turn a pathological structure into a decline (the guest runs).
constexpr uint64_t kResDicMaxSteps = 1u << 16;
constexpr uint64_t kResDicMaxBytes = 1u << 20;

inline uint8_t cr_unsigned(uint32_t a, uint32_t b, uint32_t xer) {
    return static_cast<uint8_t>((a < b ? 8u : a == b ? 2u : 4u) | (xer >> 31));
}
inline uint8_t cr_signed(int32_t a, int32_t b, uint32_t xer) {
    return static_cast<uint8_t>((a < b ? 8u : a == b ? 2u : 4u) | (xer >> 31));
}
inline void set(Outcome& o, uint32_t reg, uint32_t value) {
    o.gpr[reg] = value;
    o.gpr_mask |= uint32_t{1} << reg;
}

// H: lwz tmp,4(node); cmplw tmp,req; blt NEXT / NEXT: lwz node,0xC(node);
// cmpwi node,0; bne H.
Outcome run_fit(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                uint32_t hook, uint64_t limit) {
    Outcome o;
    uint32_t node = cpu.gpr[p.node];
    const uint32_t req = cpu.gpr[p.key];
    if (node == 0) return o;  // the guest would read address 4: let it
    uint64_t count = 0;
    for (;;) {
        const uint32_t size = m.read32(node + 4, hook);
        set(o, p.tmp, size);
        if (!(size < req)) {  // found: fall through the blt
            count += 3;
            o.cr0 = cr_unsigned(size, req, cpu.xer);
            o.pc = p.exit_a;
            break;
        }
        node = m.read32(node + 0xC, hook);
        count += 6;
        o.cr0 = cr_signed(static_cast<int32_t>(node), 0, cpu.xer);
        if (node == 0) {
            o.pc = p.exit_b;
            break;
        }
        if (count >= limit) {
            o.pc = hook;
            o.partial = true;
            break;
        }
    }
    set(o, p.node, node);
    o.cr0_set = true;
    o.count = count;
    o.ok = true;
    return o;
}

// H: cmplw blk,node; bge X / below / X: lwz tmp,0xC(node); cmpwi tmp,0;
// beq end / mr node,tmp; b H.
Outcome run_addr(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                 uint32_t hook, uint64_t limit) {
    Outcome o;
    uint32_t node = cpu.gpr[p.node];
    const uint32_t blk = cpu.gpr[p.key];
    uint64_t count = 0;
    bool wrote_tmp = false;
    uint32_t tmp = 0;
    for (;;) {
        if (blk < node) {
            count += 2;
            o.cr0 = cr_unsigned(blk, node, cpu.xer);
            o.pc = p.exit_a;
            break;
        }
        tmp = m.read32(node + 0xC, hook);
        wrote_tmp = true;
        o.cr0 = cr_signed(static_cast<int32_t>(tmp), 0, cpu.xer);
        if (tmp == 0) {
            count += 5;
            o.pc = p.exit_b;
            break;
        }
        node = tmp;
        count += 7;
        if (count >= limit) {
            o.pc = hook;
            o.partial = true;
            break;
        }
    }
    if (wrote_tmp) set(o, p.tmp, tmp);
    set(o, p.node, node);
    o.cr0_set = true;
    o.count = count;
    o.ok = true;
    return o;
}

// H: lbzu tmp,1(cur); cmpwi tmp,0; bne H.
Outcome run_strlen(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                   uint32_t hook, uint64_t limit) {
    Outcome o;
    uint32_t cur = cpu.gpr[p.node];
    uint64_t count = 0;
    uint32_t byte = 0;
    for (;;) {
        ++cur;
        byte = m.read8(cur, hook);
        count += 3;
        if (byte == 0) {
            o.pc = p.exit_a;
            break;
        }
        if (count >= limit) {
            o.pc = hook;
            o.partial = true;
            break;
        }
    }
    // lbzu writes rD after rA: with rD == rA the loaded byte stays (invalid
    // form; parse() rejects it).
    set(o, p.node, cur);
    set(o, p.tmp, byte);
    o.cr0 = cr_signed(static_cast<int32_t>(byte), 0, cpu.xer);
    o.cr0_set = true;
    o.count = count;
    o.ok = true;
    return o;
}

// H: lhzx tmp,src,i; sthx tmp,dst,i; addi i,i,2; bdnz H (ctr = element count).
// Reads every element and probes the destination before anything is written.
constexpr uint64_t kCopyMaxElements = uint64_t{1} << 24;
Outcome run_u16copy(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                    uint32_t hook, uint64_t limit) {
    Outcome o;
    const uint32_t ctr = cpu.ctr;
    if (ctr == 0) return o;  // bdnz would wrap to 2^32 iterations: let the guest run
    const uint32_t i0 = cpu.gpr[p.node], src = cpu.gpr[p.key], dst = cpu.gpr[p.dst];
    const uint64_t budget = (limit + 3) / 4;  // whole iterations; at least one
    const uint64_t k = std::min<uint64_t>(ctr, budget == 0 ? 1 : budget);
    if (k > kCopyMaxElements) return o;
    const uint64_t span = 2 * k;
    if (uint64_t{i0} + span > 0xFFFFFFFFull || uint64_t{src} + i0 + span > 0x100000000ull ||
        uint64_t{dst} + i0 + span > 0x100000000ull) {
        return o;  // an address would wrap: the guest's arithmetic is modular
    }
    const uint32_t s0 = src + i0, d0 = dst + i0;
    if (uint64_t{s0} < uint64_t{d0} + span && uint64_t{d0} < uint64_t{s0} + span) {
        return o;  // overlapping ranges: element order matters, the guest runs
    }
    o.copy.resize(static_cast<size_t>(k));
    for (uint64_t n = 0; n < k; ++n) {
        o.copy[static_cast<size_t>(n)] = m.read16(s0 + static_cast<uint32_t>(2 * n), hook);
    }
    m.validate_range(d0, static_cast<uint32_t>(span), hook, MemoryAccess::write);
    o.copy_dst = d0;
    set(o, p.tmp, o.copy.back());
    set(o, p.node, i0 + static_cast<uint32_t>(span));
    o.ctr = ctr - static_cast<uint32_t>(k);
    o.ctr_set = true;
    o.count = 4 * k;
    o.partial = k < ctr;
    o.pc = o.partial ? hook : p.exit_a;
    o.ok = true;
    return o;
}

// BiquadS32Loop (pmcsmain): the 41 words at H (see the header). Words 0 and 1
// (lis r5,ha / lfd f12,lo(r5)) are compared without their immediates.
constexpr uint32_t kBiquadWords[41] = {
    0x3CA00000u, 0xC9850000u, 0x3C004330u, 0x84AC0004u, 0x90010008u, 0x6CA58000u, 0xED6506F2u, 0x90A1000Cu,
    0xC8E10008u, 0xFD276028u, 0xFD204818u, 0xECE35A7Au, 0xED663F3Au, 0xED9F5F7Cu, 0xED6167BCu, 0xFC0B1000u,
    0x40800030u, 0xFCE0101Eu, 0xFF80D890u, 0x38010008u, 0xFFC0E890u, 0x7CE007AEu, 0x80010008u, 0xFF604890u,
    0xFFA01090u, 0x900C0000u, 0x4200FF98u, 0x48000038u, 0xFC0B2000u, 0x40810008u, 0xFD602090u, 0xFCE0581Eu,
    0xFF80D890u, 0x38010008u, 0xFFC0E890u, 0x7CE007AEu, 0x80010008u, 0xFF604890u, 0xFFA05890u, 0x900C0000u,
    0x4200FF60u};
constexpr uint32_t kBiquadExit = 0xA4;
constexpr uint64_t kBiquadMaxSamples = uint64_t{1} << 20;
template <class Word>
bool biquad_matches(const Word& word) {
    for (uint32_t i = 0; i < 41; ++i) {
        uint32_t w = 0;
        if (!word(i * 4, w)) return false;
        if (i < 2) w &= 0xFFFF0000u;
        if (w != kBiquadWords[i]) return false;
    }
    return true;
}
inline double as_double(uint64_t bits) { return std::bit_cast<double>(bits); }
inline uint64_t as_bits(double v) { return std::bit_cast<uint64_t>(v); }
inline double single(double v) { return static_cast<double>(static_cast<float>(v)); }  // set_single's value
inline uint8_t fcmpu_cr(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return 1;
    return a < b ? 8 : a > b ? 4 : a == b ? 2 : 0;
}
inline uint32_t fctiwz_bits(double v) {
    if (std::isfinite(v) && v >= static_cast<double>(std::numeric_limits<int32_t>::min()) && v < 2147483648.0)
        return std::bit_cast<uint32_t>(static_cast<int32_t>(std::trunc(v)));
    return 0x80000000u;
}
// A value the compiler may not reason about (no algebra across it). GCC folds -fma(a, c, -b) into one
// fmsub (b - a*c), which loses the sign of an exact zero (rig PMM_V3: f11 +0.0 where the guest has -0.0 on
// silent samples); the generated code keeps the interpreter's negations, so the native loop must too.
inline double opaque(double v) {
#if defined(__aarch64__)
    asm volatile("" : "+w"(v));
#elif defined(__x86_64__)
    asm volatile("" : "+x"(v));
#endif
    return v;
}
// fnmsubs' value before rounding: -fma(a, c, -b), both negations kept
inline double fnmsub_exact(double a, double c, double b) { return -opaque(std::fma(a, c, opaque(-b))); }
inline bool overlaps(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) { return a < b + bn && b < a + an; }

// The interpreter's arithmetic per instruction (ppc_semantics_inl.h): fmuls / fmadds / fnmsubs / frsp write
// both lanes (set_single), lfd / fsub / fmr / fctiwz lane 0 only. Per iteration 17 instructions to the first
// compare, then 10 (path A: below f2) or 12-13 (path B), plus the `b EXIT` after path A's last bdnz.
Outcome run_biquad(const Params& p, const CPUContext& cpu, const GuestMemory& m, uint32_t hook,
                   uint64_t limit) {
    Outcome o;
    const uint32_t ctr0 = cpu.ctr;
    if (ctr0 == 0) return o;  // bdnz would wrap: the guest runs
    const uint32_t w0 = m.read32(hook, hook), w1 = m.read32(hook + 4, hook);
    const uint32_t caddr = ((w0 & 0xFFFFu) << 16) + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(w1 & 0xFFFFu)));
    const uint32_t r1 = cpu.gpr[1], p0 = cpu.gpr[12];
    // at most this many iterations (27 instructions each at least) before the budget stop
    const uint64_t kcap = std::min<uint64_t>({ctr0, kBiquadMaxSamples, limit / 27 + 1});
    const uint64_t a0 = uint64_t{p0} + 4, span = 4 * kcap, s0 = uint64_t{r1} + 8;
    if (a0 + span > 0x100000000ull || s0 + 8 > 0x100000000ull || uint64_t{caddr} + 8 > 0x100000000ull) return o;
    if (overlaps(a0, span, s0, 8) || overlaps(a0, span, caddr, 8) || overlaps(s0, 8, caddr, 8)) return o;
    const uint64_t cbits = m.read64(caddr, hook);
    const auto& f = cpu.fpr;
    const double b0 = as_double(f[3][0]), b1 = as_double(f[5][0]), b2 = as_double(f[6][0]);
    const double a1 = as_double(f[31][0]), a2 = as_double(f[1][0]);
    const uint64_t lo_bits = f[2][0], hi_bits = f[4][0];
    const double lo = as_double(lo_bits), hi = as_double(hi_bits);
    uint64_t x1 = f[27][0], x2 = f[28][0], y1 = f[29][0], y2 = f[30][0];
    uint64_t f7_0 = 0, f7_1 = 0, f9 = 0, f11_0 = 0, f11_1 = 0, f12 = 0;
    uint32_t r5 = 0, r0 = 0, ptr = p0, ctr = ctr0;
    uint8_t cr0 = 0;
    uint64_t count = 0, k = 0;
    bool exited = false;
    o.copy32.reserve(static_cast<size_t>(kcap));
    for (;;) {
        ptr += 4;
        const uint32_t x = m.read32(ptr, hook);                         // lwzu r5,4(r12)
        r5 = x ^ 0x80000000u;                                           // xoris
        double v11 = single(b1 * as_double(x1));                        // fmuls f11,f5,f27
        const uint64_t f7_lfd = (uint64_t{0x43300000u} << 32) | r5;      // stw/stw/lfd f7,8(r1)
        double v9 = as_double(f7_lfd) - as_double(cbits);               // fsub f9,f7,f12
        v9 = single(v9);                                                // frsp f9,f9
        const double v7 = single(std::fma(b0, v9, v11));                // fmadds f7,f3,f9,f11
        v11 = single(std::fma(b2, as_double(x2), v7));                  // fmadds f11,f6,f28,f7
        const double v12 = single(fnmsub_exact(a1, as_double(y1), v11));  // fnmsubs f12,f31,f29,f11
        v11 = single(fnmsub_exact(a2, as_double(y2), v12));               // fnmsubs f11,f1,f30,f12
        f9 = as_bits(v9);
        f12 = as_bits(v12);
        f7_1 = as_bits(v7);
        f11_0 = f11_1 = as_bits(v11);
        cr0 = fcmpu_cr(v11, lo);                                        // fcmpu cr0,f11,f2
        count += 17;
        uint64_t y;
        bool path_a = false;
        if ((cr0 & 8) == 0) {                                           // bge B
            cr0 = fcmpu_cr(v11, hi);                                    // fcmpu cr0,f11,f4
            count += 2;
            if ((cr0 & 4) != 0) {                                       // ble +8 not taken: fmr f11,f4
                f11_0 = hi_bits;
                count += 1;
            }
            y = f11_0;
        } else {
            y = lo_bits;
            path_a = true;
        }
        const uint32_t out = fctiwz_bits(as_double(y));                 // fctiwz f7,y
        f7_0 = out;
        x2 = x1;                                                        // fmr f28,f27
        y2 = y1;                                                        // fmr f30,f29
        x1 = f9;                                                        // fmr f27,f9
        y1 = y;                                                         // fmr f29,y
        r0 = out;                                                       // stfiwx / lwz r0,8(r1)
        o.copy32.push_back(out);                                        // stw r0,0(r12)
        count += 10;
        ++k;
        --ctr;                                                          // bdnz H
        if (ctr == 0) {
            if (path_a) count += 1;                                     // b EXIT
            exited = true;
            break;
        }
        if (count >= limit || k >= kcap) break;
    }
    m.validate_range(p0 + 4, static_cast<uint32_t>(4 * k), hook, MemoryAccess::write);
    o.copy32_dst = p0 + 4;
    set(o, 0, r0);
    set(o, 5, r5);
    set(o, 12, ptr);
    o.ctr = ctr;
    o.ctr_set = true;
    o.cr0 = cr0;
    o.cr0_set = true;
    // the stack words as the last iteration left them: r1+8 = stfiwx (over the 0x43300000), r1+0xC = r5
    o.mem_n = 2;
    o.mem_at = {r1 + 8, r1 + 0xC};
    o.mem_value = {r0, r5};
    const auto fset = [&](uint32_t n, uint64_t ps0, uint64_t ps1) {
        o.fpr[n] = {ps0, ps1};
        o.fpr_mask |= uint32_t{1} << n;
    };
    fset(7, f7_0, f7_1);
    fset(9, f9, f9);
    fset(11, f11_0, f11_1);
    fset(12, f12, f12);
    fset(27, x1, f[27][1]);
    fset(28, x2, f[28][1]);
    fset(29, y1, f[29][1]);
    fset(30, y2, f[30][1]);
    o.count = count;
    o.partial = !exited;
    o.pc = exited ? p.exit_a : hook;
    o.ok = true;
    return o;
}

// The trie lookup function, instruction by instruction (see the header and
// work/research/sodesign-2026-12-22.md "heaphook" for the listing).
struct StackGuard {
    uint32_t a0, a1;  // the two words the prologue stores
    bool hits(uint32_t address, uint32_t size) const {
        const auto in = [&](uint32_t w) {
            return uint64_t{address} < uint64_t{w} + 4 && uint64_t{w} < uint64_t{address} + size;
        };
        return in(a0) || in(a1);
    }
};
struct Declined {};

Outcome run_resdic(const Params& p, const CPUContext& cpu, const GuestMemory& m,
                   uint32_t hook) {
    Outcome o;
    const uint32_t xer = cpu.xer;
    uint32_t r[32];
    std::memcpy(r, cpu.gpr.data(), sizeof r);
    uint32_t lr = cpu.lr;
    uint8_t cr0 = cpu.cr[0];
    bool ca_clear = false;
    uint32_t mask = 0;
    const auto w = [&](uint32_t reg, uint32_t value) {
        r[reg] = value;
        mask |= uint32_t{1} << reg;
    };
    const uint32_t r1 = cpu.gpr[1];
    const StackGuard guard{r1 + 4, r1 - 8};
    const auto rd32 = [&](uint32_t a) {
        if (guard.hits(a, 4)) throw Declined{};
        return m.read32(a, hook);
    };
    const auto rd16 = [&](uint32_t a) -> uint32_t {
        if (guard.hits(a, 2)) throw Declined{};
        return m.read16(a, hook);
    };
    const auto rd8 = [&](uint32_t a) -> uint32_t {
        if (guard.hits(a, 1)) throw Declined{};
        return m.read8(a, hook);
    };
    uint64_t n = 0;
    try {
        const uint32_t saved_lr = lr;
        w(0, lr);                        // mflr r0
        // stw r0,4(r1); stwu r1,-8(r1)
        o.mem_n = 2;
        o.mem_at = {r1 + 4, r1 - 8};
        o.mem_value = {saved_lr, r1};
        w(1, r1 - 8);
        w(12, rd16(r[3] + 0xC));         // lhz r12,0xc(r3)
        w(7, r[4]);                      // mr r7,r4
        w(6, r[3] + 8);                  // addi r6,r3,8
        w(0, rd32(r[3] + 8));            // lwz r0,8(r3)
        w(9, r[12] << 4);                // slwi r9,r12,4
        w(4, r[5]);                      // mr r4,r5
        w(5, rd32(r[6] + r[9]));         // lwzx r5,r6,r9
        cr0 = cr_unsigned(r[0], r[5], xer);  // cmplw r0,r5
        w(11, r[6] + r[9]);              // add r11,r6,r9
        n += 13;                         // .. ble
        if (r[0] > r[5]) {
            uint64_t steps = 0;
            for (;;) {
                if (++steps > kResDicMaxSteps) throw Declined{};
                w(3, r[7]);              // mr r3,r7
                lr = hook + 0x3C;        // bl helper
                n += 2;
                // helper: srwi r8,r5,3; clrlwi r10,r5,29; mr r12,r3;
                // cmplw r8,r4; li r3,0; bgelr
                w(8, r[5] >> 3);
                w(10, r[5] & 7);
                w(12, r[3]);
                cr0 = cr_unsigned(r[8], r[4], xer);
                w(3, 0);
                n += 6;
                if (r[8] < r[4]) {
                    // lbzx r0,r12,r8; sraw r9,r0,r10; clrlwi r3,r9,31; blr
                    w(0, rd8(r[12] + r[8]));
                    w(9, r[0] >> r[10]);  // byte >= 0: no sign bits, CA = 0
                    ca_clear = true;
                    w(3, r[9] & 1);
                    n += 4;
                }
                cr0 = cr_signed(static_cast<int32_t>(r[3]), 0, xer);  // cmpwi r3,0
                w(8, rd32(r[11]));       // lwz r8,0(r11)
                n += 3;                  // .. beq
                const uint32_t child = rd16(r[11] + (r[3] != 0 ? 6 : 4));  // lhz r12
                w(12, child);
                w(0, r[12] << 4);        // slwi r0,r12,4
                w(5, rd32(r[6] + r[0])); // lwzx r5,r6,r0
                cr0 = cr_unsigned(r[8], r[5], xer);  // cmplw r8,r5
                w(11, r[6] + r[0]);      // add r11,r6,r0
                n += 6;                  // .. bgt
                if (r[8] > r[5]) continue;
                if (r[3] != 0) n += 1;   // b 498C (right branch only)
                break;
            }
        }
        // 498C: lwz r0,8(r11); cmpwi r0,0; addi r6,r11,8; beq 49D8
        w(0, rd32(r[11] + 8));
        cr0 = cr_signed(static_cast<int32_t>(r[0]), 0, xer);
        w(6, r[11] + 8);
        n += 4;
        bool found = false;
        if (r[0] != 0) {
            // add r10,r6,r0; lwz r0,-4(r10); cmplw r0,r4; addi r9,r10,-4; bne
            w(10, r[6] + r[0]);
            w(0, rd32(r[10] - 4));
            cr0 = cr_unsigned(r[0], r[4], xer);
            w(9, r[10] - 4);
            n += 5;
            if (r[0] == r[4]) {
                w(7, r[7] - 1);          // addi r7,r7,-1
                w(12, r[9] + 3);         // addi r12,r9,3
                n += 2;
                uint64_t bytes = 0;
                for (;;) {
                    if (++bytes > kResDicMaxBytes) throw Declined{};
                    w(12, r[12] + 1);
                    w(8, rd8(r[12]));    // lbzu r8,1(r12)
                    w(7, r[7] + 1);
                    w(9, rd8(r[7]));     // lbzu r9,1(r7)
                    cr0 = cr_unsigned(r[8], r[9], xer);
                    n += 4;              // .. bne 49D0
                    if (r[8] != r[9]) break;
                    cr0 = cr_unsigned(r[8], 0, xer);  // cmplwi r8,0
                    n += 2;              // .. bne 49B8
                    if (r[8] == 0) break;
                }
                // 49D0: subf. r10,r9,r8; beq 49DC
                w(10, r[8] - r[9]);
                cr0 = cr_signed(static_cast<int32_t>(r[10]), 0, xer);
                n += 2;
                found = r[10] == 0;
            }
        }
        if (!found) {
            w(11, 0);                    // 49D8: li r11,0
            n += 1;
        }
        // 49DC tail: lwz r0,0xc(r1) (= the saved lr); mtlr r0; addi r1,r1,8;
        // mr r3,r11; blr
        w(0, saved_lr);
        lr = saved_lr;
        w(1, r1);
        w(3, r[11]);
        n += 5;
        o.pc = saved_lr;
    } catch (const Declined&) {
        return Outcome{};
    }
    for (uint32_t i = 0; i < 32; ++i) {
        if (mask & (uint32_t{1} << i)) set(o, i, r[i]);
    }
    o.cr0 = cr0;
    o.cr0_set = true;
    o.ca_clear = ca_clear;
    o.lr = lr;
    o.lr_set = true;
    o.count = n;
    o.ok = true;
    (void)p;
    return o;
}

uint32_t parse_reg(const std::string& v, std::string_view spec) {
    if (v.size() < 2 || v[0] != 'r') {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': register must be r0..r31");
    }
    char* end = nullptr;
    const unsigned long n = std::strtoul(v.c_str() + 1, &end, 10);
    if (*end != '\0' || n > 31) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': register must be r0..r31");
    }
    return static_cast<uint32_t>(n);
}

uint32_t parse_addr(const std::string& v, std::string_view spec) {
    char* end = nullptr;
    const unsigned long a = std::strtoul(v.c_str(), &end, 16);
    if (v.empty() || *end != '\0' || a == 0 || (a & 3) != 0 || a > 0xFFFFFFFFul) {
        throw std::runtime_error("HLE hook '" + std::string(spec) +
                                 "': exit addresses must be word-aligned hex");
    }
    return static_cast<uint32_t>(a);
}

// lock60c: optional heap=rN + head=0xNN (both or neither) for the shadow index.
void parse_heap(Params& p, std::map<std::string, std::string>& kv, std::string_view spec) {
    const auto h = kv.find("heap");
    const auto o = kv.find("head");
    if (h == kv.end() && o == kv.end()) return;
    if (h == kv.end() || o == kv.end()) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': heap= and head= go together");
    }
    p.heap = parse_reg(h->second, spec);
    char* end = nullptr;
    const unsigned long off = std::strtoul(o->second.c_str(), &end, 16);
    if (o->second.empty() || *end != '\0' || off > 0xFFFF || (off & 3) != 0) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': head= must be a word-aligned hex offset");
    }
    p.head_off = static_cast<uint32_t>(off);
    kv.erase(h);
    kv.erase(kv.find("head"));
    if (p.heap == p.node || p.heap == p.key || p.heap == p.tmp) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': heap register must differ");
    }
}

struct Counters {
    std::atomic<uint64_t> calls{}, native{}, partial{}, declined{}, verified{},
        mismatches{}, count_mismatches{}, guest_instructions{};
};
Counters g_stats;
} // namespace

bool is_leaf_hook(std::string_view name) {
    return name == "ExpHeapFitLoop" || name == "ExpHeapAddrLoop" ||
           name == "StrlenLoop" || name == "ResDicFind" ||
           name == "U16CopyLoop" || name == "BiquadS32Loop";
}

Params parse(std::string_view spec) {
    const size_t open = spec.find('(');
    const std::string_view name = open == std::string_view::npos ? spec : spec.substr(0, open);
    std::map<std::string, std::string> kv;
    if (open == std::string_view::npos || spec.back() != ')') {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': missing parameters");
    }
    std::string_view body = spec.substr(open + 1, spec.size() - open - 2);
    while (!body.empty()) {
        const size_t comma = body.find(',');
        const std::string_view item = body.substr(0, comma);
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            throw std::runtime_error("HLE hook '" + std::string(spec) + "': parameter needs key=value");
        }
        kv[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
        body = comma == std::string_view::npos ? std::string_view{} : body.substr(comma + 1);
    }
    const auto take = [&](const char* key) {
        const auto it = kv.find(key);
        if (it == kv.end()) {
            throw std::runtime_error("HLE hook '" + std::string(spec) + "': missing parameter " + key);
        }
        std::string v = it->second;
        kv.erase(it);
        return v;
    };
    Params p;
    if (name == "ExpHeapFitLoop") {
        p.kind = Kind::fit;
        p.node = parse_reg(take("node"), spec);
        p.key = parse_reg(take("req"), spec);
        p.tmp = parse_reg(take("tmp"), spec);
        p.exit_a = parse_addr(take("found"), spec);
        p.exit_b = parse_addr(take("end"), spec);
        parse_heap(p, kv, spec);
    } else if (name == "ExpHeapAddrLoop") {
        p.kind = Kind::addr;
        p.node = parse_reg(take("node"), spec);
        p.key = parse_reg(take("blk"), spec);
        p.tmp = parse_reg(take("tmp"), spec);
        p.exit_a = parse_addr(take("below"), spec);
        p.exit_b = parse_addr(take("end"), spec);
        parse_heap(p, kv, spec);
    } else if (name == "StrlenLoop") {
        p.kind = Kind::strlen_loop;
        p.node = parse_reg(take("cur"), spec);
        p.tmp = parse_reg(take("tmp"), spec);
        p.exit_a = parse_addr(take("exit"), spec);
        if (p.node == 0 || p.node == p.tmp) {
            throw std::runtime_error("HLE hook '" + std::string(spec) +
                                     "': lbzu needs cur != r0 and cur != tmp");
        }
    } else if (name == "U16CopyLoop") {
        p.kind = Kind::u16copy;
        p.key = parse_reg(take("src"), spec);
        p.dst = parse_reg(take("dst"), spec);
        p.node = parse_reg(take("i"), spec);
        p.tmp = parse_reg(take("tmp"), spec);
        p.exit_a = parse_addr(take("exit"), spec);
        const uint32_t regs[4] = {p.key, p.dst, p.node, p.tmp};
        for (int a = 0; a < 4; ++a) {
            for (int b = a + 1; b < 4; ++b) {
                if (regs[a] == regs[b]) {
                    throw std::runtime_error("HLE hook '" + std::string(spec) +
                                             "': registers must differ");
                }
            }
        }
        if (p.key == 0 || p.dst == 0) {
            throw std::runtime_error("HLE hook '" + std::string(spec) +
                                     "': lhzx/sthx base registers cannot be r0");
        }
    } else if (name == "BiquadS32Loop") {
        p.kind = Kind::biquad;
        p.exit_a = parse_addr(take("exit"), spec);
    } else if (name == "ResDicFind") {
        p.kind = Kind::resdic;
        p.exit_a = parse_addr(take("tail"), spec);
    } else {
        throw std::runtime_error("unknown HLE hook '" + std::string(spec) + "'");
    }
    if ((p.kind == Kind::fit || p.kind == Kind::addr) &&
        (p.node == p.key || p.node == p.tmp || p.key == p.tmp)) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': registers must differ");
    }
    if (!kv.empty()) {
        throw std::runtime_error("HLE hook '" + std::string(spec) + "': unknown parameter " +
                                 kv.begin()->first);
    }
    return p;
}

bool apply_heap_override(const char* list, uint32_t address, Params& p) {
    if (list == nullptr || list[0] == '\0' || (p.kind != Kind::fit && p.kind != Kind::addr)) return false;
    std::string_view rest(list);
    bool applied = false;
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        const std::string item(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        const size_t eq = item.find('='), at = item.find('@');
        if (eq == std::string::npos || at == std::string::npos || at < eq) {
            throw std::runtime_error("NWIIU_HLE_LEAF_HEAP item '" + item + "': want ADDR=rN@0xOFF");
        }
        const uint32_t a = parse_addr(item.substr(0, eq), item);
        if (a != address) continue;
        std::map<std::string, std::string> kv{{"heap", item.substr(eq + 1, at - eq - 1)},
                                              {"head", item.substr(at + 1)}};
        parse_heap(p, kv, item);
        applied = true;
    }
    return applied;
}

namespace {
// The NW4F ResDicPatricia::Find function (56 words) and its bit-test helper
// (10 words). The `bl` at word 14 is compared by opcode and its target by
// the helper words, so a re-linked copy matches wherever it sits.
constexpr uint32_t kResDicWords[56] = {
    0x7C0802A6, 0x90010004, 0x9421FFF8, 0xA183000C, 0x7C872378, 0x38C30008, 0x80030008,
    0x55892036, 0x7CA42B78, 0x7CA6482E, 0x7C002840, 0x7D664A14, 0x4081004C, 0x7CE33B78,
    0x48000001, 0x2C030000, 0x810B0000, 0x41820020, 0xA18B0006, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFD8, 0x4800001C, 0xA18B0004, 0x55802036, 0x7CA6002E,
    0x7C082840, 0x7D660214, 0x4181FFBC, 0x800B0008, 0x2C000000, 0x38CB0008, 0x41820040,
    0x7D460214, 0x800AFFFC, 0x7C002040, 0x392AFFFC, 0x4082002C, 0x38E7FFFF, 0x39890003,
    0x8D0C0001, 0x8D270001, 0x7C084840, 0x4082000C, 0x28080000, 0x4082FFEC, 0x7D494051,
    0x41820008, 0x39600000, 0x8001000C, 0x7C0803A6, 0x38210008, 0x7D635B78, 0x4E800020};
constexpr uint32_t kResDicHelper[10] = {0x54A8E8FE, 0x54AA077E, 0x7C6C1B78, 0x7C082040,
                                        0x38600000, 0x4C800020, 0x7C0C40AE, 0x7C095630,
                                        0x552307FE, 0x4E800020};
constexpr uint32_t kResDicBl = 14;      // word index of the `bl helper`
constexpr uint32_t kResDicTail = 0xCC;  // epilogue block offset

uint32_t u16copy_word(const Params& p, int n) {
    switch (n) {
    case 0: return (31u << 26) | (p.tmp << 21) | (p.key << 16) | (p.node << 11) | (279u << 1);  // lhzx
    case 1: return (31u << 26) | (p.tmp << 21) | (p.dst << 16) | (p.node << 11) | (407u << 1);  // sthx
    case 2: return (14u << 26) | (p.node << 21) | (p.node << 16) | 2u;                           // addi i,i,2
    default: return 0x4200FFF4u;                                                                 // bdnz -12
    }
}

template <class Fetch>
bool resdic_matches(const Fetch& word) {  // word(addr) -> optional-like via bool + value
    uint32_t w = 0;
    for (uint32_t i = 0; i < 56; ++i) {
        if (!word(i * 4, w)) return false;
        if (i == kResDicBl) {
            if ((w & 0xFC000003u) != kResDicWords[i]) return false;
            const int32_t disp = static_cast<int32_t>((w & 0x03FFFFFCu) << 6) >> 6;
            uint32_t h = 0;
            for (uint32_t k = 0; k < 10; ++k) {
                if (!word(static_cast<uint32_t>(i * 4 + disp + 4 * k), h) || h != kResDicHelper[k]) {
                    return false;
                }
            }
        } else if (w != kResDicWords[i]) {
            return false;
        }
    }
    return true;
}
} // namespace

bool verify_pattern(const Params& p, const GuestMemory& memory, uint32_t hook) {
    try {
        if (p.kind == Kind::u16copy) {
            for (int n = 0; n < 4; ++n) {
                if (memory.read32(hook + 4 * n, hook) != u16copy_word(p, n)) return false;
            }
            return true;
        }
        if (p.kind == Kind::biquad) {
            if (p.exit_a != hook + kBiquadExit) return false;
            return biquad_matches([&](uint32_t off, uint32_t& w) {
                w = memory.read32(hook + off, hook);
                return true;
            });
        }
        if (p.kind == Kind::resdic) {
            if (p.exit_a != hook + kResDicTail) return false;
            return resdic_matches([&](uint32_t off, uint32_t& w) {
                w = memory.read32(hook + off, hook);
                return true;
            });
        }
    } catch (const GuestFault&) {
        return false;
    }
    return true;
}

std::vector<Hit> scan(const uint8_t* text, size_t size, uint32_t base) {
    std::vector<Hit> hits;
    const auto at = [&](uint64_t off, uint32_t& w) {
        if (off + 4 > size) return false;
        w = (uint32_t{text[off]} << 24) | (uint32_t{text[off + 1]} << 16) |
            (uint32_t{text[off + 2]} << 8) | text[off + 3];
        return true;
    };
    char buf[128];
    for (uint64_t off = 0; off + 16 <= size; off += 4) {
        uint32_t w0 = 0, w1 = 0, w2 = 0, w3 = 0;
        at(off, w0);
        // lhzx tmp,src,i ... bdnz
        if ((w0 & 0xFC0007FFu) == ((31u << 26) | (279u << 1))) {
            Params p;
            p.kind = Kind::u16copy;
            p.tmp = (w0 >> 21) & 31;
            p.key = (w0 >> 16) & 31;
            p.node = (w0 >> 11) & 31;
            at(off + 4, w1);
            p.dst = (w1 >> 16) & 31;
            at(off + 8, w2);
            at(off + 12, w3);
            const bool regs_ok = p.key != 0 && p.dst != 0 && p.key != p.dst && p.tmp != p.key &&
                                 p.tmp != p.dst && p.node != p.tmp && p.node != p.key &&
                                 p.node != p.dst;
            if (regs_ok && w1 == u16copy_word(p, 1) && w2 == u16copy_word(p, 2) &&
                w3 == u16copy_word(p, 3)) {
                const uint32_t a = base + static_cast<uint32_t>(off);
                std::snprintf(buf, sizeof buf, "U16CopyLoop(src=r%u,dst=r%u,i=r%u,tmp=r%u,exit=%08X)",
                              p.key, p.dst, p.node, p.tmp, a + 16);
                hits.push_back({a, buf});
            }
        }
        if ((w0 & 0xFFFF0000u) == kBiquadWords[0] &&
            biquad_matches([&](uint32_t o2, uint32_t& w) { return at(off + o2, w); })) {
            const uint32_t a = base + static_cast<uint32_t>(off);
            std::snprintf(buf, sizeof buf, "BiquadS32Loop(exit=%08X)", a + kBiquadExit);
            hits.push_back({a, buf});
        }
        if (w0 == kResDicWords[0] &&
            resdic_matches([&](uint32_t o2, uint32_t& w) {
                return at(static_cast<uint64_t>(static_cast<int64_t>(off) + static_cast<int32_t>(o2)), w);
            })) {
            const uint32_t a = base + static_cast<uint32_t>(off);
            std::snprintf(buf, sizeof buf, "ResDicFind(tail=%08X)", a + kResDicTail);
            hits.push_back({a, buf});
        }
    }
    return hits;
}

std::vector<uint32_t> exits(const Params& p) {
    std::vector<uint32_t> out{p.exit_a};
    if (p.exit_b != 0) out.push_back(p.exit_b);
    return out;
}

Outcome run(const Params& p, const CPUContext& cpu, const GuestMemory& memory,
            uint32_t hook, uint64_t limit) {
    try {
        switch (p.kind) {
        case Kind::fit: return run_fit(p, cpu, memory, hook, limit);
        case Kind::addr: return run_addr(p, cpu, memory, hook, limit);
        case Kind::strlen_loop: return run_strlen(p, cpu, memory, hook, limit);
        case Kind::resdic: return run_resdic(p, cpu, memory, hook);
        case Kind::u16copy: return run_u16copy(p, cpu, memory, hook, limit);
        case Kind::biquad: return run_biquad(p, cpu, memory, hook, limit);
        }
    } catch (const GuestFault&) {
        // The guest code faults at the same read; let it, precisely.
    }
    return Outcome{};
}

void apply(const Outcome& o, CPUContext& cpu, GuestMemory& memory, uint32_t hook) {
    for (uint32_t i = 0; i < o.mem_n; ++i) {
        memory.write32(o.mem_at[i], o.mem_value[i], hook);
    }
    for (size_t n = 0; n < o.copy.size(); ++n) {
        memory.write16(o.copy_dst + static_cast<uint32_t>(2 * n), o.copy[n], hook);
    }
    for (size_t n = 0; n < o.copy32.size(); ++n) {
        memory.write32(o.copy32_dst + static_cast<uint32_t>(4 * n), o.copy32[n], hook);
    }
    for (uint32_t m = o.fpr_mask; m != 0; m &= m - 1) {
        const int i = __builtin_ctz(m);
        cpu.fpr[i] = o.fpr[i];
    }
    for (uint32_t m = o.gpr_mask; m != 0; m &= m - 1) {
        const int i = __builtin_ctz(m);
        cpu.gpr[i] = o.gpr[i];
    }
    if (o.ctr_set) cpu.ctr = o.ctr;
    if (o.cr0_set) cpu.cr[0] = o.cr0;
    if (o.ca_clear) cpu.xer &= ~kXerCa;
    if (o.lr_set) cpu.lr = o.lr;
    cpu.pc = o.pc;
    cpu.instruction_count += o.count;
}

bool name_off(std::string_view name, const char* list) {
    if (list == nullptr) return false;
    std::string_view rest(list);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        const std::string_view item = rest.substr(0, comma);
        if (item == name || item == "all") return true;
        if (comma == std::string_view::npos) break;
        rest.remove_prefix(comma + 1);
    }
    return false;
}

int mode() {
    const char* raw = std::getenv("NWIIU_HLE_LEAF");
    if (raw == nullptr || raw[0] == '\0' || std::strcmp(raw, "0") == 0) return 0;
    return std::strcmp(raw, "verify") == 0 ? 2 : 1;
}

namespace detail {
void count_call() { g_stats.calls.fetch_add(1, std::memory_order_relaxed); }
uint64_t count_native(bool partial, uint64_t n) {
    if (partial) g_stats.partial.fetch_add(1, std::memory_order_relaxed);
    g_stats.guest_instructions.fetch_add(n, std::memory_order_relaxed);
    return g_stats.native.fetch_add(1, std::memory_order_relaxed) + 1;
}
// nxsched NWIIU_NX_LEAF_FAST: the fast path's call + native counts per host thread, flushed in blocks of 256 (four
// relaxed RMWs per block instead of three per call on lines both Cafe workers write). stats() adds the calling
// thread's unflushed part, so one-thread readers (tests) stay exact; other threads' parts arrive with their next
// block. Returns true when this call's block flush crossed a multiple of 65536 natives (the summary cadence).
namespace {
struct FastPending {
    uint64_t calls = 0, native = 0, partial = 0, instr = 0;
};
thread_local FastPending t_fast;
}  // namespace
bool count_fast_native(bool partial, uint64_t n) {
    FastPending& f = t_fast;
    ++f.calls;
    ++f.native;
    f.partial += partial ? 1 : 0;
    f.instr += n;
    if (f.native < 256) return false;
    g_stats.calls.fetch_add(f.calls, std::memory_order_relaxed);
    if (f.partial != 0) g_stats.partial.fetch_add(f.partial, std::memory_order_relaxed);
    g_stats.guest_instructions.fetch_add(f.instr, std::memory_order_relaxed);
    const uint64_t before = g_stats.native.fetch_add(f.native, std::memory_order_relaxed);
    const uint64_t after = before + f.native;
    f = {};
    return (before >> 16) != (after >> 16);
}
void count_fast_call_only() { ++t_fast.calls; }
uint64_t count_declined() { return g_stats.declined.fetch_add(1, std::memory_order_relaxed) + 1; }
uint64_t count_verified() { return g_stats.verified.fetch_add(1, std::memory_order_relaxed) + 1; }
uint64_t count_mismatch() { return g_stats.mismatches.fetch_add(1, std::memory_order_relaxed) + 1; }
void count_count_mismatch() { g_stats.count_mismatches.fetch_add(1, std::memory_order_relaxed); }
} // namespace detail

Stats stats() {
    const detail::FastPending& f = detail::t_fast;
    return {g_stats.calls.load() + f.calls, g_stats.native.load() + f.native, g_stats.partial.load() + f.partial,
            g_stats.declined.load(), g_stats.verified.load(), g_stats.mismatches.load(),
            g_stats.count_mismatches.load(), g_stats.guest_instructions.load() + f.instr};
}

void reset_stats() {
    detail::t_fast = {};
    g_stats.calls = 0;
    g_stats.native = 0;
    g_stats.partial = 0;
    g_stats.declined = 0;
    g_stats.verified = 0;
    g_stats.mismatches = 0;
    g_stats.count_mismatches = 0;
    g_stats.guest_instructions = 0;
}
} // namespace nwii::runtime::leaf
