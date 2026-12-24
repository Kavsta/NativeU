// nxrcpu2: nx/uniform_zero_ring.h (NWIIU_NX_UNIFORM_ZERO_RING), synthetic pushes.
// A simulated command buffer (uniform chunks, forward-only cursor, acquire/reuse, trim of tail chunks) runs random
// sparse and plain pushes through write_sparse / write_plain twice: once the old way (zero_ring=false) and once with
// the zero ring. Every slot must hold the same bytes as the reference image over the bytes the old path defined
// (head, zero hole, tail, zero padding up to zero_to), and the zero ring must also leave the rest of the bound size
// zero. Chunks start as garbage (pool memory), the zero ring zeroes a chunk when it is allocated.
#undef NDEBUG
#include "nx/bind_shadow.h"
#include "nx/uniform_zero_ring.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace nwii::nx;

static void require(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        std::exit(1);
    }
}

constexpr uint32_t kChunk = 64u << 10, kAlign = 256;

struct Ring {
    bool zero_ring;
    std::vector<std::vector<uint8_t>> chunks;
    size_t index = 0;
    uint32_t cursor = 0;
    zring::Dirty dirty;
    std::mt19937* rng;
    uint64_t zeroed = 0, skipped = 0;
    void acquire() {
        index = 0;
        cursor = 0;
        if (zero_ring)
            zeroed += dirty.clear(chunks.size(), [&](uint32_t c, uint32_t off, uint32_t len) {
                std::memset(chunks[c].data() + off, 0, len);
            });
    }
    uint8_t* alloc(uint32_t size, uint32_t& chunk, uint32_t& at) {
        for (;;) {
            if (index < chunks.size() && cursor + size <= kChunk) break;
            if (index < chunks.size()) {
                ++index;
                cursor = 0;
                continue;
            }
            std::vector<uint8_t> c(kChunk);
            for (auto& b : c) b = uint8_t((*rng)() | 1);  // pool memory: garbage, never zero
            if (zero_ring) std::fill(c.begin(), c.end(), 0);
            chunks.push_back(std::move(c));
        }
        chunk = uint32_t(index);
        at = cursor;
        cursor += size;
        return chunks[index].data() + at;
    }
    void trim(size_t keep) {
        if (chunks.size() > keep) chunks.resize(keep);
    }
};

static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

int main() {
    // Dirty: sequential ranges merge, gaps do not, clear skips trimmed chunks.
    {
        zring::Dirty d;
        d.note(0, 0, 16);
        d.note(0, 16, 32);
        d.note(0, 64, 8);
        d.note(1, 0, 8);
        d.note(1, 8, 0);
        require(d.size() == 3, "merge");
        uint64_t seen = 0;
        const uint64_t z = d.clear(1, [&](uint32_t c, uint32_t, uint32_t len) {
            require(c == 0, "trimmed chunk skipped");
            seen += len;
        });
        require(z == 56 && seen == 56 && d.empty(), "clear bytes");
    }
    std::mt19937 rng(23);
    for (int round = 0; round < 40; ++round) {
        Ring ref{false, {}, 0, 0, {}, &rng}, zr{true, {}, 0, 0, {}, &rng};
        for (int use = 0; use < 12; ++use) {
            ref.acquire();
            zr.acquire();
            const int pushes = 20 + int(rng() % 60);
            for (int p = 0; p < pushes; ++p) {
                const bool sparse = rng() % 3 != 0;
                const bool trim = rng() % 2 == 0, skip = rng() % 2 == 0;
                std::vector<uint8_t> image;  // what the shader may read over the bound size
                uint32_t size = 0, defined = 0;
                uint8_t *a = nullptr, *b = nullptr;
                uint32_t ca, aa, cb, ab;
                if (sparse) {
                    const uint32_t head_len = 16 * (1 + rng() % 120), hole_len = 16 * (rng() % 700),
                                   tail_len = 16 * (rng() % 3);
                    std::vector<uint8_t> head(head_len), tail(tail_len);
                    for (auto& x : head) x = uint8_t(rng());
                    const bool zero_tail = rng() % 3 == 0;
                    for (auto& x : tail) x = zero_tail ? 0 : uint8_t(rng());
                    const auto l = uhash::sparse_layout(head_len, hole_len, tail.data(), tail_len, true, trim);
                    size = align_up(std::max<uint32_t>(l.length, 16), kAlign);
                    if (size > kChunk) continue;
                    const uint32_t end = l.tail_len != 0 ? l.tail_at + l.tail_len : head_len;
                    const bool trimmed = trim && l.length < head_len + hole_len + tail_len;
                    const uint32_t zero_to = shadow::zero_fill_to(std::max(end, l.length), size, skip, trimmed);
                    image.assign(size, 0);
                    std::copy(head.begin(), head.end(), image.begin());
                    if (l.tail_len) std::copy(tail.begin(), tail.end(), image.begin() + l.tail_at);
                    // old path: padding only when the slot ends with head/tail (end >= length); a hole with no tail
                    // after it leaves [length, zero_to) as it was (the zero ring makes it zero)
                    defined = zero_to > end && end >= l.length ? zero_to : std::max(end, l.length);
                    a = ref.alloc(size, ca, aa);
                    b = zr.alloc(size, cb, ab);
                    zring::write_sparse(a, ca, aa, l, head.data(), head_len, tail.data(), end, zero_to, false, &ref.dirty);
                    const auto s = zring::write_sparse(b, cb, ab, l, head.data(), head_len, tail.data(), end, zero_to,
                                                       true, &zr.dirty);
                    zr.skipped += s.hole + s.pad;
                    require(ref.dirty.empty(), "old path records nothing");
                } else {
                    const uint32_t length = 4 * (1 + rng() % 900);
                    std::vector<uint8_t> data(length);
                    for (auto& x : data) x = uint8_t(rng());
                    size = align_up(std::max<uint32_t>(length, 16), kAlign);
                    const uint32_t zero_to = shadow::zero_fill_to(length, size, skip, false);
                    image.assign(size, 0);
                    std::copy(data.begin(), data.end(), image.begin());
                    defined = std::max(zero_to, length);
                    a = ref.alloc(size, ca, aa);
                    b = zr.alloc(size, cb, ab);
                    zring::write_plain(a, ca, aa, data.data(), length, zero_to, false, &ref.dirty);
                    const auto s = zring::write_plain(b, cb, ab, data.data(), length, zero_to, true, &zr.dirty);
                    zr.skipped += s.pad;
                }
                for (uint32_t i = 0; i < defined; ++i) require(a[i] == image[i], "reference slot = image");
                for (uint32_t i = 0; i < size; ++i) require(b[i] == image[i], "zero-ring slot = image (whole bound size)");
            }
            if (rng() % 4 == 0) {  // trim of idle buffers (nx_sdl_trim_rings) between uses
                const size_t keep = rng() % 3;
                ref.trim(keep);
                zr.trim(keep);
            }
        }
        require(zr.skipped > 0, "zero ring skipped writes");
    }
    std::puts("nx_uniform_zero_ring_test: ok");
    return 0;
}
