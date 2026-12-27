#pragma once
// nxcpuclk NWIIU_NX_CPU_TEST_MHZ=<n> (test only, default off; USER 12-24): hold the CPU at n MHz for the whole run to
// see what a faster clock does (1.3 GHz; 1785 is too much to keep on). Never in a play env.
// Snapped to an Erista step, set through clkrst (HOS >= 8) or pcv, re-asserted every 2 s; the start and every
// census beat log the read-back clock. Wins over NWIIU_NX_CPU_MHZ; a load boost may only raise it. Stock at exit.
#include <cstdint>
#include <cstdlib>

namespace nwii::nx::cputest {

constexpr uint32_t kStepsMhz[] = {1020, 1224, 1326, 1428, 1581, 1785};  // 1785 = the maximum, no overclock

// "1326" -> 1326; "" / null / "0" / junk -> 0 (off); else the nearest step (tie: lower), clamped to 1020..1785.
inline uint32_t parse_mhz(const char* v) {
    if (v == nullptr || v[0] < '0' || v[0] > '9') return 0;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || (*end != '\0' && *end != '\n' && *end != ' ')) return 0;
    if (n == 0) return 0;
    uint32_t best = kStepsMhz[0];
    for (uint32_t s : kStepsMhz) {
        const unsigned long d = n > s ? n - s : s - n, bd = n > best ? n - best : best - n;
        if (d < bd) best = s;
    }
    return best;
}
inline uint32_t to_hz(uint32_t mhz) { return mhz * 1000000u; }

// Re-assert? Yes when the clock differs, except that a running boost may hold it higher.
inline bool needs_set(uint32_t now_hz, uint32_t want_hz, bool boosting) {
    return now_hz != want_hz && !(boosting && now_hz > want_hz);
}
// The rate NWIIU_NX_CPU_MHZ may still apply: none while the test word is on.
inline uint32_t plain_word_mhz_hz(uint32_t test_mhz, uint32_t plain_hz) { return test_mhz != 0 ? 0 : plain_hz; }

}  // namespace nwii::nx::cputest
