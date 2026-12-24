// nxgate (2026-12-23): malloc-lock census pure logic (nx/lock_census.h): caller table under concurrent inserts,
// top-k order, line format, counters reset per line.
#undef NDEBUG
#include "nx/lock_census.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace lc = nwii::nx::lockcensus;

int main() {
    // concurrent adds: 4 threads x 20000 on 8 callers -> exact counts
    lc::CallerTable<64> t;
    std::vector<std::thread> ts;
    for (int k = 0; k < 4; ++k)
        ts.emplace_back([&t, k] {
            for (int i = 0; i < 20000; ++i) t.add(0x1000 + 0x10 * (i % 8), static_cast<uint8_t>(k % 2 ? 3 : 1));
        });
    for (auto& th : ts) th.join();
    lc::CallerTable<64>::Entry top[20]{};
    const size_t n = t.take_top(top, 20);
    uint64_t sum = 0;
    for (size_t i = 0; i < n; ++i) sum += top[i].n;
    assert(n == 16 && sum == 80000);  // 8 callers x 2 roles
    for (size_t i = 1; i < n; ++i) assert(top[i - 1].n >= top[i].n);
    assert(t.take_top(top, 20) == 0);  // counts cleared, keys kept
    t.add(0x1000, 1);
    assert(t.take_top(top, 20) == 1 && top[0].caller == 0x1000 && top[0].role == 1 && top[0].n == 1);
    // overflow: a tiny table fills its probe window
    lc::CallerTable<16> small;
    for (uintptr_t c = 1; c <= 64; ++c) small.add(c * 0x40, 0);
    lc::CallerTable<16>::Entry e[16]{};
    assert(small.take_top(e, 16) == 16 && small.take_overflow() == 48);

    // line: per-role counters per frame, top callers as offsets from the base
    std::array<lc::RoleCounters, lc::kRoles> roles;
    roles[lc::kGuest].calls = 300;
    roles[lc::kGuest].contended = 30;
    roles[lc::kGuest].contended_ticks = 19200 * 3;  // 3 ms
    roles[lc::kGuest].news = 120;
    roles[lc::kRender].calls = 60;
    lc::CallerTable<64> c;
    for (int i = 0; i < 9; ++i) c.add(0x5000 + 0x40, lc::kGuest);
    for (int i = 0; i < 3; ++i) c.add(0x5000 + 0x80, lc::kRender);
    const std::string line = lc::format_line(roles, c, 3, 0x5000);
    std::printf("%s\n", line.c_str());
    assert(line.find(" malloc=guest:100/10.0/1.000/new40,render:20/0.0/0.000/new0") != std::string::npos);
    assert(line.find(" new_top=+0x40:guest:3.0,+0x80:render:1.0") != std::string::npos);
    const std::string again = lc::format_line(roles, c, 1, 0x5000);
    assert(again.find(" malloc=- new_top=-") != std::string::npos);  // reset after a line
    std::printf("nx_lock_census_test: ok\n");
    return 0;
}
