// SPDX-License-Identifier: MPL-2.0
// (swhd-base gx2vis) Host test of the stats windows' raw gap counts and the final partial window at the exit
// (runtime/src/yexp/yexp_stats.cpp). Synthetic counters, windows of 4 swaps. Built by test_gaps_window.sh.
#include "yexp/yexp_stats.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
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

static std::vector<std::string> starting(const char* p) {
    std::vector<std::string> v;
    for (const auto& l : g_lines)
        if (l.rfind(p, 0) == 0) v.push_back(l);
    return v;
}
static void swaps(int n) {
    for (int i = 0; i < n; i++) yexp::on_swap();
}

int main(int argc, char**) {
    setenv("YEXP_STATS", "4", 1);
    static const char* const gap_names[] = {
        "gx2_skip_so",  "gx2_skip_gs",       "gx2_skip_shader", "gx2_skip_unsup", "gx2_skip_other",
        "gx2_fmt_unsup", "gx2_pm4_unhandled", "so_cpu_refused", "so_cpu_vdiff",   "gs_not_ready",
        "unimpl_imports", "rect_refused",     "so_cpu_reuse_vdiff"};
    constexpr int kN = sizeof gap_names / sizeof *gap_names;
    static uint64_t gap[kN], benign, empty, draws;
    for (int i = 0; i < kN; i++) yexp::register_counter(gap_names[i], &gap[i]);
    yexp::register_counter("gx2_skip_benign", &benign);
    yexp::register_counter("gx2_pm4_empty", &empty);
    yexp::register_counter("gx2_draws", &draws);
    yexp::thread_begin(yexp::kRoleMain, "main");
    CHECK(yexp::g_on);
    if (argc > 1) {  // a skip and no swap at all: the exit still says it
        gap[2] += 2;
        yexp::flush_final();
        CHECK(starting("[yexp] frame ").empty() && starting("[yexp] work ").empty());
        const auto f = starting("[yexp] gaps (final)");
        CHECK(f.size() == 1 && f[0] == "[yexp] gaps (final) swaps=0 gx2_skip_shader=2");
    } else {
        gap[1] += 5;  // before the first swap (boot): in the first window
        draws += 9;
        swaps(1);  // starts the first window
        benign += 7;
        empty += 3;
        draws += 100;
        swaps(4);  // window 1
        CHECK(starting("[yexp] work ").size() == 1);
        auto g = starting("[yexp] gaps (window)");
        CHECK(g.size() == 1 && g[0] == "[yexp] gaps (window) gx2_skip_gs=5");
        // the other counters start at the first swap
        CHECK(starting("[yexp] work ").size() == 1 && starting("[yexp] work ")[0].find(" gx2_draws=25.00") != std::string::npos);
        for (int i = 0; i < kN; i++) gap[i] += i + 1;
        benign += 1;
        swaps(4);  // window 2: every gap counter, raw
        g = starting("[yexp] gaps (window)");
        CHECK(g.size() == 2);
        std::string want = "[yexp] gaps (window)";
        for (int i = 0; i < kN; i++) want += std::string(" ") + gap_names[i] + "=" + std::to_string(i + 1);
        CHECK(g.size() == 2 && g[1] == want);
        // the gaps line stands before its window's work line
        size_t at_gaps = 0, at_work = 0;
        for (size_t i = 0; i < g_lines.size(); i++) {
            if (g_lines[i].rfind("[yexp] gaps ", 0) == 0) at_gaps = i;
            if (g_lines[i].rfind("[yexp] work ", 0) == 0) at_work = i;
        }
        CHECK(at_gaps && at_gaps < at_work);
        swaps(4);  // window 3: nothing
        CHECK(starting("[yexp] gaps (window)").size() == 2 && starting("[yexp] work ").size() == 3);
        CHECK(starting("[yexp] gaps (final)").empty());
        swaps(2);
        gap[4] += 1;
        benign += 1;
        const size_t before = g_lines.size();
        yexp::flush_final();  // one line and no other (no partial frame times)
        CHECK(g_lines.size() == before + 1 && g_lines.back() == "[yexp] gaps (final) swaps=2 gx2_skip_other=1");
        const auto f = starting("[yexp] frame ");
        CHECK(f.size() == 3 && f.front().find("swaps=1..5 n=4 ") != std::string::npos);
        gap[0] += 1;
        yexp::flush_final();  // once only, and later swaps print nothing
        swaps(9);
        CHECK(g_lines.size() == before + 1);
    }
    printf("test_gaps_window: %d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
