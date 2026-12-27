// nxrecalloc runtime/rec_arena.h on its own (header only, no runtime library): the per-core payload arena.
//
//   unit        bump allocation, chunk reuse only after every payload of the chunk was released, the big-payload
//               and cap fallbacks (heap, counted, contents intact), check-mode poisoning of released bytes.
//   threads     one owner thread allocates payload vectors (std::vector<uint8_t, recarena::Alloc>) and hands them
//               to two consumer threads, which verify and release them (the render / other-core side). The owner
//               keeps a window of payloads alive and verifies it too. Run under ThreadSanitizer as well.
//   early       negative control, deterministic: a retired chunk is recycled at once (early_reuse_for_test) ->
//               a live payload is overwritten by the next allocation; the content check must catch it.
//   early_race  negative control for TSan / ASan builds: the threaded run with early reuse. TSan reports the
//               owner's write against a consumer's read (sanitizer control); ASan builds report use-after-poison.
//   nxrecarena2 generations (a simulated list table with the real pump, AgeQueue and promote()):
//   gen         one recording core: per-frame lists (replaced every frame) + long-lived lists (kept, some dropped
//               later = frees after retain, one held by an "active replay" = busy). After warm-up no cap fallback,
//               every long-lived list promoted exactly once young -> old and later old -> heap, contents intact,
//               per-frame lists never copied, the old arena reuses the chunks of dropped lists.
//   gen_control negative control: the same with the pump disabled (nxrecalloc): the pinned arena exhausts and the
//               cap fallback storms every frame after warm-up. The test must see it.
//   two         two recording threads (cores 0 / 2, lock-free recording) + a verifying reader thread, one table
//               lock (the GX2 lock): no cap fallback after warm-up, contents intact, foreign 0. TSan as well.
//   exhaust     a load-like burst of long-lived lists, no swaps: the arena exhausts once, the pressure pump recovers
//               it (bounded fallbacks, no storm), the next frames allocate from the arena again.
//   handover    an arena handed between two host threads under a mutex (idle steal / new host threads): foreign 0,
//               handover counted, contents intact.
#undef NDEBUG
#include "runtime/rec_arena.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace ra = nwii::runtime::recarena;
using Payload = std::vector<uint8_t, ra::Alloc<uint8_t>>;

[[noreturn]] void fail(const std::string& what) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    std::exit(1);
}
void require(bool ok, const std::string& what) {
    if (!ok) fail(what);
}

void fill(Payload& p, uint32_t seed) {
    for (size_t i = 0; i < p.size(); ++i) p[i] = static_cast<uint8_t>(seed * 131u + i * 7u + (seed >> 8));
}
bool intact(const Payload& p, uint32_t seed) {
    for (size_t i = 0; i < p.size(); ++i)
        if (p[i] != static_cast<uint8_t>(seed * 131u + i * 7u + (seed >> 8))) return false;
    return true;
}
Payload make(size_t n, uint32_t seed) {
    Payload p(n);
    fill(p, seed);
    return p;
}

struct Owning {  // a payload allocated from `a` (scope) without the global arenas
    ra::Arena* prev;
    explicit Owning(ra::Arena& a) : prev(ra::t_arena) { ra::t_arena = &a; }
    ~Owning() { ra::t_arena = prev; }
};

// deallocate_bytes finds arenas through recarena::arenas(); the tests' own arenas are freed directly instead, so
// the unit tests use the global arena of core 0 (initialised once) where a release goes through the allocator.
ra::Arena& global0(size_t cap) {
    static bool once = [cap] {
        ra::activate(1, cap);
        return true;
    }();
    (void)once;
    return ra::arena(0);
}

void test_unit() {
    ra::Arena& a = global0(4 * ra::kChunk);
    require(a.chunks_total() == 4, "cap 4 chunks");
    const auto s0 = a.stats.allocs.load();
    {
        Owning own(a);
        // 1. bump: payloads in one chunk, aligned, distinct
        std::vector<Payload> held;
        for (uint32_t i = 0; i < 64; ++i) held.push_back(make(100 + i, i));
        require(a.stats.allocs.load() - s0 == 64, "64 arena allocations");
        for (uint32_t i = 0; i < 64; ++i) {
            require(intact(held[i], i), "payload intact");
            require(reinterpret_cast<uintptr_t>(held[i].data()) % ra::kAlign == 0, "16-byte aligned");
            require(a.owns(held[i].data()), "payload from the region");
        }
        // 2. big payload: heap, counted
        const auto big0 = a.stats.fallback_big.load();
        Payload big = make(ra::kBigLimit + 1, 7);
        require(!a.owns(big.data()) && a.stats.fallback_big.load() == big0 + 1, "big payload falls back, counted");
        require(intact(big, 7), "big payload intact");
        // 3. fill every chunk while holding: cap fallback, contents intact
        const auto cap0 = a.stats.fallback_cap.load();
        std::vector<Payload> fillers;
        for (uint32_t i = 0; i < 4 * (ra::kChunk / 4096) + 8; ++i) fillers.push_back(make(4000, 1000 + i));
        require(a.stats.fallback_cap.load() > cap0, "cap reached: heap fallback counted");
        size_t heap = 0;
        for (uint32_t i = 0; i < fillers.size(); ++i) {
            require(intact(fillers[i], 1000 + i), "filler intact");
            heap += a.owns(fillers[i].data()) ? 0 : 1;
        }
        require(heap > 0, "some fillers on the heap");
        for (uint32_t i = 0; i < 64; ++i) require(intact(held[i], i), "held payloads survive the cap");
        // 4. reuse only after release: free everything, the owner moves on, chunks come back
        const auto reuse0 = a.stats.chunks_reused.load();
        fillers.clear();
        held.clear();
        a.retire_current();
        Payload again = make(200, 3);
        require(a.owns(again.data()), "after the releases the arena serves again");
        require(a.stats.chunks_reused.load() > reuse0, "a released chunk was reused");
        // 5. a chunk with one live payload is not reused
        Payload pin = make(64, 99);
        const uint8_t* pin_at = pin.data();
        a.retire_current();
        std::vector<Payload> more;
        for (uint32_t i = 0; i < 200; ++i) more.push_back(make(64, 2000 + i));
        require(intact(pin, 99) && pin.data() == pin_at, "pinned chunk untouched while its payload lives");
        for (auto& m : more)
            require(m.data() + m.size() <= pin_at || m.data() >= pin_at + 64, "no allocation over the pinned payload");
    }
    // 6. check mode: released bytes are poisoned
    a.set_poison(true);
    {
        Owning own(a);
        Payload p = make(48, 5);
        const uint8_t* at = p.data();
        p = Payload();  // release
#ifndef NWII_RECARENA_ASAN
        bool poisoned = true;
        for (int i = 0; i < 48; ++i) poisoned = poisoned && at[i] == 0xDD;
        require(poisoned, "check: released payload bytes are poisoned");
#else
        (void)at;
#endif
    }
    a.set_poison(false);
    std::printf("unit: allocs=%llu big=%llu cap=%llu new=%llu reuse=%llu frees=%llu\n",
                static_cast<unsigned long long>(a.stats.allocs.load()),
                static_cast<unsigned long long>(a.stats.fallback_big.load()),
                static_cast<unsigned long long>(a.stats.fallback_cap.load()),
                static_cast<unsigned long long>(a.stats.chunks_new.load()),
                static_cast<unsigned long long>(a.stats.chunks_reused.load()),
                static_cast<unsigned long long>(a.stats.frees.load()));
}

struct Item {
    Payload p;
    uint32_t seed;
};
struct Queue {
    std::mutex m;
    std::condition_variable cv;
    std::deque<Item> q;
    bool done = false;
};

// Owner allocates; consumers verify + release. Returns the number of corrupt payloads seen.
uint64_t run_threads(uint32_t items, bool early) {
    ra::Arena& a = global0(4 * ra::kChunk);
    ra::Arena::early_reuse_for_test().store(early);
    std::atomic<uint64_t> bad{0}, seen{0};
    Queue qs[2];
    std::vector<std::thread> consumers;
    for (int c = 0; c < 2; ++c)
        consumers.emplace_back([&, c] {
            for (;;) {
                Item it;
                {
                    std::unique_lock l(qs[c].m);
                    qs[c].cv.wait(l, [&] { return !qs[c].q.empty() || qs[c].done; });
                    if (qs[c].q.empty()) return;
                    it = std::move(qs[c].q.front());
                    qs[c].q.pop_front();
                }
                // hold it a little (a replay walking the list), read twice
                for (int r = 0; r < 2; ++r)
                    if (!intact(it.p, it.seed)) {
                        bad.fetch_add(1);
                        break;
                    }
                seen.fetch_add(1);
            }  // `it` released here, on the consumer thread
        });
    {
        Owning own(a);
        std::deque<Item> window;  // payloads the owner keeps (the current frame's lists)
        for (uint32_t i = 0; i < items; ++i) {
            Item it{make(16 + (i * 37) % 900, i), i};
            if (i % 5 == 0) {
                window.push_back(std::move(it));
                if (window.size() > 24) {
                    if (!intact(window.front().p, window.front().seed)) bad.fetch_add(1);
                    window.pop_front();
                }
            } else {
                auto& q = qs[i & 1];
                std::lock_guard l(q.m);
                q.q.push_back(std::move(it));
                q.cv.notify_one();
            }
            if (early && i % 64 == 63) a.retire_current();
        }
        for (auto& w : window)
            if (!intact(w.p, w.seed)) bad.fetch_add(1);
    }
    for (auto& q : qs) {
        std::lock_guard l(q.m);
        q.done = true;
        q.cv.notify_all();
    }
    for (auto& t : consumers) t.join();
    ra::Arena::early_reuse_for_test().store(false);
    std::printf("threads%s: items=%u consumed=%llu bad=%llu allocs=%llu cap_fallback=%llu reuse=%llu\n",
                early ? " (early reuse)" : "", items, static_cast<unsigned long long>(seen.load()),
                static_cast<unsigned long long>(bad.load()), static_cast<unsigned long long>(a.stats.allocs.load()),
                static_cast<unsigned long long>(a.stats.fallback_cap.load()),
                static_cast<unsigned long long>(a.stats.chunks_reused.load()));
    return bad.load();
}

// ---- nxrecarena2 -----------------------------------------------------------------------------------------------
struct Cmd {
    Payload data;
};
struct SimList {
    uint64_t arena_gen{};
    uint32_t seed{};
    std::vector<Cmd> commands;
};
// The list table + promotion FIFOs, under one lock (Gx2Runtime: the GX2 lock / big gate).
struct Table {
    std::mutex mu;
    std::map<uint32_t, SimList> lists;
    ra::AgeQueue young, old;
    uint64_t gen = 0, swap = 0;
    std::set<uint32_t> busy;  // addresses in an "active replay"
    uint64_t pumped_moved = 0;
    // End: store a recording (commands recorded lock-free on the caller's core), queue it young, pump.
    void store(uint32_t address, std::vector<Cmd>&& commands, uint32_t seed) {
        auto& e = lists[address];
        e.commands = std::move(commands);  // a replaced recording's payloads are released here
        e.seed = seed;
        e.arena_gen = ++gen;
        young.push({address, e.arena_gen, swap + ra::age_young()});
        ra::pump(young, old, swap, [this](const ra::AgeItem& item, bool from_young) {
            const auto it = lists.find(item.address);
            if (it == lists.end() || it->second.arena_gen != item.gen) return ra::Visit::gone;
            if (busy.count(item.address) != 0) return ra::Visit::busy;
            return ra::promote_commands(it->second.commands, from_young) ? ra::Visit::moved : ra::Visit::none;
        });
    }
    void drop(uint32_t address) { lists.erase(address); }
};
uint32_t list_seed(uint32_t address, uint32_t frame) { return address * 2654435761u ^ frame; }
std::vector<Cmd> record(uint32_t core, uint32_t seed, uint32_t payloads, uint32_t size) {
    const ra::Scope scope(core);
    std::vector<Cmd> out;
    out.reserve(payloads);
    for (uint32_t i = 0; i < payloads; ++i) out.push_back({make(size + (seed + i) % 64, seed + i)});
    return out;
}
bool list_intact(const SimList& l) {
    for (size_t i = 0; i < l.commands.size(); ++i)
        if (!intact(l.commands[i].data, l.seed + static_cast<uint32_t>(i))) return false;
    return true;
}
uint64_t young_cap() {
    uint64_t n = 0;
    for (size_t c = 0; c < ra::kCores; ++c) n += ra::arena(c).stats.fallback_cap.load();
    return n;
}
uint64_t young_allocs() {
    uint64_t n = 0;
    for (size_t c = 0; c < ra::kCores; ++c) n += ra::arena(c).stats.allocs.load();
    return n;
}

// gen / gen_control. Ages from main(): AGE=2, OLD_AGE=10.
void test_gen(bool control) {
    ra::activate(2, 16 * ra::kChunk, 64 * ra::kChunk);  // 512 KiB young, 2 MiB old
    ra::pump_disabled_for_test().store(control);
    Table t;
    constexpr uint32_t kFrames = 400, kPerFrame = 40, kLongFrames = 100, kBusyAt = 1000 + 7;
    uint32_t long_made = 0;
    std::vector<uint32_t> dropped;
    uint64_t cap_after_warmup = 0, allocs_after_warmup = 0, cap_w0 = 0, alloc_w0 = 0;
    const auto c0 = ra::counters().promo_young.load(), o0 = ra::counters().promo_old.load(),
               b0 = ra::counters().promo_busy.load();
    for (uint32_t f = 0; f < kFrames; ++f) {
        if (f == 50) {
            cap_w0 = young_cap();
            alloc_w0 = young_allocs();
        }
        if (f == 0) t.busy.insert(kBusyAt);
        if (f == 30) t.busy.clear();
        for (uint32_t i = 0; i < kPerFrame; ++i)  // per-frame lists: ~1 chunk per frame
            t.store(i, record(0, list_seed(i, f), 4, 160), list_seed(i, f));
        if (f < kLongFrames)
            for (uint32_t k = 0; k < 2; ++k) {
                const uint32_t a = 1000 + long_made++;
                t.store(a, record(0, list_seed(a, 0), 3, 96), list_seed(a, 0));
            }
        if (f >= 150 && f < 200) {  // frees after retain: drop long-lived lists (old arena / heap by now)
            const uint32_t a = 1000 + (f - 150) * 3;
            if (a != kBusyAt) {
                t.drop(a);
                dropped.push_back(a);
            }
        }
        ++t.swap;
    }
    cap_after_warmup = young_cap() - cap_w0;
    allocs_after_warmup = young_allocs() - alloc_w0;
    uint64_t bad = 0;
    for (const auto& [a, l] : t.lists) bad += list_intact(l) ? 0 : 1;
    const uint64_t promo = ra::counters().promo_young.load() - c0, promo_old = ra::counters().promo_old.load() - o0,
                   busy = ra::counters().promo_busy.load() - b0;
    const auto& old = ra::arena(ra::kOld).stats;
    std::printf("gen%s: lists=%zu long=%u dropped=%zu bad=%llu cap_after_warmup=%llu allocs_after_warmup=%llu "
                "promo=%llu promo_old=%llu to_heap=%llu busy=%llu stale=%llu old_allocs=%llu old_reuse=%llu "
                "foreign=%llu\n",
                control ? "_control" : "", t.lists.size(), long_made, dropped.size(), (unsigned long long)bad,
                (unsigned long long)cap_after_warmup, (unsigned long long)allocs_after_warmup,
                (unsigned long long)promo, (unsigned long long)promo_old,
                (unsigned long long)ra::counters().promo_to_heap.load(), (unsigned long long)busy,
                (unsigned long long)ra::counters().promo_stale.load(), (unsigned long long)old.allocs.load(),
                (unsigned long long)old.chunks_reused.load(), (unsigned long long)ra::arena(0).stats.foreign.load());
    require(bad == 0, "gen: every list intact");
    require(t.lists.size() == kPerFrame + long_made - dropped.size(), "gen: lifetimes unchanged (table size)");
    if (control) {
        require(promo == 0, "control: nothing promoted");
        require(cap_after_warmup > allocs_after_warmup, "control: the pinned arena storms (most allocations fall back)");
        return;
    }
    require(cap_after_warmup == 0, "gen: no cap fallback after warm-up");
    require(promo == long_made, "gen: each long-lived list promoted young -> old exactly once, per-frame lists never");
    require(busy > 0, "gen: the list in an active replay was retried, not copied");
    require(promo_old > 0 && promo_old <= long_made, "gen: old lists aged to the heap");
    require(ra::counters().promo_to_heap.load() == 0, "gen: the old arena took every young payload");
    require(old.allocs.load() >= 3ull * long_made, "gen: payloads copied into the old arena");
    require(ra::arena(0).stats.foreign.load() == 0 && old.foreign.load() == 0, "gen: no overlapping writers");
}

// two recording threads + a reader, one table lock
void test_two(uint32_t frames) {
    ra::activate(2, 16 * ra::kChunk, 64 * ra::kChunk);
    Table t;
    std::mutex bm;
    std::condition_variable bcv;
    uint32_t arrived = 0, phase = 0;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> bad{0}, cap_late{0};
    const auto barrier = [&] {  // end of frame: last arrival swaps
        std::unique_lock l(bm);
        const uint32_t my = phase;
        if (++arrived == 2) {
            arrived = 0;
            ++phase;
            {
                std::lock_guard g(t.mu);
                ++t.swap;
            }
            bcv.notify_all();
        } else {
            bcv.wait(l, [&] { return phase != my; });
        }
    };
    uint64_t cap_w0 = 0;
    std::atomic<uint32_t> long_made{0};
    const auto recorder = [&](uint32_t core) {
        uint32_t made = 0;
        for (uint32_t f = 0; f < frames; ++f) {
            if (core == 0 && f == 40) cap_w0 = young_cap();  // read after the barrier of frame 39 (both cores)
            for (uint32_t i = 0; i < 30; ++i) {
                const uint32_t a = core * 100000 + i, seed = list_seed(a, f);
                auto cmds = record(core, seed, 4, 150);  // lock-free, this core's arena
                std::lock_guard g(t.mu);
                t.store(a, std::move(cmds), seed);
            }
            if (f < frames / 3) {
                const uint32_t a = core * 100000 + 50000 + made++, seed = list_seed(a, 0);
                auto cmds = record(core, seed, 3, 80);
                std::lock_guard g(t.mu);
                t.store(a, std::move(cmds), seed);
                long_made.fetch_add(1);
            }
            barrier();
        }
    };
    std::thread reader([&] {  // the replaying side: verify lists under the table lock
        uint32_t k = 0;
        while (!stop.load()) {
            std::lock_guard g(t.mu);
            if (t.lists.empty()) continue;
            auto it = t.lists.lower_bound((k++ * 7919u) % 200000u);
            if (it == t.lists.end()) it = t.lists.begin();
            if (!list_intact(it->second)) bad.fetch_add(1);
        }
    });
    std::thread r0(recorder, 0u), r2(recorder, 2u);
    r0.join();
    r2.join();
    stop.store(true);
    reader.join();
    cap_late.store(young_cap() - cap_w0);
    for (const auto& [a, l] : t.lists) bad += list_intact(l) ? 0 : 1;
    uint64_t foreign = 0;
    for (size_t c = 0; c < ra::kArenas; ++c) foreign += ra::arena(c).stats.foreign.load();
    std::printf("two: frames=%u lists=%zu long=%u bad=%llu cap_after_warmup=%llu promo=%llu old_allocs=%llu "
                "foreign=%llu allocs c0/c2=%llu/%llu\n",
                frames, t.lists.size(), long_made.load(), (unsigned long long)bad.load(),
                (unsigned long long)cap_late.load(), (unsigned long long)ra::counters().promo_young.load(),
                (unsigned long long)ra::arena(ra::kOld).stats.allocs.load(), (unsigned long long)foreign,
                (unsigned long long)ra::arena(0).stats.allocs.load(),
                (unsigned long long)ra::arena(2).stats.allocs.load());
    require(bad == 0, "two: every list intact (reader + final)");
    require(t.lists.size() == 60 + long_made.load(), "two: lifetimes unchanged");
    require(cap_late.load() == 0, "two: no cap fallback after warm-up");
    require(ra::counters().promo_young.load() == long_made.load(), "two: every long-lived list promoted once");
    require(foreign == 0, "two: no overlapping arena writers");
}

// load burst without swaps: exhaustion once, pressure recovery, no storm
void test_exhaust() {
    ra::activate(2, 4 * ra::kChunk, 64 * ra::kChunk);  // 128 KiB young, 2 MiB old
    Table t;
    const uint64_t cap0 = young_cap(), a0 = young_allocs();
    constexpr uint32_t kBurst = 600;  // 600 lists x 2 x ~1 KiB = ~1.2 MiB of long-lived payloads, no swap
    for (uint32_t i = 0; i < kBurst; ++i) {
        const uint32_t a = 5000 + i;
        t.store(a, record(0, list_seed(a, 0), 2, 1000), list_seed(a, 0));
    }
    const uint64_t burst_cap = young_cap() - cap0, burst_allocs = young_allocs() - a0;
    // then normal frames
    const uint64_t cap1 = young_cap(), fa1 = young_allocs();
    uint64_t cap10 = 0;
    for (uint32_t f = 0; f < 50; ++f) {
        if (f == 10) cap10 = young_cap();
        for (uint32_t i = 0; i < 20; ++i) t.store(i, record(0, list_seed(i, f), 4, 200), list_seed(i, f));
        ++t.swap;
    }
    const uint64_t frame_cap = young_cap() - cap1, late_cap = young_cap() - cap10, frame_allocs = young_allocs() - fa1;
    uint64_t bad = 0;
    for (const auto& [a, l] : t.lists) bad += list_intact(l) ? 0 : 1;
    std::printf("exhaust: burst allocs=%llu cap=%llu (%.1f%%) pressure_pumps=%llu promo=%llu | frames allocs=%llu cap=%llu (after frame 10: %llu) bad=%llu\n",
                (unsigned long long)burst_allocs, (unsigned long long)burst_cap,
                100.0 * burst_cap / double(burst_allocs + burst_cap),
                (unsigned long long)ra::counters().promo_pressure.load(),
                (unsigned long long)ra::counters().promo_young.load(), (unsigned long long)frame_allocs,
                (unsigned long long)frame_cap, (unsigned long long)late_cap,
                (unsigned long long)bad);
    require(bad == 0, "exhaust: every list intact");
    require(t.lists.size() == kBurst + 20, "exhaust: lifetimes unchanged");
    require(ra::counters().promo_pressure.load() > 0, "exhaust: the pressure pump engaged");
    require(burst_cap * 4 < burst_allocs, "exhaust: no fallback storm in the burst (< 20 % of payloads)");
    // the burst's last lists stay young until due, so the first frames may see one short pressure episode
    require(frame_cap * 100 < frame_allocs, "exhaust: first frames after the burst: < 1 % fallbacks");
    require(late_cap == 0, "exhaust: from frame 10 on the arena serves every payload");
}

// an arena handed between two host threads under a mutex
void test_handover() {
    ra::activate(2, 8 * ra::kChunk, SIZE_MAX);
    std::mutex m;
    std::vector<Payload> live;
    const auto worker = [&](uint32_t base) {
        for (uint32_t i = 0; i < 2000; ++i) {
            std::lock_guard g(m);  // the gate: one writer at a time, happens-before between them
            const ra::Scope scope(1);
            live.push_back(make(64, base + i));
            if (live.size() > 200) live.erase(live.begin());
        }
    };
    std::thread a(worker, 0u), b(worker, 100000u);
    a.join();
    b.join();
    for (const auto& p : live) require(!p.empty(), "handover: payloads live");
    const auto& s = ra::arena(1).stats;
    std::printf("handover: allocs=%llu handover=%llu foreign=%llu\n", (unsigned long long)s.allocs.load(),
                (unsigned long long)s.handover.load(), (unsigned long long)s.foreign.load());
    require(s.foreign.load() == 0, "handover: no overlapping writers");
    require(s.handover.load() > 0, "handover: the hand-offs are counted");
}

void test_early() {
    ra::Arena& a = global0(4 * ra::kChunk);
    ra::Arena::early_reuse_for_test().store(true);
    uint64_t bad = 0;
    {
        Owning own(a);
        Payload live = make(256, 11);  // e.g. a recording still in the table
        a.retire_current();            // the owner moves on: with the control the chunk is recycled at once
        Payload next = make(256, 12);  // lands on live's bytes
        bad += intact(live, 11) ? 0 : 1;
    }
    ra::Arena::early_reuse_for_test().store(false);
    std::printf("early (deterministic): live payload overwritten = %llu\n", static_cast<unsigned long long>(bad));
    require(bad == 1, "negative control: early reuse is caught by the content check");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "unit";
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    constexpr uint32_t kItems = 20000;
#else
    constexpr uint32_t kItems = 200000;
#endif
#else
    constexpr uint32_t kItems = 200000;
#endif
    // nxrecarena2 ages (static, read once): young 2 swaps, old 10 swaps
    setenv("NWIIU_NX_GX2_REC_ARENA_AGE", "2", 1);
    setenv("NWIIU_NX_GX2_REC_ARENA_OLD_AGE", "10", 1);
    if (mode == "unit") test_unit();
    else if (mode == "gen") test_gen(false);
    else if (mode == "gen_control") test_gen(true);
    else if (mode == "two") test_two(kItems / 1000);
    else if (mode == "exhaust") test_exhaust();
    else if (mode == "handover") test_handover();
    else if (mode == "threads") require(run_threads(kItems, false) == 0, "threads: no payload corrupted");
    else if (mode == "early") test_early();
    else if (mode == "early_race") {
        // sanitizer control: only TSan (race) / ASan (use-after-poison) can fail it; content damage is printed
        const uint64_t bad = run_threads(kItems, true);
        std::printf("early_race: bad=%llu (exit 0 unless a sanitizer reports)\n", static_cast<unsigned long long>(bad));
        return 0;
    } else {
        std::fprintf(stderr, "usage: rec_arena_unit_test unit|threads|early|early_race|gen|gen_control|two|exhaust|handover\n");
        return 2;
    }
    std::printf("rec_arena_unit_test %s: ok\n", mode.c_str());
    return 0;
}
