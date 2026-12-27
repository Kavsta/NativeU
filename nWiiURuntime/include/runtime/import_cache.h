#pragma once

#include "runtime/ax_ungated.h"
#include "runtime/executor.h"
#include "runtime/leaf_imports.h"
#include "runtime/gx2_gate.h"
#include "runtime/mem_ungated.h"
#include "runtime/mutex_thin.h"
#include "runtime/small_copy.h"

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
    // nxmemfree: memfree::classify of the import (kCopy for memcpy / memmove / OSBlockMove).
    uint8_t memfree;
    // nxmutex: mutexthin::classify of the import (kLock / kUnlock / kTryLock / kGhsLock / kGhsUnlock).
    uint8_t mutexthin;
    // nxsmallcpy: smallcpy::classify of the import (memcpy / memmove / OSBlockMove / memset).
    uint8_t small;
    // pmstall NWIIU_HOT_IMPORT: the import's gate-free fast handler (fn null = none).
    FastHleBinding fast;
    // nximports: the special classes this import could take (ImportClass bits), fixed at bind time.
    uint8_t classes;
};

enum ImportClass : uint8_t {
    kClassLeaf = 1,   // gate-free leaf import
    kClassCopy = 2,   // nxmemfree copy
    kClassThin = 4,   // nxmutex thin mutex
    kClassSmall = 8,  // nxsmallcpy
    kClassFast = 16,  // NWIIU_HOT_IMPORT handler
    kClassAx = 32,    // nximports NWIIU_NX_AX_UNGATED voice call
};

// The binding of the import at pc (the maps' nodes never move).
inline ImportBinding make_import_binding(uint32_t pc, const ImportTarget& target,
                                         const std::map<uint32_t, HleHandler>& handlers,
                                         const std::map<uint32_t, FastHleBinding>* fast) {
    static const bool sampler_value = gx2gate::sampler_value_word();
    const auto handler = handlers.find(pc);
    FastHleBinding fast_binding{};
    if (fast != nullptr) {
        if (const auto f = fast->find(pc); f != fast->end()) fast_binding = f->second;
    }
    ImportBinding b{pc, &target,
                    handler == handlers.end() ? nullptr : &handler->second,
                    leafimport::classify(target.module, target.symbol),
                    gx2gate::cached_kind(target.module, target.symbol, sampler_value),
                    memfree::classify(target.module, target.symbol),
                    mutexthin::classify(target.module, target.symbol),
                    smallcpy::classify(target.module, target.symbol), fast_binding, 0};
    b.classes = static_cast<uint8_t>(
        (b.leaf == leafimport::Kind::gate_free ? kClassLeaf : 0) | (b.memfree == memfree::kCopy ? kClassCopy : 0) |
        (b.mutexthin != mutexthin::kNone ? kClassThin : 0) | (b.small != smallcpy::kNone ? kClassSmall : 0) |
        (b.fast.fn != nullptr ? kClassFast : 0) |
        (axungated::free_import(target.module, target.symbol) ? kClassAx : 0));
    return b;
}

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
            slots_.fill({uint64_t{1} << 32, nullptr, nullptr, leafimport::Kind::none, gx2gate::kNone, memfree::kNone, mutexthin::kNone, smallcpy::kNone, {}, 0});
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
        slot = make_import_binding(pc, target->second, handlers, fast);
        return &slot;
    }

private:
    uint64_t owner_{}, gap_begin_{}, gap_end_{};
    // Force initialisation even if the first lookup has two empty maps.
    size_t imports_{SIZE_MAX}, handlers_{}, fast_{};
    std::array<ImportBinding, Slots> slots_;
};

} // namespace nwii::runtime
