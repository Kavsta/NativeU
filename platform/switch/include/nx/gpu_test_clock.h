#pragma once
// best7x NWIIU_NX_GPU_TEST_MHZ=<n> (test only, default off; USER 12-23): hold the GPU at n MHz for the whole run to see
// whether the GPU limits fps (768 = the docked clock, run in handheld; no dock / sys-clk at hand). Never in a play env.
// Set through clkrst (HOS >= 8) or pcv, re-asserted every 2 s (apm profile changes reset it). Boot log + overlay
// show "GPU TEST <n> MHz".
#include <cstdint>
#include <cstdlib>

namespace nwii::nx::gputest {

constexpr uint32_t kMaxMhz = 768;  // docked GPU clock; no overclock
constexpr uint32_t kMinMhz = 76;   // lowest stock GPU step

// "768" -> 768; "" / null / "0" / junk -> 0 (off); above 768 -> 768; below 76 -> 76.
inline uint32_t parse_mhz(const char* v) {
    if (v == nullptr || v[0] < '0' || v[0] > '9') return 0;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || (*end != '\0' && *end != '\n' && *end != ' ')) return 0;
    if (n == 0) return 0;
    if (n > kMaxMhz) return kMaxMhz;
    if (n < kMinMhz) return kMinMhz;
    return static_cast<uint32_t>(n);
}
inline uint32_t to_hz(uint32_t mhz) { return mhz * 1000000u; }

}  // namespace nwii::nx::gputest
