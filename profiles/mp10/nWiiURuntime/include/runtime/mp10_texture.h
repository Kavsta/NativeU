#pragma once

#include "runtime/par_bands.h"

#include <algorithm>
#include <array>
#include <exception>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

namespace nwii::runtime {

inline bool mp10_texture_fast_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("NWIIU_MP10_TEXTURE_FAST");
        return value == nullptr || value[0] != '0';
    }();
    return enabled;
}

// Only split already validated, read-only images. Each job owns complete
// pixel rows (or four-row compression blocks). Never unwind through dispatch.
template<class Row>
void mp10_texture_rows(uint32_t rows, std::span<const uint8_t> source, Row row) {
    const size_t bands = source.size() >= 64 * 1024
        ? std::min<size_t>(4, rows / 64) : 1;
    if (bands < 2) {
        for (uint32_t y = 0; y < rows; ++y) row(y);
        return;
    }
    std::array<std::exception_ptr, 4> errors{};
    parallel_bands(rows, bands, [&](size_t start, size_t end) {
        try {
            for (size_t y = start; y < end; ++y) row(static_cast<uint32_t>(y));
        } catch (...) {
            // ceil(start * bands / rows) recovers the unique band number.
            errors[(start * bands + rows - 1) / rows] = std::current_exception();
        }
    });
    for (const auto& error : errors)
        if (error) std::rethrow_exception(error);
}

template <size_t Bytes>
const uint8_t* mp10_texture_block(std::span<const uint8_t> source,
                                  uint32_t offset) {
    if (uint64_t{offset} + Bytes > source.size()) {
        return nullptr;
    }
    return source.data() + offset;
}

// Copy only the visible texels, omitting GX2 pitch padding. Format 0x19
// swaps red and blue before the renderer applies the GX2 component map.
inline bool mp10_copy_linear_rgba8(std::span<const uint8_t> source,
                                  std::span<uint8_t> pixels, uint32_t width,
                                  uint32_t height, uint32_t pitch, bool bgra) {
    if (width == 0 || height == 0 || pitch < width ||
        uint64_t{height - 1} * pitch + width > source.size() / 4 ||
        uint64_t{width} * height > pixels.size() / 4) {
        return false;
    }
    const size_t row_size = static_cast<size_t>(width) * 4;
    if (!bgra && pitch == width) {
        std::memcpy(pixels.data(), source.data(), row_size * height);
        return true;
    }
    const size_t source_pitch = static_cast<size_t>(pitch) * 4;
    for (uint32_t y = 0; y < height; ++y) {
        const auto* in = source.data() + y * source_pitch;
        auto* out = pixels.data() + y * row_size;
        if (!bgra) {
            std::memcpy(out, in, row_size);
            continue;
        }
        for (size_t x = 0; x < row_size; x += 4) {
            out[x] = in[x + 2];
            out[x + 1] = in[x + 1];
            out[x + 2] = in[x];
            out[x + 3] = in[x + 3];
        }
    }
    return true;
}

} // namespace nwii::runtime
