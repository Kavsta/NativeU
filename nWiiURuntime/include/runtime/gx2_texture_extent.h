#pragma once

#include <cstdint>

namespace nwii::runtime {

// GX2 bounds both axes of a sampled image. Validate before multiplying
// the dimensions, allocating decoded channels or creating a host texture.
constexpr bool valid_gx2_texture_extent(uint32_t width, uint32_t height) {
    return width != 0 && height != 0 && width <= 8192 && height <= 8192;
}

} // namespace nwii::runtime
