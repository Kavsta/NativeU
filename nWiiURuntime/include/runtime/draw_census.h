#pragma once
// zdeep (2026-12-09) NWIIU_DRAW_RUN_CENSUS=1: diagnostic census of how many consecutive GX2 draws
// could merge into one draw. Compares each draw's Gx2State with the previous draw's (no other
// event in between) and counts which state groups changed:
//   args   draw count / index address / offset (index runs can absorb these)
//   mode   primitive mode / index type / instances (a run cannot absorb these)
//   vsblk  vertex uniform block addresses (same-state instanced runs can absorb these)
//   vsreg  vertex uniform register file
//   psblk  pixel uniform blocks / registers
//   shader shader addresses     tex   texture + sampler addresses     attr  attribute buffers
//   raster depth/blend/colour/polygon/viewport/scissor/target state
// A pair is "joinable" when only args / vsblk differ (or nothing). Logging only, off by default.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "runtime/gx2_runtime.h"

namespace nwii::runtime::drawcensus {

enum Group : uint32_t {
    kArgs = 1u << 0, kMode = 1u << 1, kVsBlk = 1u << 2, kVsReg = 1u << 3, kPsBlk = 1u << 4,
    kShader = 1u << 5, kTex = 1u << 6, kAttr = 1u << 7, kRaster = 1u << 8, kCount = 9};

inline uint32_t diff_groups(const Gx2State& a, const Gx2State& b) {
    uint32_t m = 0;
    const auto& x = a.last_draw;
    const auto& y = b.last_draw;
    if (x.count != y.count || x.indices != y.indices || x.offset != y.offset) m |= kArgs;
    if (x.mode != y.mode || x.index_type != y.index_type || x.indexed != y.indexed ||
        x.instances != y.instances) {
        m |= kMode;
    }
    if (a.vertex_uniform_blocks != b.vertex_uniform_blocks) m |= kVsBlk;
    if (a.uniforms.vertex_valid() != b.uniforms.vertex_valid() ||
        a.uniforms.vertex() != b.uniforms.vertex()) {
        m |= kVsReg;
    }
    if (a.pixel_uniform_blocks != b.pixel_uniform_blocks ||
        a.uniforms.pixel_valid() != b.uniforms.pixel_valid() ||
        a.uniforms.pixel() != b.uniforms.pixel()) {
        m |= kPsBlk;
    }
    if (a.vertex_shader_address != b.vertex_shader_address ||
        a.geometry_shader_address != b.geometry_shader_address || a.geometry_pm4 != b.geometry_pm4 ||
        a.pixel_shader_address != b.pixel_shader_address ||
        a.fetch_shader_address != b.fetch_shader_address) {
        m |= kShader;
    }
    if (a.vertex_texture_addresses != b.vertex_texture_addresses ||
        a.pixel_texture_addresses != b.pixel_texture_addresses ||
        a.pixel_sampler_addresses != b.pixel_sampler_addresses ||
        a.vertex_sampler_addresses != b.vertex_sampler_addresses) {
        m |= kTex;
    }
    if (a.attribute_buffers != b.attribute_buffers) m |= kAttr;
    if (a.depth_stencil != b.depth_stencil || a.polygon_control != b.polygon_control ||
        a.color_control != b.color_control || a.blend_controls != b.blend_controls ||
        a.color_buffers != b.color_buffers || a.depth_buffer_address != b.depth_buffer_address ||
        a.cb_blend_words != b.cb_blend_words || a.cb_target_mask != b.cb_target_mask ||
        a.alpha_test != b.alpha_test || a.viewport != b.viewport || a.scissor != b.scissor ||
        a.blend_constant != b.blend_constant || a.stencil_mask != b.stencil_mask ||
        a.polygon_offset != b.polygon_offset || a.cull_only_control != b.cull_only_control) {
        m |= kRaster;
    }
    return m;
}

// Joinable = nothing but args / vertex uniform block addresses changed.
inline bool joinable(uint32_t groups) { return (groups & ~(kArgs | kVsBlk)) == 0; }

struct Stats {
    uint64_t draws{}, pairs{}, break_op{};  // break_op: a non-draw event separated two draws
    uint64_t same{}, join_args{}, join_blk{}, join_both{}, not_joinable{};
    std::array<uint64_t, kCount> changed{};      // groups that differ, over non-joinable pairs
    std::array<uint64_t, kCount> sole_blocker{};  // non-joinable pairs where only this group blocks
    std::array<uint64_t, 6> run_hist{};           // run lengths 1, 2, 3-4, 5-8, 9-16, 17+
    uint64_t draws_in_runs{};                     // draws in runs of >= 2
};

class Census {
public:
    void on_event(Gx2Event event, const Gx2State& state) {
        if (event != Gx2Event::draw) {
            if (have_prev_) {
                ++s_.break_op;
                close_run();
            }
            return;
        }
        ++s_.draws;
        if (have_prev_) {
            ++s_.pairs;
            const uint32_t m = diff_groups(prev_, state);
            if (joinable(m)) {
                if (m == 0) ++s_.same;
                else if (m == kArgs) ++s_.join_args;
                else if (m == kVsBlk) ++s_.join_blk;
                else ++s_.join_both;
                ++run_;
            } else {
                ++s_.not_joinable;
                const uint32_t blockers = m & ~(kArgs | kVsBlk);
                for (uint32_t g = 0; g < kCount; ++g) {
                    if (m & (1u << g)) ++s_.changed[g];
                }
                for (uint32_t g = 0; g < kCount; ++g) {
                    if (blockers == (1u << g)) ++s_.sole_blocker[g];
                }
                close_run();
            }
        }
        prev_ = state;
        have_prev_ = true;
        if (run_ == 0) run_ = 1;
    }
    // Close the current run and return the stats (resets them).
    Stats take() {
        close_run();
        Stats out = s_;
        s_ = {};
        return out;
    }
    static std::string format(const Stats& s, uint64_t swap) {
        static const char* names[kCount] = {"args", "mode", "vsblk", "vsreg", "psblk",
                                            "shader", "tex", "attr", "raster"};
        char buf[640];
        int n = std::snprintf(
            buf, sizeof buf,
            "DRAW-CENSUS swap=%llu draws=%llu pairs=%llu break_op=%llu same=%llu join_args=%llu "
            "join_vsblk=%llu join_both=%llu not_joinable=%llu in_runs=%llu run_hist[1,2,3-4,5-8,"
            "9-16,17+]=%llu/%llu/%llu/%llu/%llu/%llu",
            (unsigned long long)swap, (unsigned long long)s.draws, (unsigned long long)s.pairs,
            (unsigned long long)s.break_op, (unsigned long long)s.same,
            (unsigned long long)s.join_args, (unsigned long long)s.join_blk,
            (unsigned long long)s.join_both, (unsigned long long)s.not_joinable,
            (unsigned long long)s.draws_in_runs, (unsigned long long)s.run_hist[0],
            (unsigned long long)s.run_hist[1], (unsigned long long)s.run_hist[2],
            (unsigned long long)s.run_hist[3], (unsigned long long)s.run_hist[4],
            (unsigned long long)s.run_hist[5]);
        std::string out(buf, n > 0 ? static_cast<size_t>(n) : 0);
        for (uint32_t g = 0; g < kCount; ++g) {
            n = std::snprintf(buf, sizeof buf, " chg_%s=%llu sole_%s=%llu", names[g],
                              (unsigned long long)s.changed[g], names[g],
                              (unsigned long long)s.sole_blocker[g]);
            out.append(buf, n > 0 ? static_cast<size_t>(n) : 0);
        }
        return out;
    }
    static bool env_enabled(const char* v) {
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }

private:
    void close_run() {
        if (run_ == 0) return;
        const uint64_t r = run_;
        ++s_.run_hist[r == 1 ? 0 : r == 2 ? 1 : r <= 4 ? 2 : r <= 8 ? 3 : r <= 16 ? 4 : 5];
        if (r >= 2) s_.draws_in_runs += r;
        run_ = 0;
        have_prev_ = false;
    }
    Stats s_;
    Gx2State prev_;
    bool have_prev_{false};
    uint64_t run_{0};
};

}  // namespace nwii::runtime::drawcensus
