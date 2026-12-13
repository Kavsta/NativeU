#pragma once

#include <cstdint>

namespace nwii::runtime {

// Both executors map a 64 KiB guest page to one slot per aligned word.
// Callers handle unaligned thunks separately. Never cache a slot's contents
// across a call: a patch can replace it or a module can retire it.
template<class Pages>
inline auto* aligned_native(const Pages& pages, uint32_t pc) {
    auto* page = pages[pc >> 16].get();
    auto* entry = page ? &(*page)[(pc & 0xffffu) >> 2] : nullptr;
    return entry && entry->instruction_count ? entry : nullptr;
}

} // namespace nwii::runtime
