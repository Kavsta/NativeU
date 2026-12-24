#pragma once
// pmstall (2026-12-23) NWIIU_HOT_IMPORT (default off): gate-free fast paths for the hottest small imports.
//
// Color Splash's load stalls make ~1.2 M memcpy and ~0.9 M OSFastMutex_Lock/Unlock import calls per stall window
// (short std::string copies, per-object update loops that lock a manager mutex around every object). With parallel
// guest cores (NWIIU_GUEST_CORES >= 2, NWIIU_NX_WORKER_CORE) every one of them takes the one HLE gate; on the Switch's
// paged guest memory every memcpy also zero-fills a 4 KiB bounce buffer and copies twice.
//
// Value: "1" / "all" = every part, else a comma list:
//   copy       memcpy / memmove / OSBlockMove: a copy whose source and destination pages hold no recorded GX2
//              display list (Gx2Runtime's page map, kept under the gate) runs without the gate and skips
//              Gx2Runtime::on_guest_copy, which would do nothing for it. On a memory without an arena (the Switch
//              NRO's paged store) the bytes move page by page with memmove semantics (no zeroed bounce buffer); faults
//              are the same (source validated first, then destination, before any byte is written).
//   fastmutex  OSFastMutex_Lock / OSFastMutex_Unlock when uncontended (no waiters, no hand-off pending, owner 0 or
//              the caller): the fast-mutex table is guarded by its own spin lock instead of the HLE gate. Anything
//              else (contention, a hand-off, a lazy init, a mutex another thread is parked on by YieldPark or a
//              TaskWait row, a fault) declines and the gated handler runs exactly as before.
// Both parts need the lean import path (NWIIU_LEAN_IMPORT + NWIIU_GX2_LEAN import cache) and no per-dispatch
// diagnostic; elsewhere (and with the word off) every import takes the gated path unchanged.
//
// A fast handler returns true when it completed the import (the call then returns to lr, as return_to_lr would),
// false when it declined without touching any guest or host state.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <cstdlib>
#include <string_view>
#include <thread>

namespace nwii::runtime {
struct CPUContext;
class GuestMemory;

using FastHle = bool (*)(void* context, CPUContext& cpu, GuestMemory& memory);
struct FastHleBinding {
    FastHle fn{};
    void* context{};
};

namespace hotimport {
enum Part : uint32_t { kCopy = 1u << 0, kFastMutex = 1u << 1, kAll = kCopy | kFastMutex };

inline uint32_t parse(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    const std::string_view s{v};
    if (s == "0") return 0;
    if (s == "1" || s == "all") return kAll;
    uint32_t mask = 0;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(',', start);
        if (end == std::string_view::npos) end = s.size();
        const std::string_view t = s.substr(start, end - start);
        if (t == "copy") mask |= kCopy;
        else if (t == "fastmutex") mask |= kFastMutex;
        start = end + 1;
    }
    return mask;
}
// Read once from the environment; tests replace it before building the runtime they exercise.
inline std::atomic<uint32_t>& mask_storage() {
    static std::atomic<uint32_t> m{parse(std::getenv("NWIIU_HOT_IMPORT"))};
    return m;
}
inline void set_mask_for_test(uint32_t mask) { mask_storage().store(mask, std::memory_order_relaxed); }
inline bool on(Part part) { return (mask_storage().load(std::memory_order_relaxed) & part) != 0; }
inline bool any() { return mask_storage().load(std::memory_order_relaxed) != 0; }

// Fast handlers completed / declined on this host thread (stats, tests).
uint64_t fast_calls();
uint64_t fast_declines();
}  // namespace hotimport

// Small test-and-set lock for host-side tables touched by gate-free paths. Critical sections are a few hundred
// nanoseconds and never block; after a bounded spin the waiter sleeps briefly (a Horizon yield only runs threads of
// the same priority on its core, so a lower-priority holder could otherwise starve).
class TinySpin {
public:
    void lock() {
        for (int spin = 0; spin < 4000; ++spin) {
            if (!flag_.load(std::memory_order_relaxed) && !flag_.exchange(true, std::memory_order_acquire)) return;
#if defined(__aarch64__)
            asm volatile("yield");
#endif
        }
        while (flag_.exchange(true, std::memory_order_acquire)) {
#if defined(NWIIU_PLATFORM_SWITCH)
            std::this_thread::sleep_for(std::chrono::microseconds(5));
#else
            std::this_thread::yield();
#endif
        }
    }
    bool try_lock() { return !flag_.load(std::memory_order_relaxed) && !flag_.exchange(true, std::memory_order_acquire); }
    void unlock() { flag_.store(false, std::memory_order_release); }

private:
    std::atomic<bool> flag_{false};
};

// Display-list page map: per 4 KiB guest page, how many recorded display lists cover it (saturating; a saturated page
// stays marked). Updated under the HLE gate, read without it.
class DlPageMap {
public:
    static constexpr uint32_t kPageBits = 12;
    static constexpr uint32_t kPages = 1u << (32 - kPageBits);
    void enable() {
        if (!counts_) counts_.reset(new std::atomic<uint16_t>[kPages]());
    }
    bool enabled() const { return counts_ != nullptr; }
    void add(uint32_t address, uint32_t size) { adjust(address, size, +1); }
    void remove(uint32_t address, uint32_t size) { adjust(address, size, -1); }
    void clear() {
        if (!counts_) return;
        for (uint32_t i = 0; i < kPages; ++i) counts_[i].store(0, std::memory_order_relaxed);
    }
    // True when no page of [address, address + size) holds a display list (size 0: true). A disabled map knows
    // nothing: false.
    bool clear_range(uint32_t address, uint32_t size) const {
        if (!counts_) return false;
        if (size == 0) return true;
        const uint64_t last = uint64_t{address} + size - 1;
        if (last > 0xFFFFFFFFull) return false;
        const uint32_t first = address >> kPageBits, end = static_cast<uint32_t>(last >> kPageBits);
        if (end - first > 64) return false;  // big copies: keep the exact gated path
        for (uint32_t p = first; p <= end; ++p)
            if (counts_[p].load(std::memory_order_acquire) != 0) return false;
        return true;
    }
    uint16_t count(uint32_t page) const { return counts_ ? counts_[page].load(std::memory_order_relaxed) : 0; }

private:
    void adjust(uint32_t address, uint32_t size, int delta) {
        if (!counts_ || size == 0) return;
        const uint64_t last = uint64_t{address} + size - 1;
        const uint32_t first = address >> kPageBits;
        const uint32_t end = last > 0xFFFFFFFFull ? kPages - 1 : static_cast<uint32_t>(last >> kPageBits);
        for (uint32_t p = first; p <= end; ++p) {
            const uint16_t v = counts_[p].load(std::memory_order_relaxed);
            if (v == 0xFFFF) continue;  // saturated: stays marked for good
            if (delta > 0) counts_[p].store(static_cast<uint16_t>(v + 1), std::memory_order_release);
            else if (v != 0) counts_[p].store(static_cast<uint16_t>(v - 1), std::memory_order_release);
        }
    }
    std::unique_ptr<std::atomic<uint16_t>[]> counts_;
};

}  // namespace nwii::runtime
