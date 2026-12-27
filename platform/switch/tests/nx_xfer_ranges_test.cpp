// nxxfer: nx/xfer_ranges.h range tracker (line widening, merge, one flush per merged range, clear per submit).
#undef NDEBUG
#include "nx/xfer_ranges.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace nwii::nx::xfer;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

struct Got {
    uintptr_t key;
    uint32_t off, len;
};

static std::vector<Got> run(RangeTracker& t) {
    std::vector<Got> g;
    t.flush([&](uintptr_t k, uint32_t o, uint32_t l) { g.push_back({k, o, l}); });
    return g;
}

int main() {
    {  // widening to cache lines, clipping to the block
        RangeTracker t;
        t.add(1, 10, 20, 4096);
        auto g = run(t);
        require(g.size() == 1 && g[0].off == 0 && g[0].len == 64, "widen to one line");
        t.add(1, 4090, 100, 4096);
        g = run(t);
        require(g.size() == 1 && g[0].off == 4032 && g[0].len == 64, "clip to block end");
        t.add(1, 5000, 10, 4096);
        t.add(1, 0, 0, 4096);
        require(t.pending() == 0, "out of block / empty ignored");
    }
    {  // overlap + touching merge, different blocks stay apart, flush once, cleared afterwards
        RangeTracker t;
        t.add(1, 0, 100, 1 << 20);     // lines 0..128
        t.add(1, 64, 200, 1 << 20);    // overlaps
        t.add(1, 256, 64, 1 << 20);    // touches the end of 0..256
        t.add(1, 1024, 64, 1 << 20);   // separate
        t.add(2, 0, 64, 1 << 20);      // other block
        auto g = run(t);
        require(g.size() == 3, "three merged ranges");
        require(g[0].key == 1 && g[0].off == 0 && g[0].len == 320, "merged 0..320");
        require(g[1].key == 1 && g[1].off == 1024 && g[1].len == 64, "separate range");
        require(g[2].key == 2 && g[2].len == 64, "other block");
        require(t.pending() == 0 && run(t).empty(), "cleared after flush");
    }
    {  // random: merged output covers exactly the union of the widened inputs, no overlaps, sorted
        std::mt19937 rng(11);
        for (int it = 0; it < 500; ++it) {
            RangeTracker t;
            std::vector<uint8_t> cover(8192, 0);
            for (int i = 0, n = 1 + rng() % 20; i < n; ++i) {
                const uint32_t off = rng() % 8192, len = 1 + rng() % 700;
                t.add(7, off, len, 8192);
                const uint32_t a = off & ~63u, b = std::min<uint32_t>(8192, ((std::min(off + len, 8192u)) + 63) & ~63u);
                for (uint32_t k = a; k < b; ++k) cover[k] = 1;
            }
            auto g = run(t);
            std::vector<uint8_t> got(8192, 0);
            uint32_t last_end = 0;
            bool first = true;
            for (auto& r : g) {
                require(first || r.off > last_end, "disjoint and not touching");
                first = false;
                last_end = r.off + r.len;
                for (uint32_t k = r.off; k < r.off + r.len; ++k) got[k] = 1;
            }
            require(got == cover, "union equals widened input");
        }
    }
    {  // counters and mbps
        RangeTracker t;
        t.add(1, 0, 64, 4096);
        t.add(1, 0, 64, 4096);
        run(t);
        require(t.added() == 2 && t.flushes() == 1, "counters");
        require(mbps(1000000, 1000000) > 999.0 && mbps(1000000, 1000000) < 1001.0, "mbps");
        require(mbps(5, 0) == 0.0, "mbps zero ns");
    }
    std::puts("nx_xfer_ranges_test OK");
    return 0;
}
