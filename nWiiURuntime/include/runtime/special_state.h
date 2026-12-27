#pragma once

// yoshicolour 2026-12-21: GX2SetSpecialState (NWIIU_SPECIAL_STATE=1).
//
// Some games clear and copy surfaces with their own statically linked helper
// instead of GX2ClearBuffers / GX2CopySurface. The helper turns a GX2 "special
// state" on, binds the surface, draws one rect and turns the state off again:
//   0 = clear, 1 = HiZ clear, 2 = copy, 8 = clear COLOUR as depth.
// State 8 binds the colour surface's memory as BOTH a colour buffer and the
// depth buffer and draws a rect whose pixel uniform register 0 holds the clear
// value (Cemu: LatteDraw_handleSpecialState8_clearAsDepth). Run as an ordinary
// draw, the rect only writes a separate host depth texture and the colour
// target keeps its old contents, so a post chain that relies on the clear
// blurs stale content into the frame (a pale veil).
//
// With the word on the renderer treats a state-8 draw as a full-surface clear
// of every host colour target at the bound depth image (no raster, no host
// depth texture), drops the self-aliased depth attachment of later draws, and
// keys PREP-DRAW reuse by the flags. States 0/1/2: census only.
// NWIIU_SPECIAL_WINDOW=1 (needs the word above): state-0 window-space rects, below.
// Word off (default) = legacy behaviour bit for bit. Pure logic, unit-tested in
// tests/special_state_test.cpp.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace nwii::runtime::specialstate {

inline constexpr unsigned kStates = 9;           // GX2_SPECIAL_STATE 0..8
inline constexpr unsigned kClear = 0, kHizClear = 1, kCopy = 2, kClearAsDepth = 8;

// Flag word after GX2SetSpecialState(id, enable). Unknown ids leave it as is.
inline uint16_t apply(uint16_t flags, uint32_t id, uint32_t enable) {
    if (id >= kStates) return flags;
    const uint16_t bit = static_cast<uint16_t>(1u << id);
    return enable != 0 ? static_cast<uint16_t>(flags | bit) : static_cast<uint16_t>(flags & ~bit);
}
inline bool on(uint16_t flags, unsigned id) { return id < kStates && ((flags >> id) & 1u) != 0; }

enum class DrawAction : uint8_t { normal, clear_as_depth };

inline DrawAction draw_action(bool word, uint16_t flags) {
    return word && on(flags, kClearAsDepth) ? DrawAction::clear_as_depth : DrawAction::normal;
}

// Clear value: pixel uniform register 0 (4 floats as bits). An empty bank
// (the helper set nothing) clears to 0.
inline std::array<float, 4> clear_value(const uint32_t* pixel_bank, bool valid) {
    std::array<float, 4> v{};
    if (!valid || pixel_bank == nullptr) return v;
    for (unsigned i = 0; i < 4; ++i) std::memcpy(&v[i], &pixel_bank[i], sizeof(float));
    return v;
}

// One host colour target as the planner sees it (image = guest base, slice =
// colour array/cube slice + 1, 0 = whole surface).
struct TargetRef {
    uint32_t image{};
    uint32_t width{}, height{};
    uint32_t slice{};
};

// Indices of the targets a state-8 draw clears: every whole-surface colour
// target whose guest base equals the bound depth image.
inline std::vector<size_t> clear_targets(uint32_t depth_image, const std::vector<TargetRef>& targets) {
    std::vector<size_t> out;
    if (depth_image == 0) return out;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (targets[i].image == depth_image && targets[i].slice == 0) out.push_back(i);
    }
    return out;
}

// No host target at the depth base yet: create one from the bound colour
// buffer when it is the helper's alias (same image, whole surface, sized), as
// the legacy draw would have, so the clear is not lost.
inline bool create_from_bound(uint32_t depth_image, uint32_t bound_image, uint32_t bound_slice,
                              uint32_t width, uint32_t height) {
    return depth_image != 0 && bound_image == depth_image && bound_slice == 0 && width != 0 &&
           height != 0;
}

// True when the bound depth image is also one of the bound colour images
// (the helper leaves its alias bound): the attachment is dropped (word on).
inline bool depth_aliases_color(bool word, uint32_t depth_image, const uint32_t* color_images,
                                size_t count) {
    if (!word || depth_image == 0) return false;
    for (size_t i = 0; i < count; ++i) {
        if (color_images[i] == depth_image) return true;
    }
    return false;
}

// PREP-DRAW key word: only with the word on (word off keeps the legacy key).
inline bool prep_key_word(bool word, uint16_t flags, uint64_t& out) {
    if (!word) return false;
    out = 0x5E5E'0000'0000ull ^ flags;
    return true;
}

// seamfable 2026-12-22: state 0 window-space rects (NWIIU_SPECIAL_WINDOW=1).
//
// GX2SetSpecialState(0, on) writes PA_CL_VTE_CNTL = 0x300 (no viewport scale /
// offset: the vertex shader's position is taken as WINDOW coordinates, pixels
// from the top-left, z as depth) and PA_CL_CLIP_CNTL = clip off + DX clip
// space (Cemu: GX2_State.cpp _setSpecialState0; its vertex shaders then end in
// pos.xy * 2/size - 1). The statically linked clear helper draws one rect list
// (3 corners; the 4th is derived) whose vertex shader has no attributes and
// returns VS uniform register [vertex id]. Run as an ordinary clip-space draw
// the pixel rect (0,0)-(w,h) is clipped to clip [0,1]^2: only the top-right
// quarter of the target is cleared and the other three keep stale content.
//
// window_rect_draw: the draw shape this path handles (everything else stays
// legacy). window_rect_to_clip: rewrites registers 0..3 (16 words, float bits)
// to the clip-space corners of the same rect for a full-target viewport, as a
// perimeter quad for the renderer's (0,1,2)(0,2,3) rect expansion, keeping
// the winding the legacy draw had on screen (so face culling is unchanged),
// z as is (the caller selects half-Z), w = 1. Returns false and leaves the
// words when the three corners are not an axis-aligned pixel rect.
inline bool window_rect_draw(bool word, uint16_t flags, uint32_t mode, uint32_t count, bool indexed,
                             uint32_t first_vertex, size_t vertex_inputs, size_t vertex_samplers) {
    return word && on(flags, kClear) && !on(flags, kClearAsDepth) && mode == 0x11 && count == 4 &&
           !indexed && first_vertex == 0 && vertex_inputs == 0 && vertex_samplers == 0;
}

inline bool window_rect_to_clip(uint32_t* c, size_t words, float target_w, float target_h) {
    if (c == nullptr || words < 16 || !(target_w > 0.0f) || !(target_h > 0.0f)) return false;
    float p[3][4];
    std::memcpy(p, c, sizeof p);
    for (const auto& v : p) {
        for (unsigned i = 0; i < 3; ++i) {
            if (!(v[i] >= -65536.0f && v[i] <= 65536.0f)) return false;  // also rejects NaN
        }
    }
    const float x0 = std::min({p[0][0], p[1][0], p[2][0]}), x1 = std::max({p[0][0], p[1][0], p[2][0]});
    const float y0 = std::min({p[0][1], p[1][1], p[2][1]}), y1 = std::max({p[0][1], p[1][1], p[2][1]});
    if (!(x1 > x0) || !(y1 > y0)) return false;
    for (const auto& v : p) {  // each vertex on a corner of the box
        if ((v[0] != x0 && v[0] != x1) || (v[1] != y0 && v[1] != y1)) return false;
    }
    const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
    if (area == 0.0f) return false;  // two vertices on one corner
    const float l = x0 * 2.0f / target_w - 1.0f, r = x1 * 2.0f / target_w - 1.0f;
    const float t = 1.0f - y0 * 2.0f / target_h, b = 1.0f - y1 * 2.0f / target_h;
    const float z = p[0][2];
    const float ccw[4][4] = {{l, b, z, 1.0f}, {r, b, z, 1.0f}, {r, t, z, 1.0f}, {l, t, z, 1.0f}};
    const float cw[4][4] = {{l, b, z, 1.0f}, {l, t, z, 1.0f}, {r, t, z, 1.0f}, {r, b, z, 1.0f}};
    std::memcpy(c, area > 0.0f ? ccw : cw, sizeof ccw);
    return true;
}

// Draws issued while each state was on; one line per id per window.
struct Census {
    std::array<uint64_t, kStates> draws{};
    uint64_t window_start{};
    void add(uint16_t flags) {
        for (unsigned id = 0; id < kStates; ++id) draws[id] += on(flags, id) ? 1u : 0u;
    }
    // Lines due at `swap` (every `window` swaps); resets the counts.
    std::vector<std::string> lines(uint64_t swap, uint64_t window = 600) {
        std::vector<std::string> out;
        if (swap < window_start + window) return out;
        for (unsigned id = 0; id < kStates; ++id) {
            if (draws[id] == 0) continue;
            char line[96];
            std::snprintf(line, sizeof line, "SPECIAL-STATE census swap=%llu id=%u draws=%llu",
                          static_cast<unsigned long long>(swap), id,
                          static_cast<unsigned long long>(draws[id]));
            out.emplace_back(line);
        }
        draws.fill(0);
        window_start = swap;
        return out;
    }
};

}  // namespace nwii::runtime::specialstate
