#pragma once

#include "runtime/executor.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <utility>

namespace nwii::runtime {

struct ImportBinding {
    uint32_t pc;
    const ImportTarget* target;
    const HleHandler* handler;
};

template <size_t SlotCount, unsigned AddressShift>
class ImportBindingCache {
    static_assert(SlotCount >= 64 && std::has_single_bit(SlotCount));

public:
    const ImportBinding* lookup(
        uint32_t pc, const decltype(ExecutionImage::imports)& imports,
        const std::map<uint32_t, HleHandler>& handlers) {
        // Runtime module loading appends imports. Existing map nodes retain
        // their addresses, but a new import can split the cached gap.
        if (import_count_ != imports.size()) [[unlikely]] {
            import_count_ = imports.size();
            gap_end_ = 0;
            valid_.fill(0);
        }
        if (pc >= gap_begin_ && pc < gap_end_) return nullptr;

        uint32_t key = pc >> AddressShift;
        if constexpr (SlotCount > 64) {
            // Mix in the import arena so two modules' stub offsets can coexist.
            key ^= pc >> 16;
        }
        const size_t slot = key & (SlotCount - 1);
        auto& valid = valid_[slot / 64];
        const uint64_t bit = uint64_t{1} << (slot % 64);
        auto& binding = bindings_[slot];
        if ((valid & bit) && binding.pc == pc) {
            if constexpr (SlotCount == 64) return &binding;
            if (binding.handler != nullptr || binding.target->guest_target != 0) {
                return &binding;
            }
        }

        const auto target = imports.lower_bound(pc);
        if (target == imports.end() || target->first != pc) {
            gap_begin_ = target == imports.begin()
                ? 0 : uint64_t{std::prev(target)->first} + 1;
            gap_end_ = target == imports.end() ? (uint64_t{1} << 32) : target->first;
            return nullptr;
        }

        if constexpr (SlotCount > 64) {
            if (target->second.guest_target != 0) {
                binding = {pc, &target->second, nullptr};
                valid |= bit;
                return &binding;
            }
        }
        const auto handler = handlers.find(pc);
        binding = {pc, &target->second,
                   handler == handlers.end() ? nullptr : &handler->second};
        // Registering a handler for an existing import need not grow imports.
        if (binding.handler != nullptr) valid |= bit;
        else valid &= ~bit;
        return &binding;
    }

private:
    uint64_t gap_begin_{}, gap_end_{};
    size_t import_count_{};
    std::array<uint64_t, SlotCount / 64> valid_{};
    std::array<ImportBinding, SlotCount> bindings_;
};

class Mp10ImportBindings {
public:
    using Cache = ImportBindingCache<256, 3>;

    explicit Mp10ImportBindings(Executor& executor) : executor_(executor) {}
    Mp10ImportBindings(const Mp10ImportBindings&) = delete;
    Mp10ImportBindings& operator=(const Mp10ImportBindings&) = delete;

    ExecutionSlice run_slice(CPUContext& cpu, uint64_t endpoint, uint32_t thread) {
        struct RestorePending {
            Mp10ImportBindings* previous;
            ~RestorePending() { pending_ = previous; }
        } restore{std::exchange(pending_, this)};
        return executor_.run_slice(cpu, endpoint, thread);
    }

    static Cache* take(Executor& executor) {
        if (pending_ == nullptr || &pending_->executor_ != &executor) return nullptr;
        // Publish only to the scheduler's immediate call. A reentrant or
        // standalone Executor call uses its own per-slice storage.
        return &std::exchange(pending_, nullptr)->cache_;
    }

private:
    inline static thread_local Mp10ImportBindings* pending_ = nullptr;
    Executor& executor_;
    Cache cache_;
};

} // namespace nwii::runtime
