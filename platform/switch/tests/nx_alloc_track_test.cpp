// nxm4: AllocTracker on synthetic allocations.
#include "nx/alloc_track.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    using namespace nwii::nx;
    static AllocTracker<1024> t(1000);
    char buf[64];
    t.record(buf, 999, 1);  // below the threshold: ignored
    CHECK(t.live() == 0);
    t.record(buf + 0, 5000, 0xA);
    t.record(buf + 1, 3000, 0xA);
    t.record(buf + 2, 9000, 0xB);
    t.record(buf + 3, 1000, 0xC);
    CHECK(t.live() == 4 && t.live_bytes() == 18000);
    AllocSite top[2];
    size_t n = t.top(top, 2);
    CHECK(n == 2);
    CHECK(top[0].caller == 0xB && top[0].bytes == 9000);
    CHECK(top[1].caller == 0xA && top[1].bytes == 8000 && top[1].count == 2);
    t.erase(buf + 2);
    t.erase(buf + 2);  // double erase is harmless
    t.erase(buf + 40);  // never recorded
    CHECK(t.live() == 3 && t.live_bytes() == 9000);
    n = t.top(top, 2);
    CHECK(top[0].caller == 0xA && top[0].bytes == 8000);
    // tombstones are reused and collisions probe on
    static char big[4096];
    static AllocTracker<8> small(1);
    for (int i = 0; i < 8; ++i) small.record(big + i * 16, 10, uintptr_t(i));
    CHECK(small.live() == 8);
    small.record(big + 200, 10, 99);
    CHECK(small.overflow() == 1);
    small.erase(big + 16);
    small.record(big + 300, 10, 7);
    CHECK(small.live() == 8 && small.overflow() == 1);
    if (g_failures == 0) std::printf("nx_alloc_track_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
