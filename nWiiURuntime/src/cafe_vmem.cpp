#include "runtime/cafe_vmem.h"

#include <algorithm>

namespace nwii::runtime {

uint32_t VirtMemory::alloc(uint32_t size, uint32_t alignment, uint32_t floor) {
    std::lock_guard lock(mutex_);
    if (size == 0) return 0;
    if (alignment == 0) alignment = 1;
    if ((alignment & (alignment - 1)) != 0) return 0;
    const uint64_t align = std::max<uint64_t>(alignment, kVirtPage);
    uint64_t current = std::max<uint64_t>({base_, floor, floor_});
    for (;;) {
        current = (current + align - 1) & ~(align - 1);
        const uint64_t stop = (current + size + kVirtPage - 1) & ~uint64_t{kVirtPage - 1};
        if (stop > end_) return 0;
        bool clear = true;
        for (const Range& range : ranges_) {
            if (current < uint64_t{range.address} + range.size && stop > range.address) {
                current = uint64_t{range.address} + range.size;
                clear = false;
                break;
            }
        }
        if (clear) {
            ranges_.push_back({static_cast<uint32_t>(current), static_cast<uint32_t>(stop - current)});
            return static_cast<uint32_t>(current);
        }
    }
}

bool VirtMemory::free(uint32_t address) {
    std::lock_guard lock(mutex_);
    const auto it = std::find_if(ranges_.begin(), ranges_.end(),
                                 [address](const Range& r) { return r.address == address; });
    if (it == ranges_.end()) return false;
    ranges_.erase(it);
    return true;
}

bool VirtMemory::in_window(uint32_t address, uint32_t size) const {
    std::lock_guard lock(mutex_);
    return address >= base_ && address >= floor_ && size != 0 && uint64_t{address} + size <= end_;
}

void VirtMemory::set_floor(uint32_t floor) {
    std::lock_guard lock(mutex_);
    floor_ = floor;
}

bool VirtMemory::in_use() const {
    std::lock_guard lock(mutex_);
    return !ranges_.empty() || !backed_.empty();
}

bool VirtMemory::has_backed() const {
    std::lock_guard lock(mutex_);
    return !backed_.empty();
}

std::vector<std::pair<uint32_t, uint32_t>> VirtMemory::take_unbacked(uint32_t address, uint32_t size) {
    std::lock_guard lock(mutex_);
    return take_unbacked_locked(address, size);
}

std::vector<std::pair<uint32_t, uint32_t>> VirtMemory::take_unbacked_locked(uint32_t address, uint32_t size) {
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    const uint64_t first = address & ~uint64_t{kVirtPage - 1};
    const uint64_t last = (uint64_t{address} + size + kVirtPage - 1) & ~uint64_t{kVirtPage - 1};
    for (uint64_t page = first; page < last; page += kVirtPage) {
        if (!backed_.insert(static_cast<uint32_t>(page)).second) continue;
        if (!runs.empty() && uint64_t{runs.back().first} + runs.back().second == page) {
            runs.back().second += kVirtPage;
        } else {
            runs.emplace_back(static_cast<uint32_t>(page), kVirtPage);
        }
    }
    return runs;
}

} // namespace nwii::runtime
