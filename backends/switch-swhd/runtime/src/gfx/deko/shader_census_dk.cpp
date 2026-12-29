// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshopt) YEXP_SHADER_CENSUS (shader_census.h): the samples each draw of a sampled frame let through, by its
// stages' GLSL hashes, for the per-shader GPU cost estimate. Reports go into the query memory block's last part
// (memory.cpp adds shcensus::kMemorySize only when the word is on). Render thread only.
#include <vector>

#include "dk.h"
#include "dk_draw.h"
#include "runtime.h"
#include "shader_census.h"

namespace gfxdk {
namespace {

struct State {
    bool ready = false;
    uint32_t period = 0, maxFrames = 8, taken = 0;
    bool recording = false;         // the frame being recorded is sampled
    uint64_t frame = 0;             // the sampled frame whose reports are pending
    std::vector<shcensus::Draw> draws;
    uint64_t overflow = 0;          // draws past kMaxDraws in the pending frame
    bool open = false;              // a before-report waits for its draw
} S;

uint8_t* report_cpu(uint32_t i) { return query_memory().cpu + kQuerySize + kOcclusionQuerySize + kHudQuerySize + size_t(i) * shcensus::kReportBytes; }
DkGpuAddr report_gpu(uint32_t i) {
    return query_memory().gpu + kQuerySize + kOcclusionQuerySize + kHudQuerySize + DkGpuAddr(i) * shcensus::kReportBytes;
}

// the word, read once (memory_init sizes the report area by it; setup uses the same value)
uint32_t g_period = ~0u;
uint32_t period_once() {
    if (g_period == ~0u) g_period = shcensus::period_from_env(getenv("YEXP_SHADER_CENSUS"));
    return g_period;
}

void setup() {
    S.ready = true;
    S.period = period_once();
    S.maxFrames = shcensus::max_frames_from_env(getenv("YEXP_SHADER_CENSUS_MAX"));
    if (S.period)
        LOG("[yexp] shader census: every %u frames, at most %u frames, up to %u draws each ('[yexp] shc' lines; "
            "YEXP_SHADER_CENSUS=%s)", S.period, S.maxFrames, shcensus::kMaxDraws, getenv("YEXP_SHADER_CENSUS"));
}

void print_pending() {
    if (S.draws.empty()) return;
    uint32_t missing = 0;
    for (uint32_t i = 0; i < S.draws.size(); i++) {
        const int64_t px = shcensus::samples_between(report_cpu(2 * i), report_cpu(2 * i + 1));
        missing += px < 0;
        LOG("%s", shcensus::draw_line(S.frame, i, S.draws[i], px,
                                      shcensus::ticks_between(report_cpu(2 * i), report_cpu(2 * i + 1))).c_str());
    }
    LOG("[yexp] shc-frame f=%llu draws=%zu overflow=%llu unwritten=%u", (unsigned long long)S.frame, S.draws.size(),
        (unsigned long long)S.overflow, missing);
    S.draws.clear();
    S.overflow = 0;
}

}  // namespace

bool g_shaderCensusOn = false;  // (draw.cpp skips both hooks without it)
bool shader_census_requested() {
    g_shaderCensusOn = period_once() != 0;
    return g_shaderCensusOn;
}

// begin_commands of `frame` (backend.cpp), before anything of the frame is recorded
void shader_census_frame_start(uint64_t frame) {
    if (!S.ready) setup();
    S.recording = false;
    S.open = false;
    if (!S.period) return;
    // the pending frame is period >= kMinPeriod frames old: its fence was waited for long ago
    if (frame % S.period == 0) print_pending();
    if (!shcensus::sampled(frame, S.period, S.taken, S.maxFrames)) return;
    S.taken++;
    S.recording = true;
    S.frame = frame;
}

void shader_census_before_draw() {
    if (!S.recording) return;
    if (S.draws.size() >= shcensus::kMaxDraws) {
        S.overflow++;
        return;
    }
    const uint32_t i = uint32_t(S.draws.size());
    memset(report_cpu(2 * i), 0, 2 * shcensus::kReportBytes);
    dkCmdBufReportCounter(R.cmd, DkCounter_SamplesPassed, report_gpu(2 * i));
    S.open = true;
}

void shader_census_after_draw(const shcensus::Draw& d) {
    if (!S.recording || !S.open) return;
    S.open = false;
    const uint32_t i = uint32_t(S.draws.size());
    dkCmdBufReportCounter(R.cmd, DkCounter_SamplesPassed, report_gpu(2 * i + 1));
    S.draws.push_back(d);
}

}  // namespace gfxdk
