// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p7) licence TBD by USER. Host unit tests of runtime/src/gfx/deko/idx_keep.h (YEXP_IDX_KEEP), synthetic data.
#include "idx_keep.h"

#include <cstdio>
#include <memory>

static int g_fail = 0, g_pass = 0;
#define REQ(c, ...)                                   \
    do {                                              \
        if (c) {                                      \
            g_pass++;                                 \
        } else {                                      \
            g_fail++;                                 \
            printf("FAIL line %d: ", __LINE__);       \
            printf(__VA_ARGS__);                      \
            printf("\n");                             \
        }                                             \
    } while (0)

using idxkeep::HashMemo;
using idxkeep::PageSeq;

static void t_pages() {
    auto ps = std::make_unique<PageSeq>();
    const uint64_t s0 = ps->now();
    REQ(!ps->changed_since(0x10000000, 600, s0), "nothing invalidated");
    ps->invalidate(0x10001000, 0x100);  // page 0x10001
    REQ(ps->now() > s0, "an invalidate advances the number");
    REQ(!ps->changed_since(0x10000000, 0x1000, s0), "the page before is untouched");
    REQ(ps->changed_since(0x10000F00, 0x101, s0), "a range that ends in the page");
    REQ(ps->changed_since(0x10001FFC, 4, s0), "the last word of the page");
    REQ(!ps->changed_since(0x10002000, 4, s0), "the page after");
    REQ(!ps->changed_since(0x10001000, 0x100, ps->now()), "made after the invalidate");
    // a range across pages marks every page it covers
    const uint64_t s1 = ps->now();
    ps->invalidate(0x20000FF0, 0x2020);  // pages 0x20000..0x20003
    for (uint32_t p = 0; p < 4; p++) REQ(ps->changed_since(0x20000000 + p * 0x1000 + 8, 4, s1), "page %u of the range", p);
    REQ(!ps->changed_since(0x20004000, 4, s1), "past the range");
    // size 0 and huge ranges mark everything; so does a wipe
    const uint64_t s2 = ps->now();
    ps->invalidate(0x30000000, 0);
    REQ(ps->changed_since(0x12345000, 4, s2), "size 0: everything");
    const uint64_t s3 = ps->now();
    ps->invalidate(0, 0xFFFFFFFFu);
    REQ(ps->changed_since(0x40000000, 4, s3), "the whole space");
    const uint64_t s4 = ps->now();
    ps->invalidate(0x50000000, PageSeq::kSlots << PageSeq::kShift);
    REQ(ps->changed_since(0x60000000, 4, s4), "kSlots pages: everything");
    const uint64_t s5 = ps->now();
    ps->invalidate(0x50000000, (PageSeq::kSlots - 1) << PageSeq::kShift);
    REQ(!ps->changed_since(0x50000000 - 4, 4, s5), "kSlots - 1 pages: only those");
    REQ(ps->changed_since(0x50000000 + ((PageSeq::kSlots - 2) << PageSeq::kShift), 4, s5), "kSlots - 1 pages: the last");
    const uint64_t s6 = ps->now();
    ps->wipe();
    REQ(ps->changed_since(0x70000000, 4, s6), "a wipe: everything");
    REQ(ps->changed_since(0, 0, s6), "a wipe: lists without bytes too");
    REQ(!ps->changed_since(0, 0, ps->now()), "lists without bytes made after the wipe");
    const uint64_t s6b = ps->now();
    ps->invalidate(0x70001000, 4);
    REQ(!ps->changed_since(0, 0, s6b), "lists without bytes: a range invalidate does not touch them");
    // pages that share a slot share the number (a list looks changed: never kept wrongly)
    const uint64_t s7 = ps->now();
    ps->invalidate(0x80000000, 4);
    REQ(ps->changed_since(0x80000000 + (PageSeq::kSlots << PageSeq::kShift), 4, s7), "aliased page looks changed");
    // a list of kSlots pages or more: changed when anything was invalidated since
    const uint64_t s8 = ps->now();
    REQ(!ps->changed_since(0x90000000, PageSeq::kSlots << PageSeq::kShift, s8), "huge list, nothing since");
    ps->invalidate(0x11111000, 4);
    REQ(ps->changed_since(0x90000000, PageSeq::kSlots << PageSeq::kShift, s8), "huge list, something since");
    // a list ending at the top of the address space
    const uint64_t s9 = ps->now();
    ps->invalidate(0xFFFFF000, 0x1000);
    REQ(ps->changed_since(0xFFFFFFFC, 4, s9), "top page");
}

static void t_memo() {
    auto ps = std::make_unique<PageSeq>();
    auto m = std::make_unique<HashMemo>();
    uint64_t h = 0;
    const uint64_t key = 0xABCDEF0123ull;
    REQ(!m->lookup(key, 0x10000000, 64, *ps, 1, h), "nothing remembered");
    REQ(m->note(key, 0x10000000, 64, *ps, 0x1111), "first hash");
    h = 0;
    REQ(m->lookup(key, 0x10000000, 64, *ps, 1, h) && h == 0x1111, "remembered hash");
    REQ(!m->lookup(key ^ 1, 0x10000000, 64, *ps, 1, h), "another key");
    REQ(!m->lookup(key + HashMemo::kSlots, 0x10000000, 64, *ps, 1, h), "another key in the same slot");
    REQ(!m->lookup(key, 0x10000000, 64, *ps, 2, h), "verify mode always hashes");
    // the bytes invalidated: hashed again, a new hash is not stale
    ps->invalidate(0x10000020, 4);
    REQ(!m->lookup(key, 0x10000000, 64, *ps, 1, h), "invalidated");
    REQ(m->note(key, 0x10000000, 64, *ps, 0x2222), "new hash after an invalidate is not stale");
    REQ(m->lookup(key, 0x10000000, 64, *ps, 1, h) && h == 0x2222, "the new hash");
    // an invalidate elsewhere does not matter
    ps->invalidate(0x20005000, 4);  // (a page that does not share the list's slot)
    REQ(m->lookup(key, 0x10000000, 64, *ps, 1, h) && h == 0x2222, "elsewhere");
    // every kRehash-th use hashes again; a differing hash then is stale
    auto m2 = std::make_unique<HashMemo>();
    m2->note(7, 0x30000000, 32, *ps, 0x77);
    uint32_t hits = 0, turn = 0;
    for (uint32_t i = 1; i <= 2 * HashMemo::kRehash; i++) {
        if (m2->lookup(7, 0x30000000, 32, *ps, 1, h)) hits++;
        else if (!turn) turn = i;
    }
    REQ(turn == HashMemo::kRehash, "rehash turn at use %u", turn);
    REQ(hits == 2 * HashMemo::kRehash - 2, "hits %u", hits);
    REQ(!m2->note(7, 0x30000000, 32, *ps, 0x78), "changed without an invalidate: stale");
    REQ(m2->stale == 1, "stale counted");
    REQ(m2->lookup(7, 0x30000000, 32, *ps, 1, h) && h == 0x78, "the memo holds the new hash");
    REQ(m2->note(7, 0x30000000, 32, *ps, 0x78), "the same hash again is not stale");
    REQ(m2->stale == 1, "still 1");
    // another key replacing a slot is not stale
    REQ(m2->note(7 + HashMemo::kSlots, 0x30000000, 32, *ps, 0x99), "replacing key");
    REQ(!m2->lookup(7, 0x30000000, 32, *ps, 1, h), "the old key is gone");
    // a wipe: hashed again
    auto m3 = std::make_unique<HashMemo>();
    m3->note(9, 0x40000000, 16, *ps, 0x9);
    ps->wipe();
    REQ(!m3->lookup(9, 0x40000000, 16, *ps, 1, h), "wiped");
    REQ(m3->note(9, 0x40000000, 16, *ps, 0xA), "after a wipe not stale");
    // a replaced key starts its use count again
    auto m4 = std::make_unique<HashMemo>();
    m4->note(3, 0x50000000, 16, *ps, 1);
    for (uint32_t i = 0; i < HashMemo::kRehash - 2; i++) m4->lookup(3, 0x50000000, 16, *ps, 1, h);
    m4->note(3 + HashMemo::kSlots, 0x50000000, 16, *ps, 2);
    uint32_t first = 0;
    for (uint32_t i = 1; i <= HashMemo::kRehash && !first; i++)
        if (!m4->lookup(3 + HashMemo::kSlots, 0x50000000, 16, *ps, 1, h)) first = i;
    REQ(first == HashMemo::kRehash, "new key's rehash turn %u", first);
}

// (base/p8) attribute invalidates by size class and caller
static void t_callers() {
    using namespace idxkeep;
    REQ(inval_class(1, 0) == kInvalWhole && inval_class(0x41, 0xFFFFFFFF) == kInvalWhole, "size 0 / all: every page");
    REQ(inval_class(1, kWholeBytes) == kInvalWhole && inval_class(1, kWholeBytes - 1) == kInvalLarge, "16 MiB edge");
    REQ(inval_class(1, kLargeBytes) == kInvalLarge && inval_class(1, kLargeBytes - 1) == kInvalSmall, "1 MiB edge");
    REQ(inval_class(4, 0) == kInvalSmall && inval_class(0x48, 0) == kInvalSmall, "not an attribute invalidate");
    REQ(kWholeBytes == (16u << 20), "PageSeq's window");
    auto t = std::make_unique<InvalCallers>();
    bool isNew = false;
    REQ(t->record(0x02001000, 0x41, 0x10000000, 0, &isNew) == 0 && isNew, "first caller, new");
    REQ(t->record(0x02001000, 0x41, 0x10000000, 0, &isNew) == 0 && !isNew, "same caller again");
    REQ(t->record(0x02001000, 0x1, 0x20000000, 4u << 20, &isNew) == 1 && isNew, "same lr, other flags: own slot");
    REQ(t->calls[0].load() == 2 && t->calls[1].load() == 1 && t->bytes[1].load() == (4u << 20), "counts");
    REQ(t->lr(1) == 0x02001000 && t->flags(1) == 1 && t->flags(0) == 0x41, "id fields");
    REQ(t->firstAddr[1].load() == 0x20000000 && t->firstSize[1].load() == (4u << 20), "first call kept");
    for (uint32_t i = 2; i < InvalCallers::kSlots; i++) REQ(t->record(0x03000000 + i * 4, 1, 0, 0) == int(i), "slot %u", i);
    REQ(t->record(0x04000000, 1, 0, 0, &isNew) == -1 && !isNew && t->other.load() == 1, "table full: other");
    REQ(t->record(0x02001000, 0x41, 0, 0) == 0 && t->calls[0].load() == 3, "known callers still counted when full");
}

int main() {
    t_pages();
    t_memo();
    t_callers();
    printf("idx_keep tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
