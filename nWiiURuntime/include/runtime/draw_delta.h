#pragma once
// nxdelta step 0 (nxslow "fabletricks" brief 2) NWIIU_NX_DRAW_DELTA=profile|verify (default off, needs
// NWIIU_RENDER_THREAD=1): counters only, no behaviour change. Guest thread, in ring order (live_record).
// Each draw's Gx2State is compared with the previous draw of the ring, group by group (below); a non-draw command
// between two draws (clear, scan copy, swap, surface op) or a GX2Invalidate (invalidate_seq moved) is a reset: the
// next draw has no predecessor and counts every group dirty, as the delta encoder of step 1 would send it.
// Texture units / samplers count as "skip" only when the address AND the descriptor bytes (read live at the call)
// equal the previous draw's on that unit: those are the snapshot ranges step 1 would not plan.
//   profile: the counters + one `delta:` line per 300 swaps.
//   verify:  profile, and a state rebuilt only from the dirty groups (shadow + apply) is compared with the full
//            copy for every draw (operator==); a mismatch counts bad=.
// Go rule for step 1: >= 50 % of bound texture-unit bindings AND >= 50 % of shader triples unchanged against the
// previous draw (denominator = every draw, resets count as changed).
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "runtime/gx2_runtime.h"

// Every Gx2State member is in exactly one group (draw_delta_test checks the lists against gx2_state_regions.h).
#define NWII_DD_SHADERS(X)                                                                                           \
    X(vertex_shader_address) X(pixel_shader_address) X(fetch_shader_address) X(compute_shader_address) X(shader_mode)  \
    X(geometry_shader_address) X(geometry_pm4)
#define NWII_DD_VTEX(X) X(vertex_texture_addresses)
#define NWII_DD_PTEX(X) X(pixel_texture_addresses)
#define NWII_DD_TEXCOPY(X) X(vertex_bindings) X(pixel_bindings)
#define NWII_DD_SAMPLERS(X) X(pixel_sampler_addresses) X(vertex_sampler_addresses)
#define NWII_DD_VBLOCKS(X) X(vertex_uniform_blocks) X(geometry_uniform_blocks)
#define NWII_DD_PBLOCKS(X) X(pixel_uniform_blocks)
#define NWII_DD_ATTRIBS(X) X(attribute_buffers)
#define NWII_DD_TARGETS(X) X(color_buffers) X(depth_buffer_address)
#define NWII_DD_RASTER(X)                                                                                            \
    X(depth_stencil) X(stencil_mask) X(polygon_control) X(color_control) X(blend_controls)                           \
    X(primitive_restart_index) X(stream_out_enable) X(tessellation) X(tessellation_limits) X(depth_only_control)     \
    X(cull_only_control) X(polygon_offset) X(point_limits) X(stencil_mask_reg) X(stream_out_buffer)                  \
    X(stream_out_context) X(stream_out_save) X(blend_constant) X(alpha_test) X(clip_half_z) X(cb_blend0_control)     \
    X(cb_blend_words) X(cb_blend_set) X(cb_color_control) X(cb_target_mask) X(target_channel_masks)                  \
    X(alpha_to_mask) X(context_setup) X(viewport) X(scissor) X(special_flags) X(aa_mode)
#define NWII_DD_DRAW(X) X(last_draw)
#define NWII_DD_REGS(X) X(uniforms)
#define NWII_DD_SETUP(X)                                                                                             \
    X(initialized) X(main_core_id) X(command_buffer_base) X(command_buffer_size) X(app_io_stack_base)                \
    X(app_io_stack_size) X(argc) X(argv) X(profile_mode) X(toss_stage) X(events_initialized)                         \
    X(flip_callback_installed) X(command_buffer_pool_initialized) X(default_state_initialized) X(last_color_clear)   \
    X(last_depth_stencil_clear) X(context_state_address) X(tv_scan_buffer) X(drc_scan_buffer) X(tv_enabled)         \
    X(drc_enabled) X(last_scan_copy) X(tv_scale) X(drc_scale) X(default_allocator) X(special_state)                 \
    X(swap_interval) X(drc_gamma) X(tv_gamma) X(misc_params) X(gx2r_allocator)
#define NWII_DD_INVAL(X) X(last_invalidate) X(invalidate_seq) X(invalidate_ring)
#define NWII_DD_COUNTERS(X)                                                                                          \
    X(flush_count) X(color_clear_count) X(depth_stencil_clear_count) X(scan_copy_count) X(vsync_wait_count)          \
    X(swap_count) X(flip_count) X(last_flip) X(last_vsync) X(draw_count) X(display_lists) X(stream_out)

// G(id, name, LIST)
#define NWII_DD_GROUPS(G)                                                                                            \
    G(kShaders, "shader", NWII_DD_SHADERS) G(kVtex, "vtex", NWII_DD_VTEX) G(kPtex, "ptex", NWII_DD_PTEX)             \
    G(kTexCopy, "texcopy", NWII_DD_TEXCOPY) G(kSamplers, "samp", NWII_DD_SAMPLERS)                                   \
    G(kVBlocks, "vblk", NWII_DD_VBLOCKS) G(kPBlocks, "pblk", NWII_DD_PBLOCKS) G(kAttribs, "attr", NWII_DD_ATTRIBS)   \
    G(kTargets, "target", NWII_DD_TARGETS) G(kRaster, "raster", NWII_DD_RASTER) G(kDraw, "draw", NWII_DD_DRAW)       \
    G(kRegs, "regs", NWII_DD_REGS) G(kSetup, "setup", NWII_DD_SETUP) G(kInval, "inval", NWII_DD_INVAL)               \
    G(kCounters, "counters", NWII_DD_COUNTERS)

namespace nwii::runtime::drawdelta {

enum Group : uint32_t {
#define NWII_DD_ENUM(id, name, LIST) id,
    NWII_DD_GROUPS(NWII_DD_ENUM)
#undef NWII_DD_ENUM
    kGroups
};
using Mask = uint32_t;
inline constexpr Mask kAll = (Mask{1} << kGroups) - 1;
inline constexpr const char* kGroupNames[kGroups] = {
#define NWII_DD_GNAME(id, name, LIST) name,
    NWII_DD_GROUPS(NWII_DD_GNAME)
#undef NWII_DD_GNAME
};
// Member names in group order (tests).
inline constexpr const char* kMemberNames[] = {
#define NWII_DD_MNAME(m) #m,
#define NWII_DD_GMEMBERS(id, name, LIST) LIST(NWII_DD_MNAME)
    NWII_DD_GROUPS(NWII_DD_GMEMBERS)
#undef NWII_DD_GMEMBERS
#undef NWII_DD_MNAME
};
// sizeof of each group's members (what a whole-state copy moves for it).
inline constexpr std::array<uint32_t, kGroups> kGroupBytes = {
#define NWII_DD_SZ(m) +sizeof(Gx2State::m)
#define NWII_DD_GSZ(id, name, LIST) static_cast<uint32_t>(0 LIST(NWII_DD_SZ)),
    NWII_DD_GROUPS(NWII_DD_GSZ)
#undef NWII_DD_GSZ
#undef NWII_DD_SZ
};

// Groups whose members differ (operator== member by member).
inline Mask diff(const Gx2State& a, const Gx2State& b) {
    Mask m = 0;
#define NWII_DD_EQ(x) &&a.x == b.x
#define NWII_DD_GDIFF(id, name, LIST)                                                                                \
    if (!(true LIST(NWII_DD_EQ))) m |= Mask{1} << id;
    NWII_DD_GROUPS(NWII_DD_GDIFF)
#undef NWII_DD_GDIFF
#undef NWII_DD_EQ
    return m;
}
// Copy the groups in `mask` from src into dst (the decoder of a delta command).
inline void apply(Gx2State& dst, const Gx2State& src, Mask mask) {
#define NWII_DD_CP(x) dst.x = src.x;
#define NWII_DD_GAPPLY(id, name, LIST)                                                                               \
    if (mask & (Mask{1} << id)) { LIST(NWII_DD_CP) }
    NWII_DD_GROUPS(NWII_DD_GAPPLY)
#undef NWII_DD_GAPPLY
#undef NWII_DD_CP
}

enum class Mode { off, profile, verify };
// "profile" / "verify"; every other value (including "1": step 1 is not built) is off.
inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::off;
    if (std::strcmp(v, "profile") == 0) return Mode::profile;
    if (std::strcmp(v, "verify") == 0) return Mode::verify;
    return Mode::off;
}

class Profile {
public:
    static constexpr uint32_t kTexBytes = 0x9C, kSampBytes = 0x0C;
    static constexpr size_t kVtex = 32, kPtex = 32, kSamp = 18;
    struct Stats {
        uint64_t draws{}, others{}, resets{}, inval_resets{};
        uint64_t clean_groups{}, dirty_groups{};
        std::array<uint64_t, kGroups> dirty{};  // per group, over every draw (resets count all dirty)
        uint64_t shader_same{};                 // vs / ps / fs address triple equal to the previous draw
        uint64_t tex_bound{}, tex_same_addr{}, tex_skip{};  // texture units with an address (vertex + pixel)
        uint64_t samp_bound{}, samp_same_addr{}, samp_skip{};
        uint64_t one_block{};  // draws equal to the previous one but for exactly one uniform block entry
        uint64_t run_max{}, runs{}, run_draws{};  // runs of one_block draws (length >= 2 counts the first one too)
        uint64_t state_bytes_saved{};             // bytes of clean groups (vs a whole-state copy)
        uint64_t checked{}, bad{};
    };

    explicit Profile(Mode mode) : verify_(mode == Mode::verify), shadow_(std::make_unique<Gx2State>()) {}
    bool verify() const { return verify_; }

    // A ring command that is not a draw (it ends the delta sequence).
    void other() {
        ++s_.others;
        have_prev_ = false;
        close_run();
    }

    // Read the live descriptor bytes: read(address, size, out) -> false on a fault.
    template <class Read>
    void draw(const Gx2State& state, Read&& read) {
        ++s_.draws;
        const bool reset = !have_prev_ || shadow_->invalidate_seq != state.invalidate_seq;
        if (have_prev_ && reset) ++s_.inval_resets;
        Mask m = kAll;
        if (reset) {
            ++s_.resets;
            *shadow_ = state;  // full copy: the encoder sends everything after a reset
            close_run();
        } else {
            m = diff(*shadow_, state);
            if (skip_diff_for_test_ != 0) m &= ~skip_diff_for_test_;
            if (shadow_->vertex_shader_address == state.vertex_shader_address &&
                shadow_->pixel_shader_address == state.pixel_shader_address &&
                shadow_->fetch_shader_address == state.fetch_shader_address)
                ++s_.shader_same;
            note_one_block(state, m);
        }
        // texture units and samplers: address + live bytes vs the previous draw
        units(state.vertex_texture_addresses, vtex_, 0, reset, kTexBytes, read, s_.tex_bound, s_.tex_same_addr,
              s_.tex_skip);
        units(state.pixel_texture_addresses, ptex_, 0, reset, kTexBytes, read, s_.tex_bound, s_.tex_same_addr,
              s_.tex_skip);
        units(state.pixel_sampler_addresses, samp_, 0, reset, kSampBytes, read, s_.samp_bound, s_.samp_same_addr,
              s_.samp_skip);
        for (uint32_t g = 0; g < kGroups; ++g) {
            if (m & (Mask{1} << g)) {
                ++s_.dirty[g];
                ++s_.dirty_groups;
            } else {
                ++s_.clean_groups;
                s_.state_bytes_saved += kGroupBytes[g];
            }
        }
        if (!reset) apply(*shadow_, state, m);
        if (verify_) {
            ++s_.checked;
            if (!(*shadow_ == state)) {
                ++s_.bad;
                *shadow_ = state;  // resync
            }
        }
        have_prev_ = true;
    }

    Stats take() {
        close_run();
        Stats out = s_;
        s_ = {};
        return out;
    }
    // Go rule of step 1 over a window.
    static bool go(const Stats& s) {
        return s.draws != 0 && s.tex_bound != 0 && 2 * s.tex_skip >= s.tex_bound && 2 * s.shader_same >= s.draws;
    }
    static std::string format(const Stats& s, uint64_t swap, double frames, bool verify) {
        const double f = frames > 0 ? frames : 1;
        const auto pct = [](uint64_t a, uint64_t b) { return b ? 100.0 * static_cast<double>(a) / b : 0.0; };
        char text[1400];
        int n = std::snprintf(
            text, sizeof text,
            "delta: swap=%llu mode=%s draws/f=%.1f others/f=%.1f resets/f=%.1f inval_resets/f=%.1f "
            "clean_groups/f=%.1f dirty_groups/f=%.1f tex_skip/f=%.1f samp_skip/f=%.1f snap_ranges_saved/f=%.1f "
            "state_bytes_saved/f=%.0f state_bytes=%u tex_bound/f=%.1f tex_same_addr%%=%.1f tex_skip%%=%.1f "
            "samp_skip%%=%.1f shader_same%%=%.1f one_block/f=%.1f run_max=%llu run_avg=%.1f go=%d checked=%llu bad=%llu"
            " | dirty%%:",
            static_cast<unsigned long long>(swap), verify ? "verify" : "profile", s.draws / f, s.others / f,
            s.resets / f, s.inval_resets / f, s.clean_groups / f, s.dirty_groups / f, s.tex_skip / f,
            s.samp_skip / f, (s.tex_skip + s.samp_skip) / f, static_cast<double>(s.state_bytes_saved) / f,
            static_cast<unsigned>(sizeof(Gx2State)), s.tex_bound / f, pct(s.tex_same_addr, s.tex_bound),
            pct(s.tex_skip, s.tex_bound), pct(s.samp_skip, s.samp_bound), pct(s.shader_same, s.draws),
            s.one_block / f, static_cast<unsigned long long>(s.run_max),
            s.runs ? static_cast<double>(s.run_draws) / s.runs : 0.0, go(s) ? 1 : 0,
            static_cast<unsigned long long>(s.checked), static_cast<unsigned long long>(s.bad));
        for (uint32_t g = 0; g < kGroups && n > 0 && static_cast<size_t>(n) < sizeof text; ++g)
            n += std::snprintf(text + n, sizeof text - n, " %s=%.1f", kGroupNames[g], pct(s.dirty[g], s.draws));
        return text;
    }

    // Tests only: drop these groups from the diff (negative control: verify must catch it).
    Mask skip_diff_for_test_ = 0;
    // Tests only: count a unit as skip on its address alone (negative control: a rewritten descriptor).
    bool addr_only_for_test_ = false;

private:
    struct Unit {
        uint32_t address{};
        bool valid{};  // bytes below were read
        std::array<uint8_t, kTexBytes> bytes{};
    };
    template <size_t N, size_t M, class Read>
    void units(const std::array<uint32_t, N>& addresses, std::array<Unit, M>& prev, size_t first, bool reset,
               uint32_t size, Read& read, uint64_t& bound, uint64_t& same_addr, uint64_t& skip) {
        static_assert(M >= N);
        for (size_t i = 0; i < N; ++i) {
            Unit& u = prev[first + i];
            const uint32_t a = addresses[i];
            if (a == 0) {
                u.address = 0;
                u.valid = false;
                continue;
            }
            ++bound;
            std::array<uint8_t, kTexBytes> now{};
            const bool ok = read(a, size, now.data());
            const bool same = !reset && u.address == a;
            if (same) {
                ++same_addr;
                if (addr_only_for_test_ ||
                    (ok && u.valid && std::memcmp(u.bytes.data(), now.data(), size) == 0))
                    ++skip;
            }
            u.address = a;
            u.valid = ok;
            u.bytes = now;
        }
    }
    void note_one_block(const Gx2State& state, Mask m) {
        // everything but the draw arguments, registers and counters equal, and one block entry differs
        const Mask fine = m & ~((Mask{1} << kDraw) | (Mask{1} << kRegs) | (Mask{1} << kCounters));
        const Mask blocks = (Mask{1} << kVBlocks) | (Mask{1} << kPBlocks);
        bool one = false;
        if (fine != 0 && (fine & ~blocks) == 0) {
            uint32_t n = 0;
            for (size_t i = 0; i < state.vertex_uniform_blocks.size(); ++i)
                n += !(shadow_->vertex_uniform_blocks[i] == state.vertex_uniform_blocks[i]);
            for (size_t i = 0; i < state.pixel_uniform_blocks.size(); ++i)
                n += !(shadow_->pixel_uniform_blocks[i] == state.pixel_uniform_blocks[i]);
            one = n == 1;
        }
        if (one) {
            ++s_.one_block;
            run_ = run_ == 0 ? 2 : run_ + 1;
        } else {
            close_run();
        }
    }
    void close_run() {
        if (run_ == 0) return;
        ++s_.runs;
        s_.run_draws += run_;
        if (run_ > s_.run_max) s_.run_max = run_;
        run_ = 0;
    }

    bool verify_{};
    bool have_prev_{};
    uint64_t run_{};
    std::unique_ptr<Gx2State> shadow_;  // the previous draw (rebuilt from dirty groups only)
    std::array<Unit, kVtex> vtex_{};
    std::array<Unit, kPtex> ptex_{};
    std::array<Unit, kSamp> samp_{};
    Stats s_;
};

}  // namespace nwii::runtime::drawdelta
