#pragma once
// nxmemfree (2026-12-24) NWIIU_NX_MEM_UNGATED=1 (default off): guest memcpy / memmove / OSBlockMove without the big
// HLE gate when the copy cannot touch the recorded display-list table.
//
// Why they were gated (leaf_imports.h, class `gated`): after the bytes move, the handlers call
// Gx2Runtime::on_guest_copy, which edits the recorded display-list table (std::map, owned by GX2 handlers under the
// big gate / GX2 lock): a list whose guest range the copy overwrites is dropped (and its replay block released), and
// a copy whose source is exactly a recorded list (same size) clones the list to the destination. Everything else
// the handlers do is already safe without the gate:
//   - the bytes: GuestMemory read_bytes / write_bytes / write_bytes_bulk / move_bytes, the same thread-safe paths
//     recompiled guest stores and the gate-free memset / OSBlockSet use (paged store: atomic page touch);
//   - nxgen: GenNoteWrite / wgen::note_write bump the lock-free write-generation map after the bytes land (shader
//     spans, stream signatures, texture validation and DL_MEMO all read generations from that map);
//   - faults: validate_range throws GuestFault exactly as in the gated path (no lock to unwind); the Switch window's
//     lazy commit runs from the exception handler under its own libnx mutex (nx_platform.cpp), gate or not;
//   - probes (sliceprobe::CopyScope) take their own mutex.
// on_guest_copy is a no-op unless the table has a list that overlaps [destination, destination + count) or starts at
// `source` with size == count (see on_guest_copy: empty table -> return; source lookup; overlap walk). So:
//
//   ListPages  one bit per 4 KiB guest page (128 KiB): set for every page in [address, address + max(size, 1)) of
//              each list put into the table (GX2EndDisplayList, on_guest_copy clone, save-state load). Bits are only
//              set under the lock that guards the table; erasing a list leaves its bits set (conservative: the next
//              copy there just takes the gate). Gx2Runtime::retire_stale_display_lists (every 120 swaps) and
//              save-state loads rebuild it word by word from the table; a word goes straight from its old value to
//              the exact new one, so the bit of a live list is never seen clear.
//   executor   (lean import loop, import cache bit) a copy import whose destination and source pages are all clear
//              calls the handler WITHOUT the gate and with t_skip_table set (the handler then skips on_guest_copy);
//              any set bit, a second live Gx2Runtime, or no published map = the old gated call, unchanged.
//
// Concurrency argument: a table mutation and an ungated copy of overlapping ranges in flight at the same time is a
// guest race on the display-list buffer itself (GX2 writes the list there on the console); linearising the copy
// before the mutation is a valid order. A copy ordered after a mutation by guest synchronisation (HLE sync imports
// take the gate; guest lwarx/stwcx + sync) sees the bit: it is set with a seq_cst RMW before the lock is released and
// read with a seq_cst load before the copy starts.
//
// NWIIU_NX_MUTEX_THIN was considered and NOT added: see the "nxmemfree" section of nxslow-2026-12-22.md.
// Kept out of executor.h / machine.h: those are in the header closure of the generated shards.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace nwii::runtime::memfree {

// Import cache bit (ImportBinding::memfree).
enum : uint8_t { kNone = 0, kCopy = 1 };
inline uint8_t classify(std::string_view module, std::string_view symbol) {
    if (module != "coreinit") return kNone;
    return symbol == "memcpy" || symbol == "memmove" || symbol == "OSBlockMove" ? kCopy : kNone;
}

// -1 = follow NWIIU_NX_MEM_UNGATED, 0 = off, 1 = on (tests).
inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline bool env_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_MEM_UNGATED");
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }();
    return on;
}
inline bool enabled() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    return env_on();
}

// Set by the executor around an ungated copy handler: the handler skips Gx2Runtime::on_guest_copy.
inline thread_local bool t_skip_table = false;
// tests only: negative controls (an ungated copy that still edits the table; a list that marks no page).
inline std::atomic<bool>& no_skip_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
inline std::atomic<bool>& no_mark_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
struct SkipTable {
    SkipTable() { t_skip_table = !no_skip_for_test().load(std::memory_order_relaxed); }
    ~SkipTable() { t_skip_table = false; }
    SkipTable(const SkipTable&) = delete;
    SkipTable& operator=(const SkipTable&) = delete;
};

class ListPages {
public:
    static constexpr unsigned kPageShift = 12;
    static constexpr uint32_t kWords = (uint64_t{1} << (32 - kPageShift)) / 64;  // 16384

    ListPages() : words_(new std::atomic<uint64_t>[kWords]()) {}

    // Table owner, under its lock: the list at [address, address + size) is in the table.
    void mark(uint32_t address, uint32_t size) {
        if (no_mark_for_test().load(std::memory_order_relaxed)) return;
        for_words(address, size, [&](uint32_t w, uint64_t bits) {
            if ((words_[w].load(std::memory_order_relaxed) & bits) != bits)
                words_[w].fetch_or(bits, std::memory_order_seq_cst);
        });
    }
    // Any page of [address, address + count) may hold a list (count 0 -> false: on_guest_copy returns early).
    bool any(uint32_t address, uint32_t count) const {
        if (count == 0) return false;
        bool hit = false;
        for_words(address, count, [&](uint32_t w, uint64_t bits) {
            if (!hit && (words_[w].load(std::memory_order_seq_cst) & bits) != 0) hit = true;
        });
        return hit;
    }
    // Table owner, under its lock: exact bits for `lists` (iterable of pair<const uint32_t, L> with L::size).
    // Built aside, then stored word by word (a live list's bit is set in the old and the new word).
    template <class Lists>
    void rebuild(const Lists& lists) {
        if (!scratch_) scratch_.reset(new uint64_t[kWords]);
        for (uint32_t w = 0; w < kWords; ++w) scratch_[w] = 0;
        if (!no_mark_for_test().load(std::memory_order_relaxed))
            for (const auto& [address, list] : lists)
                for_words(address, static_cast<uint32_t>(list.size), [&](uint32_t w, uint64_t bits) { scratch_[w] |= bits; });
        for (uint32_t w = 0; w < kWords; ++w)
            if (words_[w].load(std::memory_order_relaxed) != scratch_[w])
                words_[w].store(scratch_[w], std::memory_order_seq_cst);
        rebuilds_.fetch_add(1, std::memory_order_relaxed);
    }
    uint64_t pages_set() const {
        uint64_t n = 0;
        for (uint32_t w = 0; w < kWords; ++w) n += static_cast<uint64_t>(__builtin_popcountll(words_[w].load(std::memory_order_relaxed)));
        return n;
    }
    uint64_t rebuilds() const { return rebuilds_.load(std::memory_order_relaxed); }

private:
    // [address, address + max(size, 1)) clipped at 2^32, as (word, mask) pairs.
    template <class F>
    static void for_words(uint32_t address, uint32_t size, F&& f) {
        const uint64_t end = uint64_t{address} + (size == 0 ? 1u : size);
        const uint64_t last_byte = (end > (uint64_t{1} << 32) ? (uint64_t{1} << 32) : end) - 1;
        uint32_t page = address >> kPageShift;
        const uint32_t last = static_cast<uint32_t>(last_byte >> kPageShift);
        while (true) {
            const uint32_t w = page >> 6;
            const uint32_t lo = page & 63;
            const uint32_t hi = (last >> 6) == w ? (last & 63) : 63;
            const uint64_t bits = (hi == 63 ? ~uint64_t{0} : ((uint64_t{1} << (hi + 1)) - 1)) & (~uint64_t{0} << lo);
            f(w, bits);
            if ((last >> 6) == w) break;
            page = (w + 1) << 6;
        }
    }
    std::unique_ptr<std::atomic<uint64_t>[]> words_;
    std::unique_ptr<uint64_t[]> scratch_;
    std::atomic<uint64_t> rebuilds_{0};
};

// The published map of the one live Gx2Runtime (nullptr = none; two live runtimes = `live` > 1 = always gate).
struct Registry {
    std::atomic<ListPages*> active{nullptr};
    std::atomic<int> live{0};
    // counters (relaxed): copies run ungated / copies that fell back to the gate because a page bit was set
    std::atomic<uint64_t> ungated{0}, fallback{0};
};
inline Registry& registry() {
    static Registry r;
    return r;
}

// Owned by Gx2Runtime when the word is on at construction.
class Publication {
public:
    Publication() {
        if (!enabled()) return;
        pages_ = std::make_unique<ListPages>();
        registry().live.fetch_add(1, std::memory_order_seq_cst);
        registry().active.store(pages_.get(), std::memory_order_seq_cst);
    }
    ~Publication() {
        if (!pages_) return;
        ListPages* expected = pages_.get();
        registry().active.compare_exchange_strong(expected, nullptr, std::memory_order_seq_cst);
        registry().live.fetch_sub(1, std::memory_order_seq_cst);
    }
    Publication(const Publication&) = delete;
    Publication& operator=(const Publication&) = delete;
    ListPages* pages() const { return pages_.get(); }

private:
    std::unique_ptr<ListPages> pages_;
};

// Executor, before an ungated copy: true = take the gate (the old path).
inline bool copy_needs_gate(uint32_t destination, uint32_t source, uint32_t count) {
    auto& r = registry();
    if (r.live.load(std::memory_order_seq_cst) != 1) return true;
    const ListPages* pages = r.active.load(std::memory_order_seq_cst);
    if (pages == nullptr) return true;
    if (pages->any(destination, count) || pages->any(source, count)) {
        r.fallback.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    r.ungated.fetch_add(1, std::memory_order_relaxed);
    return false;
}

}  // namespace nwii::runtime::memfree
