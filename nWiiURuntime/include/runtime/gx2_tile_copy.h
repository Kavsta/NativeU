#pragma once

#include <cstdint>
#include <cstring>
#include <span>

namespace nwii::runtime::latte {

// Source and destination are separate staged images. A full 32-bit thin
// macro tile contains eight 256-byte microtiles. For identical pitches the
// only difference in tiled_offset is the XOR of the bank and pipe bits.
// Require full coverage so row padding and trailing storage stay untouched.
inline bool copy_full_tiles32(std::span<const uint8_t> src, std::span<uint8_t> dst,
                              uint32_t width, uint32_t height, uint32_t src_pitch,
                              uint32_t dst_pitch, uint32_t src_swizzle,
                              uint32_t dst_swizzle) {
    if (!width || !height || width % 32 || height % 16 ||
        src_pitch != width || dst_pitch != width ||
        uint64_t(width) * height > UINT32_MAX / 4) return false;
    const uint32_t bytes = width * height * 4;
    if (bytes > src.size() || bytes > dst.size()) return false;
    const uint32_t delta = (src_swizzle ^ dst_swizzle) & 0x700;
    if (!delta) {
        std::memcpy(dst.data(), src.data(), bytes);
    } else {
        for (uint32_t off = 0; off < bytes; off += 256)
            std::memcpy(dst.data() + off, src.data() + (off ^ delta), 256);
    }
    return true;
}

} // namespace nwii::runtime::latte
