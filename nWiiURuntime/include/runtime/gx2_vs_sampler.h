// macyoshi-sponge NWIIU_VS_SAMPLER=1: GX2SetVertexSampler binds the guest's
// sampler words for vertex-stage texture fetches. Without it the call is a
// no-op and every vertex texture is read through the renderer's default
// sampler (LINEAR + REPEAT). A game that reads a small lookup texture in the
// vertex shader at quarter-texel UVs with a POINT/CLAMP sampler (Yoshi 1-3
// sponge: an 8x8 cell mask) then blends neighbouring cells, and the vertices
// it collapses tear trapezoid holes into the mesh.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace nwii::runtime {

inline std::atomic<int>& vs_sampler_override() {
    static std::atomic<int> value{-1};
    return value;
}
inline void vs_sampler_set_for_test(int value) { vs_sampler_override().store(value); }
inline bool vs_sampler_enabled() {
    const int o = vs_sampler_override().load();
    if (o >= 0) return o != 0;
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_VS_SAMPLER");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    return on;
}

// One sampler per vertex texture slot of the shader, in binding order. A slot
// without a bound GX2SetVertexSampler gets nullptr (= the default sampler).
// `pick(slot, address)` decodes the guest words at `address`.
template <class Sampler, class Pick>
void vs_samplers_for(std::span<const uint32_t> slots, std::span<const uint32_t> addresses,
                     std::vector<Sampler*>& out, Pick&& pick) {
    out.clear();
    out.reserve(slots.size());
    for (const uint32_t slot : slots)
        out.push_back(slot < addresses.size() && addresses[slot] != 0 ? pick(slot, addresses[slot])
                                                                       : nullptr);
}

}  // namespace nwii::runtime
