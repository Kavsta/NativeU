// SPDX-License-Identifier: MPL-2.0
// (heapidx) A host-side index of a game heap's free list, for the native rows gf_heap_* (tools/recomp/nativelib.py).
//
// The heap (found by code shape, Yoshi's Woolly World's engine heap; not the Cafe OS MEM heaps): first-fit, one
// address-sorted doubly linked free list, a used list, 16-byte block headers in guest memory:
//   heap + 0x00 u8 "changed" flag, + 0x04 start, + 0x08 end, + 0x0C size, + 0x10 free total (cached),
//        + 0x14 free list head, + 0x18 used list head, + 0x1C alloc count, + 0x20 free count
//   block + 0x0 u8 tag (0x46 free, 0x55 used), + 0x1 u8 0, + 0x2 u16 alignment pad (used blocks: the header sits pad
//         bytes after the block start), + 0x4 u32 size (bytes after the header), + 0x8 prev, + 0xC next; data at + 0x10.
// The game's free inserts the block by walking the free list from its head to the first block at a higher address
// (merging with both neighbours when adjacent): O(free blocks) per free, a pointer chase (HW 12-29: 30 % of the
// 225 ms model-build frame).
//
// Here the game's free is done natively, store for store, with the walk replaced by a binary search in a sorted
// array of the list's block addresses (one array per heap). The array is exact while every function that edits the
// list is a row: free (native), alloc / init / clear (the game's own code, followed by an index update read from
// what the game wrote). Before the array's answer is used, the 4-node window around it is checked against guest
// memory (tags, both links of the neighbours, the head); any disagreement falls back to the game's own walk (done
// natively, the same loop) and the array is rebuilt from the list at the next free. So the guest memory written and
// the registers returned are the game's in every case; the array only decides how fast the insertion point is found.
//
// Pure logic on guest memory (ppc.h): the runtime glue is yexp_heapidx.cpp, the host test tools/swhdbase/test_heapidx.cpp,
// the equivalence check against the game's translation tools/recomp/check_heapidx.py.
//
// (yoshispikes2) The alloc (first fit, HW 12-30 job 230: 21 ms of each ~200 ms W4-1 model-build spike, growing) can use
// the same array with YEXP_HEAPIDX_ALLOC=1: a parallel array of the free blocks' sizes (s, kept by every row that edits
// the list) is scanned in address order with the game's own fit test (unsigned size compare, then the signed compare
// with the alignment pad), so the block found is the one the game's walk finds; alloc_op then makes the game's stores
// (split / take whole, used header, used-list push, zero fill) in its order. Before they are made the chosen block's
// tag, size and links (and the head / tail when nothing fits) are checked against guest memory; a difference leaves the
// alloc to the game's code. Limit: unlike the free's insertion point, "no earlier block fits" is not a local property:
// it rests on the heap's alloc / free counts (heap_same) catching every editor that is not a row; an editor that
// changes the list without counting (none in Yoshi, xref) is seen only by the window check, so this word is a second,
// separate switch (YEXP_HEAPIDX_VERIFY=1 compares every indexed alloc with the game's walk). The same holds for a free
// block's size that guest code changes outside the rows (an overflow into a header, a use after free): a skipped
// block that grew is not seen (review 12-30: keep the word off unless a VERIFY run of the title is clean).
// "Byte-identical" covers the heap objects, the blocks and the data: like the native free, the native alloc does not
// make the game's stack-frame stores (its saved registers below r1, LR in the caller's save word; nobody reads them).
// The zero fill is a host memset (alloc_finish), not the OSBlockSet import: write-watch / host-write diagnostics
// (wwhd_ww_block, scbl_note_host_write) do not see it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "ppc.h"

namespace heapidx {

// heap object
inline constexpr uint32_t kChanged = 0x00, kStart = 0x04, kEnd = 0x08, kHead = 0x14, kUsedHead = 0x18, kAllocCount = 0x1C,
                          kFreeCount = 0x20;
// block header
inline constexpr uint32_t kTag = 0x0, kZero = 0x1, kPad = 0x2, kSize = 0x4, kPrev = 0x8, kNext = 0xC, kHdr = 0x10;
inline constexpr uint8_t kFreeTag = 0x46;
inline constexpr uint32_t kMaxNodes = 1u << 20;  // a longer list (or a cycle) is not indexed
inline constexpr uint32_t kBadRetry = 256;       // frees before a heap whose list could not be indexed is tried again

struct Stats {
    uint64_t frees, free_steps, allocs, alloc_steps, rebuilds, rebuild_nodes, walks, misses, alloc_lost, drops, rebases;
    uint64_t alloc_native, alloc_game;  // (yoshispikes2) allocs made by alloc_op / left to the game's code (index on)
    uint32_t free_max, alloc_max, len_max;
};

enum : uint8_t { kUnused = 0, kValid = 1, kStale = 2, kBad = 3 };

struct Index {
    uint32_t heap;
    uint8_t state;   // kUnused slot, kValid, kStale (rebuild at the next free), kBad (rebuild after kBadRetry frees)
    uint32_t n, cap, retry;
    uint32_t* v;     // the free list's block addresses, ascending
    uint32_t* s;     // (yoshispikes2) their sizes (block + 0x4), the same positions as v
    // the heap's start / end and its alloc / free counts as the rows last left them: a change by any other code
    // (an alloc or free that was not a row, two count resets in a row) makes the index stale; one count reset is
    // followed (heap_same)
    uint32_t start, end, allocs, frees;
    Stats st;
};

inline uint32_t lower(const Index& ix, uint32_t a) {
    return uint32_t(std::lower_bound(ix.v, ix.v + ix.n, a) - ix.v);
}

inline bool reserve(Index& ix, uint32_t want) {
    if (want <= ix.cap) return true;
    uint32_t cap = ix.cap ? ix.cap : 256;
    while (cap < want) cap *= 2;
    void* p = realloc(ix.v, size_t(cap) * 4);
    if (!p) return false;
    ix.v = (uint32_t*)p;
    void* q = realloc(ix.s, size_t(cap) * 4);
    if (!q) return false;  // (v is larger now, cap unchanged: still consistent)
    ix.s = (uint32_t*)q;
    ix.cap = cap;
    return true;
}

inline void release(Index& ix) {
    free(ix.v);
    free(ix.s);
    ix.v = ix.s = nullptr;
    ix.n = ix.cap = 0;
}

// (yoshispikes2) the sizes of entries lo..hi (clamped) read again from guest memory, after a row changed them
inline void resize(Index& ix, uint32_t lo, uint32_t hi) {
    for (uint32_t j = lo; j <= hi && j < ix.n; j++) ix.s[j] = ld32(ix.v[j] + kSize);
}

inline bool insert_at(Index& ix, uint32_t i, uint32_t a) {
    if (!reserve(ix, ix.n + 1)) return false;
    memmove(ix.v + i + 1, ix.v + i, size_t(ix.n - i) * 4);
    memmove(ix.s + i + 1, ix.s + i, size_t(ix.n - i) * 4);
    ix.v[i] = a;
    ix.s[i] = ld32(a + kSize);
    ix.n++;
    if (ix.n > ix.st.len_max) ix.st.len_max = ix.n;
    return true;
}

inline void erase_at(Index& ix, uint32_t i) {
    memmove(ix.v + i, ix.v + i + 1, size_t(ix.n - i - 1) * 4);
    memmove(ix.s + i, ix.s + i + 1, size_t(ix.n - i - 1) * 4);
    ix.n--;
}

// the array from the guest list: strictly ascending addresses, free tags, prev links that match. Else kBad.
inline bool rebuild(Index& ix) {
    ix.st.rebuilds++;
    ix.n = 0;
    uint32_t prev = 0, node = ld32(ix.heap + kHead);
    while (node) {
        if (ix.n >= kMaxNodes || (prev && node <= prev) || ld8(node + kTag) != kFreeTag || ld32(node + kPrev) != prev ||
            !reserve(ix, ix.n + 1)) {
            ix.n = 0;
            ix.state = kBad;
            ix.retry = 0;
            return false;
        }
        ix.s[ix.n] = ld32(node + kSize);
        ix.v[ix.n++] = node;
        prev = node;
        node = ld32(node + kNext);
    }
    ix.start = ld32(ix.heap + kStart);
    ix.end = ld32(ix.heap + kEnd);
    ix.allocs = ld32(ix.heap + kAllocCount);
    ix.frees = ld32(ix.heap + kFreeCount);
    ix.st.rebuild_nodes += ix.n;
    if (ix.n > ix.st.len_max) ix.st.len_max = ix.n;
    ix.state = kValid;
    return true;
}

// the heap object still says what it said after the rows' last operation. dfree: this operation's own free-count
// increment (1 in free, already stored; alloc has already counted itself in ix.allocs). The game resets the counts
// (once a frame on HW 12-29): kLastAllocs / kLastFrees = the counts, counts = 0. A reset since the rows' last
// operation is accepted when the saved counts plus the counts since add up to what the rows expect, and the index
// takes the new counts; any other change (an alloc or free that was not a row) makes the index stale. Two resets
// with nothing between are not accepted (the first one's counts are gone). Limit (review 12-29): over two or more
// resets the sums can match by coincidence when an op that was not a row fell between them (the first interval's
// counts are lost); no such editor exists in Yoshi (xref), and the window check stays as the second layer.
inline constexpr uint32_t kLastAllocs = 0x24, kLastFrees = 0x28;
inline bool heap_same(Index& ix, uint32_t dfree) {
    if (ld32(ix.heap + kStart) != ix.start || ld32(ix.heap + kEnd) != ix.end) return false;
    const uint32_t a = ld32(ix.heap + kAllocCount), f = ld32(ix.heap + kFreeCount), want_f = ix.frees + dfree;
    if (a == ix.allocs && f == want_f) return true;
    if (a <= ix.allocs && f <= want_f && ld32(ix.heap + kLastAllocs) + a == ix.allocs &&
        ld32(ix.heap + kLastFrees) + f == want_f) {
        ix.allocs = a;
        ix.frees = f - dfree;
        ix.st.rebases++;
        return true;
    }
    return false;
}

// the array's answer for a block at h (index i = first entry above h) agrees with the guest list around it:
// P = v[i-1] and S = v[i] are linked to each other and to their own array neighbours, both ways, and carry the free
// tag; with no P the head is S. h itself is not an entry.
inline bool window_ok(const Index& ix, uint32_t h, uint32_t i) {
    const uint32_t n = ix.n;
    const uint32_t* v = ix.v;
    if (i < n && v[i] == h) return false;
    const uint32_t P = i ? v[i - 1] : 0, S = i < n ? v[i] : 0;
    const uint32_t head = ld32(ix.heap + kHead);
    if (!P) {
        if (head != S) return false;
    } else {
        const uint32_t PP = i >= 2 ? v[i - 2] : 0;
        if (ld8(P + kTag) != kFreeTag || ld32(P + kNext) != S || ld32(P + kPrev) != PP) return false;
        if (PP ? ld32(PP + kNext) != P : head != P) return false;
    }
    if (S) {
        const uint32_t SN = i + 1 < n ? v[i + 1] : 0;
        if (ld8(S + kTag) != kFreeTag || ld32(S + kPrev) != P || ld32(S + kNext) != SN) return false;
        if (SN && ld32(SN + kPrev) != S) return false;
    }
    return true;
}

// the game's merge of b into a (a + 0x10 + a.size == b): a takes b's size and its next. 1 when merged, else 0.
inline uint32_t merge_into_prev(uint32_t a, uint32_t b) {
    const uint32_t as = ld32(a + kSize);
    if (a + as + kHdr != b) return 0;
    st32(a + kSize, as + ld32(b + kSize) + kHdr);
    uint32_t bn = ld32(b + kNext);
    if (bn) {
        st32(bn + kPrev, a);
        bn = ld32(b + kNext);
    }
    st32(a + kNext, bn);
    return 1;
}

// The game's free(heap = r3, data = r4), every guest store as the game's code makes it, in its order; r3 / r4 as the
// game's code leaves them. ix: the heap's index (or null: the game's walk). Returns the walk's step count (the game's
// loop iterations), for the statistics.
inline uint32_t free_op(Cpu* c, Index* ix) {
    const uint32_t heap = c->r[3], h0 = c->r[4] - kHdr;
    // not a used block (a double free, a stray pointer): the game's stores below may edit the free list anywhere through
    // the block's old links, so the index is not trusted for this free (review 12-29 hardening)
    const bool used_tag = ld8(h0 + kTag) == 0x55;
    st32(heap + kFreeCount, ld32(heap + kFreeCount) + 1);
    {   // out of the used list
        const uint32_t pr = ld32(h0 + kPrev), nx = ld32(h0 + kNext);
        if (pr) st32(pr + kNext, nx);
        else st32(heap + kUsedHead, nx);
        const uint32_t n2 = ld32(h0 + kNext);
        if (n2) st32(n2 + kPrev, ld32(h0 + kPrev));
        st32(h0 + kPrev, 0);
        st32(h0 + kNext, 0);
    }
    const uint32_t pad = ld16(h0 + kPad), size = ld32(h0 + kSize);
    const uint32_t h = pad ? h0 - pad : h0;
    st8(h + kTag, kFreeTag);
    st32(h + kSize, size);
    st32(h + kPrev, 0);
    st8(h + kZero, 0);
    st32(h + kNext, 0);
    st16(h + kPad, 0);

    bool use = false;
    uint32_t i = 0;
    if (ix && !used_tag) {
        ix->state = kStale;
        ix->st.misses++;
    } else if (ix) {
        if ((ix->state == kStale || (ix->state == kBad && ++ix->retry >= kBadRetry)) && rebuild(*ix))
            ix->frees--;  // the count before this free (this free's own increment is above)
        if (ix->state == kValid) {
            i = lower(*ix, h);
            if (heap_same(*ix, 1) && window_ok(*ix, h, i)) use = true;
            else { ix->state = kStale; ix->st.misses++; }
        }
    }
    const uint32_t head = ld32(heap + kHead);
    if (!head) {
        st32(heap + kHead, h);
        st8(heap + kChanged, 1);
        c->r[3] = heap;
        c->r[4] = h;
        if (use) {
            ix->frees++;
            if (!insert_at(*ix, 0, h)) ix->state = kBad;
        }
        return 0;
    }
    uint32_t S = 0, T = 0, steps;
    if (use) {
        S = i < ix->n ? ix->v[i] : 0;
        T = S ? 0 : ix->v[ix->n - 1];
        steps = S ? i + 1 : ix->n;
    } else {
        if (ix) ix->st.walks++;
        uint32_t r7 = head;
        steps = 1;
        for (;;) {
            if (h < r7) { S = r7; break; }
            const uint32_t nx = ld32(r7 + kNext);
            if (!nx) { T = r7; break; }
            r7 = nx;
            steps++;
        }
    }
    if (S) {
        uint32_t ms = 0;
        {   // merge with the next free block when adjacent
            const uint32_t hs = ld32(h + kSize);
            if (h + hs + kHdr == S) {
                st32(h + kSize, hs + ld32(S + kSize) + kHdr);
                ms = 1;
            }
        }
        if (ms) {
            const uint32_t sp = ld32(S + kPrev);
            st32(h + kPrev, sp);
            st32(h + kNext, ld32(S + kNext));
            if (sp) st32(sp + kNext, h);
            else st32(heap + kHead, h);
            const uint32_t hn = ld32(h + kNext);
            if (hn) st32(hn + kPrev, h);
        } else {  // link in before S
            const uint32_t sp = ld32(S + kPrev);
            if (sp) st32(sp + kNext, h);
            else st32(heap + kHead, h);
            st32(h + kPrev, ld32(S + kPrev));
            st32(S + kPrev, h);
            st32(h + kNext, S);
            st8(heap + kChanged, 1);
        }
        const uint32_t hp = ld32(h + kPrev);
        uint32_t r3 = ms ? 1 : heap, mp = 0;
        if (hp) r3 = mp = merge_into_prev(hp, h);
        st8(heap + kChanged, 1);
        c->r[3] = r3;
        c->r[4] = hp;
        if (use) {
            if (!ms && !mp) { if (!insert_at(*ix, i, h)) ix->state = kBad; }
            else if (ms && !mp) ix->v[i] = h;
            else if (ms && mp) erase_at(*ix, i);
            resize(*ix, i ? i - 1 : 0, i);  // h (merged with S), or P (merged with h)
        }
    } else {
        const uint32_t m = merge_into_prev(T, h);
        if (!m) {
            st32(T + kNext, h);
            st32(h + kPrev, T);
        }
        st8(heap + kChanged, 1);
        c->r[3] = m;
        c->r[4] = T;
        if (use && !m && !insert_at(*ix, ix->n, h)) ix->state = kBad;
        if (use) resize(*ix, ix->n ? ix->n - 1 : 0, ix->n);  // T (merged with h)
    }
    if (use) ix->frees++;
    if (ix && !use && ix->state == kValid) ix->state = kStale;
    return steps;
}

// After the game's alloc(heap, size, align) returned p: the block it took (p - 0x10 - pad) left the list, or was
// replaced by the split-off rest right after the new block. Read from guest memory; anything unexpected marks the
// index stale. Returns the game's walk steps (first-fit position), 0 when unknown.
inline uint32_t after_alloc(Index& ix, uint32_t p) {
    if (ix.state != kValid) return 0;
    ix.allocs++;  // the game's alloc counts every call, found or not
    if (!heap_same(ix, 0)) {
        ix.state = kStale;
        ix.st.alloc_lost++;
        return 0;
    }
    if (!p) return ix.n;
    const uint32_t hdr = p - kHdr, blk = hdr - ld16(hdr + kPad), sz = ld32(hdr + kSize);
    const uint32_t i = lower(ix, blk);
    if (i >= ix.n || ix.v[i] != blk) {
        ix.state = kStale;
        ix.st.alloc_lost++;
        return 0;
    }
    const uint32_t P = i ? ix.v[i - 1] : 0, S = i + 1 < ix.n ? ix.v[i + 1] : 0;
    const uint32_t link = P ? ld32(P + kNext) : ld32(ix.heap + kHead);
    const uint32_t R = blk + kHdr + sz;
    if (link == R && R != S && R > blk && (!S || R < S) && ld8(R + kTag) == kFreeTag && ld32(R + kPrev) == P &&
        ld32(R + kNext) == S && (!S || ld32(S + kPrev) == R)) {
        ix.v[i] = R;  // split: the rest took the block's place
        ix.s[i] = ld32(R + kSize);
    } else if (link == S && (!S || ld32(S + kPrev) == P)) {
        erase_at(ix, i);  // taken whole
    } else {
        ix.state = kStale;
        ix.st.alloc_lost++;
    }
    return i + 1;
}

// (yoshispikes2) the game's fit test for a free block (address blk, size bs) and a request of rsize bytes (size rounded
// up to 4, as the game does) at alignment align: the unsigned size compare first, then the signed compare of the size
// with rsize plus the pad that aligns the data (blk + 0x10). pad: the pad (written only when it fits).
inline bool fits(uint32_t blk, uint32_t bs, uint32_t rsize, uint32_t align, uint32_t& pad) {
    if (bs < rsize) return false;
    const uint32_t data = blk + kHdr;
    pad = ((data + align - 1) & ~(align - 1)) - data;
    return int32_t(bs) >= int32_t(rsize + pad);
}

// the first entry of the array that fits (n when none): the block the game's walk takes when the array is the list
inline uint32_t first_fit(const Index& ix, uint32_t rsize, uint32_t align, uint32_t& pad) {
    const uint32_t n = ix.n;
    const uint32_t* s = ix.s;
    for (uint32_t i = 0; i < n; i++)
        if (s[i] >= rsize && fits(ix.v[i], s[i], rsize, align, pad)) return i;
    return n;
}

// the game's walk over the guest list (the debug word's check of an indexed alloc): the block it takes, 0 for none
inline uint32_t walk_fit(uint32_t heap, uint32_t rsize, uint32_t align) {
    uint32_t pad = 0, k = 0;
    for (uint32_t b = ld32(heap + kHead); b && k < kMaxNodes; b = ld32(b + kNext), k++)
        if (fits(b, ld32(b + kSize), rsize, align, pad)) return b;
    return 0;
}

// The game's alloc(heap = r3, size = r4, align = r5) from the index, every guest store as the game's code makes it, in
// its order; r3 = the data pointer or 0. The last two (the zero fill and the "changed" flag) are alloc_finish(zero_at,
// zero_len), which the caller makes after it has let go of its lock (a fill can be megabytes); zero_len = 0: nothing. The index must be kValid and agree with the heap's counts (heap_same(ix, 0)).
// Returns false, with nothing written, when the guest list around the answer does not match the array (the caller marks
// the index stale and runs the game's code), or when the data pointer would be 0 (the game's code then walks on). steps:
// the game's walk steps for this alloc (its position in the list).
inline bool alloc_op(Cpu* c, Index& ix, uint32_t& steps, uint32_t& zero_at, uint32_t& zero_len) {
    zero_at = zero_len = 0;
    const uint32_t heap = c->r[3], align = c->r[5], rsize = (c->r[4] + 3) & ~3u;
    const uint32_t n = ix.n;
    uint32_t pad = 0;
    const uint32_t i = first_fit(ix, rsize, align, pad);
    uint32_t blk = 0;
    if (i < n) {
        blk = ix.v[i];
        const uint32_t P = i ? ix.v[i - 1] : 0, N = i + 1 < n ? ix.v[i + 1] : 0;
        if (ld8(blk + kTag) != kFreeTag || ld32(blk + kSize) != ix.s[i] || ld32(blk + kPrev) != P || ld32(blk + kNext) != N)
            return false;
        if (P ? ld32(P + kNext) != blk : ld32(heap + kHead) != blk) return false;
        if (N && ld32(N + kPrev) != blk) return false;
        if (blk + pad + kHdr == 0) return false;
        // (review) a pad that passes the signed compare but not an unsigned one (alignment 0 / not a power of two):
        // the game's split lands outside the block; left to its code (the index then goes stale in after_alloc)
        if (rsize + pad > ix.s[i] || rsize + pad < rsize) return false;
    } else if (ld32(heap + kHead) != (n ? ix.v[0] : 0) || (n && ld32(ix.v[n - 1] + kNext) != 0)) {
        return false;
    }
    steps = i < n ? i + 1 : n;
    st32(heap + kAllocCount, ld32(heap + kAllocCount) + 1);
    ix.allocs++;
    if (i == n) {
        c->r[3] = 0;
        return true;
    }
    const uint32_t bs = ix.s[i], need = rsize + pad, rest = bs - need;
    uint32_t taken;
    if (rest >= 0x14) {  // split: the rest (a new free header right after the taken bytes) takes the block's place
        const uint32_t R = blk + need + kHdr;
        st8(R + kTag, kFreeTag);
        st32(R + kSize, rest - kHdr);
        st32(R + kPrev, 0);
        st8(R + kZero, 0);
        st32(R + kNext, 0);
        st16(R + kPad, 0);
        const uint32_t pr = ld32(blk + kPrev);
        st32(R + kPrev, pr);
        st32(R + kNext, ld32(blk + kNext));
        if (pr) {
            st32(pr + kNext, R);
        } else {
            st8(heap + kChanged, 1);
            st32(heap + kHead, R);
        }
        const uint32_t rn = ld32(R + kNext);
        if (rn) st32(rn + kPrev, R);
        taken = need;
        ix.v[i] = R;
        ix.s[i] = rest - kHdr;
    } else {  // taken whole: out of the free list
        taken = bs;
        const uint32_t pr = ld32(blk + kPrev), nx = ld32(blk + kNext);
        if (pr) st32(pr + kNext, nx);
        else st32(heap + kHead, nx);
        const uint32_t n2 = ld32(blk + kNext);
        if (n2) st32(n2 + kPrev, ld32(blk + kPrev));
        st32(blk + kPrev, 0);
        st32(blk + kNext, 0);
        st8(heap + kChanged, 1);
        erase_at(ix, i);
    }
    const uint32_t u = blk + pad;  // the used header, pad bytes after the block start
    st8(u + kTag, 0x55);
    st32(u + kSize, taken);
    st32(u + kPrev, 0);
    st8(u + kZero, 0);
    st32(u + kNext, 0);
    st16(u + kPad, uint16_t(pad));
    {   // pushed on the used list
        const uint32_t old = ld32(heap + kUsedHead);
        if (old) {
            st32(u + kNext, old);
            st32(ld32(heap + kUsedHead) + kPrev, u);
        } else {
            st32(u + kNext, 0);
            st32(u + kPrev, 0);
        }
        st32(heap + kUsedHead, u);
    }
    const uint32_t data = u + kHdr;
    zero_at = data;
    zero_len = rsize;
    c->r[3] = data;
    return true;
}

// the end of an alloc_op that took a block (zero_at != 0): the game's OSBlockSet(data, 0, rsize), then its "changed" flag
inline void alloc_finish(uint32_t heap, uint32_t zero_at, uint32_t zero_len) {
    if (!zero_at) return;
    memset(ppc_ptr(zero_at), 0, zero_len);  // the game's OSBlockSet(data, 0, rsize)
    st8(heap + kChanged, 1);
}

// the array equals the guest list (the debug word's full check)
inline bool same_as_list(const Index& ix) {
    uint32_t node = ld32(ix.heap + kHead), k = 0;
    while (node) {
        if (k >= ix.n || ix.v[k] != node || ix.s[k] != ld32(node + kSize)) return false;
        k++;
        node = ld32(node + kNext);
    }
    return k == ix.n;
}

}  // namespace heapidx
