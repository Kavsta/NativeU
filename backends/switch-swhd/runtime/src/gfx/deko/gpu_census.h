// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp-gpu) Pure helpers of the deko3d renderer's GPU lane, kept free of deko3d so a host test can check them
// (runtime/tools/yexp_gpu_census_test.cpp):
// - YEXP_GPU_CENSUS=<frames>: one sampled frame every <frames> (1 = every 240th, ~4 s at 60 fps) whose GPU
//   timestamps are printed as one `[yexp] gpu` line, with the GPU's waits for the next submit split off from the
//   passes (backend.cpp GpuPasses). Off without the word: the renderer behaves as before.
// - YEXP_DYNRES_60=1: dynamic resolution aims at the frame rate the game asked for (60 / swap interval) instead of
//   gfx/gl's fixed 30. Off without the word: the same thresholds as before (31.5 ms, 29.0 / 29.7 fps).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace gpucensus {

// YEXP_GPU_CENSUS: nullptr, "" or "0" = off (0); "1" = every 240th frame; n = every n-th frame, at least 30
inline uint32_t period_from_env(const char* e) {
    if (!e || !*e) return 0;
    char* end = nullptr;
    const unsigned long v = strtoul(e, &end, 10);
    if (end == e || *end) return 0;
    if (v == 0) return 0;
    if (v == 1) return 240;
    return uint32_t(std::clamp<unsigned long>(v, 30, 100000));
}

// One timestamp of a sampled frame. `idle` marks the start of a wait: the GPU reached the end of a submitted command
// list, and the next mark is the first command of the next list (written when the GPU starts on it).
struct Mark {
    std::string label;
    uint64_t ts = 0;
    uint64_t draws = 0;  // draws recorded before this mark
    bool idle = false;
};
struct Pass {
    std::string label;
    uint64_t ticks = 0;
    uint64_t draws = 0;
};
struct Summary {
    bool ok = false;           // every timestamp written and in order
    uint64_t startIdle = 0;    // mark 0 -> mark 1: the GPU idle at the frame's start (frame start's own submit)
    uint64_t idleGaps = 0;     // the GPU waiting for the next submit inside the frame
    uint32_t gaps = 0;         // how many such waits
    uint64_t busy = 0;         // mark 1 -> last mark, minus idleGaps
    std::vector<Pass> passes;  // merged by label, the largest first (idle gaps not among them)
};

// marks[0] is the frame start, the last one the frame end. Interval i (marks[i] -> marks[i + 1]) belongs to
// marks[i]'s label, or to the idle gaps when marks[i].idle.
inline Summary summarize(const std::vector<Mark>& marks) {
    Summary s;
    if (marks.size() < 2) return s;
    for (size_t i = 0; i < marks.size(); i++)
        if (!marks[i].ts || (i && marks[i].ts < marks[i - 1].ts)) return s;  // a report the GPU did not write
    s.ok = true;
    s.startIdle = marks[1].ts - marks[0].ts;
    for (size_t i = 1; i + 1 < marks.size(); i++) {
        const uint64_t d = marks[i + 1].ts - marks[i].ts;
        if (marks[i].idle) {
            s.idleGaps += d;
            s.gaps++;
            continue;
        }
        auto it = std::find_if(s.passes.begin(), s.passes.end(), [&](const Pass& p) { return p.label == marks[i].label; });
        if (it == s.passes.end()) {
            s.passes.push_back({marks[i].label, 0, 0});
            it = s.passes.end() - 1;
        }
        it->ticks += d;
        it->draws += marks[i + 1].draws - marks[i].draws;
    }
    s.busy = (marks.back().ts - marks[1].ts) - s.idleGaps;
    std::stable_sort(s.passes.begin(), s.passes.end(), [](const Pass& a, const Pass& b) { return a.ticks > b.ticks; });
    return s;
}

// dynamic resolution's aim (backend.cpp DynamicRes)
struct DynresTarget {
    double fps;      // the frame rate aimed at
    double frameMs;  // GPU work a frame that still fits (with a margin)
    double fpsDown;  // below this, the resolution may step down
    double fpsUp;    // at or above this, it may step up
    double pauseMs;  // a frame start with less GPU idle than this had no pause (the GPU is the limit)
    double spareMs;  // the idle a step up needs on top of its own growth
};
inline DynresTarget dynres_target(bool follow, uint32_t interval) {
    if (!follow) return {30.0, 31.5, 29.0, 29.7, 2.5, 3.0};  // gfx/gl's, as before
    const uint32_t n = std::clamp<uint32_t>(interval, 1, 4);
    const double fps = 60.0 / double(n);
    // the 30 fps rule's margins in proportion: 31.5 ms of 33.3, 29.0 and 29.7 of 30 fps
    const double k = 30.0 / fps;
    return {fps, 31.5 * k, fps * (29.0 / 30.0), fps * (29.7 / 30.0), 2.5 * k, 3.0 * k};
}
// the share of GPU time to cut so a frame fits frameMs, at the measured fps
inline double dynres_cut(const DynresTarget& t, double fps) { return 1.0 - t.frameMs / (1000.0 / fps); }

}  // namespace gpucensus
