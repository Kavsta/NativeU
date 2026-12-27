// NWIIU_NX_SNAP_TARGETS (runtime/snap_targets.h) and SnapView's extra ranges, on synthetic memory.
// The property: every queued command reads, whenever the consumer gets to it, exactly the descriptor bytes
// that were live when it was queued. Negative controls inject the two faults that would break it.
#include "runtime/snap_targets.h"
#include "test_support.h"

#include <array>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace rt = nwii::runtime::rthread;
constexpr uint32_t kDesc = 8, kStride = 0x100;

struct Queued {
    uint64_t ticket;
    uint32_t count;
    std::array<rt::SnapRange, SnapTargets::kMax> ranges;
    std::vector<std::vector<uint8_t>> expect;
};

// Returns the number of queued commands whose bytes differed when consumed.
uint64_t run(uint32_t seed, uint32_t slots, uint32_t fault, SnapTargets::Stats* out = nullptr) {
    std::mt19937 rng(seed);
    std::vector<uint8_t> guest(kDesc * kStride);
    for (auto& b : guest) b = static_cast<uint8_t>(rng());
    std::vector<uint8_t> storage(rt::DescCache::storage_bytes(slots));
    constexpr uint64_t kBase = 4096;
    SnapTargets targets(storage.data(), kBase, slots);
    SnapTargets::fault_for_test() = fault;
    const auto live = [&](uint32_t address, uint32_t, uint8_t*) -> const uint8_t* {
        const uint32_t i = address / 0x1000 - 1;
        return i < kDesc ? guest.data() + i * kStride : nullptr;
    };
    std::deque<Queued> ring;
    uint64_t ticket = 0, completed = 0, bad = 0;
    std::array<uint32_t, 3> bound{1, 2, 3};  // descriptor numbers, 0 = unbound
    const auto consume = [&] {
        const Queued q = ring.front();
        ring.pop_front();
        bool wrong = false;
        for (uint32_t i = 0; i < q.count; ++i)
            wrong |= std::memcmp(storage.data() + (q.ranges[i].offset - kBase), q.expect[i].data(),
                                 q.expect[i].size()) != 0;
        bad += wrong;
        completed = q.ticket;
    };
    for (int step = 0; step < 20000; ++step) {
        const uint32_t op = rng() % 100;
        if (op < 4) guest[(rng() % kDesc) * kStride + rng() % 0x9C] ^= 1;      // un-notified rewrite
        else if (op < 6) bound[rng() % 3] = rng() % (kDesc + 1);               // rebind
        else if (op < 7) targets.end_frame();
        else if (op < 9) { while (!ring.empty()) consume(); }
        else if (op < 40) { if (!ring.empty()) consume(); }
        else {
            SnapTargets::Wants wants;
            for (const uint32_t d : bound) wants.add(d * 0x1000, d == 0 ? 0 : (d == 3 ? 0xACu : 0x9Cu));
            Queued q{++ticket, 0, {}, {}};
            if (targets.capture(wants, live, ticket, completed, q.ranges.data(), q.count)) {
                targets.verify(wants, live, q.ranges.data(), q.count);
                for (uint32_t i = 0; i < wants.count; ++i) {
                    const uint8_t* p = live(wants.item[i].address, 0, nullptr);
                    q.expect.emplace_back(p, p + wants.item[i].size);
                }
                ring.push_back(std::move(q));
            }
            while (ring.size() > 24) consume();
        }
    }
    while (!ring.empty()) consume();
    SnapTargets::fault_for_test() = 0;
    const auto s = targets.take_stats();
    if (out) *out = s;
    return bad;
}

void property() {
    uint64_t reused = 0, built = 0, fallback = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        SnapTargets::Stats s;
        const uint32_t slots = seed & 1 ? 5u : 256u;  // tight: slots recycle and run out
        test::require(run(seed, slots, 0, &s) == 0, "queue-time bytes, seed " + std::to_string(seed));
        test::require(s.bad == 0 && s.checked != 0, "verify agrees");
        reused += s.reused;
        built += s.built;
        fallback += s.fallback;
    }
    test::require(reused > built && built > 100 && fallback > 0, "reuse, rebuild and fallback all ran");
}

void negative_controls() {
    SnapTargets::Stats s;
    uint64_t bad = 0, verify_bad = 0, recycled = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        bad += run(seed, 256, SnapTargets::kFaultNoCompare, &s);
        verify_bad += s.bad;
        recycled += run(seed, 5, SnapTargets::kFaultNoPin);
    }
    test::require(bad != 0 && verify_bad != 0, "control: reuse without the byte compare is caught");
    test::require(recycled != 0, "control: reuse without pinning the ticket is caught");
}

// SnapView(ranges + extra) answers like SnapView over all of them (disjoint ranges).
void view_extras() {
    std::vector<uint8_t> arena(1 << 20);
    for (const size_t count : {0u, 1u, 4u, 9u, 64u, 90u}) {
        std::mt19937 rng(static_cast<uint32_t>(count) + 7);
        std::vector<rt::SnapRange> main, extra, all;
        uint32_t address = 0x1000;
        uint64_t offset = 0;
        for (size_t i = 0; i < count + 12; ++i) {
            address += 16 + rng() % 3000;
            const uint32_t size = 1 + rng() % 300;
            const rt::SnapRange r{address, size, offset};
            offset += size;
            address += size;
            (i % ((count + 12) / 12) == 0 && extra.size() < 12 ? extra : main).push_back(r);
        }
        all = main;
        all.insert(all.end(), extra.begin(), extra.end());
        std::vector<rt::SnapView::Sorted> s1, s2;
        const rt::SnapView split(main.data(), main.size(), arena.data(), &s1, extra.data(), extra.size());
        const rt::SnapView whole(all.data(), all.size(), arena.data(), &s2);
        test::require(!split.empty(), "extras alone are not empty");
        for (int i = 0; i < 20000; ++i) {
            const auto& pick = all[rng() % all.size()];
            const uint32_t a = pick.address + rng() % 400 - 50;
            const uint64_t n = 1 + rng() % 64;
            test::require(split.find(a, n) == whole.find(a, n), "find");
            test::require(split.overlaps(a, n) == whole.overlaps(a, n), "overlaps");
            test::require(split.clear_of(a, n) == whole.clear_of(a, n), "clear_of");
        }
    }
}
}

int main() {
    view_extras();
    property();
    negative_controls();
    return 0;
}
