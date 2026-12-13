#pragma once

#include "runtime/latte_tiling.h"
#include <cstdint>
#include <cstring>
#include <span>

namespace nwii::runtime::latte {

// Thin 32-bit microtiles are 256 contiguous bytes, including in a banked
// macro tile. Each row consists of two 16-byte runs (x2 is above y0).
// Accept only complete tiles in a bounded snapshot. The caller keeps the
// scalar path for clipped textures, other formats and live guest memory.
inline bool copy_tiled_rgba8(std::span<const uint8_t> src, std::span<uint8_t> dst,
                             uint32_t width, uint32_t height, uint32_t pitch,
                             uint32_t mode, uint32_t swizzle) {
    if ((mode != 2 && mode != 4) || !width || !height ||
        (width | height) % 8 || width > pitch ||
        pitch % (mode == 4 ? 32 : 8) || pitch > 16384 || height > 16384)
        return false;
    const size_t padded_rows = mode == 4 ? (height + 15u) & ~15u : height;
    if (src.size() < padded_rows * pitch * 4 ||
        dst.size() < size_t{width} * height * 4) return false;
    for (uint32_t y = 0; y < height; y += 8) {
        for (uint32_t x = 0; x < width; x += 8) {
            const auto* tile = src.data() + tiled_offset(x, y, pitch, mode, swizzle, 4);
            for (uint32_t row = 0; row < 8; ++row) {
                const auto* from = tile + micro_pixel_index(0, row, 4) * 4;
                auto* to = dst.data() + ((y + row) * width + x) * 4;
                std::memcpy(to, from, 16);
                std::memcpy(to + 16, from + 32, 16);
            }
        }
    }
    return true;
}

} // namespace nwii::runtime::latte
