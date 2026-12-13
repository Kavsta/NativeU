#pragma once

#include "runtime/executor.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>

namespace nwii::runtime {

struct ImportBinding {
    // One value outside the guest address space marks an empty slot.
    uint64_t pc;
    const ImportTarget* target;
    const HleHandler* handler;
};

// One cache per executor run or host thread. The import and handler maps
// are append-only. Replacing a mapped value preserves its node address.
// Keep references to the live nodes, never a copy of a redirected target.
template <size_t Slots, unsigned Shift>
class ImportCache {
    static_assert(std::has_single_bit(Slots) && Shift < 32);

public:
    const ImportBinding* lookup(
        uint32_t pc, const decltype(ExecutionImage::imports)& imports,
        const std::map<uint32_t, HleHandler>& handlers, uint64_t owner = 0) {
        if (owner_ != owner || imports_ != imports.size() ||
            handlers_ != handlers.size()) [[unlikely]] {
            owner_ = owner;
            imports_ = imports.size();
            handlers_ = handlers.size();
            gap_end_ = 0;
            slots_.fill({uint64_t{1} << 32, nullptr, nullptr});
        }

        // Mix module pages into the stub index. Compare the complete PC
        // before dereferencing either pointer, including on unaligned input.
        auto& slot = slots_[((pc >> Shift) ^ (pc >> 16)) & (Slots - 1)];
        if (slot.pc == pc) return &slot;
        if (pc >= gap_begin_ && pc < gap_end_) return nullptr;

        const auto target = imports.lower_bound(pc);
        if (target == imports.end() || target->first != pc) {
            gap_begin_ = target == imports.begin()
                ? 0 : uint64_t{std::prev(target)->first} + 1;
            gap_end_ = target == imports.end() ? uint64_t{1} << 32 : target->first;
            return nullptr;
        }
        const auto handler = handlers.find(pc);
        slot = {pc, &target->second,
                handler == handlers.end() ? nullptr : &handler->second};
        return &slot;
    }

private:
    uint64_t owner_{}, gap_begin_{}, gap_end_{};
    // Force initialisation even if the first lookup has two empty maps.
    size_t imports_{SIZE_MAX}, handlers_{};
    std::array<ImportBinding, Slots> slots_;
};

} // namespace nwii::runtime
