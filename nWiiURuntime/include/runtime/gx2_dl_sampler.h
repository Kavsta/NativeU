#pragma once

// wwhd5 NWIIU_DL_SAMPLER_VALUE=1 (default off): a GX2SetPixelSampler recorded
// into a display list keeps the 3 sampler words it was recorded with (a
// by-value copy of the GX2Sampler, like the texture / colour buffer setters
// and NWIIU_DL_DEPTH_VIEW's depth buffer). On hardware the recorded PM4
// carries SQ_TEX_SAMPLER_WORD0-2 written at call time (Cemu: GX2SetPixelSampler
// emits the register words into the command buffer), so a replay never
// re-reads the struct. Replaying through the live pointer reads whatever the
// game has stored there since: Wind Waker HD's half-resolution sky / cloud
// composite (a display-list draw) sampled with words that were heap pointers
// (3B7E1BD0, 3B7E1CD0, 0) where Cemu has 02441292 (clamp, bilinear).

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {

inline constexpr uint32_t kGx2SamplerSize = 0x0C;

inline std::atomic<int>& dl_sampler_value_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void dl_sampler_value_set_for_test(int value) { dl_sampler_value_override().store(value); }
inline bool dl_sampler_value_enabled() {
    const int o = dl_sampler_value_override().load();
    if (o >= 0) return o != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_DL_SAMPLER_VALUE");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}
// Display-list payload bytes for a recorded GX2 command (0 = the live pointer
// is replayed, the old behaviour). Only the pixel sampler setter: the vertex
// and geometry sampler setters are no-ops in this runtime.
inline uint32_t dl_sampler_payload_bytes(bool on, std::string_view name) {
    return on && name == "GX2SetPixelSampler" ? kGx2SamplerSize : 0u;
}

} // namespace nwii::runtime
