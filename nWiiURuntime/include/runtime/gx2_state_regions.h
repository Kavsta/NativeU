// nxrbr0: every Gx2State member is in exactly one region (gx2_state_regions_test fails on a new member until it
// is listed).
//   P = the uniform registers (rewritten per draw);
//   V = counters and logs that change without changing what later draws bind;
//   W = the bind state.
// state_key hashes W member by member, so struct padding never enters. The overloads take each struct apart with
// structured bindings: a new field there fails to compile until it is hashed.
#pragma once
#include "runtime/gx2_runtime.h"
#include "runtime/rbr_profile.h"
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include "runtime/third_party/xxhash.h"

#include <cstring>
#include <type_traits>
#include <vector>

#define NWII_GX2_STATE_W(X)                                                                                          \
    X(initialized) X(main_core_id) X(command_buffer_base) X(command_buffer_size) X(app_io_stack_base)                \
    X(app_io_stack_size) X(argc) X(argv) X(profile_mode) X(toss_stage) X(events_initialized)                         \
    X(flip_callback_installed) X(command_buffer_pool_initialized) X(default_state_initialized) X(depth_stencil)      \
    X(stencil_mask) X(polygon_control) X(shader_mode) X(vertex_uniform_blocks) X(pixel_uniform_blocks)               \
    X(color_control) X(blend_controls) X(color_buffers) X(depth_buffer_address) X(primitive_restart_index)           \
    X(stream_out_enable) X(tessellation) X(tessellation_limits) X(depth_only_control) X(cull_only_control)           \
    X(polygon_offset) X(point_limits) X(stencil_mask_reg) X(stream_out_buffer) X(stream_out_context)                 \
    X(stream_out_save) X(last_color_clear) X(last_depth_stencil_clear) X(blend_constant) X(alpha_test)               \
    X(clip_half_z) X(cb_blend0_control) X(cb_blend_words) X(cb_blend_set) X(cb_color_control) X(cb_target_mask)      \
    X(target_channel_masks) X(alpha_to_mask) X(context_setup) X(viewport) X(scissor) X(context_state_address)        \
    X(tv_scan_buffer) X(drc_scan_buffer) X(tv_enabled) X(drc_enabled) X(last_scan_copy) X(tv_scale) X(drc_scale)     \
    X(default_allocator) X(special_state) X(special_flags) X(swap_interval) X(vertex_shader_address)                 \
    X(pixel_shader_address) X(fetch_shader_address) X(compute_shader_address) X(drc_gamma) X(tv_gamma) X(aa_mode)    \
    X(misc_params) X(gx2r_allocator) X(vertex_bindings) X(pixel_bindings) X(vertex_texture_addresses)                \
    X(pixel_texture_addresses) X(attribute_buffers) X(pixel_sampler_addresses)                \
    X(vertex_sampler_addresses) X(geometry_shader_address) X(geometry_pm4) X(geometry_uniform_blocks)
// last_draw is W too; it is hashed apart (Gx2StateKey::draw).
#define NWII_GX2_STATE_W_DRAW(X) X(last_draw)
#define NWII_GX2_STATE_P(X) X(uniforms)
#define NWII_GX2_STATE_V(X)                                                                                          \
    X(flush_count) X(color_clear_count) X(depth_stencil_clear_count) X(scan_copy_count) X(vsync_wait_count)          \
    X(swap_count) X(flip_count) X(last_flip) X(last_vsync) X(draw_count) X(last_invalidate) X(invalidate_seq)        \
    X(invalidate_ring) X(display_lists) X(stream_out)

namespace nwii::runtime::stateregions {

struct Bytes {
    std::vector<uint8_t>& out;
    void raw(const void* p, size_t n) {
        const size_t at = out.size();
        out.resize(at + n);
        std::memcpy(out.data() + at, p, n);
    }
};
template <class T>
    requires std::is_arithmetic_v<T> || std::is_enum_v<T>
void put(Bytes& b, const T& v) { b.raw(&v, sizeof v); }
template <class T, size_t N>
void put(Bytes& b, const std::array<T, N>& v) {
    if constexpr (std::is_arithmetic_v<T>) b.raw(v.data(), sizeof(T) * N);
    else for (const T& e : v) put(b, e);
}
template <size_t N>
void put(Bytes& b, const Gx2ScalarState<N>& v) {
    const auto& [valid, args] = v;
    put(b, valid);
    put(b, args);
}
inline void put(Bytes& b, const Gx2UniformBlockState& v) {
    const auto& [valid, address, size] = v;
    put(b, valid), put(b, address), put(b, size);
}
inline void put(Bytes& b, const Gx2AttribBufferState& v) {
    const auto& [valid, address, size, stride] = v;
    put(b, valid), put(b, address), put(b, size), put(b, stride);
}
inline void put(Bytes& b, const Gx2ScanBufferState& v) {
    const auto& [valid, address, size, mode, format, buffering, width, height, pitch] = v;
    put(b, valid), put(b, address), put(b, size), put(b, mode), put(b, format);
    put(b, buffering), put(b, width), put(b, height), put(b, pitch);
}
inline void put(Bytes& b, const Gx2DrawState& v) {
    const auto& [valid, indexed, mode, count, index_type, indices, offset, instances, base_instance] = v;
    put(b, valid), put(b, indexed), put(b, mode), put(b, count), put(b, index_type);
    put(b, indices), put(b, offset), put(b, instances), put(b, base_instance);
}
inline void put(Bytes& b, const Gx2TextureBindings& v) {
    const auto* table = v.table();
    if (table == nullptr) return put(b, uint8_t{0});
    put(b, uint8_t{1});
    for (uint8_t slot = 0; slot < table->size(); ++slot) {
        const auto& d = (*table)[slot];
        if (d.size == 0) continue;
        put(b, slot), put(b, d.address), put(b, d.size);
        b.raw(d.bytes.data(), std::min<size_t>(d.size, d.bytes.size()));
    }
    put(b, uint8_t{0xFF});
}

// nxhit0: one hash per W member (last_draw last), for the profile's "which member moved" line.
#define NWII_NAME(name) #name,
inline constexpr const char* w_names[] = {NWII_GX2_STATE_W(NWII_NAME) NWII_GX2_STATE_W_DRAW(NWII_NAME)};
#undef NWII_NAME
inline void field_hashes(const Gx2State& s, std::vector<uint8_t>& scratch, std::vector<uint64_t>& out) {
    out.clear();
    Bytes b{scratch};
#define NWII_FIELD(name)                                                                                             \
    scratch.clear();                                                                                                 \
    put(b, s.name);                                                                                                  \
    out.push_back(XXH3_64bits(scratch.data(), scratch.size()));
    NWII_GX2_STATE_W(NWII_FIELD)
    NWII_GX2_STATE_W_DRAW(NWII_FIELD)
#undef NWII_FIELD
}

// `scratch` is reused between calls (~5 KB).
inline Gx2StateKey state_key(const Gx2State& s, std::vector<uint8_t>& scratch) {
    scratch.clear();
    Bytes b{scratch};
#define NWII_PUT(name) put(b, s.name);
    NWII_GX2_STATE_W(NWII_PUT)
    const auto bind = XXH3_128bits(scratch.data(), scratch.size());
    scratch.clear();
    NWII_GX2_STATE_W_DRAW(NWII_PUT)
#undef NWII_PUT
    return {bind.low64, bind.high64, XXH3_64bits(scratch.data(), scratch.size())};
}
}
