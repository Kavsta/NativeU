// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) definitions of the counters in yexp_gx2_counts.h
#include "yexp_gx2_counts.h"
#include "../gfx/deko/latte_exact.h"  // (stubaudit) the census names

void log_msg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));  // runtime.h

std::atomic<uint64_t> g_yexp_gx2_draws_submitted{0}, g_yexp_gx2_draws_skip_streamout{0}, g_yexp_gx2_draws_skip_gs{0},
    g_yexp_gx2_draws_skip_shader{0}, g_yexp_gx2_draws_skip_unsupported{0},
    g_yexp_gx2_draws_skip_other{0}, g_yexp_gx2_draws_skip_benign{0}, g_yexp_gx2_format_unsupported{0};
std::atomic<uint64_t> g_yexp_gx2_special_state_on[9];
std::atomic<uint64_t> g_yexp_gx2_so_vertices_skipped{0};
std::atomic<uint64_t> g_yexp_dk_translations{0}, g_yexp_dk_dksh_loads{0}, g_yexp_dk_captures{0};  // (base/p8)
std::atomic<uint64_t> g_yexp_gx2_pm4_lists{0}, g_yexp_gx2_pm4_regs{0}, g_yexp_gx2_pm4_unhandled{0},
    g_yexp_gx2_pm4_empty{0}, g_yexp_gx2_dl_copies{0};
std::atomic<uint64_t> g_yexp_gx2_ublock_binds{0}, g_yexp_gx2_ublock_bind_bytes{0}, g_yexp_gx2_ublock_upload_bytes{0};
std::atomic<uint64_t> g_yexp_gx2_shader_compiles_fg{0}, g_yexp_gx2_shader_compiles_bg{0},
    g_yexp_gx2_shader_sync_waits{0}, g_yexp_gx2_shader_sync_wait_ns{0};
std::atomic<uint64_t> g_yexp_gx2_stub[kYexpStubCount];
std::atomic<uint64_t> g_yexp_gx2_stub_total{0};
uint64_t g_yexp_state_census[14];
static_assert(sizeof g_yexp_state_census / sizeof g_yexp_state_census[0] == gfxdk::latte_exact::kCensusCount,
              "census rows");

const char* const g_yexp_gx2_stub_names[kYexpStubCount] = {
    "GX2SetAAMode",          "GX2SetHiStencilInfo",  "GX2SetComputeShader",      "GX2SetDebugMode",
    "GX2DebugTagUserString", "GX2Shutdown",          "GX2SaveStreamOutContext",  "GX2PatchDisplayList(GS)",
    "GX2SetTessellation*",   "GX2SetGeometryShader*RingBuffer",  "GX2SetAAMode(MSAA)",
};

// the per-name table at exit (yexp_exit_switch.cpp); the counting costs nothing more per frame
void yexp_gx2_stub_report() {
    unsigned n = 0;
    for (uint32_t i = 0; i < kYexpStubCount; i++) n += g_yexp_gx2_stub[i].load(std::memory_order_relaxed) != 0;
    log_msg("[gx2-stub-table] %u GX2 stubs called (answered without their work)", n);
    for (uint32_t i = 0; i < kYexpStubCount; i++)
        if (const uint64_t v = g_yexp_gx2_stub[i].load(std::memory_order_relaxed))
            log_msg("[gx2-stub-table] %-40s %12llu", g_yexp_gx2_stub_names[i], (unsigned long long)v);
    // (stubaudit) the state census (YEXP_STATE_CENSUS=1): every row, zeros included, once it counted a draw
    if (g_yexp_state_census[gfxdk::latte_exact::kCensusDraws]) {
        log_msg("[gx2-state-census] %u rows (draws / sampler_binds = denominators)", unsigned(gfxdk::latte_exact::kCensusCount));
        for (uint32_t i = 0; i < gfxdk::latte_exact::kCensusCount; i++)
            log_msg("[gx2-state-census] %-40s %12llu", gfxdk::latte_exact::kCensusNames[i],
                    (unsigned long long)g_yexp_state_census[i]);
    }
}

// The stats line (runtime/src/yexp) prints registered counters per frame. Weak: this file links without
// that module too. Its table holds 96 counters for all modules: the per-name stubs and special states stay out
// (their totals and the names table are here for a debugger or a later line).
namespace yexp {
void register_counter(const char* name, const void* counter) __attribute__((weak));
}
namespace {
struct YexpGx2Register {
    YexpGx2Register() {
        if (!yexp::register_counter) return;
        static const struct {
            const char* name;
            const std::atomic<uint64_t>* counter;
        } list[] = {
            {"gx2_draws", &g_yexp_gx2_draws_submitted},
            {"gx2_skip_so", &g_yexp_gx2_draws_skip_streamout},
            {"gx2_skip_gs", &g_yexp_gx2_draws_skip_gs},
            {"gx2_skip_shader", &g_yexp_gx2_draws_skip_shader},
            {"gx2_skip_unsup", &g_yexp_gx2_draws_skip_unsupported},
            {"gx2_skip_other", &g_yexp_gx2_draws_skip_other},
            {"gx2_skip_benign", &g_yexp_gx2_draws_skip_benign},
            {"gx2_so_verts_skipped", &g_yexp_gx2_so_vertices_skipped},
            {"gx2_stub_calls", &g_yexp_gx2_stub_total},
            {"gx2_pm4_lists", &g_yexp_gx2_pm4_lists},
            {"gx2_pm4_unhandled", &g_yexp_gx2_pm4_unhandled},
            {"gx2_pm4_empty", &g_yexp_gx2_pm4_empty},
            {"gx2_dl_copies", &g_yexp_gx2_dl_copies},
            {"gx2_ublock_binds", &g_yexp_gx2_ublock_binds},
            {"gx2_ublock_bind_bytes", &g_yexp_gx2_ublock_bind_bytes},
            {"gx2_ublock_upload_bytes", &g_yexp_gx2_ublock_upload_bytes},
            {"gx2_fmt_unsup", &g_yexp_gx2_format_unsupported},
            {"gx2_sh_compiles_fg", &g_yexp_gx2_shader_compiles_fg},
            {"gx2_sh_compiles_bg", &g_yexp_gx2_shader_compiles_bg},
            {"gx2_sh_sync_waits", &g_yexp_gx2_shader_sync_waits},
            {"gx2_sh_sync_wait_ns", &g_yexp_gx2_shader_sync_wait_ns},
            {"dk_translations", &g_yexp_dk_translations},  // (base/p8)
            {"dk_dksh_loads", &g_yexp_dk_dksh_loads},
            {"dk_captures", &g_yexp_dk_captures},
        };
        static_assert(sizeof(std::atomic<uint64_t>) == sizeof(uint64_t), "the stats line reads counters as uint64");
        for (const auto& c : list) yexp::register_counter(c.name, (const void*)c.counter);
    }
} g_yexp_gx2_register;
}  // namespace
