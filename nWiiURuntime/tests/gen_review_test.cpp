// revA (review of nxgen / nxL1 on best14b): regression tests on synthetic data.
//  1. Store: a verify refill after an unnotified write has no content label, so
//     a memo keyed by content_gen (the renderer's index scan memo) cannot serve
//     the result computed from the stale bytes.
//  2. StreamCache: a vertex span that crosses 2^32 (read wrapped) never reuses
//     a generation-keyed signature: range_gen stops at 2^32 and would miss a
//     write to the wrapped low pages.
#undef NDEBUG
#include "runtime/gx2_draw_prep.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_verify_refill_unlabelled() {
    std::vector<uint8_t> guest(4096, 0x11);
    std::vector<uint8_t> storage(16 * 1024);
    wgen::Store store(storage.data(), storage.size(), 0);
    const auto copy = [&](uint8_t* d) { std::memcpy(d, guest.data(), 512); };
    bool hit = false, bad = false;
    uint32_t label = 0;
    constexpr uint32_t kA = 0x20000000;
    store.get(kA, 512, 9, 1, 0, true, copy, &hit, &bad, &label);
    test::require(!hit && label == 9, "fill: labelled with its generation");
    store.get(kA, 512, 9, 2, 0, true, copy, &hit, &bad, &label);
    test::require(hit && !bad && label == 9, "equal verified reuse keeps the label");
    guest[17] = 0x22;  // no notification: generation stays 9
    const uint64_t o = store.get(kA, 512, 9, 3, 0, true, copy, &hit, &bad, &label);
    test::require(bad && store.bytes_at(o)[17] == 0x22, "verify refills with the fresh bytes");
    test::require(label == wgen::Store::kNoLabel,
                  "the refill is not labelled 9 (9 named the stale bytes)");
    store.get(kA, 512, 9, 4, 0, true, copy, &hit, &bad, &label);
    test::require(hit && !bad && label == wgen::Store::kNoLabel, "later reuses stay unlabelled");
    // a notified write moves the generation: a normal fill, labelled again
    guest[18] = 0x33;
    store.get(kA, 512, 10, 5, 0, true, copy, &hit, &bad, &label);
    test::require(!hit && label == 10, "a moved generation labels the new block");
    test::require(wgen::Store::kNoLabel >= wgen::Map::kLimit, "kNoLabel is never a real generation");

    // The renderer's use (wiiu_renderer.h live_snap_plan): ScanMemo keyed by the label.
    wgen::ScanMemo<drawprep::IndexRange> memo;
    drawprep::IndexRange stale{false, 0, 5}, out{};
    memo.put(kA, 256, 0, 0, 9, stale);  // scanned from the stale bytes at label 9
    test::require(memo.find(kA, 256, 0, 0, 9, out), "control: the stale result is keyed by 9");
    test::require(!memo.find(kA, 256, 0, 0, wgen::Store::kNoLabel, out),
                  "the refilled block's label does not find it");
}

// Sparse big-endian guest memory over the whole 32-bit space (4 KiB pages).
struct SparseMem {
    mutable std::unordered_map<uint32_t, std::vector<uint8_t>> pages;
    uint8_t* at(uint32_t a) const {
        auto& p = pages[a >> 12];
        if (p.empty()) p.assign(4096, 0);
        return p.data() + (a & 0xFFF);
    }
    uint8_t read8(uint32_t a, uint32_t) const { return *at(a); }
    uint32_t read32(uint32_t a, uint32_t) const {
        return (uint32_t{read8(a, 0)} << 24) | (uint32_t{read8(a + 1, 0)} << 16) |
               (uint32_t{read8(a + 2, 0)} << 8) | read8(a + 3, 0);
    }
    void write32(uint32_t a, uint32_t v) {
        *at(a) = uint8_t(v >> 24), *at(a + 1) = uint8_t(v >> 16), *at(a + 2) = uint8_t(v >> 8), *at(a + 3) = uint8_t(v);
    }
};

void test_span_across_4g() {
    wgen::Map map;
    wgen::KindCounters counters;
    drawprep::StreamCache cache;
    cache.set_gen(&map, /*fast*/ true, /*verify*/ false, &counters);
    SparseMem mem;
    // 4 vertices, stride 0x800, 4-byte elements: 0xFFFFF000, 0xFFFFF800, then
    // wrapped 0x00000000 and 0x00000800.
    const drawprep::StreamKey k{0xFFFFF000u, 0x800, 0, 26, 2, 0, 0, 0, 4, 4};
    for (uint32_t v = 0; v < 4; ++v) mem.write32(0xFFFFF000u + v * 0x800, 0x1000 + v);
    const uint64_t s1 = cache.span_signature(mem, k, 1, false);
    const uint64_t s1b = cache.span_signature(mem, k, 2, false);
    test::require(s1 == s1b, "stable signature without writes");
    // a notified write to the wrapped part of the span
    mem.write32(0x00000000u, 0xABCD);
    map.bump(0x00000000u, 4, wgen::kSrcDcFlush);
    const uint64_t s2 = cache.span_signature(mem, k, 3, false);
    test::require(s2 != s1, "a notified write to the wrapped low page changes the signature");
    test::require(counters.reuse[wgen::kSpan].load() == 0, "a span across 2^32 is never reused by generation");

    // control: a span below 2^32 is still generation-keyed
    const drawprep::StreamKey low{0x10000000u, 0x800, 0, 26, 2, 0, 0, 0, 4, 4};
    cache.span_signature(mem, low, 4, false);
    cache.span_signature(mem, low, 5, false);
    test::require(counters.reuse[wgen::kSpan].load() == 1, "control: an in-range span reuses its signature");
}
}  // namespace

int main() {
    test_verify_refill_unlabelled();
    test_span_across_4g();
    std::puts("gen_review_test ok");
    return 0;
}
