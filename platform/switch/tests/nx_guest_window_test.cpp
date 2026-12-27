// nxmem (2026-12-22): nx/guest_window.h (word parsing, code-memory backing slabs). Synthetic data only.
#include "nx/guest_window.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
int g_failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

using nwii::nx::BackingSlab;
using nwii::nx::GuestWindowKind;
using nwii::nx::parse_guest_window;

void test_words() {
    check(!parse_guest_window(nullptr, nullptr).on(), "unset = off");
    check(!parse_guest_window("0", "touch").on(), "0 = off");
    check(!parse_guest_window("", nullptr).on(), "empty = off");
    check(!parse_guest_window(nullptr, nullptr).commit_on_touch, "off: whole-mapping commits (nxm1 behaviour)");
    const auto a = parse_guest_window("1", nullptr);
    check(a.kind == GuestWindowKind::automatic && a.try_physical() && a.try_codemem(), "1 = physical then codemem");
    check(a.commit_on_touch, "on: touch by default");
    check(!parse_guest_window("1", "map").commit_on_touch, "NWIIU_NX_WINDOW_COMMIT=map");
    check(parse_guest_window("1", "touch").commit_on_touch, "NWIIU_NX_WINDOW_COMMIT=touch");
    // nxfaultheap: hybrid = its own policy, never touch; only with the window word on.
    check(parse_guest_window("1", "hybrid").commit_hybrid && !parse_guest_window("1", "hybrid").commit_on_touch,
          "NWIIU_NX_WINDOW_COMMIT=hybrid");
    check(!parse_guest_window("1", "map").commit_hybrid && !parse_guest_window("1", nullptr).commit_hybrid &&
              !parse_guest_window("1", "touch").commit_hybrid,
          "other commit words are not hybrid");
    check(!parse_guest_window("0", "hybrid").commit_hybrid, "window off: hybrid ignored");
    const auto c = parse_guest_window("codemem", nullptr);
    check(c.try_codemem() && !c.try_physical(), "codemem only");
    const auto p = parse_guest_window("physical", nullptr);
    check(p.try_physical() && !p.try_codemem(), "physical only");
    check(parse_guest_window("auto", nullptr).kind == GuestWindowKind::automatic, "auto");
}

struct FakeHeap {
    static std::vector<std::pair<size_t, size_t>> calls;  // (align, bytes)
    static size_t budget;                                 // bytes left
    static std::vector<void*> blocks;
    static void* alloc(size_t align, size_t bytes) {
        calls.push_back({align, bytes});
        if (bytes > budget) return nullptr;
        budget -= bytes;
        void* p = std::aligned_alloc(align, bytes);
        blocks.push_back(p);
        return p;
    }
    static void reset(size_t b) {
        for (void* p : blocks) std::free(p);
        blocks.clear();
        calls.clear();
        budget = b;
    }
};
std::vector<std::pair<size_t, size_t>> FakeHeap::calls;
size_t FakeHeap::budget = 0;
std::vector<void*> FakeHeap::blocks;

constexpr uint64_t G = 0x200000;  // 2 MiB granule

void test_slab_carving() {
    FakeHeap::reset(size_t{1} << 30);
    BackingSlab<void* (*)(size_t, size_t)> s(FakeHeap::alloc, G, 8 * G);
    uint8_t* a = s.take(G);
    uint8_t* b = s.take(2 * G);
    uint8_t* c = s.take(G);
    check(a != nullptr && b == a + G && c == b + 2 * G, "consecutive pieces are contiguous in one slab");
    check(FakeHeap::calls.size() == 1 && FakeHeap::calls[0].first == G && FakeHeap::calls[0].second == 8 * G,
          "one 2 MiB-aligned slab");
    check(reinterpret_cast<uintptr_t>(a) % G == 0, "pieces granule-aligned");
    check(s.take(G + 1) == nullptr && s.take(0) == nullptr, "only granule multiples");
    uint8_t* d = s.take(5 * G);  // 4 left in the slab: new slab, tail wasted
    check(d != nullptr && FakeHeap::calls.size() == 2, "a request larger than the rest opens a new slab");
    check(s.wasted_bytes() == 4 * G, "the tail of the old slab is counted as wasted");
    uint8_t* e = s.take(20 * G);  // larger than a slab: own slab of exactly that size
    check(e != nullptr && FakeHeap::calls.back().second == 20 * G, "oversized request = own slab");
    check(s.taken_bytes() == (1 + 2 + 1 + 5 + 20) * G, "taken");
    check(s.reserved_bytes() == (8 + 8 + 20) * G, "reserved");
    check(s.slabs().size() == 3, "slab list (for release)");
}

void test_slab_low_memory() {
    FakeHeap::reset(3 * G);
    BackingSlab<void* (*)(size_t, size_t)> s(FakeHeap::alloc, G, 8 * G);
    uint8_t* a = s.take(G);  // 8 G slab does not fit: falls back to exactly 1 G
    check(a != nullptr && FakeHeap::calls.size() == 2 && FakeHeap::calls[1].second == G, "fallback to the exact size");
    check(s.take(2 * G) != nullptr, "the last 2 granules");
    check(s.take(G) == nullptr, "out of memory = nullptr");
}

void test_give_back() {
    FakeHeap::reset(size_t{1} << 30);
    BackingSlab<void* (*)(size_t, size_t)> s(FakeHeap::alloc, G, 8 * G);
    uint8_t* a = s.take(G);
    uint8_t* b = s.take(G);
    s.give_back(b, G);  // a failed map returns its piece
    check(s.take(G) == b, "the returned piece is reused");
    s.give_back(a, G);  // not the last piece: ignored
    check(s.take(G) == b + G, "only the last piece can go back");
    check(s.taken_bytes() == 3 * G, "taken after give_back");
}

// nxfaultheap: take_some uses the tail of the current slab before opening a new one (no wasted tails).
void test_take_some() {
    FakeHeap::reset(size_t{1} << 30);
    BackingSlab<void* (*)(size_t, size_t)> s(FakeHeap::alloc, G, 8 * G);
    uint64_t got = 0;
    uint8_t* a = s.take_some(3 * G, &got);
    check(a != nullptr && got == 3 * G, "fits: whole request");
    uint8_t* b = s.take_some(7 * G, &got);  // 5 left: the tail first
    check(b == a + 3 * G && got == 5 * G && FakeHeap::calls.size() == 1, "tail first, no new slab yet");
    uint8_t* c = s.take_some(2 * G, &got);  // slab empty: new slab
    check(c != nullptr && got == 2 * G && FakeHeap::calls.size() == 2, "then a new slab for the rest");
    check(s.wasted_bytes() == 0, "no wasted tail");
    uint8_t* d = s.take_some(40 * G, &got);  // 6 left in slab 2, then an oversized request
    check(d == c + 2 * G && got == 6 * G, "tail of slab 2");
    uint8_t* e = s.take_some(34 * G, &got);
    check(e != nullptr && got == 34 * G && FakeHeap::calls.back().second == 34 * G, "rest = own slab");
    check(s.taken_bytes() == (3 + 5 + 2 + 6 + 34) * G && s.reserved_bytes() == (8 + 8 + 34) * G && s.wasted_bytes() == 0,
          "taken == reserved, nothing wasted");
    check(s.take_some(G + 1, &got) == nullptr && got == 0 && s.take_some(0, &got) == nullptr, "only granule multiples");
    // A loop like map_codemem's: every request is served in pieces whose sizes add up, all granule aligned.
    FakeHeap::reset(size_t{1} << 30);
    BackingSlab<void* (*)(size_t, size_t)> t(FakeHeap::alloc, G, 8 * G);
    uint64_t want_total = 0;
    for (uint64_t req : {1, 3, 5, 2, 9, 1, 1, 12, 4, 7}) {
        uint64_t done = 0;
        while (done < req * G) {
            uint8_t* p = t.take_some(req * G - done, &got);
            check(p != nullptr && got != 0 && got % G == 0 && reinterpret_cast<uintptr_t>(p) % G == 0, "piece ok");
            done += got;
        }
        check(done == req * G, "request served exactly");
        want_total += req * G;
    }
    check(t.taken_bytes() == want_total && t.wasted_bytes() == 0, "loop: no waste");
    check(t.reserved_bytes() - t.taken_bytes() < 8 * G, "only the open slab's tail is unused");
    // Low memory: the tail is still usable when a new slab cannot be had.
    FakeHeap::reset(8 * G);
    BackingSlab<void* (*)(size_t, size_t)> u(FakeHeap::alloc, G, 8 * G);
    check(u.take_some(6 * G, &got) != nullptr && got == 6 * G, "low: first");
    check(u.take_some(4 * G, &got) != nullptr && got == 2 * G, "low: the tail");
    check(u.take_some(2 * G, &got) == nullptr && got == 0, "low: then out of memory");
}

// nxwindow: NWIIU_NX_WINDOW_GRANULE_KB parsing.
void test_granule_word() {
    using nwii::nx::kWindowGranuleDefault;
    using nwii::nx::parse_window_granule;
    check(parse_window_granule(nullptr) == kWindowGranuleDefault, "unset = 2 MiB");
    check(parse_window_granule("") == kWindowGranuleDefault, "empty = 2 MiB");
    check(parse_window_granule("2048") == (uint64_t{2} << 20), "2048 KiB");
    check(parse_window_granule("256") == (uint64_t{256} << 10), "256 KiB");
    check(parse_window_granule("64") == (uint64_t{64} << 10), "64 KiB = minimum");
    check(parse_window_granule("32") == kWindowGranuleDefault, "below 64 KiB -> default");
    check(parse_window_granule("4096") == kWindowGranuleDefault, "above 2 MiB -> default");
    check(parse_window_granule("192") == kWindowGranuleDefault, "not a power of two -> default");
    check(parse_window_granule("12x") == kWindowGranuleDefault, "junk -> default");
    check(parse_window_granule("99999999999999999999") == kWindowGranuleDefault, "overflow -> default");
}

// nxwindow: guest address -> window offset and granules. Synthetic Wii U regions: MEM2 (0x10000000..0x50000000),
// foreground bucket (0xE0000000, 40 MiB), MEM1 (0xF4000000, 32 MiB), the top of the 4 GiB space.
void test_guest_mapping() {
    using nwii::nx::guest_granules;
    using nwii::nx::kWindowAttrBytes;
    using nwii::nx::window_offset_of_guest;
    check(window_offset_of_guest(0) == kWindowAttrBytes, "guest 0 right after the 1 MiB attribute table");
    check(window_offset_of_guest(0xFFFFFFFFu) == kWindowAttrBytes + 0xFFFFFFFFull, "top byte inside 4 GiB + 1 MiB");
    check(window_offset_of_guest(0xFFFFFFFFu) < (uint64_t{1} << 32) + kWindowAttrBytes, "window size bound");
    for (uint64_t gran : {uint64_t{64} << 10, uint64_t{256} << 10, uint64_t{2} << 20}) {
        // The attribute table never shares a granule with guest byte 0 except at 2 MiB (1 MiB table + 1 MiB guest).
        const auto g0 = guest_granules(0, 1, gran);
        check(g0.first == kWindowAttrBytes / gran, "guest 0 granule");
        // MEM1: 32 MiB at 0xF4000000; 0xF4000000 + 1 MiB is gran-aligned for every pow2 granule <= 1 MiB.
        const auto m1 = guest_granules(0xF4000000u, uint64_t{32} << 20, gran);
        check(m1.last - m1.first + 1 == ((uint64_t{32} << 20) / gran) + (gran > kWindowAttrBytes ? 1 : 0),
              "MEM1 granule count (2 MiB: offset by the 1 MiB table, one extra granule)");
        // Every granule start is gran-aligned inside the window, and the span covers the region exactly.
        check(m1.first * gran <= window_offset_of_guest(0xF4000000u), "MEM1 first granule starts at/below");
        check((m1.last + 1) * gran >= window_offset_of_guest(0xF4000000u) + (uint64_t{32} << 20), "MEM1 covered");
        // Foreground bucket and MEM2 region boundaries: a single byte at each edge lands in one granule.
        for (uint32_t edge : {0x10000000u, 0x4FFFFFFFu, 0xE0000000u, 0xE27FFFFFu}) {
            const auto e = guest_granules(edge, 1, gran);
            check(e.first == e.last, "one byte = one granule");
            check(e.first * gran <= window_offset_of_guest(edge) && window_offset_of_guest(edge) < (e.first + 1) * gran,
                  "edge byte inside its granule");
        }
        // A 4-byte access straddling a granule boundary needs two granules.
        const uint64_t boundary = 8 * gran;  // window offset
        const auto st = guest_granules(static_cast<uint32_t>(boundary - kWindowAttrBytes - 2), 4, gran);
        check(st.last == st.first + 1, "straddling access = two granules");
        // Top of the guest space stays inside the window's granules.
        const auto top = guest_granules(0xFFFFFFFCu, 4, gran);
        check((top.last + 1) * gran >= window_offset_of_guest(0xFFFFFFFFu) + 1, "top covered");
        check(top.last < (((uint64_t{1} << 32) + kWindowAttrBytes + gran - 1) / gran), "top inside the window");
    }
}

// nxwindow: slabs with a small granule stay contiguous and granule-aligned (the source side of consecutive pieces is
// one heap range: the kernel merges the blocks).
void test_small_granule_slab() {
    const uint64_t g = uint64_t{64} << 10;
    FakeHeap::reset(size_t{1} << 30);
    BackingSlab<void* (*)(size_t, size_t)> s(FakeHeap::alloc, g, uint64_t{16} << 20);
    uint8_t* a = s.take(g);
    uint8_t* b = s.take(3 * g);
    check(a != nullptr && b == a + g, "64 KiB pieces contiguous");
    check(reinterpret_cast<uintptr_t>(a) % g == 0, "64 KiB aligned");
    check(FakeHeap::calls.size() == 1 && FakeHeap::calls[0].first == g, "slab aligned to the granule");
    check(s.take(g / 2) == nullptr, "half a granule refused");
}
// pmwin: NWIIU_NX_WINDOW_CHECK_ONLY / NWIIU_NX_WINDOW_LOG_BIG_MB, and the arena split for the nxm4 line.
void test_check_words_and_budget() {
    using nwii::nx::parse_window_check;
    auto c = parse_window_check(nullptr, nullptr);
    check(c.check_only && c.log_big_bytes == (uint64_t{64} << 20), "unset: check-only on, log >= 64 MiB");
    check(!parse_window_check("0", nullptr).check_only && !parse_window_check("off", nullptr).check_only, "0/off");
    check(parse_window_check("1", nullptr).check_only && parse_window_check("", nullptr).check_only, "1/empty = on");
    check(parse_window_check(nullptr, "0").log_big_bytes == 0, "log 0 = off");
    check(parse_window_check(nullptr, "16").log_big_bytes == (uint64_t{16} << 20), "log 16 MiB");
    check(parse_window_check(nullptr, "1x").log_big_bytes == (uint64_t{64} << 20), "junk -> default");
    check(parse_window_check(nullptr, "99999").log_big_bytes == (uint64_t{64} << 20), "too big -> default");
    // b5PW numbers: arena 1458 MiB with 1118 MiB of window backing inside it = 340 MiB of everything else.
    const nwii::nx::WindowBudget b{uint64_t{1458} << 20, uint64_t{1118} << 20};
    check(b.non_window() == (uint64_t{340} << 20), "non-window part of the arena");
    check(nwii::nx::WindowBudget{10, 20}.non_window() == 0, "no underflow");
}
}  // namespace

int main() {
    test_check_words_and_budget();
    test_words();
    test_slab_carving();
    test_slab_low_memory();
    test_give_back();
    test_take_some();
    test_granule_word();
    test_guest_mapping();
    test_small_granule_slab();
    FakeHeap::reset(0);
    {   // nxwin-s1: window candidate vs stack/alias/heap regions
        using nwii::nx::VaRegion;
        const uint64_t G = 1ull << 30;
        const VaRegion r[3] = {{8 * G, 2 * G}, {64 * G, 64 * G}, {0x08000000, 0x180000000ull}};
        check(!nwii::nx::va_overlap(0, 0, 0, 10) && !nwii::nx::va_overlap(5, 5, 10, 5), "s1 overlap case");  // empty / touching = clear
        check(nwii::nx::va_overlap(5, 6, 10, 5) && nwii::nx::va_overlap(10, 5, 5, 6), "s1 overlap case");
        check(nwii::nx::window_conflict(12 * G, 4 * G + (2u << 20), r, 3) == -1, "s1 overlap case");          // between stack and alias
        check(nwii::nx::window_conflict(6 * G, 4 * G + (2u << 20), r, 3) == 0, "s1 overlap case");            // crosses the stack region
        check(nwii::nx::window_conflict(9 * G, G, r, 3) == 0, "s1 overlap case");                             // inside it
        check(nwii::nx::window_conflict(62 * G, 4 * G, r, 3) == 1, "s1 overlap case");                        // runs into alias
        check(nwii::nx::window_conflict(1 * G, 2 * G, r, 3) == 2, "s1 overlap case");                         // heap
        const VaRegion none[1] = {{0, 0}};                                                 // region unknown (0 size)
        check(nwii::nx::window_conflict(6 * G, 4 * G, none, 1) == -1, "s1 overlap case");
        check(nwii::nx::kWindowFindTries >= 8, "s1 overlap case");
    }
    if (g_failures == 0) std::printf("nx_guest_window_test: ok\n");
    return g_failures == 0 ? 0 : 1;
}
