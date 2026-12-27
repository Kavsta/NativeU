// best7x nxentrylog: entry name -> archive directory name.
#undef NDEBUG
#include "nx/entry_logs.h"

#include <cstdio>
#include <string>

using namespace nwii::nx::entrylog;
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    CHECK(dir_name(nullptr) == "main");
    CHECK(dir_name("") == "main");
    CHECK(dir_name("pipe") == "pipe");
    CHECK(dir_name("gpu768") == "gpu768");
    CHECK(dir_name("s-main_2") == "s-main_2");
    CHECK(dir_name("../evil") == "___evil");       // no path escape
    CHECK(dir_name("a b/c") == "a_b_c");
    CHECK(dir_name("pipe\n") == "pipe");           // entry.txt line end
    CHECK(dir_name(std::string(80, 'x').c_str()).size() == 32);
    CHECK(sizeof(kFiles) / sizeof(kFiles[0]) == 6);
    CHECK(file_for("yoshi_log.txt", "yoshi") == "yoshi_log.txt");   // first port unchanged
    CHECK(file_for("yoshi_log.txt", "pmcs") == "pmcs_log.txt");     // pmcs13: Color Splash NRO
    CHECK(file_for("stderr.txt", "pmcs") == "stderr.txt");
    CHECK(file_for("yoshi_log.txt", "") == "yoshi_log.txt");
    // pmcsb31: entry.txt per title. Yoshi writes the bare entry name (byte-identical); another title writes
    // "<slug>-<entry>" plus its title log on line 2, so its runs never land in Yoshi's runs/<entry>/.
    CHECK(state_text("pipe", "yoshi") == "pipe");
    CHECK(state_text(nullptr, "yoshi") == "main");
    CHECK(state_text(nullptr, "") == "main");
    CHECK(state_text(nullptr, "pmcs") == "pmcs-main\npmcs_log.txt");
    CHECK(state_text("gpu768", "pmcs") == "pmcs-gpu768\npmcs_log.txt");
    // The files to move belong to the PREVIOUS run's title (its log name from line 2; none = the first port).
    {
        const auto y = previous_run("pipe");  // a Yoshi run (old entry.txt)
        CHECK(y.dir == "pipe");
        CHECK(y.files.size() == 6);
        for (size_t i = 0; i < 6 && i < y.files.size(); ++i) CHECK(y.files[i] == kFiles[i]);  // same set, same order
        const auto y2 = previous_run("pipe\n");
        CHECK(y2.dir == "pipe" && y2.files.size() == 6 && y2.files[2] == "yoshi_log.txt");
        const auto p = previous_run("pmcs-main\npmcs_log.txt");
        CHECK(p.dir == "pmcs-main");
        CHECK(p.files.size() == 6 && p.files[2] == "pmcs_log.txt" && p.files[1] == "stderr.txt");
        const auto e = previous_run("");
        CHECK(e.dir == "main" && e.files.size() == 6 && e.files[2] == "yoshi_log.txt");
        const auto bad = previous_run("pmcs-main\n../evil_log.txt");  // no path escape: falls back to the first port
        CHECK(bad.files.size() == 6 && bad.files[2] == "yoshi_log.txt");
        const auto odd = previous_run("pmcs-main\nstderr.txt");       // line 2 must name a *_log.txt
        CHECK(odd.files[2] == "yoshi_log.txt");
        // the round trip: what a title writes is what the next start reads
        const auto rt = previous_run(state_text("s1", "pmcs").c_str());
        CHECK(rt.dir == "pmcs-s1" && rt.files[2] == "pmcs_log.txt");
        const auto ry = previous_run(state_text("s1", "yoshi").c_str());
        CHECK(ry.dir == "s1" && ry.files[2] == "yoshi_log.txt");
    }
    if (g_failures) { std::fprintf(stderr, "nx_entry_logs_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_entry_logs_test ok");
    return 0;
}
