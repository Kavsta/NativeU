#pragma once

#include "runtime/state_archive.h"

// tphdgfx NWIIU_CONTEXT_REGS=1 (default off): GX2 context-state register
// shadowing for the render state the runtime mirrors (Cemu GX2_ContextState:
// GX2SetupContextStateEx makes a context current and applies the default
// state into it; while a context is current every register write lands in its
// shadow area; GX2SetContextState(ctx) reloads ctx's shadowed registers and
// makes it current; GX2SetContextState(NULL) stops shadowing). Before, only
// the context address was recorded, so a library that switches to its own
// context, changes CB_TARGET_MASK / blend / depth state and switches back left
// those values behind for the main context (Twilight Princess HD's
// post-processing: the edge-AA pass then wrote scene alpha, the bloom chain
// kept the main context's RGB-only mask -> dark slabs over the sky).
//
// Shadowed here: the colour / depth / raster state the renderer reads
// (CB_COLOR_CONTROL, CB_TARGET_MASK, CB_BLENDn_CONTROL and their GX2 call
// mirrors, DB depth / stencil, PA polygon control / offset, alpha test /
// alpha-to-mask, blend constant, viewport, scissor) and graphics shaders.
// Context switches can select a preconfigured shader pass without issuing
// another GX2Set*Shader. Resource descriptors remain separate.
// Default state additionally resets the Latte mirrors GX2SetDefaultState
// writes (CB_TARGET_MASK all 0xF, CB_COLOR_CONTROL copy / no blend; it sets no
// blend control).

// Included by runtime/gx2_runtime.h right after the Gx2State definition (it
// needs Gx2State and Gx2ScalarState); include gx2_runtime.h, not this file.
#include <array>
#include <cstdint>
#include <map>

namespace nwii::runtime::gx2ctx {

inline bool enabled_from(const char* v) {
    return v != nullptr && v[0] != '\0' && v[0] != '0';
}
// NWIIU_CONTEXT_REGS=2 also shadows the render-target bindings (CB_COLORn /
// DB_DEPTH registers are context registers on Latte, so GX2SetContextState
// restores them: Yoshi's Woolly World clears each MRT slot through slot 0 in
// the NULL context and relies on the switch back to restore slot 0).
inline bool targets_from(const char* v) {
    return v != nullptr && v[0] == '2';
}

struct Regs {
    Gx2ScalarState<13> depth_stencil;
    Gx2ScalarState<6> stencil_mask;
    Gx2ScalarState<9> polygon_control;
    Gx2ScalarState<4> color_control;
    std::array<Gx2ScalarState<8>, 8> blend_controls;
    Gx2ScalarState<8> polygon_offset;
    Gx2ScalarState<8> stencil_mask_reg;
    Gx2ScalarState<4> blend_constant;
    Gx2ScalarState<3> alpha_test;
    uint32_t cb_blend0_control{};
    std::array<uint32_t, 8> cb_blend_words{};
    uint8_t cb_blend_set{};
    uint32_t cb_color_control{};
    uint32_t cb_target_mask{};
    Gx2ScalarState<8> target_channel_masks;
    Gx2ScalarState<2> alpha_to_mask;
    Gx2ScalarState<6> viewport;
    Gx2ScalarState<4> scissor;
    uint32_t vertex_shader{};
    uint32_t pixel_shader{};
    uint32_t fetch_shader{};
    bool has_targets{};
    std::array<Gx2ScalarState<2>, 8> color_buffers{};
    uint32_t depth_buffer_address{};
    bool operator==(const Regs&) const = default;
};

inline Regs capture(const Gx2State& s, bool targets = false) {
    Regs r{s.depth_stencil, s.stencil_mask, s.polygon_control, s.color_control,
           s.blend_controls, s.polygon_offset, s.stencil_mask_reg, s.blend_constant,
           s.alpha_test, s.cb_blend0_control, s.cb_blend_words, s.cb_blend_set,
           s.cb_color_control, s.cb_target_mask, s.target_channel_masks, s.alpha_to_mask,
           s.viewport, s.scissor, s.vertex_shader_address, s.pixel_shader_address,
           s.fetch_shader_address};
    if (targets) {
        r.has_targets = true;
        r.color_buffers = s.color_buffers;
        r.depth_buffer_address = s.depth_buffer_address;
    }
    return r;
}

inline void restore(Gx2State& s, const Regs& r) {
    if (r.has_targets) {
        s.color_buffers = r.color_buffers;
        s.depth_buffer_address = r.depth_buffer_address;
    }
    s.depth_stencil = r.depth_stencil;
    s.stencil_mask = r.stencil_mask;
    s.polygon_control = r.polygon_control;
    s.color_control = r.color_control;
    s.blend_controls = r.blend_controls;
    s.polygon_offset = r.polygon_offset;
    s.stencil_mask_reg = r.stencil_mask_reg;
    s.blend_constant = r.blend_constant;
    s.alpha_test = r.alpha_test;
    s.cb_blend0_control = r.cb_blend0_control;
    s.cb_blend_words = r.cb_blend_words;
    s.cb_blend_set = r.cb_blend_set;
    s.cb_color_control = r.cb_color_control;
    s.cb_target_mask = r.cb_target_mask;
    s.target_channel_masks = r.target_channel_masks;
    s.alpha_to_mask = r.alpha_to_mask;
    s.viewport = r.viewport;
    s.scissor = r.scissor;
    s.vertex_shader_address = r.vertex_shader;
    s.pixel_shader_address = r.pixel_shader;
    s.fetch_shader_address = r.fetch_shader;
}

// GX2SetDefaultState's register values for the Latte mirrors (the GX2 call
// mirrors are set by apply_default_state).
inline void default_latte_mirrors(Gx2State& s) {
    s.cb_target_mask = 0xFFFFFFFFu;  // GX2SetTargetChannelMasks(0xF x 8)
    s.cb_color_control = 0x00CC0000u;  // GX2SetColorControl(COPY, no blend, no multiwrite)
}

// The shadow bookkeeping: which context is current and what each one holds.
class Shadow {
public:
    // GX2SetupContextStateEx(ctx): ctx becomes current (its contents are the
    // default state the caller just applied; captured when it is left).
    void set_targets(bool on) { targets_ = on; }
    void setup(uint32_t ctx, const Gx2State& s) {
        leave(s);
        current_ = ctx;
        saved_[ctx] = capture(s, targets_);
    }
    // GX2SetContextState(ctx): returns true if `s` was reloaded from ctx.
    bool activate(uint32_t ctx, Gx2State& s) {
        leave(s);
        current_ = ctx;
        if (ctx == 0) {
            return false;  // shadowing off
        }
        const auto it = saved_.find(ctx);
        if (it == saved_.end()) {
            return false;  // never set up here: keep the registers as they are
        }
        restore(s, it->second);
        return true;
    }
    uint32_t current() const { return current_; }
    size_t contexts() const { return saved_.size(); }
    // nustate (savestate.h).
    NWII_STATE_FIELDS(targets_, current_, saved_)

private:
    void leave(const Gx2State& s) {
        if (current_ != 0) {
            saved_[current_] = capture(s, targets_);
        }
    }
    bool targets_{};
    uint32_t current_{};
    std::map<uint32_t, Regs> saved_;
};

}  // namespace nwii::runtime::gx2ctx
