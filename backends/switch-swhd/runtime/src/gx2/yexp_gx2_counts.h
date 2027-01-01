// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) GX2 / renderer work counters for the Yoshi experiment. Plain cumulative globals: the stats line
// (runtime/src/yexp) reads them and divides by frames itself. Nothing here resets them. Every draw the
// renderer does not draw and every GX2 call that is answered without doing its work is counted, so a scene that
// runs because unsupported work is dropped says by how much.
#pragma once
#include <atomic>
#include <cstdint>

// ---- draws (render thread: the front end's execute of OP_DRAW / OP_DRAW_INDEXED)
extern std::atomic<uint64_t> g_yexp_gx2_draws_submitted;    // every draw the front end executed (incl. skipped ones)
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_streamout;  // VGT_STRMOUT_EN set: the stream-out draw is not run
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_gs;      // VGT_GS_MODE set: geometry-shader draw not run
// the renderer's own skips (deko3d draw.cpp skip(), cumulative; the [dk] stats line resets its copy)
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_shader;   // no fetch shader, shader pending or failed
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_unsupported;  // unsupported primitive type
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_other;    // stream slice full
extern std::atomic<uint64_t> g_yexp_gx2_draws_skip_benign;   // no target, empty scissor: nothing to draw (no gap)
// surface formats the renderer has no image format for (lookups; their surfaces are not drawn)
extern std::atomic<uint64_t> g_yexp_gx2_format_unsupported;

// GX2SetSpecialState(id, enable) turned on, by id 0..8 (the game's clear / copy helper rects, drawn as plain draws)
extern std::atomic<uint64_t> g_yexp_gx2_special_state_on[9];

// ---- stream-out bookkeeping (game thread)
extern std::atomic<uint64_t> g_yexp_gx2_so_vertices_skipped;  // count x instances of the skipped stream-out draws

// ---- raw PM4 display lists (game thread; Yoshi's NW4F shader lists are PM4 patched with GX2PatchDisplayList)
// (base/p8) for the hitch line's ext: shader translations and DKSH loads on the render thread, captures (pictures)
extern std::atomic<uint64_t> g_yexp_dk_translations, g_yexp_dk_dksh_loads, g_yexp_dk_captures;
extern std::atomic<uint64_t> g_yexp_gx2_pm4_lists;        // PM4 lists called / copied (translated to commands)
extern std::atomic<uint64_t> g_yexp_gx2_pm4_regs;         // register words they set
extern std::atomic<uint64_t> g_yexp_gx2_pm4_unhandled;    // packets not understood (skipped)
extern std::atomic<uint64_t> g_yexp_gx2_pm4_empty;        // register packets with no values (nothing to set; no gap)
extern std::atomic<uint64_t> g_yexp_gx2_dl_copies;        // GX2CopyDisplayList of our own command lists

// ---- uniform blocks
extern std::atomic<uint64_t> g_yexp_gx2_ublock_binds;     // GX2Set*UniformBlock calls (game thread, incl. recording)
extern std::atomic<uint64_t> g_yexp_gx2_ublock_bind_bytes;  // their sizes
extern std::atomic<uint64_t> g_yexp_gx2_ublock_upload_bytes;  // block bytes sent to the GPU (deko3d: slices + pushes)

// ---- shaders (deko3d worker threads / render thread)
extern std::atomic<uint64_t> g_yexp_gx2_shader_compiles_fg;  // compiled for a draw that asked
extern std::atomic<uint64_t> g_yexp_gx2_shader_compiles_bg;  // compiled from the background list
extern std::atomic<uint64_t> g_yexp_gx2_shader_sync_waits;   // the render thread waited for a compile
extern std::atomic<uint64_t> g_yexp_gx2_shader_sync_wait_ns;

// ---- GX2 calls answered without their work: one counter per name
enum YexpGx2Stub : uint32_t {
    kYexpStubSetAAMode,             // mode 1X: single-sampled, as asked
    kYexpStubSetHiStencilInfo,
    kYexpStubSetComputeShader,
    kYexpStubSetDebugMode,
    kYexpStubDebugTag,
    kYexpStubShutdown,
    kYexpStubSaveStreamOutContext,  // writes the offset we track (never advanced: stream-out is skipped)
    kYexpStubPatchDisplayListGs,    // a geometry (copy) shader patched into a list
    kYexpStubTessellation,          // GX2SetTessellation / Min / Max level
    kYexpStubGsRingBuffer,          // GX2SetGeometryShaderInput / OutputRingBuffer
    kYexpStubSetAAModeMsaa,         // GX2SetAAMode with 2X/4X/8X
    kYexpStubCount
};
extern std::atomic<uint64_t> g_yexp_gx2_stub[kYexpStubCount];
extern std::atomic<uint64_t> g_yexp_gx2_stub_total;  // all of them
extern const char* const g_yexp_gx2_stub_names[kYexpStubCount];
inline void yexp_gx2_stub(YexpGx2Stub s) {
    g_yexp_gx2_stub[s].fetch_add(1, std::memory_order_relaxed);
    g_yexp_gx2_stub_total.fetch_add(1, std::memory_order_relaxed);
}

// (stubaudit) YEXP_STATE_CENSUS: per-draw / per-sampler counts of approximated or ignored state (gfx/deko/latte_exact.h
// Census; render thread only, read at exit)
extern uint64_t g_yexp_state_census[14];

// (swhd-base gx2vis) at exit: "[gx2-stub-table] name count" for every stub called (check_gaps.py reads it); (stubaudit)
// then "[gx2-state-census] name count" rows when the census ran
void yexp_gx2_stub_report();

// (swhd-base gx2vis) the cumulative counter a renderer skip goes to: `reason` is one of the members of `s`
// (deko3d DrawSkips)
template <class Skips>
std::atomic<uint64_t>& yexp_gx2_skip_counter(const Skips& s, const uint64_t& reason) {
    if (&reason == &s.noFetchShader || &reason == &s.shaderPending || &reason == &s.shaderFailed)
        return g_yexp_gx2_draws_skip_shader;
    if (&reason == &s.unsupported) return g_yexp_gx2_draws_skip_unsupported;
    if (&reason == &s.noTarget || &reason == &s.scissorEmpty) return g_yexp_gx2_draws_skip_benign;
    return g_yexp_gx2_draws_skip_other;
}

// one counter, relaxed (all of these are statistics)
inline void yexp_count(std::atomic<uint64_t>& c, uint64_t n = 1) { c.fetch_add(n, std::memory_order_relaxed); }
