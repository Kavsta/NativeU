// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gfx/deko/gpu_census.h (yoshi-exp-gpu): YEXP_GPU_CENSUS parsing, the sampled frame's summary
// (idle gaps split from passes), and dynamic resolution's aim (YEXP_DYNRES_60; without it, the old 30 fps numbers).
//   c++ -std=c++20 runtime/tools/yexp_gpu_census_test.cpp -o t && ./t
#include <cmath>
#include <cstdio>

#include "../src/gfx/deko/gpu_census.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    using namespace gpucensus;
    // ---- the word
    CHECK(period_from_env(nullptr) == 0);
    CHECK(period_from_env("") == 0);
    CHECK(period_from_env("0") == 0);
    CHECK(period_from_env("1") == 240);
    CHECK(period_from_env("2") == 30);
    CHECK(period_from_env("30") == 30);
    CHECK(period_from_env("29") == 30);
    CHECK(period_from_env("31") == 31);
    CHECK(period_from_env("240") == 240);
    CHECK(period_from_env("1000000") == 100000);
    CHECK(period_from_env("x") == 0);
    CHECK(period_from_env("12x") == 0);
    CHECK(period_from_env("-5") == 100000);  // strtoul wraps: never a short period

    // ---- a sampled frame: start, idle at start, pass A, a submit gap, A continues, pass B, frame end
    {
        std::vector<Mark> m = {
            {"frame start", 1000, 0, false},
            {"pass A", 1100, 0, false},         // start idle 100
            {"wait", 1300, 10, true},           // A ran 200 with 10 draws
            {"pass A", 1800, 10, false},        // gap 500
            {"pass B", 1900, 15, false},        // A again 100, 5 draws
            {"frame end", 2300, 40, false},     // B 400, 25 draws
        };
        Summary s = summarize(m);
        CHECK(s.ok);
        CHECK(s.startIdle == 100);
        CHECK(s.idleGaps == 500 && s.gaps == 1);
        CHECK(s.busy == 1200 - 500);
        CHECK(s.passes.size() == 2);
        CHECK(s.passes[0].label == "pass B" && s.passes[0].ticks == 400 && s.passes[0].draws == 25);
        CHECK(s.passes[1].label == "pass A" && s.passes[1].ticks == 300 && s.passes[1].draws == 15);
        uint64_t sum = 0;
        for (auto& p : s.passes) sum += p.ticks;
        CHECK(sum + s.idleGaps + s.startIdle == m.back().ts - m.front().ts);  // every tick counted once
        // the frame end's own label is never a pass
        for (auto& p : s.passes) CHECK(p.label != "frame end");
    }
    // a report the GPU did not write, or time going back: not used
    {
        std::vector<Mark> m = {{"frame start", 10, 0, false}, {"a", 0, 0, false}, {"frame end", 30, 0, false}};
        CHECK(!summarize(m).ok);
        m[1].ts = 40;
        CHECK(!summarize(m).ok);
        m[1].ts = 20;
        CHECK(summarize(m).ok);
        CHECK(!summarize({}).ok);
        CHECK(!summarize({{"frame start", 0, 0, false}, {"a", 20, 0, false}, {"frame end", 30, 0, false}}).ok);  // first unwritten
        CHECK(!summarize({{"frame start", 5, 0, false}}).ok);
    }
    // two marks only: start idle, nothing busy
    {
        Summary s = summarize({{"frame start", 5, 0, false}, {"frame end", 9, 0, false}});
        CHECK(s.ok && s.startIdle == 4 && s.busy == 0 && s.passes.empty());
    }

    // ---- dynamic resolution's aim
    {
        const DynresTarget o = dynres_target(false, 1);  // without the word: the old numbers whatever the interval
        CHECK(near(o.fps, 30) && near(o.frameMs, 31.5) && near(o.fpsDown, 29.0) && near(o.fpsUp, 29.7));
        CHECK(near(o.pauseMs, 2.5) && near(o.spareMs, 3.0));
        const DynresTarget o2 = dynres_target(false, 2);
        CHECK(near(o2.frameMs, o.frameMs) && near(o2.fpsDown, o.fpsDown));
        CHECK(near(dynres_cut(o, 25.0), 1.0 - 31.5 / 40.0));  // the old formula
        const DynresTarget a = dynres_target(true, 1);
        CHECK(near(a.fps, 60) && near(a.frameMs, 15.75) && near(a.fpsDown, 58.0) && near(a.fpsUp, 59.4));
        CHECK(near(a.pauseMs, 1.25) && near(a.spareMs, 1.5));
        const DynresTarget b = dynres_target(true, 2);  // the game's 30 mode: the old aim
        CHECK(near(b.fps, 30) && near(b.frameMs, 31.5) && near(b.fpsDown, 29.0) && near(b.fpsUp, 29.7));
        CHECK(near(dynres_target(true, 0).fps, 60) && near(dynres_target(true, 9).fps, 15));  // clamped 1..4
        // at 48 fps against 60: about a fifth of the GPU's work to cut
        CHECK(near(dynres_cut(a, 48.0), 1.0 - 15.75 / (1000.0 / 48.0)));
        CHECK(dynres_cut(a, 48.0) > 0.2 && dynres_cut(a, 48.0) < 0.3);
        CHECK(dynres_cut(a, 60.0) > 0.0 && dynres_cut(a, 60.0) < 0.06);  // the margin
    }
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
