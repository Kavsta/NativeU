// SPDX-License-Identifier: MPL-2.0
// (heapidx) host test of the engine-heap index (runtime/src/yexp/yexp_heapidx.h) on synthetic heaps: hand-built lists,
// every insertion / merge case with its expected bytes and r3 / r4, index vs no index on random sequences (a first-fit
// alloc written here from the layout), stale indexes found by the window and counter checks, rebuild of unsorted or
// cyclic lists. No game code (tools/recomp/check_heapidx.py runs the rows against the game's own translation).
//   c++ -std=c++17 -O1 -I runtime/include -I runtime/src/yexp tools/swhdbase/test_heapidx.cpp -o /tmp/t && /tmp/t
#include "yexp_heapidx.h"
#include "yexp_heapidx.cpp"  // (yoshispikes2) the glue too (glue_verify)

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
        release(ix);
    }
    {   // empty list: the block becomes the head; r3 = heap, r4 = block
        heap_obj(R, RS); free_list({});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == H && c.r[4] == R + 0x200 && ld32(H + kHead) == R + 0x200 && ld8(H) == 1 && ix.n == 1);
        CHECK(ld32(H + kFreeCount) == 1 && ld8(R + 0x200) == kFreeTag && ld32(H + kUsedHead) == 0);
        release(ix);
    }
    {   // middle, no merge: linked between; r3 = 0 (prev not adjacent), r4 = prev
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 0 && c.r[4] == R && list() == (std::vector<uint32_t>{R, R + 0x200, R + 0x400}) && ix.n == 3);
        release(ix);
    }
    {   // merge with next only: takes its place; r3 = 0, r4 = prev
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x240, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);  // ends at 0x240
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 0 && list() == (std::vector<uint32_t>{R, R + 0x200}) && ld32(R + 0x200 + kSize) == 0x30 + 0x40 + 0x10);
        CHECK(ix.n == 2 && ix.v[1] == R + 0x200);
        release(ix);
    }
    {   // merge with prev only: r3 = 1
        heap_obj(R, RS); free_list({{R + 0x000, 0x1F0}, {R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && c.r[4] == R && list() == (std::vector<uint32_t>{R, R + 0x400}) && ld32(R + kSize) == 0x1F0 + 0x40);
        CHECK(ix.n == 2);
        release(ix);
    }
    {   // merge both: one block left
        heap_obj(R, RS); free_list({{R + 0x000, 0x1F0}, {R + 0x240, 0x40}, {R + 0x800, 0x10}});
        const uint32_t d = used(R + 0x200, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && list() == (std::vector<uint32_t>{R, R + 0x800}) && ld32(R + kSize) == 0x1F0 + 0x40 + 0x40 + 0x10);
        CHECK(ix.n == 2 && ix.v[1] == R + 0x800);
        release(ix);
    }
    {   // first block (no prev, no merge): head; r3 = heap (linked in), r4 = 0
        heap_obj(R, RS); free_list({{R + 0x400, 0x40}});
        const uint32_t d = used(R + 0x100, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == H && c.r[4] == 0 && ld32(H + kHead) == R + 0x100);
        release(ix);
    }
    {   // first block merging with next: r3 = 1, r4 = 0
        heap_obj(R, RS); free_list({{R + 0x140, 0x40}});
        const uint32_t d = used(R + 0x100, 0x30);
        Index ix = fresh();
        Cpu c = both(d, ix);
        CHECK(c.r[3] == 1 && c.r[4] == 0 && ld32(H + kHead) == R + 0x100 && ix.n == 1 && ix.v[0] == R + 0x100);
        release(ix);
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
        release(ix);
    }
    {   // aligned block: the header sits pad bytes in; the free block starts at the block start, pad cleared
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}});
        const uint32_t d = used(R + 0x200, 0x38, 8);
        Index ix = fresh();
        both(d, ix);
        CHECK(ld8(R + 0x200) == kFreeTag && ld16(R + 0x202) == 0 && ld32(R + 0x204) == 0x38 && list().back() == R + 0x200);
        release(ix);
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
        const uint32_t d = used(b, taken, uint16_t(pad));
        memset(ppc_ptr(d), 0, need);  // the game's zero fill (OSBlockSet)
        return d;
    }
    return 0;
}

// (yoshispikes2) alloc from the index (alloc_op) and model_alloc from the same memory: same bytes, same r3; the index
// then equals the list. Returns r3; *native: alloc_op did it (false: it declined, nothing written, the model's result
// stands and the index is marked stale as the glue does)
static uint32_t alloc_both(uint32_t size, uint32_t align, Index& ix, bool* native = nullptr) {
    std::vector<uint8_t> pre(ppc_ptr(H), ppc_ptr(H) + 0x40), preR(ppc_ptr(R), ppc_ptr(R) + RS);
    const uint32_t want = model_alloc(size, align);
    std::vector<uint8_t> postH(ppc_ptr(H), ppc_ptr(H) + 0x40), postR(ppc_ptr(R), ppc_ptr(R) + RS);
    memcpy(ppc_ptr(H), pre.data(), 0x40); memcpy(ppc_ptr(R), preR.data(), RS);
    if (ix.state == kStale) rebuild(ix);
    bool done = false;
    uint32_t steps = 0;
    Cpu c{}; c.r[3] = H; c.r[4] = size; c.r[5] = align; c.r[6] = 0x1234;
    uint32_t zat = 0, zlen = 0;
    if (ix.state == kValid && heap_same(ix, 0)) done = alloc_op(&c, ix, steps, zat, zlen);
    if (done) alloc_finish(H, zat, zlen);
    if (!done) {  // declined: nothing written; the model (= the game) runs
        CHECK(!memcmp(pre.data(), ppc_ptr(H), 0x40) && !memcmp(preR.data(), ppc_ptr(R), RS));
        memcpy(ppc_ptr(H), postH.data(), 0x40); memcpy(ppc_ptr(R), postR.data(), RS);
        ix.state = kStale;
        if (native) *native = false;
        return want;
    }
    CHECK(c.r[3] == want && c.r[6] == 0x1234);
    CHECK(!memcmp(postH.data(), ppc_ptr(H), 0x40) && !memcmp(postR.data(), ppc_ptr(R), RS));
    CHECK(same_as_list(ix) && ix.allocs == ld32(H + kAllocCount));
    if (native) *native = true;
    return c.r[3];
}

static void alloc_cases() {
    {   // first fit by address, not best fit: the first block big enough, split (rest >= 0x14) in its place
        heap_obj(R, RS); free_list({{R + 0x000, 0x20}, {R + 0x200, 0x100}, {R + 0x800, 0x40}});
        Index ix = fresh();
        bool nat = false;
        const uint32_t p = alloc_both(0x30, 4, ix, &nat);
        CHECK(nat && p == R + 0x210 && ix.n == 3 && ix.v[1] == R + 0x240 && ix.s[1] == 0x100 - 0x30 - 0x10);
        release(ix);
    }
    {   // taken whole (rest < 0x14): out of the list; the used size is the whole block; head block taken (changed flag)
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x200, 0x100}});
        Index ix = fresh();
        bool nat = false;
        const uint32_t p = alloc_both(0x30, 4, ix, &nat);  // 0x40 - 0x30 = 0x10 < 0x14
        CHECK(nat && p == R + 0x10 && ix.n == 1 && ld32(H + kHead) == R + 0x200 && ld32(R + kSize) == 0x40 && ld8(H) == 1);
        release(ix);
    }
    {   // rest exactly 0x14: split
        heap_obj(R, RS); free_list({{R + 0x000, 0x44}});
        Index ix = fresh();
        bool nat = false;
        alloc_both(0x30, 4, ix, &nat);
        CHECK(nat && ix.n == 1 && ix.v[0] == R + 0x40 && ix.s[0] == 4);
        release(ix);
    }
    {   // alignment: a pad before the used header; a block that fits by size but not with the pad is passed over
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x200}});
        Index ix = fresh();
        bool nat = false;
        const uint32_t p = alloc_both(0x38, 0x100, ix, &nat);  // R + 0x10 -> pad 0xF0: too big for 0x40
        CHECK(nat && p == R + 0x500 && ld16(R + 0x4F2) == 0xF0 && ld32(R + 0x4F4) == 0x38 + 0xF0);
        release(ix);
    }
    {   // nothing fits: r3 = 0, only the alloc count moves; size words that wrap when rounded up; align 0
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}});
        Index ix = fresh();
        bool nat = false;
        CHECK(alloc_both(0x100, 4, ix, &nat) == 0 && nat && ld32(H + kAllocCount) == 1);
        alloc_both(0xFFFFFFFEu, 4, ix, &nat);  // rounds to 0: fits anything
        CHECK(nat);
        alloc_both(0x10, 0, ix, &nat);  // alignment 0: data pointer 0, left to the game's code
        CHECK(!nat);
        CHECK(rebuild(ix));
        alloc_both(0x7FFFFFF0u, 1, ix, &nat);  // the signed compare
        release(ix);
    }
    {   // empty list
        heap_obj(R, RS); free_list({});
        Index ix = fresh();
        bool nat = false;
        CHECK(alloc_both(0x10, 4, ix, &nat) == 0 && nat);
        release(ix);
    }
    {   // the zero fill covers exactly the rounded size
        heap_obj(R, RS); free_list({{R + 0x000, 0x200}});
        memset(ppc_ptr(R + 0x10), 0xA5, 0x100);
        Index ix = fresh();
        const uint32_t p = alloc_both(0x21, 4, ix);
        CHECK(ld8(p) == 0 && ld8(p + 0x23) == 0 && ld8(p + 0x24 + 0x10) == 0xA5);  // the rest's data is not touched
        release(ix);
    }
    {   // stale by hand: a block's guest size differs from the array, a node removed behind the index, a wrong tail:
        // alloc_op declines with nothing written
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x200, 0x100}, {R + 0x800, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        st32(R + 0x200 + kSize, 0xF0);  // size moved without a row (the chosen block's: a skipped block's is not seen)
        bool nat = true;
        alloc_both(0x50, 4, ix, &nat);
        CHECK(!nat && ix.state == kStale);
        CHECK(rebuild(ix));
        free_list({{R + 0x000, 0x40}, {R + 0x800, 0x40}});  // 0x200 gone (the array still has it)
        ix.state = kValid;
        nat = true;
        alloc_both(0x50, 4, ix, &nat);
        CHECK(!nat);
        heap_obj(R, RS); free_list({{R + 0x000, 0x10}});
        ix = fresh(); CHECK(rebuild(ix));
        st32(R + kNext, R + 0x400);  // the last entry is not the tail any more; nothing fits in the array
        hdr(R + 0x400, kFreeTag, 0x400, R, 0);
        nat = true;
        alloc_both(0x100, 4, ix, &nat);
        CHECK(!nat);
        release(ix);
    }
}

// (review 12-30) every check of alloc_op's window, one corrupted field at a time: declined, nothing written
static void alloc_window() {
    struct Case { const char* what; void (*corrupt)(); };
    static const Case cases[] = {
        {"tag", [] { st8(R + 0x200 + kTag, 0x55); }},
        {"size", [] { st32(R + 0x200 + kSize, 0x104); }},
        {"prev link", [] { st32(R + 0x200 + kPrev, R + 0x10); }},
        {"next link", [] { st32(R + 0x200 + kNext, R + 0x810); }},
        {"P.next", [] { st32(R + 0x000 + kNext, R + 0x210); }},
        {"N.prev", [] { st32(R + 0x800 + kPrev, R + 0x210); }},
    };
    for (const Case& k : cases) {
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x200, 0x100}, {R + 0x800, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        k.corrupt();
        std::vector<uint8_t> pre(ppc_ptr(H), ppc_ptr(H) + 0x40), preR(ppc_ptr(R), ppc_ptr(R) + RS);
        Cpu c{}; c.r[3] = H; c.r[4] = 0x50; c.r[5] = 4;
        uint32_t steps = 0, zat = 0, zlen = 0;
        const bool done = heap_same(ix, 0) && alloc_op(&c, ix, steps, zat, zlen);
        if (done) printf("FAIL window check %s\n", k.what);
        CHECK(!done && c.r[3] == H);
        CHECK(!memcmp(pre.data(), ppc_ptr(H), 0x40) && !memcmp(preR.data(), ppc_ptr(R), RS));
        release(ix);
    }
    {   // the first entry as head; nothing fits: head and tail checked (an empty array with a list, a tail with a next)
        heap_obj(R, RS); free_list({{R + 0x200, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        st32(H + kHead, R + 0x000);  // the head is another block
        hdr(R, kFreeTag, 0x40, 0, R + 0x200);
        Cpu c{}; c.r[3] = H; c.r[4] = 0x20; c.r[5] = 4;
        uint32_t steps = 0, zat = 0, zlen = 0;
        CHECK(!alloc_op(&c, ix, steps, zat, zlen));
        c.r[4] = 0x100;  // nothing fits: the head differs from the array's first entry
        CHECK(!alloc_op(&c, ix, steps, zat, zlen));
        heap_obj(R, RS); free_list({});
        Index e = fresh();
        CHECK(rebuild(e) && e.n == 0);
        st32(H + kHead, R);  // a list the empty array does not know
        hdr(R, kFreeTag, 0x40, 0, 0);
        c.r[4] = 0x100;
        CHECK(!alloc_op(&c, e, steps, zat, zlen));
        release(ix);
        release(e);
    }
}

// (review 12-30) the run-time glue (yexp_heapidx.cpp, linked into this test): YEXP_HEAPIDX_ALLOC with VERIFY finds a
// skipped block that grew without a row (the game's walk would take it): declined, nothing written, counted
static void glue_verify() {
    yexp_hx_test_set(1, 1, 0, 64);
    yexp_hx_test_alloc(1);
    heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x200, 0x100}});
    const uint32_t d = used(R + 0x600, 0x30);
    Cpu f{}; f.r[3] = H; f.r[4] = d;
    yexp_hx_free(&f);  // indexes the heap
    st32(R + kSize, 0x80);  // the first block grew behind the index (0x80 fits a 0x50 request; the array says 0x40)
    std::vector<uint8_t> pre(ppc_ptr(H), ppc_ptr(H) + 0x40), preR(ppc_ptr(R), ppc_ptr(R) + RS);
    Cpu c{}; c.r[3] = H; c.r[4] = 0x50; c.r[5] = 4;
    CHECK(yexp_hx_alloc(&c) == 0);
    CHECK(!memcmp(pre.data(), ppc_ptr(H), 0x40) && !memcmp(preR.data(), ppc_ptr(R), RS));
    uint64_t at[3];
    yexp_hx_test_alloc_totals(at);
    CHECK(at[0] == 0 && at[2] == 1);
    // the next alloc rebuilds the index and is made from it
    Cpu c2{}; c2.r[3] = H; c2.r[4] = 0x50; c2.r[5] = 4;
    CHECK(yexp_hx_alloc(&c2) == 1 && c2.r[3] == R + 0x10);
    yexp_hx_test_alloc_totals(at);
    CHECK(at[0] == 1 && at[2] == 1);
    yexp_hx_test_set(0, 0, 0, 64);
}

static void alloc_sequences() {
    uint64_t native = 0, declined = 0, frees = 0;
    for (int seq = 0; seq < 60; seq++) {
        const uint32_t size = 0x1000u << (rnd() % 7);
        heap_obj(R, size);
        hdr(R, kFreeTag, size - kHdr, 0, 0);
        st32(H + kHead, R);
        Index ix = fresh();
        std::vector<uint32_t> live;
        for (int i = 0; i < 3000; i++) {
            const bool frag = i < 600;
            if ((frag ? i < 400 : rnd() % 2) || live.empty()) {
                static const uint32_t al[] = {1, 4, 4, 8, 16, 64, 256, 4096};
                bool nat = false;
                const uint32_t p = alloc_both(frag ? uint32_t(rnd() % 40) : uint32_t(rnd() % 600), al[rnd() % 8], ix, &nat);
                (nat ? native : declined)++;
                if (p) live.push_back(p);
            } else {
                const size_t k = frag ? (rnd() % live.size()) & ~size_t(1) : rnd() % live.size();
                const uint32_t d = live[k];
                live[k] = live.back();
                live.pop_back();
                both(d, ix);
                frees++;
            }
            if (ix.state == kValid) CHECK(same_as_list(ix));
        }
        CHECK(ix.st.misses == 0 && ix.st.walks == 0);
        release(ix);
    }
    CHECK(declined == 0 && native > 50000);
    printf("alloc sequences: %llu allocs from the index, %llu declined, %llu frees\n", (unsigned long long)native,
           (unsigned long long)declined, (unsigned long long)frees);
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
        release(ix);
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
        release(ix);
    }
    {   // a free count that moved without the rows (a counter reset): stale
        heap_obj(R, RS); free_list({{R + 0x000, 0x40}, {R + 0x400, 0x40}});
        Index ix = fresh();
        CHECK(rebuild(ix));
        st32(H + kFreeCount, 7);
        both(used(R + 0x200, 0x30), ix);
        CHECK(ix.st.misses == 1);
        release(ix);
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
        release(ix);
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
        release(ix);
    }
}

// (best1230 release gate) the env words: STATS / VERIFY are read in developer builds only; the index word always
static void env_words() {
    setenv("YEXP_HEAPIDX", "1", 1);
    setenv("YEXP_HEAPIDX_STATS", "1", 1);
    setenv("YEXP_HEAPIDX_VERIFY", "1", 1);
    setenv("YEXP_HEAPIDX_ALLOC", "1", 1);
    yexp_hx_state = 0;
    const bool on = yexp_hx_decide();
#if defined(YEXP_RELEASE) && YEXP_RELEASE
    const bool diag = false;
#else
    const bool diag = true;
#endif
    if (!on || g_stats != diag || g_verify != diag || !g_alloc) {
        printf("FAIL env words: on %d stats %d verify %d alloc %d (release %d)\n", on, g_stats, g_verify, g_alloc, !diag);
        fails++;
    }
    unsetenv("YEXP_HEAPIDX"); unsetenv("YEXP_HEAPIDX_STATS"); unsetenv("YEXP_HEAPIDX_VERIFY"); unsetenv("YEXP_HEAPIDX_ALLOC");
    yexp_hx_test_set(0, 0, 0, 0);
}

int main() {
    if (mmap(PPC_MEM_BASE, 0x40000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) ==
        MAP_FAILED) { printf("mmap failed\n"); return 2; }
    env_words();
    cases();
    stale_by_hand();
    sequences();
    alloc_cases();
    alloc_window();
    glue_verify();
    alloc_sequences();
    if (fails) { printf("test_heapidx: %d FAILED\n", fails); return 1; }
    printf("test_heapidx: ok\n");
    return 0;
}
