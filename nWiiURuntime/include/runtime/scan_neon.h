#pragma once

// nxcapdiet commit 1: NWIIU_NX_SCAN_NEON=1|verify (default off).
//
// Raw min / max of a draw's index buffer, the inner loop of
// rthread::scan_index_range (snap_plan.h). The scalar loop is what GCC emits at
// O2 for an unknown trip count (no vectorisation); on the Switch it costs ~6.7 ns
// per index, 2.1 % of the main thread at the play-stack level (fablecapture).
// The NEON kernel reads 64 bytes per iteration into four min and four max
// accumulators (32 u16 or 16 u32 indices), byte-swaps big-endian layouts with
// vrev16q_u8 / vrev32q_u8, then 16 bytes per step, then a scalar tail.
//
// Exact: min and max are order-free, so the result equals the scalar loop's for
// every input (proven by scan_index_neon_test on random buffers, every tail
// length and unaligned starts). Hosts without NEON use the scalar loop.
//
// Modes: 0 = off (scalar, today's code), 1 = NEON, 2 = verify (both run, the
// scalar result is used, a difference counts in `scanbad`). Read once from the
// environment; tests set it with set_mode_for_test.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define NWII_SCAN_HAVE_NEON 1
#else
#define NWII_SCAN_HAVE_NEON 0
#endif

namespace nwii::runtime::scanneon {

struct MinMax {
    uint32_t lo{0xFFFFFFFFu};
    uint32_t hi{0};
    bool operator==(const MinMax&) const = default;
};

// Index layouts of drawprep::DrawDesc::index_type: 0 = u16 host order (little
// endian), 4 = u16 big endian, 1 = u32 host order, anything else = u32 big endian.
inline bool is_u16(uint32_t type) { return type == 0 || type == 4; }

// Today's loops (snap_plan.h before nxcapdiet), kept as the reference and the off path.
inline MinMax scalar(uint32_t type, const uint8_t* p, uint32_t n) {
    MinMax r;
    if (is_u16(type)) {
        uint16_t l16 = 0xFFFF, h16 = 0;
        if (type == 4) {
            for (uint32_t i = 0; i < n; ++i) {
                uint16_t v;
                std::memcpy(&v, p + 2 * i, 2);
                v = static_cast<uint16_t>(v << 8 | v >> 8);  // big-endian
                l16 = std::min(l16, v);
                h16 = std::max(h16, v);
            }
        } else {
            for (uint32_t i = 0; i < n; ++i) {
                uint16_t v;
                std::memcpy(&v, p + 2 * i, 2);  // little-endian (host)
                l16 = std::min(l16, v);
                h16 = std::max(h16, v);
            }
        }
        r.lo = l16;
        r.hi = h16;
    } else {
        const bool le = type == 1;
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t v;
            std::memcpy(&v, p + 4 * i, 4);
            if (!le) v = __builtin_bswap32(v);
            r.lo = std::min(r.lo, v);
            r.hi = std::max(r.hi, v);
        }
    }
    return r;
}

#if NWII_SCAN_HAVE_NEON
namespace detail {
template <bool kSwap>
inline MinMax neon_u16(const uint8_t* p, uint32_t n) {
    uint16x8_t mn0 = vdupq_n_u16(0xFFFF), mn1 = mn0, mn2 = mn0, mn3 = mn0;
    uint16x8_t mx0 = vdupq_n_u16(0), mx1 = mx0, mx2 = mx0, mx3 = mx0;
    const auto load = [](const uint8_t* q) {
        uint8x16_t b = vld1q_u8(q);  // no alignment needed
        if constexpr (kSwap) b = vrev16q_u8(b);
        return vreinterpretq_u16_u8(b);
    };
    uint32_t i = 0;
    for (; i + 32 <= n; i += 32) {
        const uint8_t* q = p + 2 * i;
        const uint16x8_t a = load(q), b = load(q + 16), c = load(q + 32), d = load(q + 48);
        mn0 = vminq_u16(mn0, a);
        mx0 = vmaxq_u16(mx0, a);
        mn1 = vminq_u16(mn1, b);
        mx1 = vmaxq_u16(mx1, b);
        mn2 = vminq_u16(mn2, c);
        mx2 = vmaxq_u16(mx2, c);
        mn3 = vminq_u16(mn3, d);
        mx3 = vmaxq_u16(mx3, d);
    }
    for (; i + 8 <= n; i += 8) {
        const uint16x8_t a = load(p + 2 * i);
        mn0 = vminq_u16(mn0, a);
        mx0 = vmaxq_u16(mx0, a);
    }
    mn0 = vminq_u16(vminq_u16(mn0, mn1), vminq_u16(mn2, mn3));
    mx0 = vmaxq_u16(vmaxq_u16(mx0, mx1), vmaxq_u16(mx2, mx3));
    uint16_t lo = vminvq_u16(mn0), hi = vmaxvq_u16(mx0);
    for (; i < n; ++i) {  // scalar tail (< 8 indices)
        uint16_t v;
        std::memcpy(&v, p + 2 * i, 2);
        if constexpr (kSwap) v = static_cast<uint16_t>(v << 8 | v >> 8);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    return {lo, hi};
}

template <bool kSwap>
inline MinMax neon_u32(const uint8_t* p, uint32_t n) {
    uint32x4_t mn0 = vdupq_n_u32(0xFFFFFFFFu), mn1 = mn0, mn2 = mn0, mn3 = mn0;
    uint32x4_t mx0 = vdupq_n_u32(0), mx1 = mx0, mx2 = mx0, mx3 = mx0;
    const auto load = [](const uint8_t* q) {
        uint8x16_t b = vld1q_u8(q);
        if constexpr (kSwap) b = vrev32q_u8(b);
        return vreinterpretq_u32_u8(b);
    };
    uint32_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const uint8_t* q = p + 4 * i;
        const uint32x4_t a = load(q), b = load(q + 16), c = load(q + 32), d = load(q + 48);
        mn0 = vminq_u32(mn0, a);
        mx0 = vmaxq_u32(mx0, a);
        mn1 = vminq_u32(mn1, b);
        mx1 = vmaxq_u32(mx1, b);
        mn2 = vminq_u32(mn2, c);
        mx2 = vmaxq_u32(mx2, c);
        mn3 = vminq_u32(mn3, d);
        mx3 = vmaxq_u32(mx3, d);
    }
    for (; i + 4 <= n; i += 4) {
        const uint32x4_t a = load(p + 4 * i);
        mn0 = vminq_u32(mn0, a);
        mx0 = vmaxq_u32(mx0, a);
    }
    mn0 = vminq_u32(vminq_u32(mn0, mn1), vminq_u32(mn2, mn3));
    mx0 = vmaxq_u32(vmaxq_u32(mx0, mx1), vmaxq_u32(mx2, mx3));
    uint32_t lo = vminvq_u32(mn0), hi = vmaxvq_u32(mx0);
    for (; i < n; ++i) {  // scalar tail (< 4 indices)
        uint32_t v;
        std::memcpy(&v, p + 4 * i, 4);
        if constexpr (kSwap) v = __builtin_bswap32(v);
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    return {lo, hi};
}
}  // namespace detail
#endif

inline constexpr bool kHaveNeon = NWII_SCAN_HAVE_NEON != 0;

// The NEON kernel (the scalar loop on hosts without NEON). n == 0 gives what the
// scalar loop gives ({0xFFFF, 0} for u16, {0xFFFFFFFF, 0} for u32).
inline MinMax neon(uint32_t type, const uint8_t* p, uint32_t n) {
#if NWII_SCAN_HAVE_NEON
    if (type == 4) return detail::neon_u16<true>(p, n);
    if (type == 0) return detail::neon_u16<false>(p, n);
    if (type == 1) return detail::neon_u32<false>(p, n);
    return detail::neon_u32<true>(p, n);
#else
    return scalar(type, p, n);
#endif
}

enum Mode : int { kOff = 0, kOn = 1, kVerify = 2 };

inline int parse_mode(const char* v) {
    if (v == nullptr) return kOff;
    if (v[0] == '1' && v[1] == '\0') return kOn;
    if (std::strcmp(v, "verify") == 0) return kVerify;
    return kOff;
}

inline std::atomic<int>& mode_slot() {
    static std::atomic<int> m{-1};
    return m;
}
inline int mode() {
    int m = mode_slot().load(std::memory_order_relaxed);
    if (m < 0) [[unlikely]] {
        m = parse_mode(std::getenv("NWIIU_NX_SCAN_NEON"));
        mode_slot().store(m, std::memory_order_relaxed);
    }
    return m;
}
inline void set_mode_for_test(int m) { mode_slot().store(m, std::memory_order_relaxed); }

// verify counters (cumulative): scans compared, and scans whose NEON result differed
struct Counters {
    std::atomic<uint64_t> checked{0};
    std::atomic<uint64_t> bad{0};
};
inline Counters& counters() {
    static Counters c;
    return c;
}

// Raw min / max under the active mode (the entry snap_plan.h uses).
inline MinMax minmax(uint32_t type, const uint8_t* p, uint32_t n) {
    const int m = mode();
    if (m == kOff) return scalar(type, p, n);
    if (m == kOn) return neon(type, p, n);
    const MinMax want = scalar(type, p, n);
    const MinMax got = neon(type, p, n);
    auto& c = counters();
    c.checked.fetch_add(1, std::memory_order_relaxed);
    if (!(got == want)) c.bad.fetch_add(1, std::memory_order_relaxed);
    return want;
}

// "nxscan:" line (every 300 swaps from the renderer while the word is on): the
// mode, and with verify the cumulative scans compared and mismatches (scanbad).
inline void report(unsigned long long swap) {
    const int m = mode();
    if (m == kOff) return;
    std::fprintf(stderr, "nxscan: swap=%llu mode=%s neon=%d checked=%llu scanbad=%llu\n", swap,
                 m == kVerify ? "verify" : "1", kHaveNeon ? 1 : 0,
                 static_cast<unsigned long long>(counters().checked.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(counters().bad.load(std::memory_order_relaxed)));
}

}  // namespace nwii::runtime::scanneon
