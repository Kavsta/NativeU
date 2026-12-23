#pragma once
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace nwii::nx::trial {
// Bounded on-device comparison. Only changes newly acquired command buffers.
// C B C U and its reverse give both candidates equal local control windows.
struct Plan {
    uint32_t start{}, length{};
    static Plan parse(const char* s) {
        if (!s || *s < '0' || *s > '9') return {};
        char* end{};
        auto first = std::strtoul(s, &end, 10);
        if (*end != ':' || end[1] < '0' || end[1] > '9') return {};
        auto len = std::strtoul(end + 1, &end, 10);
        if (*end || len < 10 || len > 100000 || first > std::numeric_limits<uint32_t>::max() - len * 8)
            return {};
        return {uint32_t(first), uint32_t(len)};
    }
    char at(uint64_t completed) const {
        if (!length || completed < start) return '-';
        auto i = (completed - start) / length;
        return i < 8 ? "CBCUUCBC"[i] : '-';
    }
};
inline const Plan& plan() {
    static const Plan p = Plan::parse(std::getenv("NWIIU_NX_DRAW_AB"));
    return p;
}
inline std::atomic<uint64_t> ordinal{0};
} // namespace nwii::nx::trial
