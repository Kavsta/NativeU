#pragma once

#include <cstdint>

namespace nwii::runtime {

// GX2SetDefaultState changes render controls within the active context.
// Do not replace the context, buffers, viewport, counters or display lists.
template<class State>
inline void reset_gx2_render_controls(State& state) {
    constexpr uint32_t one = 0x3f800000;
    state.shader_mode = {true, {0}};
    state.polygon_offset = {true, {}};
    state.point_limits = {true, {one, one}};
    state.primitive_restart_index = 0xffffffffu;
    state.stream_out_enable = {true, {0}};
    state.tessellation = {true, {0, 0x84, 9}};
    state.tessellation_limits = {true, {one, one}};
    state.clip_half_z = false;
    state.depth_only_control = {};
    state.cull_only_control = {};
    state.stencil_mask_reg = {};
    state.cb_target_mask = 0xffffffffu;
    state.cb_color_control = 0x00cc0000u;
    // Source alpha and one minus source alpha for both channels.
    state.cb_blend0_control = 4u | (5u << 8) | (4u << 16) | (5u << 24) | (1u << 29);
    if constexpr (requires { state.cb_blend_words; state.cb_blend_set; }) {
        state.cb_blend_words.fill(state.cb_blend0_control);
        state.cb_blend_set = 0xff;
    }
}

} // namespace nwii::runtime
