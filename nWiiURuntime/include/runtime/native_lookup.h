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
