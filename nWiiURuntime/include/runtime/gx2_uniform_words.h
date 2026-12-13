#pragma once

#include "runtime/memory.h"

#include <cstdint>
#include <cstring>

namespace nwii::runtime {

// Each component is a big-endian word. Keep its bits intact even for NaNs.
// Fixed trip counts let the compiler vectorize common vector and matrix writes.
inline void copy_uniform_words(uint32_t* out, const uint8_t* src, uint32_t count) {
    const auto copy = [=](uint32_t n) {
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t raw;
            std::memcpy(&raw, src + 4 * i, sizeof(raw));
            out[i] = NWII_BSWAP32(raw);
        }
    };
    switch (count) {
    case 4: return copy(4);
    case 12: return copy(12);
    case 16: return copy(16);
    default: return copy(count);
    }
}

} // namespace nwii::runtime
