#pragma once
// nxdrawfast (2026-12-26) NWIIU_NX_STATE_REUSE=1 (default off): register-generation reuse in the Switch SDL_GPU shim.
// A pipeline bind records each deko3d state block it would emit (shaders, rasterizer, colour, colour write, blend,
// depth-stencil, vertex attribute / buffer layouts, depth bias, stencil masks); a block byte-equal to the one already
// bound in this render pass is not emitted again. Pipelines that differ only in their shaders (or only in one block)
// then cost one or two state commands instead of ten. The shadow is reset at every pass begin (the pass begin binds
// its own colour-write / depth-stencil state for clears) and at every compute pass; any other writer of a block calls
// forget(). Pure (host-testable).
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::stateshadow {

enum Slot : uint8_t { kShaders, kRaster, kColor, kColorWrite, kBlend, kDepthStencil, kVtxAttrib, kVtxBuffer, kDepthBias,
                      kStencil, kSlots };
inline constexpr const char* kSlotNames[kSlots] = {"shaders", "raster", "color", "cwrite", "blend",
                                                   "ds",      "vattr",  "vbuf",  "bias",   "stencil"};

inline bool parse(const char* v) { return v != nullptr && v[0] == '1'; }

class Shadow {
public:
    // true = the block differs from the bound one (the caller emits it; it is now the bound one);
    // false = byte-equal to the bound one (the caller skips it).
    bool update(Slot s, const void* p, size_t n) {
        auto& v = v_[s];
        if (valid_[s] && v.size() == n && (n == 0 || std::memcmp(v.data(), p, n) == 0)) {
            ++skips[s];
            return false;
        }
        v.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
        valid_[s] = true;
        ++binds[s];
        return true;
    }
    void forget(Slot s) { valid_[s] = false; }
    void reset() { valid_.fill(false); }
    bool valid(Slot s) const { return valid_[s]; }
    uint64_t total_skips() const {
        uint64_t t = 0;
        for (auto x : skips) t += x;
        return t;
    }
    uint64_t total_binds() const {
        uint64_t t = 0;
        for (auto x : binds) t += x;
        return t;
    }
    std::array<uint64_t, kSlots> skips{}, binds{};

private:
    std::array<std::vector<uint8_t>, kSlots> v_{};
    std::array<bool, kSlots> valid_{};
};

}  // namespace nwii::nx::stateshadow
