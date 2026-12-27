// nxrender: nx/uniform_hash.h (sparse push layout, hash shadow), synthetic images.
// A reference ring slot is built from the full image; the sparse layout must give the same bytes over every byte a
// shader can read inside the bound length (the hole compared only in zero mode), and the hash must separate images
// that differ in head, tail or hole length.
#undef NDEBUG
#include "nx/uniform_hash.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <vector>

using namespace nwii::nx::uhash;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

static std::vector<uint8_t> apply(const SparseLayout& l, const std::vector<uint8_t>& head,
                                  const std::vector<uint8_t>& tail, uint8_t stale) {
    std::vector<uint8_t> slot(l.length + 64, stale);
    std::copy(head.begin(), head.end(), slot.begin());
    for (uint32_t i = l.zero_from; i < l.zero_to; ++i) slot[i] = 0;
    if (l.tail_len) std::copy(tail.begin(), tail.end(), slot.begin() + l.tail_at);
    slot.resize(l.length);
    return slot;
}

int main() {
    std::mt19937 rng(7);
    for (int iter = 0; iter < 2000; ++iter) {
        const uint32_t head_len = 16 * (1 + rng() % 300), hole_len = 16 * (rng() % 1600),
                       tail_len = 16 * (rng() % 3);
        std::vector<uint8_t> head(head_len), tail(tail_len);
        for (auto& b : head) b = uint8_t(rng());
        const bool zero_tail = rng() % 3 == 0;
        for (auto& b : tail) b = zero_tail ? 0 : uint8_t(rng());
        std::vector<uint8_t> full = head;
        full.resize(head_len + hole_len, 0);
        full.insert(full.end(), tail.begin(), tail.end());
        for (int zero = 0; zero < 2; ++zero)
            for (int trim = 0; trim < 2; ++trim) {
                const auto l = sparse_layout(head_len, hole_len, tail.data(), tail_len, zero, trim);
                const auto slot = apply(l, head, tail, 0xCD);
                require(l.length <= full.size(), "never binds more than the image");
                if (trim && (tail_len == 0 || zero_tail)) {
                    require(l.length == head_len, "zero tail + trim: binding ends after the head");
                } else {
                    require(l.length == full.size(), "binding covers the whole image");
                }
                for (uint32_t i = 0; i < l.length; ++i) {
                    const bool in_hole = i >= head_len && i < head_len + hole_len;
                    if (in_hole && !zero) continue;  // skip mode: don't care
                    require(slot[i] == full[i], "slot bytes equal the full image (hole zero in zero mode)");
                }
            }
    }
    // hash
    std::vector<uint8_t> a(4096);
    for (auto& b : a) b = uint8_t(rng());
    auto b = a;
    require(hash(a.data(), 4096) == hash(b.data(), 4096), "equal bytes equal hash");
    std::set<uint64_t> seen;
    for (uint32_t i = 0; i < 4096; i += 7) {
        b = a;
        b[i] ^= 1;
        require(seen.insert(hash(b.data(), 4096)).second, "single-bit changes give distinct hashes");
    }
    for (uint32_t n = 0; n < 70; ++n) require(seen.insert(hash(a.data(), n)).second, "lengths separate");
    const uint64_t s1 = sparse_hash(a.data(), 256, 1024, a.data() + 256, 16);
    require(s1 != sparse_hash(a.data(), 256, 1040, a.data() + 256, 16), "hole length is part of the hash");
    require(s1 != sparse_hash(a.data(), 256, 1024, a.data() + 272, 16), "tail is part of the hash");
    require(s1 == sparse_hash(a.data(), 256, 1024, a.data() + 256, 16), "sparse hash is stable");
    HashShadow sh;
    require(!sh.same(0, 0, 1, 16), "empty shadow");
    sh.record(0, 0, 1, 16);
    require(sh.same(0, 0, 1, 16) && !sh.same(0, 0, 1, 32) && !sh.same(1, 0, 1, 16) && !sh.same(0, 0, 2, 16),
            "match needs stage, slot, hash and length");
    sh.forget(0, 0);
    require(!sh.same(0, 0, 1, 16), "forget");
    sh.record(2, 3, 5, 16);
    sh.reset();
    require(!sh.same(2, 3, 5, 16), "reset");
    require(!sh.same(3, 0, 0, 0) && !sh.same(0, 4, 0, 0), "out of range never matches");
    std::puts("nx_uniform_hash_test OK");
    return 0;
}
