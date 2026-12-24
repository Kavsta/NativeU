#pragma once

#include "runtime/executor.h"
#include "runtime/leaf_imports.h"
#include "runtime/gx2_gate.h"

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
    // nximport: leafimport::classify of the import, computed once per slot fill.
    leafimport::Kind leaf;
    // nxgate: gx2gate::classify of the import (kNone / kGx2 / kOwn / kOwnDraw), computed once per slot fill,
    // | gx2gate::kRecordable (fableF2 REC) for the recordable gx2 imports.
    uint8_t gx2;
    // pmstall NWIIU_HOT_IMPORT: the import's gate-free fast handler (fn null = none).
    FastHleBinding fast;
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
        const std::map<uint32_t, HleHandler>& handlers, uint64_t owner = 0,
        const std::map<uint32_t, FastHleBinding>* fast = nullptr) {
        const size_t fast_size = fast ? fast->size() : 0;
        if (owner_ != owner || imports_ != imports.size() ||
            handlers_ != handlers.size() || fast_ != fast_size) [[unlikely]] {
            owner_ = owner;
            imports_ = imports.size();
            handlers_ = handlers.size();
            fast_ = fast_size;
            gap_end_ = 0;
            slots_.fill({uint64_t{1} << 32, nullptr, nullptr, leafimport::Kind::none, gx2gate::kNone, {}});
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
        FastHleBinding fast_binding{};
        if (fast != nullptr) {
            if (const auto f = fast->find(pc); f != fast->end()) fast_binding = f->second;
        }
        slot = {pc, &target->second,
                handler == handlers.end() ? nullptr : &handler->second,
                leafimport::classify(target->second.module, target->second.symbol),
                gx2gate::cached_kind(target->second.module, target->second.symbol, sampler_value()), fast_binding};
        return &slot;
    }

private:
    static bool sampler_value() {
        static const bool v = gx2gate::sampler_value_word();
        return v;
    }
    uint64_t owner_{}, gap_begin_{}, gap_end_{};
    // Force initialisation even if the first lookup has two empty maps.
    size_t imports_{SIZE_MAX}, handlers_{}, fast_{};
    std::array<ImportBinding, Slots> slots_;
};

} // namespace nwii::runtime
