// nxcensus2: nx/alloc_census.h - the word, bucket edges, cross-role frees from two threads, the site table with 10k
// synthetic sites (no overflow), per-frame line format and reset, the frame walk.
#include <cassert>
#include <cstdio>
#include <memory>
#include <string>
#include <random>
#include <thread>
#include <unordered_map>
#include <vector>

#include "nx/alloc_census.h"
#include "nx/alloc_census_hooks.h"

namespace ac = nwii::nx::acensus;
namespace lc = nwii::nx::lockcensus;

static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

int main() {
    // word: only "2"; the hooks are off until the platform switches them on (no line, no counters touched)
    assert(!ac::word_on(nullptr) && !ac::word_on("") && !ac::word_on("0") && !ac::word_on("1") && ac::word_on("2"));
    // nxallocgrow: "3" = census + live table; "2" stays without it
    assert(ac::word_on("3") && ac::live_word("3") && !ac::live_word("2") && !ac::live_word(nullptr) && !ac::word_on("4"));
    assert(!ac::on());

    const size_t edges[][2] = {{0, 0},          {64, 0},           {65, 1},      {503, 1},           {504, 2},
                               {4096, 2},       {4097, 3},         {65536, 3},   {65537, 4},         {1u << 20, 4},
                               {(1u << 20) + 1, 5}};
    for (const auto& e : edges) assert(ac::bucket_of(e[0]) == e[1]);
    assert(ac::req_of(503) == ac::kReqSmall && ac::req_of(504) == ac::kReqMid && ac::req_of(4096) == ac::kReqMid &&
           ac::req_of(4097) == ac::kReqBig);

    auto c = std::make_unique<ac::Census>();
    // two threads: guest allocates, render frees (all cross); render allocates and frees its own (none cross)
    {
        std::vector<std::unique_ptr<char[]>> g, r;
        for (int i = 0; i < 600; ++i) g.emplace_back(new char[32]), r.emplace_back(new char[32]);
        std::thread a([&] {
            for (auto& p : g) c->on_alloc(lc::kGuest, 32, p.get(), 0x100, 0x200);
        });
        a.join();
        std::thread b([&] {
            for (auto& p : r) c->on_alloc(lc::kRender, 600, p.get(), 0x300, 0x400);
            for (auto& p : g) c->on_free(lc::kRender, p.get());
            for (auto& p : r) c->on_free(lc::kRender, p.get());
            int stranger = 0;
            c->on_free(lc::kRender, &stranger);  // never seen: counted as a free, not as known
            c->on_free(lc::kRender, nullptr);
        });
        b.join();
        c->on_newlib(lc::kRender, ac::kReqBig, static_cast<uint64_t>(lc::kTicksPerMs * 30));
        const std::string line = c->format_lines(300);
        assert(has(line, "acensus: swap=300 frames=300"));
        assert(has(line, " guest=2.0/0.0/0.0/0.0/0.0/0.0 f=0.0"));
        assert(has(line, " render=0.0/0.0/2.0/0.0/0.0/0.0 f=4.0 xfree=2.0/4.0 nlms=0.000/0.000/0.100/0.000"));
        assert(has(line, "acensus-top: swap=300 guest +0x100+0x200:2.0/0.0/0.0\n"));
        assert(has(line, "acensus-big: swap=300 render +0x300+0x400:2.0/2.0/0.0\n"));
        assert(!has(line, "acensus-big: swap=300 guest"));
        assert(has(line, " sites=2 over=0\n"));
        // next window: counts start again
        const std::string again = c->format_lines(600);
        assert(!has(again, "guest") && !has(again, "render") && has(again, "sites=2 over=0"));
    }

    // 10k synthetic sites from 4 threads (7 roles), all kept
    {
        std::vector<std::thread> t;
        for (int k = 0; k < 4; ++k)
            t.emplace_back([&c] {
                for (uint32_t i = 0; i < 10000; ++i)
                    c->on_alloc(static_cast<uint8_t>(i % ac::kRoles), 16, nullptr, 0x1000 + 4 * i, 0x900000 + 8 * i);
            });
        for (auto& x : t) x.join();
        const std::string line = c->format_lines(900);
        assert(c->overflow() == 0);
        assert(c->sites_used() == 10002);
        assert(has(line, "over=0"));
    }
    // a table that is too small says so
    {
        auto s = std::make_unique<ac::SiteTable<64>>();
        for (uint32_t i = 0; i < 100; ++i) s->add(1, 4 * (i + 1), 0, 8);
        assert(s->used() == 64 && s->take_overflow() == 36 && s->take_overflow() == 0);
    }
    // frame walk over synthetic records
    {
        alignas(16) uintptr_t st[8] = {};
        const uintptr_t sp = reinterpret_cast<uintptr_t>(&st[0]);
        st[0] = reinterpret_cast<uintptr_t>(&st[2]), st[1] = 0xA;
        st[2] = reinterpret_cast<uintptr_t>(&st[4]), st[3] = 0xB;
        st[4] = 0, st[5] = 0xC;
        uintptr_t ra[4]{};
        assert(ac::walk_frames(sp, sp, ra, 3) == 3 && ra[0] == 0xA && ra[1] == 0xB && ra[2] == 0xC);
        assert(ac::walk_frames(sp, sp, ra, 2) == 2);
        st[2] = sp;  // not ascending
        assert(ac::walk_frames(sp, sp, ra, 3) == 2);
        assert(ac::walk_frames(sp + 8, sp, ra, 3) == 0);        // misaligned
        assert(ac::walk_frames(sp - 32, sp, ra, 3) == 0);       // below the stack pointer
        assert(ac::walk_frames(sp + (2u << 20), sp, ra, 3) == 0);  // too far
    }
    // nxallocgrow: LiveTable against a reference map, random insert / take (backward-shift delete keeps every
    // remaining entry findable)
    {
        auto t = std::make_unique<ac::LiveTable<4, 1024>>();
        std::unordered_map<uintptr_t, int32_t> ref;
        std::mt19937_64 rng(7);
        std::vector<uintptr_t> keys;
        for (int step = 0; step < 200000; ++step) {
            const bool add = keys.empty() || (ref.size() < 3000 && (rng() & 1));
            if (add) {
                const uintptr_t p = (rng() & 0xFFFFFFFFF0ull) | 0x10;
                ac::LiveTable<4, 1024>::Ent old{};
                if (t->insert(reinterpret_cast<void*>(p), step & 0xFFFF, 16, &old)) {
                    assert((old.p != 0) == (ref.count(p) != 0));
                    if (!ref.count(p)) keys.push_back(p);
                    ref[p] = step & 0xFFFF;
                }
            } else {
                const size_t k = rng() % keys.size();
                const uintptr_t p = keys[k];
                keys[k] = keys.back();
                keys.pop_back();
                ac::LiveTable<4, 1024>::Ent e{};
                assert(t->take(reinterpret_cast<void*>(p), &e) && e.site == ref[p] && e.p == p);
                ref.erase(p);
                assert(!t->take(reinterpret_cast<void*>(p), &e));
            }
        }
        assert(t->used() == ref.size());
        for (const auto& [p, site] : ref) {
            ac::LiveTable<4, 1024>::Ent e{};
            assert(t->take(reinterpret_cast<void*>(p), &e) && e.site == site);
        }
        assert(t->used() == 0);
        // full shard refuses (7/8), counted
        auto small = std::make_unique<ac::LiveTable<1, 64>>();
        ac::LiveTable<1, 64>::Ent old{};
        int ok = 0;
        for (uintptr_t i = 1; i <= 100; ++i) ok += small->insert(reinterpret_cast<void*>(i << 4), 0, 8, &old);
        assert(ok == 56 && small->over() == 44);
    }
    // nxallocgrow: synthetic 10 000-frame feed, 4 threads: a leaking site (render, 10 kept per frame) shows as the
    // top grower with ~linear live count; a balanced site (guest, alloc + free each frame, freed by another role)
    // never shows growth; the live total of the balanced role stays ~0.
    {
        auto lc2 = std::make_unique<ac::Census>(true);
        assert(lc2->live());
        uintptr_t next = 0x100000;
        auto addr = [&next] { return next += 0x40; };
        std::vector<uintptr_t> pending;
        std::string last;
        for (int frame = 1; frame <= 10000; ++frame) {
            for (int i = 0; i < 10; ++i) lc2->on_alloc(lc::kRender, 96, reinterpret_cast<void*>(addr()), 0x4440, 0x5550);
            pending.clear();
            for (int i = 0; i < 40; ++i) {
                pending.push_back(addr());
                lc2->on_alloc(lc::kGuest, 200, reinterpret_cast<void*>(pending.back()), 0x6660, 0x7770);
            }
            std::thread fr([&] {
                for (uintptr_t p : pending) lc2->on_free(lc::kRender, reinterpret_cast<void*>(p));
            });
            fr.join();
            if (frame % 2500 == 0) last = lc2->format_lines(static_cast<uint64_t>(frame));
        }
        // last window: 2500 frames x 10 = 25 000 new render blocks, estimate within 15 %
        const size_t at = last.find("acensus-live: swap=10000 render n=");
        assert(at != std::string::npos);
        const size_t site = last.find("+0x4440+0x5550:", at);
        assert(site != std::string::npos);
        long long ln = 0, lkb = 0, d = 0;
        assert(std::sscanf(last.c_str() + site, "+0x4440+0x5550:%lld/%lld/%lld", &ln, &lkb, &d) == 3);
        assert(d > 25000 * 85 / 100 && d < 25000 * 115 / 100);
        assert(ln > 100000 * 85 / 100 && ln < 100000 * 115 / 100);
        assert(lkb > 9375 * 85 / 100 && lkb < 9375 * 115 / 100);
        std::string live_lines;  // only the acensus-live: lines (acensus-top lists every site)
        for (size_t q = last.find("acensus-live:"); q != std::string::npos; q = last.find("acensus-live:", q + 1))
            live_lines += last.substr(q, last.find('\n', q) - q + 1);
        assert(!has(live_lines, "+0x6660+0x7770:"));  // balanced site: never a grower
        const size_t m = last.find("acensus-live: swap=10000 guest n=");
        if (m != std::string::npos) assert(has(last.substr(m, 40), "guest n=0/kb=0"));
        assert(has(last, " live=") && has(last, " ptab="));
        assert(has(last, "/0 sites="));  // ptab over=0
    }
    // word 2 Census has no live lines
    {
        auto c2 = std::make_unique<ac::Census>();
        c2->on_alloc(lc::kRender, 96, reinterpret_cast<void*>(0x1230), 0x10, 0x20);
        const std::string l = c2->format_lines(300);
        assert(!has(l, "acensus-live") && !has(l, " ptab="));
    }
    std::puts("nx_alloc_census_test: ok");
    return 0;
}
