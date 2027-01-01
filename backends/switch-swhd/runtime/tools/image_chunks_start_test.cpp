// SPDX-License-Identifier: MPL-2.0
// (yoshi-imgheap-1231) WWHD_DK_IMAGE_CHUNKS_START (runtime/src/gfx/deko/image_chunks_start.h). Synthetic:
//   - parse: off for unset / empty / 0 / 1 / signs / spaces / trailing text / not a number; 2..kMax as given; above
//     kMax (and numbers that overflow) clamped to kMax;
//   - fill: makes exactly want - have chunks, none when the heap already has them, stops at the first "no" (and does
//     not ask again), counts only chunks made;
//   - a model of the heap with chunks never given back (memory.cpp): for every demand trace, the start word with the
//     trace's own peak ends with the same chunk count (= the same memory at the peak) and makes no chunk after start;
//     a smaller word makes exactly the missing ones later; a limit (max chunks) is never passed.
// Build: tools/swhdbase/test_imgheap.sh (ASan+UBSan).
#include "gfx/deko/image_chunks_start.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#define CHECK(x)                                                                  \
    do {                                                                          \
        if (!(x)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); \
            std::abort();                                                         \
        }                                                                         \
    } while (0)

namespace cs = gfxdk::chunks_start;

static void test_parse() {
    CHECK(cs::parse(nullptr) == 0);
    CHECK(cs::parse("") == 0);
    CHECK(cs::parse("0") == 0);
    CHECK(cs::parse("1") == 0);
    CHECK(cs::parse("-1") == 0);
    CHECK(cs::parse("-4") == 0);
    CHECK(cs::parse("+4") == 0);
    CHECK(cs::parse(" 4") == 0);
    CHECK(cs::parse("4 ") == 0);
    CHECK(cs::parse("4x") == 0);
    CHECK(cs::parse("x4") == 0);
    CHECK(cs::parse("on") == 0);
    CHECK(cs::parse("2") == 2);
    CHECK(cs::parse("3") == 3);
    CHECK(cs::parse("4") == 4);
    CHECK(cs::parse("04") == 4);
    CHECK(cs::parse("7") == 7);
    CHECK(cs::parse("8") == cs::kMax);
    CHECK(cs::kMax == 8);
    CHECK(cs::parse("9") == cs::kMax);
    CHECK(cs::parse("64") == cs::kMax);
    CHECK(cs::parse("99999999999999999999999") == cs::kMax);  // strtoul overflow: ULONG_MAX, clamped
    for (uint32_t v = 2; v <= cs::kMax; v++) {
        char b[8];
        snprintf(b, sizeof b, "%u", v);
        CHECK(cs::parse(b) == v);
    }
}

static void test_fill() {
    int calls = 0;
    auto yes = [&] { calls++; return true; };
    CHECK(cs::fill(4, 1, yes) == 3 && calls == 3);
    calls = 0;
    CHECK(cs::fill(4, 4, yes) == 0 && calls == 0);
    calls = 0;
    CHECK(cs::fill(4, 6, yes) == 0 && calls == 0);  // more than wanted already: none
    calls = 0;
    CHECK(cs::fill(0, 1, yes) == 0 && calls == 0);  // off
    calls = 0;
    CHECK(cs::fill(2, 0, yes) == 2 && calls == 2);
    // stops at the first no and does not ask again
    for (int okBefore = 0; okBefore < 5; okBefore++) {
        calls = 0;
        auto some = [&] { return calls++ < okBefore; };
        const uint32_t made = cs::fill(5, 0, some);
        CHECK(made == uint32_t(okBefore));
        CHECK(calls == okBefore + 1);
    }
}

// the heap model: demand per frame in chunks (the image bytes a frame needs, rounded up to chunks); a chunk is made when
// demand passes the count and never given back; maxChunks = WWHD_DK_IMAGE_CHUNKS_MAX
struct Heap {
    size_t chunks = 0, maxChunks;
    std::vector<size_t> madeAt;  // frame of each chunk (0 = start)
    explicit Heap(size_t m) : maxChunks(m) {}
    bool add(size_t frame) {
        if (chunks >= maxChunks) return false;
        chunks++;
        madeAt.push_back(frame);
        return true;
    }
};

static Heap run(const std::vector<size_t>& demand, const char* word, size_t maxChunks) {
    Heap h(maxChunks);
    CHECK(h.add(0));  // memory_init's first chunk
    cs::fill(cs::parse(word), h.chunks, [&] { return h.add(0); });
    for (size_t f = 0; f < demand.size(); f++)
        while (h.chunks < demand[f] && h.add(f + 1)) {}
    return h;
}

static void test_model() {
    std::mt19937 rng(1231);
    for (int t = 0; t < 20000; t++) {
        std::vector<size_t> d(1 + rng() % 200);
        size_t cur = 1;
        for (auto& v : d) {
            if (rng() % 8 == 0) cur = std::min<size_t>(cur + 1 + rng() % 2, 10);
            else if (rng() % 16 == 0 && cur > 1) cur--;  // demand drops (evictions): chunks stay
            v = cur;
        }
        const size_t peak = std::max<size_t>(1, *std::max_element(d.begin(), d.end()));
        const size_t maxChunks = rng() % 4 == 0 ? 1 + rng() % 12 : SIZE_MAX;
        const Heap off = run(d, nullptr, maxChunks);
        CHECK(off.chunks == std::min(peak, maxChunks));
        char w[8];
        snprintf(w, sizeof w, "%zu", peak);
        const Heap on = run(d, w, maxChunks);
        if (peak <= cs::kMax) {
            CHECK(on.chunks == off.chunks);  // the same memory at the peak
            for (size_t f : on.madeAt) CHECK(f == 0);  // none in a frame
        } else {
            CHECK(on.chunks == off.chunks);
            CHECK(size_t(std::count(on.madeAt.begin(), on.madeAt.end(), 0)) == std::min<size_t>(cs::kMax, maxChunks));
        }
        CHECK(on.chunks <= maxChunks);
        // a smaller start word: exactly the missing chunks come later, the total as without the word
        if (peak > 2) {
            snprintf(w, sizeof w, "%zu", peak - 1);
            const Heap part = run(d, w, maxChunks);
            CHECK(part.chunks == off.chunks);
            if (maxChunks >= peak && peak - 1 <= cs::kMax) CHECK(std::count_if(part.madeAt.begin(), part.madeAt.end(), [](size_t f) { return f > 0; }) == 1);
        }
    }
}

int main() {
    test_parse();
    test_fill();
    test_model();
    puts("image_chunks_start_test: ok");
    return 0;
}
