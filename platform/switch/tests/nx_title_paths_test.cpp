// pmnx: per-title SD layout (nx/title_paths.h) on a synthetic file system: env override, .wua, the build default RPX,
// a single other RPX, none / several, and the Yoshi paths staying what they were.
#include "nx/title_paths.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

// The NRO defines slug() in nx_platform.cpp from the build; the test fixes it.
const char* nwii::nx::title::slug() { return "pmcs"; }

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using namespace nwii::nx::title;
    std::set<std::string> files;
    std::vector<std::string> rpx_in_code;
    auto exists = [&](const std::string& p) { return files.count(p) != 0; };
    auto list = [&](const std::string&) { return rpx_in_code; };

    // layout
    CHECK(root_for("yoshi") == "/switch/nxport-yoshi");
    CHECK(log_file_for("yoshi", "log.txt") == "sdmc:/nxport/yoshi_log.txt");
    CHECK(log_file_for("yoshi", "boot.txt") == "sdmc:/nxport/yoshi_boot.txt");
    CHECK(root() == "/switch/nxport-pmcs");
    CHECK(path("env.txt") == "/switch/nxport-pmcs/env.txt");
    CHECK(log_file("log.txt") == "sdmc:/nxport/pmcs_log.txt");
    // pmcsb31: the picker (profiles/ + env.txt base) and the splash follow the title; Yoshi stays where it was
    CHECK(picker_root_for("yoshi") == "/switch/nxport-yoshi");
    CHECK(picker_root() == "/switch/nxport-pmcs");
    CHECK(splash_file_for("yoshi") == "/switch/nxport-yoshi/splash.img");
    CHECK(splash_file() == "/switch/nxport-pmcs/splash.img");

    // Yoshi: the build default under content/code (unchanged behaviour)
    files = {"/switch/nxport-yoshi/content/code/pj023.rpx"};
    rpx_in_code = {"pj023.rpx"};
    auto in = resolve_input("/switch/nxport-yoshi", nullptr, "pj023.rpx", exists, list);
    CHECK(in.rpx == "/switch/nxport-yoshi/content/code/pj023.rpx");
    CHECK(in.title_root == "/switch/nxport-yoshi/content");
    CHECK(!in.wua && in.error.empty());

    // a title whose RPX has another name: the only .rpx in code/
    files = {};
    rpx_in_code = {"main.rpx"};
    in = resolve_input("/switch/nxport-pmcs", nullptr, "pj023.rpx", exists, list);
    CHECK(in.rpx == "/switch/nxport-pmcs/content/code/main.rpx" && in.error.empty());
    CHECK(in.title_root == "/switch/nxport-pmcs/content");

    // the build default wins over the directory listing
    files = {"/switch/nxport-pmcs/content/code/main.rpx"};
    rpx_in_code = {"main.rpx", "other.rpx"};
    in = resolve_input("/switch/nxport-pmcs", nullptr, "main.rpx", exists, list);
    CHECK(in.rpx == "/switch/nxport-pmcs/content/code/main.rpx" && in.error.empty());

    // several and none: an error, the default path kept for the loader's message
    files = {};
    in = resolve_input("/switch/nxport-pmcs", nullptr, "main.rpx", exists, list);
    CHECK(!in.error.empty() && in.rpx == "/switch/nxport-pmcs/content/code/main.rpx");
    rpx_in_code = {};
    in = resolve_input("/switch/nxport-pmcs", nullptr, "", exists, list);
    CHECK(!in.error.empty());

    // a .wua beside the folder is preferred (the archive is the title root)
    files = {"/switch/nxport-pmcs/content.wua", "/switch/nxport-pmcs/content/code/main.rpx"};
    in = resolve_input("/switch/nxport-pmcs", nullptr, "main.rpx", exists, list);
    CHECK(in.wua && in.rpx == "/switch/nxport-pmcs/content.wua" && in.title_root == in.rpx);

    // NWIIU_NX_RPX wins: a plain RPX (root = two levels up) or a .wua
    in = resolve_input("/switch/nxport-pmcs", "/x/t/code/a.rpx", "main.rpx", exists, list);
    CHECK(!in.wua && in.rpx == "/x/t/code/a.rpx" && in.title_root == "/x/t");
    in = resolve_input("/switch/nxport-pmcs", "/x/game.wua", "main.rpx", exists, list);
    CHECK(in.wua && in.title_root == "/x/game.wua");
    in = resolve_input("/switch/nxport-pmcs", "", "main.rpx", exists, list);  // empty = unset
    CHECK(in.wua);

    if (g_failures == 0) std::printf("nx_title_paths_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
