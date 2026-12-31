#pragma once

// coreinit virtual memory mapping (OSGetAvailPhysAddrRange, OSAllocVirtAddr,
// OSFreeVirtAddr, OSMapMemory, OSUnmapMemory), as Cemu coreinit_MemoryMapping:
// virtual ranges come from a fixed window; mapping backs them with fresh
// zeroed memory (the physical address is not aliased). Used by Unity's Mono
// heap (Affordable Space Adventures). Guest memory cannot be unmapped here, so
// a page stays backed once mapped; OSUnmapMemory zeroes it, a later map of the
// same page reuses the backing.

#include <cstdint>
#include <mutex>
#include <set>
#include <vector>

namespace nwii::runtime {

inline constexpr uint32_t kVirtRangeBase = 0xA0000000;
inline constexpr uint32_t kVirtRangeSize = 0x20000000;  // below the loader area at 0xC0000000
inline constexpr uint32_t kPhysRangeBase = 0x10000000;
inline constexpr uint32_t kPhysRangeSize = 0x40000000;
inline constexpr uint32_t kVirtPage = 0x20000;          // Espresso mapping granule (128 KiB)

class VirtMemory {
public:
    VirtMemory(uint32_t base = kVirtRangeBase, uint32_t size = kVirtRangeSize)
        : base_(base), end_(base + size) {}
    // First fit, page-aligned (and `alignment`-aligned); 0 when full. A range
    // starting below `floor` is skipped (the overlay arena when enabled).
    uint32_t alloc(uint32_t size, uint32_t alignment, uint32_t floor = 0);
    bool free(uint32_t address);
    // Inside the window and at/above the floor (set_floor: the overlay arena owns the range below).
    bool in_window(uint32_t address, uint32_t size) const;
    void set_floor(uint32_t floor);
    // Anything allocated or backed (a save state does not carry this yet; OSEnableOverlayArena
    // cannot take over the window once pages are backed).
    bool in_use() const;
    bool has_backed() const;
    // Pages of [address, address+size) not backed yet; they become backed.
    std::vector<std::pair<uint32_t, uint32_t>> take_unbacked(uint32_t address, uint32_t size);
    // take_unbacked + map each new run while holding the lock, so a second thread mapping the
    // same page cannot see it backed before it is.
    template <class MapRun>
    void back(uint32_t address, uint32_t size, MapRun&& map_run) {
        std::lock_guard lock(mutex_);
        for (const auto& [run, bytes] : take_unbacked_locked(address, size)) map_run(run, bytes);
    }

private:
    std::vector<std::pair<uint32_t, uint32_t>> take_unbacked_locked(uint32_t address, uint32_t size);
    struct Range {
        uint32_t address, size;
    };
    mutable std::mutex mutex_;
    std::vector<Range> ranges_;
    std::set<uint32_t> backed_;  // page addresses
    uint32_t base_, end_;
    uint32_t floor_{0};
};

} // namespace nwii::runtime
