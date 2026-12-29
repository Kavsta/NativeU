// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p7) licence TBD by USER. YEXP_IDX_KEEP: index lists kept while no GX2Invalidate of attribute buffers (flag 1;
// index buffers are those) touched their guest bytes, instead of while no invalidate at all happened in the frame
// (g_indexGen) and instead of hashing the bytes at every use across frames (YEXP_IDX_PERSIST).
//
//  PageSeq: the sequence number of the last invalidate per 4 KiB page (direct-mapped, kSlots slots: pages that share a
//    slot share the newest number, which only makes a list look changed when it is not). An invalidate of size 0, or of
//    kSlots pages or more, or a wipe (state load) marks every page. changed_since(addr, bytes, s): an invalidate that
//    touched [addr, addr + bytes) came after the number s (now() when the list was made).
//  HashMemo: the content hash of an index buffer (by the persist key of its draw identity) while PageSeq says its bytes
//    did not change; every kRehash-th use, every use in mode 2 (verify), and after any change the bytes are hashed
//    again, and a hash that differs although nothing was invalidated is a stale one (counted, the memo then holds the
//    new hash).
// Pure (no runtime / deko3d): host unit tests in tools/swhdbase/test_idx_keep.cpp. Render thread only.
#pragma once
#include <atomic>
#include <cstdint>

namespace idxkeep {

struct PageSeq {
    static constexpr uint32_t kShift = 12, kSlots = 4096;
    uint64_t seq = 1, all = 0;
    uint64_t page[kSlots] = {};

    uint64_t now() const { return seq; }
    void wipe() { all = ++seq; }
    void invalidate(uint32_t addr, uint32_t size) {
        ++seq;
        const uint64_t lo = addr >> kShift, hi = (uint64_t(addr) + (size ? size : 1) - 1) >> kShift;
        if (!size || hi - lo + 1 >= kSlots) {
            all = seq;
            return;
        }
        for (uint64_t p = lo; p <= hi; p++) page[p % kSlots] = seq;
    }
    bool changed_since(uint32_t addr, uint32_t bytes, uint64_t since) const {
        if (all > since) return true;
        if (!bytes) return false;
        const uint64_t lo = addr >> kShift, hi = (uint64_t(addr) + bytes - 1) >> kShift;
        if (hi - lo + 1 >= kSlots) return seq > since;
        for (uint64_t p = lo; p <= hi; p++)
            if (page[p % kSlots] > since) return true;
        return false;
    }
};

struct HashMemo {
    static constexpr uint32_t kSlots = 1024, kRehash = 256;
    struct Slot {
        uint64_t key = 0, seq = 0, hash = 0;
        uint32_t uses = 0;
        bool used = false;
    };
    Slot s[kSlots];
    uint64_t stale = 0;

    // true + hash: the remembered hash stands for the bytes (mode 1, not the rehash turn, nothing invalidated since)
    bool lookup(uint64_t key, uint32_t addr, uint32_t bytes, const PageSeq& ps, int mode, uint64_t& hash) {
        Slot& x = s[key % kSlots];
        if (!x.used || x.key != key || mode == 2 || ps.changed_since(addr, bytes, x.seq)) return false;
        if (++x.uses % kRehash == 0) return false;
        hash = x.hash;
        return true;
    }
    // the hash just computed from the bytes; false: the remembered one differed though nothing was invalidated
    bool note(uint64_t key, uint32_t addr, uint32_t bytes, const PageSeq& ps, uint64_t hash) {
        Slot& x = s[key % kSlots];
        const bool same = x.used && x.key == key;
        const bool isStale = same && !ps.changed_since(addr, bytes, x.seq) && x.hash != hash;
        stale += isStale;
        x.uses = same ? x.uses : 0;
        x.key = key;
        x.seq = ps.now();
        x.hash = hash;
        x.used = true;
        return !isStale;
    }
};

// (base/p8) Why the remembered hash never applied on HW (idx_keep_nohash 0 in q-p7): attribute invalidates (flag 1) that
// mark every page (size 0 or >= kWholeBytes) or many (>= kLargeBytes), counted per caller (the guest lr of GX2Invalidate,
// gx2_core.cpp). kSlots callers are kept (the first ones seen, lock-free); more go to `other`. Any game thread.
constexpr uint32_t kWholeBytes = PageSeq::kSlots << PageSeq::kShift;  // 16 MiB: PageSeq marks every page
constexpr uint32_t kLargeBytes = 1u << 20;
enum InvalClass : int { kInvalSmall = 0, kInvalLarge = 1, kInvalWhole = 2 };
inline InvalClass inval_class(uint32_t flags, uint32_t size) {
    if (!(flags & 1)) return kInvalSmall;
    if (size == 0 || size >= kWholeBytes) return kInvalWhole;
    return size >= kLargeBytes ? kInvalLarge : kInvalSmall;
}
struct InvalCallers {
    static constexpr int kSlots = 8;
    std::atomic<uint64_t> id[kSlots] = {};  // lr << 32 | flags << 1 | 1 (0 = free)
    std::atomic<uint64_t> calls[kSlots] = {}, bytes[kSlots] = {};
    std::atomic<uint32_t> firstAddr[kSlots] = {}, firstSize[kSlots] = {};
    std::atomic<uint64_t> other{0};
    // the caller's slot (claimed on its first call: *isNew), -1 when the table is full
    int record(uint32_t lr, uint32_t flags, uint32_t addr, uint32_t size, bool* isNew = nullptr) {
        const uint64_t want = uint64_t(lr) << 32 | uint64_t(flags & 0x7FFFFFFF) << 1 | 1;
        if (isNew) *isNew = false;
        for (int i = 0; i < kSlots; i++) {
            uint64_t cur = id[i].load(std::memory_order_acquire);
            if (cur == 0) {
                if (id[i].compare_exchange_strong(cur, want, std::memory_order_acq_rel)) {
                    firstAddr[i].store(addr, std::memory_order_relaxed);
                    firstSize[i].store(size, std::memory_order_relaxed);
                    if (isNew) *isNew = true;
                    cur = want;
                }
            }
            if (cur == want) {
                calls[i].fetch_add(1, std::memory_order_relaxed);
                bytes[i].fetch_add(size, std::memory_order_relaxed);
                return i;
            }
        }
        other.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    uint32_t lr(int i) const { return uint32_t(id[i].load(std::memory_order_relaxed) >> 32); }
    uint32_t flags(int i) const { return uint32_t(id[i].load(std::memory_order_relaxed) >> 1) & 0x7FFFFFFF; }
};

}  // namespace idxkeep
