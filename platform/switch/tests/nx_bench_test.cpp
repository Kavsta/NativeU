// nxperf: bench row formatting + fingerprint (synthetic windows).
#undef NDEBUG
#include "nx/bench.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static void require(bool c, const char* m) {
    if (!c) { std::fprintf(stderr, "FAIL: %s\n", m); std::exit(1); }
}

int main() {
    using namespace nwii::nx::bench;
    Window w;
    w.swap_end = 300; w.frames = 300; w.wall_ms = 300 * 20.0; w.guest_ms = 300 * 12.0; w.present_ms = 300 * 6.0;
    w.draw_ms = 300 * 3.0; w.instructions = 300ull * 2'000'000; w.dispatches = 300ull * 50'000; w.fallbacks = 300ull * 7;
    uint64_t fp = kFnvOffset;
    const std::string a = row("A", w, fp);
    require(a.rfind("A,300,300,20.000,12.000,6.000,3.000,2.000,50.00,7.0,", 0) == 0, a.c_str());
    require(fp != kFnvOffset, "fingerprint advances");
    // Same windows in a fresh state give the same fingerprint (A/B gate), different counters give another.
    uint64_t fp2 = kFnvOffset;
    row("B", w, fp2);
    require(fp2 == fp, "tag and timings do not enter the fingerprint");
    Window w2 = w; w2.fallbacks += 1;
    uint64_t fp3 = kFnvOffset;
    row("A", w2, fp3);
    require(fp3 != fp, "a counter difference changes the fingerprint");
    // Timing noise does not change it.
    Window w3 = w; w3.wall_ms *= 1.3; w3.guest_ms *= 0.9;
    uint64_t fp4 = kFnvOffset;
    row("A", w3, fp4);
    require(fp4 == fp, "timing noise is outside the fingerprint");
    Window empty;
    uint64_t fp5 = kFnvOffset;
    require(row("A", empty, fp5).empty() && fp5 == kFnvOffset, "empty window: no row, fingerprint untouched");
    require(std::string(csv_header()).find("fp") != std::string::npos, "header");
    return 0;
}
