// nxsync: GPU busy % from command-buffer timestamps (nx/gpu_busy.h), synthetic timelines.
#include "nx/gpu_busy.h"

#include <cstdio>
#include <cstdlib>
#include <random>

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    using nwii::nx::gpubusy::Merge;
    using nwii::nx::gpubusy::busy_pct;
    require(nwii::nx::gpubusy::enabled_from_env("1") && !nwii::nx::gpubusy::enabled_from_env("0") &&
                !nwii::nx::gpubusy::enabled_from_env(nullptr) && !nwii::nx::gpubusy::enabled_from_env("11"), "word");
    {
        Merge m;  // disjoint submits: busy = sum
        m.add(100, 200);
        m.add(300, 450);
        require(m.busy_ns() == 250 && m.span_ns() == 250 && m.spans() == 2, "disjoint");
    }
    {
        Merge m;  // overlap (next top-of-pipe before previous end): counted once
        m.add(100, 300);
        m.add(200, 400);
        m.add(250, 350);  // inside
        require(m.busy_ns() == 300 && m.spans() == 3, "overlap counted once");
    }
    {
        Merge m;  // unwritten reports (0) and inverted pairs are ignored
        m.add(0, 50);
        m.add(90, 0);
        m.add(500, 400);
        m.add(10, 20);
        require(m.busy_ns() == 10 && m.bad() == 3, "bad pairs ignored");
    }
    require(busy_pct(50000000, 100.0) == 50.0 && busy_pct(200000000, 100.0) == 100.0 && busy_pct(1, 0.0) == 0.0,
            "percent");
    // random: union never exceeds the window, equals a brute-force bitmap
    std::mt19937 rng(23);
    for (int it = 0; it < 200; ++it) {
        Merge m;
        static bool cov[4000];
        for (bool& c : cov) c = false;
        uint64_t t = 1;
        for (int i = 0; i < 30; ++i) {
            t += rng() % 60;
            const uint64_t b = t, e = b + rng() % 120;
            if (e >= 4000) break;
            m.add(b, e);
            for (uint64_t x = b; x < e; ++x) cov[x] = true;
        }
        uint64_t n = 0;
        for (bool c : cov) n += c;
        require(m.busy_ns() == n, "union == brute force");
    }
    std::puts("nx_gpu_busy_test ok");
    return 0;
}
