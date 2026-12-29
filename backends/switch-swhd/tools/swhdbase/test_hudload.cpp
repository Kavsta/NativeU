// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base, licence TBD by USER) yexp_hudload.h: tick deltas, smoothing, wraparound, GPU pairs, the window, the text.
//   c++ -std=c++20 -Wall -Wextra -I runtime/src tools/swhdbase/test_hudload.cpp -o /tmp/t && /tmp/t
#include "yexp/yexp_hudload.h"

#include <cmath>
#include <cstdio>
#include <cstring>

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace yexp::hud;
static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    CHECK(!parse_on(nullptr) && !parse_on("") && !parse_on("0") && parse_on("1"));
    CHECK(advance(10, 15) == 5 && advance(10, 10) == 0 && advance(15, 10) == -1);
    CHECK(advance(~0ull - 2, 7) == 10);  // wrapped
    CHECK(advance(0, (1ull << 62) + 1) == -1);  // too far to be forwards

    CHECK(busy_from_idle(0, 250, 0, 1000) == 750);
    CHECK(busy_from_idle(100, 100, 500, 1500) == 1000);
    CHECK(busy_from_idle(0, 1000, 0, 1000) == 0);
    CHECK(busy_from_idle(0, 1001, 0, 1000) == 0);  // idle read a little after the tick
    CHECK(busy_from_idle(0, 1004, 0, 1000) == 0);
    CHECK(busy_from_idle(0, 1, 0, 3) == 667);      // rounded
    CHECK(busy_from_idle(~0ull - 99, 150, ~0ull - 499, 500) == 750);  // both counters wrap
    CHECK(busy_from_idle(0, 1, 5, 5) == -1);       // no time passed
    CHECK(busy_from_idle(0, 1, 9, 5) == -1);       // tick backwards
    CHECK(busy_from_idle(9, 5, 0, 100) == -1);     // idle backwards
    CHECK(busy_from_idle(0, 4'800'000, 0, 9'600'000) == 500);  // 500 ms at 19.2 MHz

    CHECK(busy_from_run(0, 250, 0, 1000) == 250);
    CHECK(busy_from_run(0, 1200, 0, 1000) == 1000);
    CHECK(busy_from_run(9, 5, 0, 1000) == -1);  // a thread ended: the sum fell
    CHECK(busy_from_run(0, 1, 5, 5) == -1);

    CHECK(near(smooth(-1, 40), 40) && near(smooth(40, 60), 50) && near(smooth(40, -1), 40) && near(smooth(-1, -1), -1));
    CHECK(near(smooth(50, 0), 25) && near(smooth(0, 100), 50));

    uint64_t t = 99;
    CHECK(gpu_span(100, 160, t) && t == 60);
    CHECK(gpu_span(100, 100, t) && t == 0);
    CHECK(!gpu_span(0, 160, t) && !gpu_span(100, 0, t) && !gpu_span(160, 100, t));

    CHECK(near(gpu_percent(10, 40), 25) && near(gpu_percent(50, 40), 100) && near(gpu_percent(0, 40), 0));
    CHECK(gpu_percent(-1, 40) == -1 && gpu_percent(10, 0) == -1 && gpu_percent(10, -1) == -1);

    Window w;
    w.restart(1'000'000'000);
    CHECK(!w.due(2'000'000'000) && w.frame_ms(2'000'000'000) == -1 && w.gpu_ms() == -1);  // no frame yet
    for (int i = 0; i < 10; i++) w.frame();
    CHECK(!w.due(1'499'999'999) && w.due(1'500'000'000));
    CHECK(near(w.frame_ms(1'500'000'000), 50.0));
    w.gpu(10);
    w.gpu(20);
    CHECK(near(w.gpu_ms(), 15.0));
    w.restart(3'000'000'000);
    CHECK(w.startNs == 3'000'000'000 && w.frames == 0 && w.gpuFrames == 0 && w.gpuMs == 0);

    CHECK(!slot_written(0) && !slot_written(kGpuSlots - 1) && slot_written(kGpuSlots) && slot_written(kGpuSlots + 1));
    CHECK(kGpuSlots >= 4);  // more than the frames in flight

    Values v;
    auto l = lines(v);
    CHECK(l.size() == 3 && l[0] == "CPU 0:- 1:- 2:-" && l[1] == "MAIN - RT - GST - MS" && l[2] == "GPU - - -");
    v.core[0] = 83.4; v.core[1] = 45; v.core[2] = 0; v.mainMs = 9.14; v.renderMs = 7.25001; v.guestMs = 3;
    v.gpuPct = 71.4; v.gpuMs = 11.83; v.gpuMhz = 384.0;
    l = lines(v);
    CHECK(l.size() == 3 && l[0] == "CPU 0:83% 1:45% 2:0%");
    CHECK(l[1] == "MAIN 9.1 RT 7.3 GST 3.0 MS");
    CHECK(l[2] == "GPU 71% 11.8MS 384MHZ");
    v.core[3] = 12; v.coreFallback = true; v.gpuUtilPct = 64.2;
    l = lines(v);
    CHECK(l.size() == 4 && l[0] == "CPU OWN 0:83% 1:45% 2:0% 3:12%" && l[3] == "GPU UTIL 64%");
    v.gpuUtilPct = 0;
    CHECK(lines(v).size() == 4);  // an idle GPU is a value, not "no counter"
    for (const std::string& s : lines(v))
        for (char c : s) CHECK(std::strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789%:/-. ", c) != nullptr);

    std::printf("test_hudload: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
