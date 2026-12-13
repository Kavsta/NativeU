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

// For executors with stable, never-retired pages. A same-page successor
// needs no directory lookup. Reload the slot itself on every edge because
// registering a patch or replacing a module can change it in place.
template<class Pages, class Entry>
inline Entry* next_aligned_native(const Pages& pages, uint32_t previous,
                                  Entry* slot, uint32_t pc) {
    if ((previous ^ pc) >= 0x10000u) return aligned_native(pages, pc);
    // Same page and word-aligned: the signed byte distance fits in 17
    // bits and is exactly divisible by four. Subtract unsigned PCs first
    // so even addresses near 0xffffffff wrap safely on a backward edge.
    const auto bytes = static_cast<int32_t>(pc - previous);
    auto* next = slot + (bytes >> 2);
    return next->instruction_count ? next : nullptr;
}

// The caller has already checked the remaining instruction budget and
// import/hook precedence. Re-evaluate the patch predicate on every entry,
// including patches published after registration. Resolve the cold target
// lazily so a compact native page need only hold one function pointer.
template<class Fn, class Patched, class Fallback>
inline Fn select_native_entry(bool enabled, uint32_t pc, uint64_t count,
                              Fn block, Patched patched, Fallback fallback) {
    if (enabled && block != nullptr && count <= UINT32_MAX &&
        !patched(pc, static_cast<uint32_t>(count))) {
        return block;
    }
    return fallback();
}

} // namespace nwii::runtime
