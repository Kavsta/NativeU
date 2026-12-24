// nxmembudget: memory governor on synthetic data: word parsing, accounting, pressure levels with hysteresis,
// trimmer order and stop rule, rate limit, LRU picking that never takes pinned / young / in-flight entries,
// cross-thread trim requests.
#include "runtime/mem_budget.h"

#include <cstdio>
#include <map>
#include <thread>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::runtime::membudget;

static void words() {
    CHECK(mode_from(nullptr) == Mode::off);
    CHECK(mode_from("") == Mode::off);
    CHECK(mode_from("0") == Mode::off);
    CHECK(mode_from("census") == Mode::census);
    CHECK(mode_from("1") == Mode::govern);
    CHECK(mode_from("govern") == Mode::govern);
    CHECK(mode_from("yes") == Mode::off);
    const Thresholds d = thresholds_from(nullptr);
    CHECK(d.low == 400 * kMiB && d.mid == 200 * kMiB && d.high == 100 * kMiB && d.hysteresis == 48 * kMiB);
    const Thresholds t = thresholds_from("600,300,150,32");
    CHECK(t.low == 600 * kMiB && t.mid == 300 * kMiB && t.high == 150 * kMiB && t.hysteresis == 32 * kMiB);
    const Thresholds t3 = thresholds_from("500,250,80");
    CHECK(t3.low == 500 * kMiB && t3.hysteresis == 48 * kMiB);
    CHECK(thresholds_from("100,200,300").low == 400 * kMiB);  // not decreasing: defaults
    CHECK(thresholds_from("abc").low == 400 * kMiB);
}

static void levels() {
    const Thresholds t;  // 400/200/100, hyst 48
    CHECK(next_level(1000 * kMiB, Level::ok, t) == Level::ok);
    CHECK(next_level(399 * kMiB, Level::ok, t) == Level::low);
    CHECK(next_level(199 * kMiB, Level::ok, t) == Level::mid);
    CHECK(next_level(99 * kMiB, Level::ok, t) == Level::high);   // straight to the worst level
    CHECK(next_level(0, Level::low, t) == Level::high);
    // hysteresis on the way back
    CHECK(next_level(120 * kMiB, Level::high, t) == Level::high);  // above 100 but below 148
    CHECK(next_level(150 * kMiB, Level::high, t) == Level::mid);   // past 148 -> mid (raw mid)
    CHECK(next_level(230 * kMiB, Level::mid, t) == Level::mid);    // below 248
    CHECK(next_level(250 * kMiB, Level::mid, t) == Level::low);
    CHECK(next_level(430 * kMiB, Level::low, t) == Level::low);    // below 448
    CHECK(next_level(460 * kMiB, Level::low, t) == Level::ok);
    CHECK(next_level(2000 * kMiB, Level::high, t) == Level::ok);   // big recovery: all the way
    CHECK(next_level(420 * kMiB, Level::high, t) == Level::low);   // past high+h and mid+h, not low+h
    // a sequence never flaps around a threshold
    Level l = Level::ok;
    int changes = 0;
    for (int i = 0; i < 100; ++i) {
        const uint64_t h = (i % 2) ? 395 * kMiB : 405 * kMiB;
        const Level n = next_level(h, l, t);
        changes += n != l;
        l = n;
    }
    CHECK(changes == 1 && l == Level::low);
    CHECK(min_age_for(Level::ok, 120) == 120);
    CHECK(min_age_for(Level::low, 120) == 60);
    CHECK(min_age_for(Level::mid, 120) == 15);
    CHECK(min_age_for(Level::high, 120) == 2);
    CHECK(min_age_for(Level::mid, 8) == 2);
}

static void accounting() {
    Governor g;
    uint64_t guest = 300 * kMiB;
    g.add_source("guest", [&] { return guest; });
    const size_t tex = g.add_counter("tex");
    g.charge(tex, 10 * kMiB);
    g.charge(tex, 6 * kMiB);
    g.credit(tex, 4 * kMiB);
    CHECK(g.source_bytes("tex") == 12 * kMiB);
    g.credit(tex, 100 * kMiB);  // never below zero
    CHECK(g.source_bytes("tex") == 0);
    g.charge(tex, kMiB / 2);
    CHECK(g.source_bytes("guest") == 300 * kMiB);
    CHECK(g.source_bytes("none") == 0);
    const std::string line = g.census_line();
    CHECK(line == "guest=300.0 tex=0.5 sum=300.5");
    guest = 0;
    CHECK(g.census_line() == "guest=0.0 tex=0.5 sum=0.5");
    // concurrent push accounting balances
    std::thread a([&] { for (int i = 0; i < 10000; ++i) g.charge(tex, 4096); });
    std::thread b([&] { for (int i = 0; i < 10000; ++i) g.charge(tex, 4096); });
    a.join();
    b.join();
    CHECK(g.source_bytes("tex") == kMiB / 2 + 2 * 10000 * 4096ull);
}

struct FakeCache {
    std::string name;
    uint64_t bytes;
    std::vector<std::string>* order;
    uint64_t take(uint64_t want) {
        order->push_back(name);
        const uint64_t got = std::min(want, bytes);
        bytes -= got;
        return got;
    }
};

static void governor_order() {
    std::vector<std::string> order;
    FakeCache staging{"staging", 30 * kMiB, &order}, tex{"tex", 500 * kMiB, &order}, ring{"ring", 50 * kMiB, &order};
    Governor g;
    g.set_mode(Mode::govern);
    g.add_trimmer("staging", Level::low, [&](uint64_t w, Level) { return staging.take(w); });
    g.add_trimmer("tex", Level::low, [&](uint64_t w, Level) { return tex.take(w); });
    g.add_trimmer("ring", Level::high, [&](uint64_t w, Level) { return ring.take(w); });

    auto s = g.step(1000 * kMiB, 1000);  // ok: nothing runs
    CHECK(s.level == Level::ok && !s.trimmed && order.empty());

    s = g.step(380 * kMiB, 1100);  // low: want 448-380 = 68: staging 30 then tex 38; ring (high only) skipped
    CHECK(s.level == Level::low && s.trimmed);
    CHECK(s.want == 68 * kMiB && s.freed == 68 * kMiB);
    CHECK(order.size() == 2 && order[0] == "staging" && order[1] == "tex");
    CHECK(staging.bytes == 0 && tex.bytes == 462 * kMiB);

    order.clear();
    s = g.step(380 * kMiB, 1200);  // same level inside the interval (250 ms): no trimming
    CHECK(s.level == Level::low && !s.trimmed && order.empty());

    s = g.step(90 * kMiB, 1210);  // worse level: trims at once, ring now allowed (want 358)
    CHECK(s.level == Level::high && s.trimmed);
    CHECK(order.size() == 2 && order[0] == "staging" && order[1] == "tex");  // tex alone covers it: ring not asked
    CHECK(tex.bytes == 104 * kMiB);

    order.clear();
    tex.bytes = 0;
    s = g.step(90 * kMiB, 1500);  // nothing left in staging/tex: the ring is asked last
    CHECK(order.size() == 3 && order[2] == "ring" && s.freed == 50 * kMiB);

    order.clear();
    s = g.step(1000 * kMiB, 1600);
    CHECK(s.level == Level::ok && order.empty());
    const std::string tl = g.trim_line();
    CHECK(tl.find("trims=3") == 0);
    CHECK(tl.find("ring:1/50.0") != std::string::npos);

    // census mode: levels tracked, nothing trimmed
    Governor c;
    c.set_mode(Mode::census);
    int calls = 0;
    c.add_trimmer("x", Level::low, [&](uint64_t, Level) { ++calls; return uint64_t{0}; });
    s = c.step(50 * kMiB, 1);
    CHECK(s.level == Level::high && !s.trimmed && calls == 0);
}

static void lru() {
    // id, bytes, last_use, fence, pinned
    std::vector<Candidate> c = {
        {1, 10, 100, 0, false},
        {2, 10, 10, 0, true},     // oldest but pinned: never
        {3, 10, 20, 9, false},    // old but its submit (fence 9) is still in flight
        {4, 10, 30, 0, false},
        {5, 10, 195, 0, false},   // young
        {6, 10, 40, 5, false},    // fence 5 completed
    };
    auto v = pick_lru(c, 25, 200, 50, /*completed_fence=*/5);
    CHECK((v == std::vector<uint64_t>{4, 6, 1}));
    for (uint64_t id : v) CHECK(id != 2 && id != 3 && id != 5);
    v = pick_lru(c, 1000, 200, 50, 5);  // wants everything: still only the safe ones
    CHECK((v == std::vector<uint64_t>{4, 6, 1}));
    v = pick_lru(c, 1000, 200, 2, 100);  // fence 9 done now, min_age 2: 3 and 5 too, never 2
    CHECK((v == std::vector<uint64_t>{3, 4, 6, 1, 5}));
    CHECK(pick_lru(c, 0, 200, 0, 100).empty());
    CHECK(pick_lru({}, 10, 200, 0, 100).empty());
    // random fuzz: the invariants hold for any input
    uint64_t seed = 12345;
    auto rnd = [&] { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return seed >> 33; };
    for (int round = 0; round < 2000; ++round) {
        std::vector<Candidate> r;
        const int n = int(rnd() % 40);
        for (int i = 0; i < n; ++i)
            r.push_back({uint64_t(i), 1 + rnd() % 100, rnd() % 1000, rnd() % 4 == 0 ? rnd() % 50 : 0, rnd() % 5 == 0});
        const uint64_t now = 1000, age = rnd() % 300, done = rnd() % 50, want = rnd() % 2000;
        const auto out = pick_lru(r, want, now, age, done);
        uint64_t got = 0, prev_use = 0;
        for (uint64_t id : out) {
            const auto& e = r[id];
            CHECK(!e.pinned);
            CHECK(e.fence <= done);
            CHECK(now >= e.last_use + age);
            CHECK(e.last_use >= prev_use);
            prev_use = e.last_use;
            got += e.bytes;
        }
        if (!out.empty()) CHECK(got - r[out.back()].bytes < want);  // stops once want is reached
    }
}

static void requests() {
    TrimRequest r;
    uint64_t w = 0;
    Level l = Level::ok;
    CHECK(!r.take(w, l));
    r.post(64 * kMiB, Level::mid);
    CHECK(r.pending());
    CHECK(r.take(w, l) && w == 64 * kMiB && l == Level::mid);
    CHECK(!r.pending() && !r.take(w, l));  // taken once
    r.report_released(10);
    r.report_released(5);
    CHECK(r.released() == 15);
    r.publish_bytes(77);
    CHECK(r.bytes() == 77);
    // posted from one thread, taken on another
    std::thread t([&] { r.post(3, Level::high); });
    t.join();
    CHECK(r.take(w, l) && w == 3 && l == Level::high);
}

static void host_budget() {
    CHECK(budget_from(nullptr, 16 * 1024 * kMiB) == 8 * 1024 * kMiB);  // default: half the RAM
    CHECK(budget_from("", 16 * 1024 * kMiB) == 8 * 1024 * kMiB);
    CHECK(budget_from("6000", 16 * 1024 * kMiB) == 6000 * kMiB);
    CHECK(budget_from("0", 8 * 1024 * kMiB) == 4 * 1024 * kMiB);
    CHECK(headroom_of(1000, 400) == 600);
    CHECK(headroom_of(400, 1000) == 0);
#if defined(__APPLE__) && !defined(NWIIU_PLATFORM_SWITCH)
    const uint64_t fp = host_footprint();
    CHECK(fp > kMiB && fp < host_physical());
    std::vector<uint8_t> big(64 * kMiB, 1);  // touched: the footprint grows
    asm volatile("" : : "r"(big.data()) : "memory");
    CHECK(host_footprint() >= fp + 48 * kMiB);
#endif
}

int main() {
    host_budget();
    words();
    levels();
    accounting();
    governor_order();
    lru();
    requests();
    if (g_failures == 0) std::printf("mem_budget_test: PASS\n");
    return g_failures == 0 ? 0 : 1;
}
