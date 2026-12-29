// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yexpshopt) Pure helpers of YEXP_SHADER_CENSUS, kept free of deko3d so a host test can check them
// (runtime/tools/yexp_shader_census_test.cpp). The renderer side is shader_census_dk.cpp.
//
// YEXP_SHADER_CENSUS=<frames>: one sampled frame every <frames> (1 = every 600th, ~10 s at 60 fps), at most
// YEXP_SHADER_CENSUS_MAX sampled frames (default 8). In a sampled frame every draw gets a samples-passed report
// (dkCmdBufReportCounter DkCounter_SamplesPassed) before and after it; one period later each draw is printed as
//   [yexp] shc f=<frame> d=<draw> vs=<glsl hash> ps=<glsl hash> tgt=<w>x<h> prim=<p> n=<count> inst=<i> z=<0|1> px=<n>
//              gt=<ticks>
// px = the samples that passed the depth/stencil test during the draw (with early-z about the pixel shader
// invocations; with late-z / discard the ones that survived), -1 when the GPU did not write both reports.
// gt = the GPU timer ticks between the two reports (each report's timestamp, written once the work before it is
// done): the draw's GPU time on the console (ns = ticks x 625 / 384 on the Switch, deko3d dkTimestampToNs; the
// first draws after a pass change also carry the change), meaningless under an emulator; -1 as for px. It is the
// interval between two completion timestamps of an overlapping pipeline, not the draw's cost in isolation, and the
// reports themselves may change the GPU's overlap / tiled binning a little in the sampled frame.
// tgt = the guest surface size; px counts at the renderer's scaled resolution (WWHD_RES_SCALE).
// The pending frame is printed at the next period multiple (a session ending before it loses the last one), all
// its lines at once on the render thread (a hitch in that frame; they push older lines out of the crash-log ring).
// The per-shader cost tool (tools/swhdbase/shader_cost.py) weights the shaders by these lines.
// Off without the word: no memory, no report, no line; the renderer behaves as before.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace shcensus {

constexpr uint32_t kMinPeriod = 8;           // > the renderer's frames in flight: a sample is read once it is done
constexpr uint32_t kMaxDraws = 2048;         // draws counted per sampled frame (the rest: overflow)
constexpr uint32_t kReportBytes = 16;        // dkCmdBufReportCounter: u64 counter, u64 timestamp
constexpr uint32_t kMemorySize = kMaxDraws * 2 * kReportBytes;  // 64 KiB, only when the word is on

// YEXP_SHADER_CENSUS: nullptr, "" or "0" = off (0); "1" = every 600th frame; n = every n-th frame, at least kMinPeriod
inline uint32_t period_from_env(const char* e) {
    if (!e || !*e) return 0;
    char* end = nullptr;
    const unsigned long v = strtoul(e, &end, 10);
    if (end == e || *end) return 0;
    if (v == 0) return 0;
    if (v == 1) return 600;
    if (v < kMinPeriod) return kMinPeriod;
    return v > 100000 ? 100000u : uint32_t(v);
}

// YEXP_SHADER_CENSUS_MAX: sampled frames in the whole session (default 8, 1..1000)
inline uint32_t max_frames_from_env(const char* e) {
    if (!e || !*e) return 8;
    char* end = nullptr;
    const unsigned long v = strtoul(e, &end, 10);
    if (end == e || *end || v == 0) return 8;
    return v > 1000 ? 1000u : uint32_t(v);
}

// is `frame` sampled: every period-th frame, while fewer than maxFrames were taken
inline bool sampled(uint64_t frame, uint32_t period, uint32_t taken, uint32_t maxFrames) {
    return period && frame && frame % period == 0 && taken < maxFrames;
}

// the samples between two reports (each 16 bytes: counter, timestamp; zeroed before they were recorded).
// -1 when either was not written (timestamp 0) or they are out of order.
inline int64_t samples_between(const uint8_t* before, const uint8_t* after) {
    uint64_t c0, t0, c1, t1;
    memcpy(&c0, before, 8);
    memcpy(&t0, before + 8, 8);
    memcpy(&c1, after, 8);
    memcpy(&t1, after + 8, 8);
    if (!t0 || !t1 || t1 < t0 || c1 < c0) return -1;
    return int64_t(c1 - c0);
}

struct Draw {
    uint64_t vs = 0, ps = 0;  // the stages' GLSL hashes (the DKSH caches' keys)
    uint32_t w = 0, h = 0;    // the first colour target's size, else the depth target's (0x0: none)
    uint32_t prim = 0, count = 0, instances = 0;
    bool depthTest = false;
};

// the timer ticks between two reports, -1 as samples_between
inline int64_t ticks_between(const uint8_t* before, const uint8_t* after) {
    if (samples_between(before, after) < 0) return -1;
    uint64_t t0, t1;
    memcpy(&t0, before + 8, 8);
    memcpy(&t1, after + 8, 8);
    return int64_t(t1 - t0);
}

inline std::string draw_line(uint64_t frame, uint32_t index, const Draw& d, int64_t px, int64_t ticks) {
    char b[288];
    snprintf(b, sizeof b, "[yexp] shc f=%llu d=%u vs=%016llx ps=%016llx tgt=%ux%u prim=%u n=%u inst=%u z=%d px=%lld gt=%lld",
             (unsigned long long)frame, index, (unsigned long long)d.vs, (unsigned long long)d.ps, d.w, d.h, d.prim,
             d.count, d.instances, d.depthTest ? 1 : 0, (long long)px, (long long)ticks);
    return b;
}

}  // namespace shcensus
