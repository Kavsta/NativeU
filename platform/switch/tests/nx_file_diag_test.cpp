// nxshade: DKSH open diagnostics helpers (synthetic values).
#undef NDEBUG
#include "nx/file_diag.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::filediag;
    char b[64];
    format_result(0x202, b, sizeof b);  // fs (module 2) PathNotFound (desc 1)
    require(std::string(b) == "2002-0001 (0x00000202)", "PathNotFound");
    format_result(0x1a3e02, b, sizeof b);  // module 2, desc 3359
    require(std::string(b) == "2002-3359 (0x001a3e02)", "fs desc 3359");
    format_result(0, b, sizeof b);
    require(std::string(b) == "2000-0000 (0x00000000)", "success");

    require(std::string(device_path("sdmc:/switch/x.dksh")) == "/switch/x.dksh", "strip sdmc:");
    require(std::string(device_path("/switch/x.dksh")) == "/switch/x.dksh", "plain path kept");
    require(std::string(device_path("romfs:/x")) == "romfs:/x", "other device kept");

    OpenStats s;
    require(!s.note(1000, true), "fast open not logged");
    int logged = 0;
    for (int i = 0; i < 250; ++i) logged += s.note(60000, i % 2 == 0) ? 1 : 0;
    require(s.opens == 251 && s.slow == 250 && s.fails == 125, "counters");
    require(logged == 12, "first 10 slow + slow #100 + #200");
    require(s.max_us == 60000 && s.mean_us() == (1000 + 250ull * 60000) / 251, "max/mean");
    OpenStats e;
    require(e.mean_us() == 0, "empty mean");
    std::puts("nx_file_diag_test: ok");
    return 0;
}
