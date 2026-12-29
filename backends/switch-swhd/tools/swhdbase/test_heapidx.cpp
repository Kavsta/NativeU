// SPDX-License-Identifier: MPL-2.0
// (heapidx) host test of the engine-heap index (runtime/src/yexp/yexp_heapidx.h) on synthetic heaps: hand-built lists,
// every insertion / merge case with its expected bytes and r3 / r4, index vs no index on random sequences (a first-fit
// alloc written here from the layout), stale indexes found by the window and counter checks, rebuild of unsorted or
// cyclic lists. No game code (tools/recomp/check_heapidx.py runs the rows against the game's own translation).
//   c++ -std=c++17 -O1 -I runtime/include -I runtime/src/yexp tools/swhdbase/test_heapidx.cpp -o /tmp/t && /tmp/t
#include "yexp_heapidx.h"

#include <sys/mman.h>

#include <cstdio>
#include <vector>

using namespace heapidx;

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static constexpr uint32_t H = 0x0F800000u, R = 0x10000000u, RS = 0x40000u;
static uint64_t s_ = 0x9E3779B97F4A7C15ull;
static uint64_t rnd() { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }

static void hdr(uint32_t b, uint8_t tag, uint32_t size, uint32_t prev, uint32_t next, uint16_t pad = 0) {
    st8(b, tag); st8(b + 1, 0); st16(b + 2, pad); st32(b + 4, size); st32(b + 8, prev); st32(b + 12, next);
}
static void heap_obj(uint32_t start, uint32_t size) {
    memset(ppc_ptr(H), 0, 0x2c);
    st32(H + kStart, start); st32(H + kEnd, start + size); st32(H + 0xC, size);
}
// a free list over the given blocks (address, size), linked in the order given
static void free_list(const std::vector<std::pair<uint32_t, uint32_t>>& b) {
    for (size_t i = 0; i < b.size(); i++)
        hdr(b[i].first, kFreeTag, b[i].second, i ? b[i - 1].first : 0, i + 1 < b.size() ? b[i + 1].first : 0);
    st32(H + kHead, b.empty() ? 0 : b[0].first);
}
// a used block with data at d (header d - 0x10, pad bytes after the block start), pushed on the used list
static uint32_t used(uint32_t blk, uint32_t size, uint16_t pad = 0) {
    const uint32_t h0 = blk + pad, old = ld32(H + kUsedHead);
    hdr(h0, 0x55, size, 0, old, pad);
    if (old) st32(old + kPrev, h0);
    st32(H + kUsedHead, h0);
    return h0 + kHdr;
}
static std::vector<uint32_t> list() {
    std::vector<uint32_t> v;
    for (uint32_t n = ld32(H + kHead); n && v.size() < 100000; n = ld32(n + kNext)) v.push_back(n);
    return v;
}
static Index fresh() { Index ix{}; ix.heap = H; ix.state = kStale; return ix; }
static Cpu call(uint32_t data) { Cpu c{}; c.r[3] = H; c.r[4] = data; return c; }

// free with an index and without one from the same memory: same bytes, same r3 / r4; returns the indexed run's Cpu
static Cpu both(uint32_t data, Index& ix, std::vector<uint8_t>* after = nullptr) {
    std::vector<uint8_t> pre(ppc_ptr(H), ppc_ptr(H) + 0x40), preR(ppc_ptr(R), ppc_ptr(R) + RS);
    Cpu a = call(data);
    free_op(&a, nullptr);
    std::vector<uint8_t> postH(ppc_ptr(H), ppc_ptr(H) + 0x40), postR(ppc_ptr(R), ppc_ptr(R) + RS);
    memcpy(ppc_ptr(H), pre.data(), 0x40); memcpy(ppc_ptr(R), preR.data(), RS);
    Cpu b = call(data);
    free_op(&b, &ix);
    CHECK(a.r[3] == b.r[3] && a.r[4] == b.r[4]);
    CHECK(!memcmp(postH.data(), ppc_ptr(H), 0x40) && !memcmp(postR.data(), ppc_ptr(R), RS));
    if (after) *after = postR;
    return b;
}

static void cases() {
    {   // rebuild: sorted list ok; unsorted and cyclic lists are bad (and end)
        heap_obj(R, RS); free_list({{R + 0x100, 0x40}, {R + 0x300, 0x40}, {R + 0x800, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix) && ix.n == 3 && ix.v[2] == R + 0x800 && ix.state == kValid);
        free_list({{R + 0x300, 0x40}, {R + 0x100, 0x40}});
        CHECK(!rebuild(ix) && ix.state == kBad && ix.n == 0);
        free_list({{R + 0x100, 0x40}, {R + 0x300, 0x40}});
        st32(R + 0x300 + kNext, R + 0x100);  // cycle
        CHECK(!rebuild(ix));
        free(ix.v);
    }
    {   // empty list: the block becomes the head; r3 = heap, r4 = block
        heap_obj(R, RS); free_list({});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == H && c.r[4] == R + 0x200 && ld32(H + kHead) == R + 0x200 && ld8(H) == 1 && ix.n == 1);
        CHECK(ld32(H + kFreeCount) == 1 && ld8(R + 0x200) == kFreeTag && ld32(H + kUsedHead) == 0);
        free(ix.v);
    }
    {   // middle, no merge: linked between; r3 = 0 (prev not adjacent), r4 = prev
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 0 && c.r[4] == R && list() == (std::vector<uint32_t>{R, R + 0x200, R + 0x400}) && ix.n == 3);
        free(ix.v);
    }
    {   // merge with next only: takes its place; r3 = 0, r4 = prev
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x240, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);  // ends at 0x240
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 0 && list() == (std::vector<uint32_t>{R, R + 0x200}) && ld32(R + 0x200 + kSize) == 0x30 + 0x40 + 0x10);
        CHECK(ix.n == 2 && ix.v[1] == R + 0x200);
        free(ix.v);
    }
    {   // merge with prev only: r3 = 1
        heap_obj(R, RS); free_list({{R + 0x000, 0x1F0}, {R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && c.r[4] == R && list() == (std::vector<uint32_t>{R, R + 0x400}) && ld32(R + kSize) == 0x1F0 + 0x40);
        CHECK(ix.n == 2);
        free(ix.v);
    }
    {   // merge both: one block left
        heap_obj(R, RS); free_list({{R + 0x000, 0x1F0}, {R + 0x240, 0x40}, {R + 0x800, 0x10}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && list() == (std::vector<uint32_t>{R, R + 0x800}) && ld32(R + kSize) == 0x1F0 + 0x40 + 0x40 + 0x10);
        CHECK(ix.n == 2 && ix.v[1] == R + 0x800);
        free(ix.v);
    }
    {   // first block (no prev, no merge): head; r3 = heap (linked in), r4 = 0
        heap_obj(R, RS); free_list({{R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x100, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == H && c.r[4] == 0 && ld32(H + kHead) == R + 0x100);
        free(ix.v);
    }
    {   // first block merging with next: r3 = 1, r4 = 0
        heap_obj(R, RS); free_list({{R + 0x140, 0x40}});
        const uint32_t d = used(R + 0x100, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && c.r[4] == 0 && ld32(H + kHead) == R + 0x100 && ix.n == 1 && ix.v[0] == R + 0x100);
        free(ix.v);
    }
    {   // tail append (r3 = 0) and tail merge (r3 = 1); r4 = the old tail
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 0 && c.r[4] == R && list().back() == R + 0x200 && ix.n == 2);
        const uint32_t d2 = used(R + 0x240, 0x20);
        c = both(d2, ix);
        CHECK(c.r[3] == 1 && c.r[4] == R + 0x200 && ld32(R + 0x200 + kSize) == 0x30 + 0x20 + 0x10 && ix.n == 2);
        free(ix.v);
    }
    {   // aligned block: the header sits pad bytes in; the free block starts at the block start, pad cleared
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}});
        const uint32_t d = used(R + 0x200, 0x38, 8);
        Index ix = fresh();
        both(d, ix);
        CHECK(ld8(R + 0x200) == kFreeTag && ld16(R + 0x202) == 0 && ld32(R + 0x204) == 0x38 && list().back() == R + 0x200);
        free(ix.v);
    }
}

// a first-fit alloc from the layout (heapidx.h): the test's stand-in for the game's (check_heapidx.py uses the game's)
static uint32_t model_alloc(uint32_t size, uint32_t align) {
    st32(H + kAllocCount, ld32(H + kAllocCount) + 1);
    const uint32_t need = (size + 3) & ~3u;
    for (uint32_t b = ld32(H + kHead); b; b = ld32(b + kNext)) {
        const uint32_t bs = ld32(b + kSize);
        if (bs < need) continue;
        const uint32_t pad = ((b + kHdr + align - 1) & ~(align - 1)) - (b + kHdr), take = need + pad;
        if (int32_t(bs) < int32_t(take)) continue;
        const uint32_t pr = ld32(b + kPrev), nx = ld32(b + kNext);
        uint32_t taken = bs;
        if (bs - take >= 0x14) {  // split: the rest takes the block's place in the list
            const uint32_t r = b + kHdr + take;
            hdr(r, kFreeTag, bs - take - kHdr, pr, nx);
            if (pr) st32(pr + kNext, r); else st32(H + kHead, r);
            if (nx) st32(nx + kPrev, r);
            taken = take;
        } else {
            if (pr) st32(pr + kNext, nx); else st32(H + kHead, nx);
            if (nx) st32(nx + kPrev, pr);
            st32(b + kPrev, 0); st32(b + kNext, 0);
        }
        st8(H, 1);
        return used(b, taken, uint16_t(pad));
    }
    return 0;
}

static void sequences() {
    uint64_t misses = 0, lost = 0, frees = 0, maxlen = 0;
    for (int seq = 0; seq < 60; seq++) {
        const uint32_t size = 0x1000u << (rnd() % 7);
        heap_obj(R, size);
        hdr(R, kFreeTag, size - kHdr, 0, 0);
        st32(H + kHead, R);
        Index ix = fresh();
        std::vector<uint32_t> live;
        const bool tamper = seq % 3 == 2;
        for (int i = 0; i < 3000; i++) {
            const bool frag = i < 600;
            if ((frag ? i < 400 : rnd() % 2) || live.empty()) {
                static const uint32_t al[] = {1, 4, 4, 8, 16, 64, 256};
                const uint32_t p = model_alloc(frag ? uint32_t(rnd() % 40) : uint32_t(rnd() % 600), al[rnd() % 7]);
                if (p) live.push_back(p);
                if (!(tamper && rnd() % 40 == 0)) after_alloc(ix, p);  // tamper: an alloc the index does not see
            } else {
                const size_t k = frag ? (rnd() % live.size()) & ~size_t(1) : rnd() % live.size();
                const uint32_t d = live[k];
                live[k] = live.back();
                live.pop_back();
                both(d, ix);
                frees++;
            }
            if (!tamper && ix.state == kValid) CHECK(same_as_list(ix));
            if (ix.n > maxlen) maxlen = ix.n;
        }
        if (!tamper) CHECK(ix.st.misses == 0 && ix.st.alloc_lost == 0 && ix.st.walks == 0);
        misses += ix.st.misses;
        lost += ix.st.alloc_lost;
        free(ix.v);
    }
    CHECK(misses > 0 && lost > 0);  // the tampered sequences were noticed
    printf("sequences: %llu frees, longest list %llu, tampered: %llu misses, %llu lost allocs\n", (unsigned long long)frees,
           (unsigned long long)maxlen, (unsigned long long)misses, (unsigned long long)lost);
}

static void stale_by_hand() {
    {   // a node removed behind the index: the window check sees it, the walk is used, the bytes are the walk's
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x200, 0x40}, {R + 0x400, 0x40}, {R + 0x800, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        ix.frees = 0;
        free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}, {R + 0x800, 0x40}});  // 0x200 gone
        const uint32_t d = used(R + 0x300, 0x30);
        both(d, ix);
        CHECK(ix.st.misses == 1 && ix.st.walks == 1 && ix.state == kStale);
        const uint32_t d2 = used(R + 0x600, 0x30);
        both(d2, ix);  // rebuilt, then used
        CHECK(ix.state == kValid && ix.st.rebuilds == 2 && same_as_list(ix));
        free(ix.v);
    }
    {   // a free count that moved without the rows (a counter reset): stale
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        st32(H + kFreeCount, 7);
        both(used(R + 0x200, 0x30), ix);
        CHECK(ix.st.misses == 1);
        free(ix.v);
    }
    {   // the game's count reset (+0x24 / +0x28 = counts, counts = 0) between row operations: followed, not stale
        auto reset = [] {
            st32(H + kLastAllocs, ld32(H + kAllocCount)); st32(H + kLastFrees, ld32(H + kFreeCount));
            st32(H + kAllocCount, 0); st32(H + kFreeCount, 0);
        };
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}, {R + 0x800, 0x40}});
        st32(H + kAllocCount, 9); st32(H + kFreeCount, 4);
        Index ix = fresh();
        CHECK(rebuild(ix));
        reset();
        both(used(R + 0x200, 0x30), ix);
        CHECK(ix.st.misses == 0 && ix.st.rebases == 1 && ix.state == kValid && ix.frees == 1 && ix.allocs == 0);
        reset();
        after_alloc(ix, model_alloc(0x20, 4));
        CHECK(ix.state == kValid && ix.st.alloc_lost == 0 && ix.st.rebases == 2 && same_as_list(ix));
        reset(); reset();  // two resets with nothing between: the first one's counts are gone, stale
        both(used(R + 0x600, 0x30), ix);
        CHECK(ix.st.misses == 1 && ix.st.rebases == 2);
        both(used(R + 0xA00, 0x30), ix);  // rebuilt at the next free
        CHECK(ix.state == kValid && same_as_list(ix));
        st32(H + kFreeCount, ld32(H + kFreeCount) + 1);  // a free that was not a row, then a reset: the sums differ, stale
        reset();
        both(used(R + 0xC00, 0x30), ix);
        CHECK(ix.st.misses == 2 && ix.st.rebases == 2);
        both(used(R + 0xE00, 0x30), ix);  // rebuilt
        CHECK(ix.state == kValid);
        st32(H + kAllocCount, ld32(H + kAllocCount) + 1);  // an alloc that was not a row, then a reset: stale too
        reset();
        both(used(R + 0x1000, 0x30), ix);
        CHECK(ix.st.misses == 3 && ix.st.rebases == 2);
        free(ix.v);
    }
    {   // after_alloc: a block that is not in the index, or an alloc count that jumped: stale
        heap_obj(R, RS); free_list({{R + 0x000, 0x400}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        st32(H + kAllocCount, 5);
        after_alloc(ix, model_alloc(0x20, 4));
        CHECK(ix.state == kStale && ix.st.alloc_lost == 1);
        CHECK(rebuild(ix));
        const uint32_t p = model_alloc(0x20, 4);
        after_alloc(ix, p);
        CHECK(ix.state == kValid && ix.n == 1 && ix.v[0] == R + 0x60);  // split rest (the first alloc took R .. R + 0x30)
        after_alloc(ix, p);  // reported twice: not in the index any more
        CHECK(ix.state == kStale);
        free(ix.v);
    }
}

int main() {
    if (mmap(PPC_MEM_BASE, 0x40000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) ==
        MAP_FAILED) { printf("mmap failed\n"); return 2; }
    cases();
    stale_by_hand();
    sequences();
    if (fails) { printf("test_heapidx: %d FAILED\n", fails); return 1; }
    printf("test_heapidx: ok\n");
    return 0;
}
