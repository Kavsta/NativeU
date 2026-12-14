#pragma once

#include "runtime/gx2_format.h"
#include "runtime/gx2_texture_extent.h"
#include "runtime/latte_tiling.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace nwii::runtime {

// GX2 0x823: four little-endian IEEE words per texel. Keep the raw bits on
// the GPU path (lookup textures can encode negative and out-of-range data).
// The CPU renderer applies component selection later, after RGBA8 conversion.
template <typename Read>
inline void decode_gx2_rgba32f(uint32_t width, uint32_t height, uint32_t pitch,
                              uint32_t mode, uint32_t swizzle, uint32_t image,
                              uint32_t image_size, uint32_t component_map,
                              HostFormat output, std::vector<uint8_t>& pixels,
                              Read read) {
    if (!valid_gx2_texture_extent(width, height) || pitch < width ||
        uint64_t{pitch} * height * 16 > image_size ||
        uint64_t{image} + image_size > (uint64_t{1} << 32) ||
        (mode != 0 && mode != 1 && mode != 2 && mode != 4 && mode != 16) ||
        (mode == 2 && pitch % 8) || (mode == 4 && pitch % 32) ||
        (output != HostFormat::rgba32f && output != HostFormat::rgba8)) {
        throw std::invalid_argument("invalid GX2 RGBA32F surface");
    }
    const bool native = output == HostFormat::rgba32f;
    const size_t stride = native ? 16 : 4;
    pixels.resize(static_cast<size_t>(width) * height * stride);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const auto offset = latte::tiled_offset(x, y, pitch, mode, swizzle, 16);
            if (offset > image_size - 16)
                throw std::runtime_error("RGBA32F texel exceeds GX2 surface");
            auto* dst = pixels.data() + (static_cast<size_t>(y) * width + x) * stride;
            std::array<uint8_t, 16> raw;
            read(image + offset, std::span<uint8_t>(raw));
            if (!native) {
                texel_to_rgba8(HostFormat::rgba32f, raw.data(), dst);
            } else if (component_map == 0x00010203u) {
                std::memcpy(dst, raw.data(), 16);
            } else {
                for (unsigned i = 0; i < 4; ++i) {
                    const unsigned sel = (component_map >> (24 - i * 8)) & 255u;
                    if (sel < 4) {
                        std::memcpy(dst + i * 4, raw.data() + sel * 4, 4);
                    } else {
                        const float constant = sel == 5 ? 1.f : 0.f;
                        std::memcpy(dst + i * 4, &constant, 4);
                    }
                }
            }
        }
    }
}
} // namespace nwii::runtime
