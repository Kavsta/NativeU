// SPDX-License-Identifier: MPL-2.0
// (swhd-base shared2) Host test of yexp_run_place.h: a player build (YEXP_DEV_TOOLS=OFF) never makes a run folder under
// sdmc:/nxport/runs and keeps one log name across boots; a developer build makes one folder per boot. Also checks that
// yexp_main.cpp's switch_start() takes its places from run_place() (no hand-made runs/yexp- path left there).
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include "yexp_run_place.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

int main(int argc, char** argv) {
    using yexp::run_place;
    const std::string home = "sdmc:/switch/yexp";
    // player build: same file every boot, never below the runs root
    const auto p1 = run_place(false, home, "1000"), p2 = run_place(false, home, "2000");
    CHECK(!p1.runFolder && !p2.runFolder);
    CHECK(p1.dir == home + "/logs" && p1.log == "yexp.log");
    CHECK(p1.dir == p2.dir && p1.log == p2.log);  // rolling: one file
    CHECK(p1.dir.find("nxport") == std::string::npos);
    CHECK(!run_place(false, home, "3000", false).runFolder);
    // developer build: a folder per boot, fallback a per-boot file in <home>/logs
    const auto d1 = run_place(true, home, "1000"), d2 = run_place(true, home, "2000");
    CHECK(d1.runFolder && d1.dir == "sdmc:/nxport/runs/yexp-1000" && d1.log == "yexp.log" && d1.dir != d2.dir);
    const auto f = run_place(true, home, "1000", false);
    CHECK(!f.runFolder && f.dir == home + "/logs" && f.log == "yexp-1000.log");
    if (argc > 1) {  // the boot code uses it
        std::ifstream in(argv[1]);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string m = ss.str();
        CHECK(m.find("yexp::run_place(YEXP_DEV_TOOLS, home, stamp)") != std::string::npos);
        CHECK(m.find("\"sdmc:/nxport/runs/yexp-\"") == std::string::npos);
        CHECK(m.find("mkdir(\"sdmc:/nxport/runs\"") == std::string::npos);
        CHECK(m.find("if (place.runFolder) {") != std::string::npos);
        // the fs guard allows a mkdir only below home or the run folder: the run folder is set before its mkdir
        const size_t set = m.find("yexp::set_run_dir(place.dir);  // before the mkdir"), mk = m.find("mkdir(place.dir.c_str(), 0777) != 0");
        CHECK(set != std::string::npos && mk != std::string::npos && set < mk);
    }
    if (g_fail) { std::fprintf(stderr, "%d checks failed\n", g_fail); return 1; }
    std::printf("run place: all checks passed\n");
    return 0;
}
