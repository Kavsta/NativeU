#pragma once

#include <cstdint>
#include <map>
#include <span>

namespace nwiiu::recomp {

// Extend only across consecutive profiled words, stopping on the first
// control transfer. The caller still emits every original entry point.
// Offsets are bytes relative to the executable segment.
inline uint32_t straight_line_count(std::span<const uint8_t> text,
                                    const std::map<uint32_t, uint32_t>& ranges,
                                    uint32_t offset, uint32_t initial) {
    constexpr uint32_t limit = 64; // RPL profile instruction limit
    uint32_t count = initial;
    while (count && count < limit) {
        const auto end = uint64_t{offset} + count * 4u;
        if (end > text.size() || end > UINT32_MAX) break;
        const auto* p = text.data() + end - 4;
        const uint32_t op = p[0] >> 2;
        const uint32_t xo = ((uint32_t{p[2]} << 8 | p[3]) >> 1) & 1023;
        if (op == 16 || op == 18 || (op == 19 && (xo == 16 || xo == 528))) break;
        const auto next = ranges.find(static_cast<uint32_t>(end));
        if (next == ranges.end() || !next->second || next->second > limit - count ||
            end + 4 * next->second > text.size()) break;
        count += next->second;
    }
    return count;
}

} // namespace nwiiu::recomp
