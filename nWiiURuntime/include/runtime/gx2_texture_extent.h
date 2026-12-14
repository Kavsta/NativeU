#pragma once

#include <cstdint>

namespace nwii::runtime {

// GX2 bounds both axes of a sampled image. Validate before multiplying
// the dimensions, allocating decoded channels or creating a host texture.
constexpr bool valid_gx2_texture_extent(uint32_t width, uint32_t height) {
    return width != 0 && height != 0 && width <= 8192 && height <= 8192;
}

// Host-scaled dimensions. SDL transfer sizes and per-layer offsets are Uint32.
constexpr bool valid_layered_upload(uint32_t w, uint32_t h, uint32_t layers,
                                    uint32_t bytes_per_texel, bool volume) {
    const uint32_t max_axis = volume ? 2048u : 16384u;
    return w && h && w <= max_axis && h <= max_axis && layers && layers <= 2048u &&
           bytes_per_texel && bytes_per_texel <= 16u &&
           uint64_t(w) * h * layers * bytes_per_texel <= UINT32_MAX;
}

} // namespace nwii::runtime
