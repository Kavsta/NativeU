// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p7) licence TBD by USER. Host test of the yexp stats hitch line (runtime/src/yexp/yexp_stats.cpp, YEXP_STATS +
// YEXP_HITCH_LINE_MS): a frame over the limit gets one '[yexp] hitch' line with that frame's own waits, render ops and
// moved counters; frames under it none; the per-session cap; off with YEXP_HITCH_LINE_MS=0. Synthetic: the clock is
// steady_clock here (frames are slept), thread CPU reads return 0 on macOS (printed as -1).
//   test_hitch_line [on|off|cap]   (test_hitch_line.sh runs all three, each in its own process: the words are read once)
#include "yexp/yexp_stats.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static std::vector<std::string> g_lines;
void log_msg(const char* fmt, ...) {
    char b[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    g_lines.push_back(b);
}

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); ++g_fail; } } while (0)

static std::vector<std::string> hitches() {
    std::vector<std::string> v;
    for (const auto& l : g_lines)
        if (l.rfind("[yexp] hitch", 0) == 0) v.push_back(l);
    return v;
}
static bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
static void frame(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    yexp::on_swap();
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "on";
    setenv("YEXP_STATS", "100000", 1);  // (no group in the test: only hitch lines)
    if (mode == "off") setenv("YEXP_HITCH_LINE_MS", "0", 1);
    if (mode == "cap") setenv("YEXP_HITCH_LINE_MAX", "2", 1);
    if (mode == "on") setenv("YEXP_HITCH_LINE_MS", "30", 1);
    static uint64_t files = 0, quiet = 0;
    yexp::register_counter("files", &files);
    yexp::register_counter("quiet", &quiet);
    yexp::thread_begin(yexp::kRoleMain, "main");
    CHECK(yexp::g_on);
    yexp::on_swap();  // the first swap
    frame(1);
    if (mode == "on") {
        CHECK(hitches().empty());
        files += 3;
        yexp::render_op(1);
        yexp::render_op(1);
        yexp::wait_end(yexp::kWDrawDone, yexp::tick() - 5000000);  // 5 ms of GX2DrawDone (steady_clock ns here)
        frame(45);
        auto h = hitches();
        CHECK(h.size() == 1);
        if (h.size() == 1) {
            CHECK(has(h[0], "swap=3 "));
            CHECK(has(h[0], " ext{files=3}"));
            CHECK(!has(h[0], "quiet"));
            CHECK(has(h[0], " rop{draw=2}"));
            CHECK(has(h[0], "wait{drawdone=5.0"));
            CHECK(has(h[0], "main_blocked=5.0"));
            const double ms = atof(h[0].c_str() + h[0].find("ms=") + 3);
            CHECK(ms > 40 && ms < 1000);
        }
        frame(1);  // under the limit: none, and its counts are not carried into the next hitch
        files += 1;
        frame(1);
        CHECK(hitches().size() == 1);
        frame(35);  // over 30 (YEXP_HITCH_LINE_MS=30): nothing moved in it
        h = hitches();
        CHECK(h.size() == 2);
        yexp::wait_end(yexp::kWRendezvous, yexp::tick() - 2000000);  // a second wait: its own delta only
        yexp::wait_end(yexp::kWDrawDone, yexp::tick() - 1000000);
        frame(40);
        h = hitches();
        CHECK(h.size() == 3 && has(h.back(), "wait{drawdone=1.0") && has(h.back(), "rdv=2.0") && has(h.back(), "main_blocked=3.0"));
        h.pop_back();
        if (h.size() == 2) {
            CHECK(has(h[1], " ext{}"));
            CHECK(has(h[1], " rop{}"));
            CHECK(has(h[1], "wait{}"));
            CHECK(has(h[1], "swap=6 "));
        }
        // a counter registered later: no delta until it has a previous value
        static uint64_t late = 5;
        yexp::register_counter("late", &late);
        late += 2;
        frame(40);
        h = hitches();
        CHECK(h.size() == 4 && !has(h.back(), "late"));
        late += 4;
        frame(40);
        h = hitches();
        CHECK(h.size() == 5 && has(h.back(), "ext{late=4}"));
    } else if (mode == "off") {
        frame(45);
        frame(45);
        CHECK(hitches().empty());
    } else {  // cap 2: two lines, then the note, then nothing
        for (int i = 0; i < 5; i++) frame(36);
        auto h = hitches();
        CHECK(h.size() == 3);
        if (h.size() == 3) CHECK(has(h[2], "2 lines written, no more"));
    }
    printf("test_hitch_line %s: %d checks, %d failures\n", mode.c_str(), g_checks, g_fail);
    return g_fail ? 1 : 0;
}
