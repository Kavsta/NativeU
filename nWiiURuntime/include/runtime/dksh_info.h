// Fields of a deko3d DKSH (devkitPro uam output) the host tool and the Switch runtime both need.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace nwii::runtime::dksh {

inline constexpr uint32_t kMagic = 0x48534B44u;            // "DKSH"
inline constexpr uint32_t kScratchDefault = 2048;          // dkQueueMakerDefaults: 4 * 0x200
inline constexpr uint32_t kScratchUnknownPack = 0x2000;    // pack without the meta entry (largest seen: 6656)
inline constexpr uint32_t kScratchMax = 0x10000;

struct Info {
    bool ok = false;
    uint32_t code_size = 0;
    uint32_t scratch = 0;  // program header word 5: per-warp scratch bytes the shader asks for
};

// `data` must cover at least the control section (header + program header).
inline Info parse(const uint8_t* data, size_t size) {
    Info out;
    uint32_t h[6];  // magic, header_sz, control_sz, code_sz, programs_off, num_programs
    if (size < sizeof h) return out;
    std::memcpy(h, data, sizeof h);
    if (h[0] != kMagic || h[5] == 0 || uint64_t(h[4]) + 24 > size) return out;
    out.code_size = h[3];
    std::memcpy(&out.scratch, data + h[4] + 20, 4);
    out.ok = true;
    return out;
}

// DkQueueMaker::perWarpScratchMemorySize for a shader set whose largest request is `pack_max` (0 = unknown).
inline uint32_t queue_scratch_bytes(uint32_t pack_max) {
    if (pack_max == 0) return kScratchUnknownPack;
    if (pack_max >= kScratchMax) return kScratchMax;
    const uint32_t v = (pack_max + 0x1FFu) & ~0x1FFu;
    return v < kScratchDefault ? kScratchDefault : v;
}

}  // namespace nwii::runtime::dksh
