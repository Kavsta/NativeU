#pragma once

#include "runtime/cafe_cores.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace nwii::runtime {

// Optional cooperative scheduler accounting. A borrowed callback can consume
// a second selection after a ready thread has already lost its round slot.
// Keep at most one such claim and one short-slice remainder per logical core.
// Nothing changes the next selection, and claims expire at run() boundaries.
class CafeTurnBudget {
    struct Spare {
        uint64_t instructions{};
        uint32_t donor{};
        uint32_t displaced{};
    };
    std::array<Spare, kCafeCoreCount> spare_{};

public:
    void displaced(unsigned core, uint32_t thread) {
        spare_[core].displaced = thread;
    }

    uint64_t allowance(unsigned core, uint32_t thread, uint64_t quantum,
                       uint64_t remaining, bool eligible) {
        const auto base = std::min(quantum, remaining);
        if (!eligible) return base;
        auto& spare = spare_[core];
        uint64_t extra = thread == spare.donor ? 0 : spare.instructions;
        if (thread == spare.displaced) {
            spare.displaced = 0;
            extra = quantum;
        }
        // Never stack the two credits or exceed the caller's instruction limit.
        if (extra) spare.instructions = 0;
        return base + std::min({remaining - base, quantum, extra});
    }

    void rescheduled(unsigned core, uint32_t thread, uint64_t used, uint64_t quantum) {
        if (used && used < quantum) {
            spare_[core].instructions = quantum - used;
            spare_[core].donor = thread;
        }
    }
};

} // namespace nwii::runtime
