// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Host unit test of gfx/deko/shader_census.h (yexpshopt): YEXP_SHADER_CENSUS / _MAX parsing, frame sampling,
// samples between two reports, and the '[yexp] shc' line the cost tool (tools/swhdbase/shader_cost.py) reads.
//   c++ -std=c++20 runtime/tools/yexp_shader_census_test.cpp -o t && ./t
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/gfx/deko/shader_census.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

static void report(uint8_t* p, uint64_t counter, uint64_t ts) {
    memcpy(p, &counter, 8);
    memcpy(p + 8, &ts, 8);
}

int main() {
    using namespace shcensus;
    // ---- the words
    CHECK(period_from_env(nullptr) == 0);
    CHECK(period_from_env("") == 0);
    CHECK(period_from_env("0") == 0);
    CHECK(period_from_env("1") == 600);
    CHECK(period_from_env("2") == kMinPeriod);
    CHECK(period_from_env("7") == kMinPeriod);
    CHECK(period_from_env("8") == 8);
    CHECK(period_from_env("9") == 9);
    CHECK(period_from_env("300") == 300);
    CHECK(period_from_env("100000") == 100000);
    CHECK(period_from_env("100001") == 100000);
    CHECK(period_from_env("x") == 0);
    CHECK(period_from_env("30x") == 0);
    CHECK(period_from_env("-5") == 0 || period_from_env("-5") == 100000);  // strtoul wraps: never a small period
    CHECK(max_frames_from_env(nullptr) == 8);
    CHECK(max_frames_from_env("") == 8);
    CHECK(max_frames_from_env("0") == 8);
    CHECK(max_frames_from_env("3") == 3);
    CHECK(max_frames_from_env("1000") == 1000);
    CHECK(max_frames_from_env("1001") == 1000);
    CHECK(max_frames_from_env("q") == 8);
    CHECK(kMemorySize == 65536);
    // ---- sampling
    CHECK(!sampled(0, 300, 0, 8));    // frame 0 never (nothing was set up before it)
    CHECK(sampled(300, 300, 0, 8));
    CHECK(!sampled(301, 300, 0, 8));
    CHECK(sampled(600, 300, 7, 8));
    CHECK(!sampled(900, 300, 8, 8));  // the cap
    CHECK(!sampled(300, 0, 0, 8));    // off
    // ---- samples between reports
    uint8_t a[16], b[16];
    report(a, 1000, 50);
    report(b, 1500, 60);
    CHECK(samples_between(a, b) == 500);
    report(b, 1000, 60);
    CHECK(samples_between(a, b) == 0);   // a draw that wrote nothing (all culled / depth-failed)
    report(b, 1500, 0);
    CHECK(samples_between(a, b) == -1);  // the after-report not written
    report(a, 1000, 0);
    report(b, 1500, 60);
    CHECK(samples_between(a, b) == -1);  // the before-report not written
    report(a, 1000, 70);
    CHECK(samples_between(a, b) == -1);  // time backwards
    report(a, 2000, 50);
    CHECK(samples_between(a, b) == -1);  // counter backwards (a reset between them)
    report(a, 0, 50);
    report(b, 0x100000000ull + 7, 51);
    CHECK(samples_between(a, b) == int64_t(0x100000000ull + 7));  // 64-bit counts kept
    report(b, 7, 50);
    CHECK(samples_between(a, b) == 7);  // same timestamp: in order
    // ---- the line
    Draw d;
    d.vs = 0x5e5849bac7b3a0c1ull;
    d.ps = 0x8dc4928c5273195bull;
    d.w = 1280;
    d.h = 720;
    d.prim = 4;
    d.count = 690;
    d.instances = 1;
    d.depthTest = true;
    const std::string l = draw_line(2361, 17, d, 12345, 777);
    CHECK(l == "[yexp] shc f=2361 d=17 vs=5e5849bac7b3a0c1 ps=8dc4928c5273195b tgt=1280x720 prim=4 n=690 inst=1 z=1 px=12345 gt=777");
    d.depthTest = false;
    d.vs = 1;
    CHECK(draw_line(1, 0, d, -1, -1) == "[yexp] shc f=1 d=0 vs=0000000000000001 ps=8dc4928c5273195b tgt=1280x720 prim=4 n=690 inst=1 z=0 px=-1 gt=-1");
    // ---- ticks between reports
    report(a, 1000, 50);
    report(b, 1500, 90);
    CHECK(ticks_between(a, b) == 40);
    report(b, 1500, 50);
    CHECK(ticks_between(a, b) == 0);
    report(b, 1500, 0);
    CHECK(ticks_between(a, b) == -1);    // after not written
    report(a, 1000, 0);
    report(b, 1500, 60);
    CHECK(ticks_between(a, b) == -1);    // before not written
    report(a, 1000, 70);
    CHECK(ticks_between(a, b) == -1);    // backwards
    report(a, 0, 1);
    report(b, 0, 0x100000001ull);
    CHECK(ticks_between(a, b) == int64_t(0x100000000ull));
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "OK", g_n, g_fail);
    return g_fail ? 1 : 0;
}
