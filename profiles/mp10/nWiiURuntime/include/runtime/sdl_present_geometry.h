#pragma once

#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <cstdint>

namespace nwii::runtime::present_geometry {

inline SDL_FRect fit(int output_width, int output_height,
                     uint32_t picture_width, uint32_t picture_height) {
    if (output_width <= 0 || output_height <= 0 || picture_width == 0 || picture_height == 0) {
        return {};
    }
    const float scale = std::min(static_cast<float>(output_width) / picture_width,
                                 static_cast<float>(output_height) / picture_height);
    const float width = picture_width * scale;
    const float height = picture_height * scale;
    return {(output_width - width) / 2.0f, (output_height - height) / 2.0f, width, height};
}

inline SDL_FRect tv(int output_width, int output_height) {
    return fit(output_width, output_height, 16, 9);
}

} // namespace nwii::runtime::present_geometry
