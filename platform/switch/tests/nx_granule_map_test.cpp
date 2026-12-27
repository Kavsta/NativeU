// nxm1: GranuleMap / commit_range (Horizon guest-window bookkeeping), synthetic, runs on the Mac build.
#include "nx/granule_map.h"

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

using nwii::nx::GranuleMap;
using nwii::nx::GranuleRun;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

int main() {
    constexpr uint64_t MiB = 1ull << 20;
    // A 4 GiB + 1 MiB window in 2 MiB granules (the memory.cpp arena) rounds up to 2049 granules.
    GranuleMap window((4096 + 1) * MiB, 2 * MiB);
    CHECK(window.granule_count() == 2049);
    CHECK(window.committed_bytes() == 0);

    GranuleMap map(64 * MiB, 2 * MiB);
    // [3 MiB, 7 MiB) touches granules 1..3
    auto runs = map.missing(3 * MiB, 4 * MiB);
    CHECK(runs.size() == 1 && runs[0] == (GranuleRun{1, 3}));
    CHECK(map.mark(runs[0]) == 3 && map.committed_bytes() == 6 * MiB);
    // a second mark of the same run adds nothing
    CHECK(map.mark(runs[0]) == 0 && map.committed_granules() == 3);
    // a range across committed granules splits into the gaps around them
    runs = map.missing(0, 10 * MiB);
    CHECK(runs.size() == 2 && runs[0] == (GranuleRun{0, 1}) && runs[1] == (GranuleRun{4, 1}));
    // zero size, past the end, clipped at the end
    CHECK(map.missing(5 * MiB, 0).empty());
    CHECK(map.missing(64 * MiB, 1).empty());
    runs = map.missing(63 * MiB, 10 * MiB);
    CHECK(runs.size() == 1 && runs[0] == (GranuleRun{31, 1}));
    // offset + size wrapping 2^64 is clipped, not looped
    runs = map.missing(62 * MiB, ~0ull);
    CHECK(runs.size() == 1 && runs[0] == (GranuleRun{31, 1}));

    // commit_range: commits only missing runs, in byte units, stops at the first failure
    std::vector<std::pair<uint64_t, uint64_t>> calls;
    bool ok = nwii::nx::commit_range(map, 0, 12 * MiB, [&](uint64_t at, uint64_t bytes) {
        calls.push_back({at, bytes});
        return true;
    });
    CHECK(ok && calls.size() == 2);
    CHECK(calls[0] == (std::pair<uint64_t, uint64_t>{0, 2 * MiB}));
    CHECK(calls[1] == (std::pair<uint64_t, uint64_t>{8 * MiB, 4 * MiB}));
    CHECK(map.committed_bytes() == 12 * MiB);
    int n = 0;
    ok = nwii::nx::commit_range(map, 20 * MiB, 8 * MiB, [&](uint64_t, uint64_t) { return ++n < 1; });
    CHECK(!ok && n == 1 && !map.committed(10));
    // nxfaultheap: committed_in counts whole granules overlapping the range
    CHECK(map.committed_in(0, 1) == 2 * MiB);                 // granule 0 committed
    CHECK(map.committed_in(MiB, 4 * MiB) == 6 * MiB);         // touches granules 0..2
    CHECK(map.committed_in(0, 0) == 0);
    CHECK(map.committed_in(1ull << 40, MiB) == 0);            // past the window
    {
        uint64_t sum = 0;
        for (uint64_t g = 0; g < map.granule_count(); ++g) sum += map.committed_in(g * 2 * MiB, 2 * MiB);
        CHECK(sum == map.committed_bytes());
    }
    // clear() releases
    map.clear({0, 6});
    CHECK(map.committed_bytes() == 0);

    // concurrent marks count each granule once
    GranuleMap shared(256 * MiB, 2 * MiB);
    std::vector<std::thread> threads;
    std::atomic<uint64_t> fresh{0};
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] { for (uint64_t g = 0; g < 128; ++g) fresh += shared.mark({g, 1}); });
    for (auto& t : threads) t.join();
    CHECK(fresh == 128 && shared.committed_granules() == 128);

    if (g_failures == 0) std::printf("nx_granule_map_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
