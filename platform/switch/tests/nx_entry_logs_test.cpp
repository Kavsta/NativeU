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
    if (g_failures) { std::fprintf(stderr, "nx_entry_logs_test: %d failures\n", g_failures); return 1; }
    std::puts("nx_entry_logs_test ok");
    return 0;
}
