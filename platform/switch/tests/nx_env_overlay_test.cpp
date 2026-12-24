// nxbest4: env overlay path rule (synthetic paths) + overlay-wins load order with a host env file.
#include "nx/env_overlay.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
// same parser rule as nx_platform.cpp load_env_file (KEY=VALUE, '#' comments, overwrite)
int load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return -1;
    int n = 0; char line[1024];
    while (std::fgets(line, sizeof line, f)) {
        std::string t(line);
        while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ')) t.pop_back();
        if (t.empty() || t[0] == '#') continue;
        const auto eq = t.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        setenv(t.substr(0, eq).c_str(), t.substr(eq + 1).c_str(), 1); ++n;
    }
    std::fclose(f);
    return n;
}
}  // namespace

int main() {
    using namespace nwii::nx::envov;
    check(overlay_path("sdmc:/switch/yoshi-best4-60/yoshi.nro", "/switch/nxport-yoshi") == "/switch/yoshi-best4-60/env.txt", "other folder -> overlay");
    check(overlay_path("/switch/yoshi-best4-60/yoshi.nro", "/switch/nxport-yoshi/") == "/switch/yoshi-best4-60/env.txt", "no device prefix");
    check(overlay_path("sdmc:/switch/nxport-yoshi/nxport-yoshi.nro", "/switch/nxport-yoshi").empty(), "same folder -> no double load");
    check(overlay_path("sdmc:/switch/nxport-yoshi//x.nro", "sdmc:/switch/nxport-yoshi").empty(), "same folder, slashes/prefix");
    check(overlay_path(nullptr, "/switch/nxport-yoshi").empty(), "no argv");
    check(overlay_path("", "/switch/nxport-yoshi").empty(), "empty argv");
    check(overlay_path("yoshi.nro", "/switch/nxport-yoshi").empty(), "no folder");
    check(overlay_path("sdmc:/x.nro", "/switch/nxport-yoshi").empty(), "root folder");
    check(folder_of("sdmc:/switch/a/b.nro") == "/switch/a", "folder_of");

    // load order: base then overlay, overlay keys win, missing overlay = no-op
    const std::string base = "nx_env_overlay_base.txt", ov = "nx_env_overlay_ov.txt";
    if (FILE* f = std::fopen(base.c_str(), "w")) { std::fputs("# base\nNXOV_A=1\nNXOV_B=base\n", f); std::fclose(f); }
    if (FILE* f = std::fopen(ov.c_str(), "w")) { std::fputs("NXOV_B=overlay\nNXOV_C=3\n", f); std::fclose(f); }
    check(load(base) == 2, "base keys");
    check(load(ov) == 2, "overlay keys");
    check(std::string(getenv("NXOV_A")) == "1", "base key kept");
    check(std::string(getenv("NXOV_B")) == "overlay", "overlay wins");
    check(std::string(getenv("NXOV_C")) == "3", "overlay-only key");
    check(load("nx_env_overlay_missing.txt") == -1, "missing overlay = no-op");
    check(std::string(getenv("NXOV_B")) == "overlay", "unchanged after missing");
    std::remove(base.c_str()); std::remove(ov.c_str());
    std::printf("nx_env_overlay_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
