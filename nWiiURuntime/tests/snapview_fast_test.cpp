// nxsnapview: SnapView after the NWIIU_NX_SNAPVIEW_FAST change (inline last-hit check, extra ranges in the page
// bits) against a verbatim copy of the previous SnapView (RefSnapView). Property: for every query sequence the
// same pointer (same range chosen, same bytes) and the same last(), in both word modes, for random views with
// overlapping / nested / wide / zero-size / top-of-address-space ranges, 0..80 ranges, 0..10 extra ranges,
// with and without scratch, scratch reused while the range count grows. Negative control: a reference with the
// extra-range order reversed must be caught.
#include "runtime/render_thread.h"
#include "test_support.h"

#include <cstdio>
#include <random>
#include <vector>

namespace {
namespace rt = nwii::runtime::rthread;

class RefSnapView {
public:
    // Sorted lookup entry (render-thread scratch, see the constructor).
    struct Sorted {
        uint64_t start{}, end{};  // [start, end) guest bytes
        uint64_t max_end{};       // largest end of this and every earlier entry
        uint32_t index{};
    };
    RefSnapView() = default;
    // Use a bit per range for ordinary draws. Reserve the interval sort
    // for draws with more than 64 ranges. Without scratch, keep the
    // linear reference path used by verification and tests.
    // `extra` (NWIIU_NX_SNAP_TARGETS): a few more ranges over the same base, searched after `ranges` and
    // kept out of the page bits / interval sort. Any range covering an address holds its queue-time bytes.
    RefSnapView(const rt::SnapRange* ranges, size_t count, const uint8_t* base,
             std::vector<rt::SnapView::Sorted>* scratch = nullptr, const rt::SnapRange* extra = nullptr, size_t extra_count = 0)
        : ranges_(ranges), count_(count), base_(base), extra_(extra), extra_count_(extra_count) {
        if (scratch == nullptr || count <= 4) return;
        // Local to the consumer's pair of views. No per-ring-slot storage.
        if (count <= 64) {
            pages_.emplace();
            for (size_t i = 0; i < count; ++i) {
                const auto& r = ranges[i];
                if (!r.size) continue;
                const auto first = r.address >> kPageShift;
                const auto last = (uint64_t{r.address} + r.size - 1) >> kPageShift;
                const uint64_t bit = uint64_t{1} << i;
                // Bound setup for large index/vertex streams. Every lookup
                // considers those ranges regardless of its page.
                if (last - first >= 8) {
                    wide_ |= bit;
                } else {
                    for (auto page = first; page <= last; ++page)
                        (*pages_)[bucket(page)] |= bit;
                }
            }
            return;
        }
        scratch->resize(count);
        for (size_t i = 0; i < count; ++i)
            (*scratch)[i] = {ranges[i].address, uint64_t{ranges[i].address} + ranges[i].size, 0,
                             static_cast<uint32_t>(i)};
        std::sort(scratch->begin(), scratch->end(),
                  [](const rt::SnapView::Sorted& a, const rt::SnapView::Sorted& b) { return a.start < b.start; });
        uint64_t max_end = 0;
        for (auto& e : *scratch) {
            max_end = std::max(max_end, e.end);
            e.max_end = max_end;
        }
        sorted_ = scratch->data();
    }
    bool empty() const { return count_ == 0 && extra_count_ == 0; }
    // A failed find() only excludes full coverage. Even one captured
    // word in the middle of a program precludes a bulk live shader read.
    bool overlaps(uint32_t address, uint64_t size) const {
        if (!size) return false;
        if (size > (uint64_t{1} << 32) - address) return true;
        const uint64_t end = address + size;
        for (size_t i = 0; i < count_; ++i) {
            const auto& r = ranges_[i];
            if (r.size && r.address < end && uint64_t{r.address} + r.size > address)
                return true;
        }
        return extra_overlaps(address, end);
    }
    // True when no captured range covers any byte of [address, address + size).
    // nxF3a: a range inside the cached gap is answered without the linear scan.
    bool clear_of(uint32_t address, uint64_t size) const {
        // the cached gap is a gap of `ranges` only
        if (size && address >= gap_begin_ && address + size <= gap_end_)
            return !extra_overlaps(address, uint64_t{address} + size);
        return !overlaps(address, size);
    }
    // index of the range that served the last successful find()
    size_t last() const { return last_; }
    const uint8_t* find(uint32_t address, uint64_t size) const {
        if (const uint8_t* p = find_ranges(address, size)) return p;
        for (size_t i = 0; i < extra_count_; ++i)
            if (const uint8_t* p = in(extra_[i], address, size)) return p;
        return nullptr;
    }

private:
    bool extra_overlaps(uint64_t address, uint64_t end) const {
        for (size_t i = 0; i < extra_count_; ++i) {
            const auto& r = extra_[i];
            if (r.size && r.address < end && uint64_t{r.address} + r.size > address) return true;
        }
        return false;
    }
    const uint8_t* find_ranges(uint32_t address, uint64_t size) const {
        if (count_ == 0) return nullptr;
        // sequential word reads hit the same range: try the last hit first
        if (const uint8_t* p = in(ranges_[last_], address, size)) return p;
        if (sorted_ != nullptr) {
            // Shader words and texture data are often sequential reads in
            // the gaps between snapshots. Only cache a gap in the union of
            // all intervals, never a miss due to the requested read size.
            if (address >= gap_begin_ && address < gap_end_) return nullptr;
            // last entry starting at or below the address, then back while
            // an earlier entry may still reach past it
            // Halve the search span independently of the comparison result.
            // Check the final candidate separately for a leading gap.
            size_t lo = 0;
            for (size_t n = count_; n > 1; n -= n / 2) {
                const size_t mid = lo + n / 2;
                lo = sorted_[mid].start <= address ? mid : lo;
            }
            lo += sorted_[lo].start <= address;
            const uint64_t covered_end = lo ? sorted_[lo - 1].max_end : 0;
            if (covered_end <= address) {
                gap_begin_ = covered_end;
                gap_end_ = lo < count_ ? sorted_[lo].start : uint64_t{1} << 32;
                return nullptr;
            }
            const uint64_t end = uint64_t{address} + size;
            for (size_t i = lo; i-- > 0;) {
                if (sorted_[i].max_end < end) return nullptr;
                if (sorted_[i].end >= end) {
                    last_ = sorted_[i].index;
                    return in(ranges_[last_], address, size);
                }
            }
            return nullptr;
        }
        if (pages_) {
            // A whole read can only fit in a range covering its first
            // page. Hash collisions add candidates, never false hits.
            // Visit overlaps in capture order like the reference scan.
            uint64_t bits = (*pages_)[bucket(address >> kPageShift)] | wide_;
            while (bits) {
                const size_t i = std::countr_zero(bits);
                if (const uint8_t* p = in(ranges_[i], address, size)) {
                    last_ = i;
                    return p;
                }
                bits &= bits - 1;
            }
            return nullptr;
        }
        for (size_t i = 0; i < count_; ++i) {
            if (const uint8_t* p = in(ranges_[i], address, size)) {
                last_ = i;
                return p;
            }
        }
        return nullptr;
    }

private:
    const uint8_t* in(const rt::SnapRange& r, uint32_t address, uint64_t size) const {
        const uint32_t off = address - r.address;  // wraps when below
        if (off >= r.size || size > uint64_t{r.size} - off) return nullptr;
        return base_ + r.offset + off;
    }
    const rt::SnapRange* ranges_{};
    size_t count_{};
    const uint8_t* base_{};
    const rt::SnapRange* extra_{};
    size_t extra_count_{};
    static constexpr unsigned kPageShift = 10;
    static size_t bucket(uint32_t page) { return (page ^ (page >> 6)) & 63u; }
    std::optional<std::array<uint64_t, 64>> pages_;
    uint64_t wide_{};
    const rt::SnapView::Sorted* sorted_{};
    mutable size_t last_{};
    mutable uint64_t gap_begin_{}, gap_end_{};
};

struct Case {
    std::vector<rt::SnapRange> ranges, extra;
};

Case make_case(std::mt19937& rng, size_t n, size_t ne, uint64_t arena) {
    Case c;
    const uint32_t region = 0x10000u + (rng() % 4) * 0x7FF00000u;  // low, mid, high (near 4 GiB)
    auto one = [&]() -> rt::SnapRange {
        const uint32_t kind = rng() % 16;
        uint32_t size = kind == 0 ? 0u : kind < 3 ? 0x2000u + rng() % 0x6000 : 1u + rng() % 0x300;
        uint32_t addr = region + rng() % 0x9000;
        if (kind == 15) addr = 0xFFFFFFFFu - (rng() % 64);  // top of the guest space
        if (uint64_t{addr} + size > (uint64_t{1} << 32)) size = static_cast<uint32_t>((uint64_t{1} << 32) - addr);
        return {addr, size, static_cast<uint64_t>(rng() % (arena - 0x8000))};
    };
    for (size_t i = 0; i < n; ++i) c.ranges.push_back(one());
    // duplicates and nested copies of earlier ranges (overlap order matters for the pointer)
    for (size_t i = 1; i < c.ranges.size(); i += 5) {
        auto& r = c.ranges[i];
        const auto& p = c.ranges[rng() % i];
        if (p.size > 8) r = {p.address + 2, p.size - 4, static_cast<uint64_t>(rng() % (arena - 0x8000))};
    }
    for (size_t i = 0; i < ne; ++i) {
        rt::SnapRange r = one();
        if (!c.ranges.empty() && rng() % 2) {  // an extra overlapping a range
            const auto& p = c.ranges[rng() % c.ranges.size()];
            r.address = p.address + (p.size ? rng() % p.size : 0);
            r.size = 1 + rng() % 0x200;
            if (uint64_t{r.address} + r.size > (uint64_t{1} << 32)) r.size = 1;
        }
        c.extra.push_back(r);
    }
    return c;
}

uint32_t pick_address(std::mt19937& rng, const Case& c, uint32_t prev) {
    const auto& all = (rng() % 3 == 0 && !c.extra.empty()) ? c.extra : c.ranges;
    switch (rng() % 6) {
    case 0: return prev + 4;  // sequential words
    case 1: return prev + 1;
    case 2:
        if (!all.empty()) {  // range edges
            const auto& r = all[rng() % all.size()];
            const uint32_t e[] = {r.address, r.address - 1, r.address + r.size, r.address + r.size - 1,
                                  r.address + r.size - 4};
            return e[rng() % 5];
        }
        [[fallthrough]];
    case 3:
        if (!all.empty()) {
            const auto& r = all[rng() % all.size()];
            return r.address + (r.size ? rng() % (r.size + 16) : 0);
        }
        [[fallthrough]];
    default: return static_cast<uint32_t>(rng());
    }
}

// Returns the number of (pointer or last()) mismatches.
template <class Ref>
uint64_t compare(uint32_t seed, int rounds, bool fast, std::vector<rt::SnapView::Sorted>& s_new,
                 std::vector<rt::SnapView::Sorted>& s_ref, uint64_t* queries, uint64_t* hits) {
    std::mt19937 rng(seed);
    constexpr uint64_t kArena = 1 << 17;
    std::vector<uint8_t> arena(kArena);
    uint64_t bad = 0;
    for (int round = 0; round < rounds; ++round) {
        // growth: the range count climbs through 0..80 (scratch reused, crosses 4 / 64)
        const size_t n = round % 81;
        const size_t ne = rng() % 11;
        const Case c = make_case(rng, n, ne, kArena);
        const bool scratch = rng() % 4 != 0;
        const rt::SnapView v(c.ranges.data(), c.ranges.size(), arena.data(), scratch ? &s_new : nullptr,
                             c.extra.empty() ? nullptr : c.extra.data(), c.extra.size(), fast);
        const Ref r(c.ranges.data(), c.ranges.size(), arena.data(), scratch ? &s_ref : nullptr,
                    c.extra.empty() ? nullptr : c.extra.data(), c.extra.size());
        if (v.empty() != r.empty()) ++bad;
        uint32_t a = c.ranges.empty() ? 0x10000u : c.ranges[0].address;
        for (int q = 0; q < 600; ++q) {
            a = pick_address(rng, c, a);
            static constexpr uint64_t kSizes[] = {1, 2, 4, 4, 4, 8, 16, 64, 0x100, 0x1000};
            const uint64_t size = kSizes[rng() % 10];
            const uint8_t* x = v.find(a, size);
            const uint8_t* y = r.find(a, size);
            ++*queries;
            *hits += x != nullptr;
            if (x != y || v.last() != r.last()) ++bad;
            if (q % 50 == 0) {
                const uint64_t osz = 1 + rng() % 0x400;
                if (v.overlaps(a, osz) != r.overlaps(a, osz) || v.clear_of(a, osz) != r.clear_of(a, osz)) ++bad;
            }
        }
    }
    return bad;
}

// Negative control: the old view with its extra ranges searched last-first. Must differ somewhere.
class ReversedExtra {
public:
    ReversedExtra(const rt::SnapRange* ranges, size_t count, const uint8_t* base,
                  std::vector<rt::SnapView::Sorted>* scratch, const rt::SnapRange* extra, size_t extra_count)
        : rev_(extra, extra + extra_count), inner_(ranges, count, base, scratch, nullptr, 0), base_(base) {
        std::reverse(rev_.begin(), rev_.end());
    }
    bool empty() const { return inner_.empty() && rev_.empty(); }
    size_t last() const { return inner_.last(); }
    bool overlaps(uint32_t a, uint64_t s) const { return inner_.overlaps(a, s) || any(a, s, true); }
    bool clear_of(uint32_t a, uint64_t s) const { return !overlaps(a, s); }
    const uint8_t* find(uint32_t a, uint64_t s) const {
        if (const uint8_t* p = inner_.find(a, s)) return p;
        for (const auto& r : rev_) {
            const uint32_t off = a - r.address;
            if (off < r.size && s <= uint64_t{r.size} - off) return base_ + r.offset + off;
        }
        return nullptr;
    }
private:
    bool any(uint32_t a, uint64_t s, bool) const {
        if (!s) return false;
        for (const auto& r : rev_)
            if (r.size && r.address < uint64_t{a} + s && uint64_t{r.address} + r.size > a) return true;
        return false;
    }
    std::vector<rt::SnapRange> rev_;
    RefSnapView inner_;
    const uint8_t* base_;
};
}  // namespace

int main() {
    std::vector<rt::SnapView::Sorted> s_new, s_ref;
    uint64_t total_q = 0, total_h = 0;
    for (const bool fast : {false, true}) {
        uint64_t bad = 0, q = 0, h = 0;
        for (uint32_t seed = 1; seed <= 12; ++seed) bad += compare<RefSnapView>(seed, 243, fast, s_new, s_ref, &q, &h);
        std::printf("fast=%d queries=%llu hits=%llu mismatches=%llu\n", fast ? 1 : 0,
                    static_cast<unsigned long long>(q), static_cast<unsigned long long>(h),
                    static_cast<unsigned long long>(bad));
        test::require(bad == 0, fast ? "FAST=1: identical to the previous SnapView" : "FAST=0: identical");
        test::require(h > q / 20 && h < q, "both hits and misses exercised");
        total_q += q;
        total_h += h;
    }
    {
        uint64_t q = 0, h = 0, bad = 0;
        for (uint32_t seed = 1; seed <= 12; ++seed)
            bad += compare<ReversedExtra>(seed, 243, true, s_new, s_ref, &q, &h);
        std::printf("negative control (extra order reversed): mismatches=%llu\n", static_cast<unsigned long long>(bad));
        test::require(bad > 0, "negative control: a changed extra-range order is caught");
    }
    // The default word reads the environment once; unset = on.
    test::require(rt::SnapView::fast_default(), "NWIIU_NX_SNAPVIEW_FAST unset: on");
    // A view with extras in the bits: an extra-only hit leaves last() on the range that last served.
    {
        std::vector<uint8_t> b(256);
        rt::SnapRange rs[6], ex[2];
        for (uint32_t i = 0; i < 6; ++i) rs[i] = {0x1000u + i * 0x100u, 16, i * 16u};
        ex[0] = {0x2000, 8, 128};
        ex[1] = {0x2000, 16, 160};  // overlaps ex[0]: ex[0] wins (order)
        std::vector<rt::SnapView::Sorted> sc;
        const rt::SnapView v(rs, 6, b.data(), &sc, ex, 2, true);
        test::require(v.find(0x1300, 4) == b.data() + 48 && v.last() == 3, "range hit");
        test::require(v.find(0x2004, 4) == b.data() + 132 && v.last() == 3, "extra hit, last() unchanged");
        test::require(v.find(0x2008, 4) == b.data() + 168, "second extra past the first");
        test::require(v.find(0x2010, 1) == nullptr && v.find(0x1310, 1) == nullptr, "misses");
    }
    std::printf("snapview_fast_test: ok (%llu queries)\n", static_cast<unsigned long long>(total_q));
    (void)total_h;
    return 0;
}
