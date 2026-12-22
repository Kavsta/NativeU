// nxpic: NWIIU_NX_BC_FORMATS=<mask> (diagnostic, default all): which BCn formats the Switch SDL_GPU shim reports
// as supported (SDL_GPUTextureSupportsFormat). A format left out makes NWIIU_TEX_BC_NATIVE fall back to the CPU
// decode for it, so one run can bisect a BC picture fault by format. Bits: 1 BC1, 2 BC2, 4 BC3, 8 BC4, 16 BC5,
// 32 BC7 (hex 0x.. or decimal). Pure logic, host-tested by tests/nx_bc_mask_test.cpp.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace nwii::nx::bcmask {

enum : uint32_t { kBc1 = 1, kBc2 = 2, kBc3 = 4, kBc4 = 8, kBc5 = 16, kBc7 = 32, kAll = 63 };

inline uint32_t parse(const char* v) {
    if (v == nullptr || *v == '\0') return kAll;
    char* end = nullptr;
    const unsigned long m = std::strtoul(v, &end, 0);
    if (end == v || *end != '\0') return kAll;
    return static_cast<uint32_t>(m) & kAll;
}

// `bit` = the kBc* bit of a format (0 for non-BC formats, which are always allowed).
constexpr bool allowed(uint32_t mask, uint32_t bit) { return bit == 0 || (mask & bit) != 0; }

}  // namespace nwii::nx::bcmask
