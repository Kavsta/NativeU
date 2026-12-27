// nxsnapspan step 1: NWIIU_NX_SNAPSPAN (runtime/snap_span.h + RenderMemory::struct_span).
// Property: whenever struct_span(address, size) returns bytes, every read32 / read16 / read8 of the range returns
// the same values (copies hold the queue-time image Q, live memory was rewritten to L afterwards, so serving a word
// from the wrong side is visible). Random range sets: nested, partial, wide (>= 8 KiB), page ends, extras
// (SNAP_TARGETS), <= 64 ranges (page bits) and > 64 (interval sort), with and without scratch, FAST on and off.
// Negative control: a span that skips the clear_of check (live bytes where a range overlaps) must be caught.
// Also: snapspan::read_words in off / 1 / verify (counters, verify catches wrong span bytes), and the census
// count: one descriptor = 1 find with the span, 9 finds per word without.
#include "runtime/async_render.h"
#include "runtime/read32_census.h"
#include "runtime/snap_span.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <vector>

using namespace nwii::runtime;
namespace ss = nwii::runtime::snapspan;

namespace {

constexpr uint32_t kBase = 0x100000, kSize = 0x40000;

struct World {
    GuestMemory memory{GmemMode::fast};
    std::vector<uint8_t> q, arena;
    std::vector<rthread::SnapRange> ranges, extra;
    World() {
        memory.map(kBase, kSize, {true, true, false});
        q.resize(kSize);
        for (uint32_t i = 0; i < kSize; ++i) q[i] = static_cast<uint8_t>(i * 7 + (i >> 9) + 1);
        // the guest rewrote everything after queuing: live != copies everywhere
        std::vector<uint8_t> l(kSize);
        for (uint32_t i = 0; i < kSize; ++i) l[i] = static_cast<uint8_t>(~q[i]);
        memory.write_bytes(kBase, l, 0);
    }
    rthread::SnapRange copy(uint32_t address, uint32_t size) {
        const uint64_t off = arena.size();
        arena.insert(arena.end(), q.begin() + (address - kBase), q.begin() + (address - kBase) + size);
        return {address, size, off};
    }
};

rthread::SnapRange random_range(std::mt19937& rng, World& w, const std::vector<rthread::SnapRange>& prev) {
    const uint32_t kind = rng() % 10;
    uint32_t size, addr;
    if (kind == 0 && !prev.empty()) {  // nested in an earlier range
        const auto& p = prev[rng() % prev.size()];
        size = p.size > 8 ? 1 + rng() % (p.size - 4) : p.size;
        addr = p.address + (p.size > size ? rng() % (p.size - size + 1) : 0);
    } else if (kind == 1 && !prev.empty()) {  // straddles an earlier range's end
        const auto& p = prev[rng() % prev.size()];
        addr = p.address + p.size - std::min<uint32_t>(p.size, 1 + rng() % 16);
        size = 4 + rng() % 0x80;
    } else if (kind == 2) {  // wide
        size = 0x2000 + rng() % 0x4000;
        addr = kBase + rng() % (kSize - size - 0x100);
    } else if (kind == 3) {  // ends at a 4 KiB page end
        size = 4 + rng() % 0x100;
        addr = kBase + (1 + rng() % 60) * 0x1000 - size;
    } else {
        size = 4 + rng() % 0x100;
        addr = kBase + rng() % (kSize - 0x200);
    }
    if (addr < kBase) addr = kBase;
    if (addr + size > kBase + kSize) size = kBase + kSize - addr;
    return w.copy(addr, size);
}

uint32_t random_query(std::mt19937& rng, const World& w, uint32_t& size) {
    const auto pick = [&](const std::vector<rthread::SnapRange>& v) -> const rthread::SnapRange* {
        return v.empty() ? nullptr : &v[rng() % v.size()];
    };
    const auto* r = (rng() % 4 == 0) ? pick(w.extra) : pick(w.ranges);
    size = 4 * (1 + rng() % 40);  // descriptor / sampler / uniform run sizes
    switch (rng() % 5) {
    case 0:
        if (r) return r->address;  // a range start
        break;
    case 1:
        if (r) return r->address + r->size - std::min(size, r->size);  // ends at the range end
        break;
    case 2:
        if (r) return r->address + (r->size > 4 ? rng() % r->size : 0) - 2;  // straddles
        break;
    case 3: return kBase + (1 + rng() % 60) * 0x1000 - size / 2;  // crosses a page end
    default: break;
    }
    return kBase + rng() % (kSize - 0x200);
}

// Negative control: the copy when it holds the whole range, else live, without clear_of.
const uint8_t* broken_span(const rthread::SnapView& v, const GuestMemory& m, uint32_t a, uint64_t n) {
    if (const uint8_t* p = v.find(a, n)) return p;
    return m.fast_read_span(a, n);
}

struct Tally {
    uint64_t spans{}, copy_spans{}, live_spans{}, nulls{}, bad{}, broken_bad{};
};

void run_case(std::mt19937& rng, size_t n, size_t ne, bool scratch_on, bool fast, Tally& t) {
    World w;
    for (size_t i = 0; i < n; ++i) w.ranges.push_back(random_range(rng, w, w.ranges));
    for (size_t i = 0; i < ne; ++i) w.extra.push_back(random_range(rng, w, w.ranges));
    std::vector<rthread::SnapView::Sorted> scratch;
    const rthread::SnapView view(w.ranges.data(), w.ranges.size(), w.arena.data(), scratch_on ? &scratch : nullptr,
                                 w.extra.data(), w.extra.size(), fast);
    RenderMemory mem(w.memory);
    mem.overlay(&view);
    for (int k = 0; k < 400; ++k) {
        uint32_t size = 0;
        const uint32_t a = random_query(rng, w, size);
        if (a < kBase || a + size > kBase + kSize) continue;
        const uint8_t* p = mem.struct_span(a, size);
        if (p == nullptr) {
            ++t.nulls;
        } else {
            ++t.spans;
            const bool in_arena = p >= w.arena.data() && p < w.arena.data() + w.arena.size();
            ++(in_arena ? t.copy_spans : t.live_spans);
            for (uint32_t o = 0; o + 4 <= size; o += 4) t.bad += ss::be32(p + o) != mem.read32(a + o, 0);
            for (uint32_t o = 0; o + 2 <= size; o += 2) t.bad += ss::be16(p + o) != mem.read16(a + o, 0);
            for (uint32_t o = 0; o < size; ++o) t.bad += p[o] != mem.read8(a + o, 0);
        }
        if (const uint8_t* b = broken_span(view, w.memory, a, size))
            for (uint32_t o = 0; o + 4 <= size; o += 4) t.broken_bad += ss::be32(b + o) != mem.read32(a + o, 0);
    }
}

void check_differential() {
    std::mt19937 rng(0x5A9C0DE);
    Tally t;
    for (int c = 0; c < 240; ++c) {
        const size_t n = c % 3 == 0 ? 65 + rng() % 40 : 1 + rng() % 64;
        run_case(rng, n, rng() % 6, c % 2 == 0, c % 4 < 2, t);
    }
    std::printf("differential: spans=%llu (copy %llu, live %llu) nulls=%llu bad=%llu broken_bad=%llu\n",
                static_cast<unsigned long long>(t.spans), static_cast<unsigned long long>(t.copy_spans),
                static_cast<unsigned long long>(t.live_spans), static_cast<unsigned long long>(t.nulls),
                static_cast<unsigned long long>(t.bad), static_cast<unsigned long long>(t.broken_bad));
    test::require(t.bad == 0, "struct_span bytes equal every per-word / half / byte read");
    test::require(t.copy_spans > 1000 && t.live_spans > 1000 && t.nulls > 1000, "all three outcomes exercised");
    test::require(t.broken_bad > 0, "negative control: live bytes over a partly captured range are caught");
}

void check_refusals() {
    World w;
    w.ranges.push_back(w.copy(kBase + 0x100, 0x40));
    const rthread::SnapView view(w.ranges.data(), w.ranges.size(), w.arena.data());
    RenderMemory mem(w.memory);
    test::require(mem.struct_span(kBase + 0x100, 0x40) != nullptr, "no overlay: plain live span");
    mem.overlay(&view);
    test::require(mem.struct_span(kBase + 0x100, 0x40) == w.arena.data(), "whole copy");
    test::require(mem.struct_span(kBase + 0x120, 0x20) == w.arena.data() + 0x20, "inside the copy");
    test::require(mem.struct_span(kBase + 0xF0, 0x20) == nullptr, "partly captured: per word");
    test::require(mem.struct_span(kBase + 0x200, 0x20) != nullptr, "clear of every range: live");
    test::require(mem.struct_span(kBase + 0x200, 0) == nullptr, "empty range");
    test::require(mem.struct_span(0xFFFFFFF0u, 0x20) == nullptr, "wraps the address space");
    test::require(mem.struct_span(0x10, 0x20) == nullptr, "unmapped: per word (faults stay on the word path)");
    rthread::ReadCheck check;
    mem.check(&check);
    test::require(mem.struct_span(kBase + 0x100, 0x40) == nullptr, "read check set: per word");
    mem.check(nullptr);
    RenderSnapshot snap(8);
    snap.add(kBase + 0x100, 0x40);
    snap.finalize(w.memory);
    mem.overlay(nullptr);
    mem.bind(&snap);
    test::require(mem.struct_span(kBase + 0x100, 0x40) == nullptr, "snapshot bound: per word");
}

void check_read_words() {
    World w;
    RenderMemory mem(w.memory);
    const auto span = [&](uint32_t a, uint64_t n) { return mem.struct_span(a, n); };
    const auto word = [&](uint32_t a) { return mem.read32(a, 0); };
    const auto seven = [](uint32_t) { return 7u; };
    uint32_t ref[8], out[8];
    for (uint32_t i = 0; i < 8; ++i) ref[i] = mem.read32(kBase + 0x400 + 4 * i, 0);

    ss::set_mode_for_test(ss::Mode::off);
    auto s0 = ss::snapshot();
    ss::read_words(kBase + 0x400, 8, out, span, word);
    auto s1 = ss::snapshot();
    test::require(std::equal(out, out + 8, ref) && s1.used == s0.used && s1.fallback == s0.fallback,
                  "off: per word, nothing counted");

    ss::set_mode_for_test(ss::Mode::on);
    ss::read_words(kBase + 0x400, 8, out, span, seven);
    auto s2 = ss::snapshot();
    test::require(std::equal(out, out + 8, ref) && s2.used == s1.used + 1 && s2.words == s1.words + 8,
                  "on: span used (the word function is not called)");
    ss::read_words(0x10, 2, out, span, seven);
    auto s3 = ss::snapshot();
    test::require(out[0] == 7u && s3.fallback == s2.fallback + 1, "on: no span -> per word, counted");

    ss::set_mode_for_test(ss::Mode::verify);
    ss::read_words(kBase + 0x400, 8, out, span, word);
    auto s4 = ss::snapshot();
    test::require(std::equal(out, out + 8, ref) && s4.bad == s3.bad, "verify: same bytes, bad 0");
    std::array<uint8_t, 32> wrong{};
    ss::read_words(kBase + 0x400, 8, out, [&](uint32_t, uint64_t) { return wrong.data(); }, word);
    auto s5 = ss::snapshot();
    test::require(std::equal(out, out + 8, ref), "verify returns the per-word values");
    test::require(s5.bad == s4.bad + 8, "verify counts every differing word (negative control)");
    test::require(ss::line(600, 300, s5, s0).rfind("sspan: swap=600 frames=300 mode=verify ", 0) == 0, "line");
    ss::set_mode_for_test(ss::Mode::off);
    test::require(ss::parse("1") == ss::Mode::on && ss::parse("verify") == ss::Mode::verify &&
                      ss::parse("0") == ss::Mode::off && ss::parse(nullptr) == ss::Mode::off &&
                      ss::parse("yes") == ss::Mode::off,
                  "word parse");
}

// The census sees the saving: a 9-word descriptor = 9 finds per word, 1 find with the span.
void check_find_count() {
    namespace rc = nwii::runtime::rd32census;
    World w;
    w.ranges.push_back(w.copy(kBase + 0x800, 0x88));
    const rthread::SnapView view(w.ranges.data(), w.ranges.size(), w.arena.data());
    RenderMemory mem(w.memory);
    mem.overlay(&view);
    rc::set_on_for_test(true);
    rc::flush_this_thread();
    auto c0 = rc::snapshot();
    {
        rc::Scope s(rc::kDesc);
        for (uint32_t o : {0x04u, 0x08u, 0x14u, 0x20u, 0x24u, 0x30u, 0x34u, 0x3Cu, 0x84u})
            (void)mem.read32(kBase + 0x800 + o, 0);
    }
    rc::flush_this_thread();
    auto c1 = rc::snapshot();
    {
        rc::Scope s(rc::kDesc);
        (void)mem.struct_span(kBase + 0x800, 0x88);
    }
    rc::flush_this_thread();
    auto c2 = rc::snapshot();
    rc::set_on_for_test(false);
    test::require(c1.c[rc::kDesc][rc::kFd] - c0.c[rc::kDesc][rc::kFd] == 9, "per word: 9 finds");
    test::require(c2.c[rc::kDesc][rc::kFd] - c1.c[rc::kDesc][rc::kFd] == 1, "span: 1 find");
}

}  // namespace

int main() {
    check_refusals();
    check_read_words();
    check_find_count();
    check_differential();
    std::puts("snap_span_test OK");
    return 0;
}
