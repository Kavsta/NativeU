#pragma once

#include "runtime/dynamic_rpl.h"
#include "runtime/executor.h"
#include "runtime/patch_guard.h"

#include <algorithm>
#include <cstring>
#include <span>
#include <string_view>

namespace nwii::runtime {

void rpl_ps_mul(CPUContext& cpu, uint32_t d, uint32_t a, uint32_t c);

void rpl_store_single(CPUContext& cpu, GuestMemory& memory, uint32_t frs,
                      uint32_t ra, int32_t displacement, bool update);

void rpl_store_pair(CPUContext& cpu, GuestMemory& memory, uint32_t frs,
                    uint32_t ra, bool w, uint32_t gqr, int32_t displacement,
                    bool update);

struct RplBlock {
    uint32_t offset;
    std::span<const uint8_t> bytes;
    NativeThunk thunk;
};

struct RplCatalog {
    std::string_view name;
    std::string_view digest;
    std::span<const RplBlock> blocks;
};

// The optional generated translation unit is linked into the player only.
inline RplCatalog& player_rpl_catalog() {
    static RplCatalog catalog{};
    return catalog;
}

size_t install_rpl_blocks(Executor& executor, const ExecutionImage& image,
                          const RplLinkedModule& module, RplCatalog catalog);

// Thrown before any guest state changes. A host patch can be applied even
// to read-only text after mounting. In that case retire just this block.
struct ChangedRplBlock {};

// An emitted basic block is straight-line up to its last instruction.
// Keep the time base current on every instruction, but publish the ring
// in one batch at block exit. On a fault only the executed prefix counts.
class RplHistory {
public:
    RplHistory(CPUContext& cpu, std::span<const uint8_t> bytes)
        : cpu_(cpu), bytes_(bytes), start_(cpu.pc), before_(cpu.instruction_count) {}
    ~RplHistory() {
        const size_t n = cpu_.instruction_count - before_;
        if (!n) return;
        const auto capacity = cpu_.pc_history.size();
        const auto begin = n - std::min(n, capacity);
        for (size_t i = begin; i < n; ++i) {
            cpu_.pc_history[(cpu_.history_cursor + i) % capacity] = start_ + 4 * i;
        }
        cpu_.history_cursor = (cpu_.history_cursor + n) % capacity;
        cpu_.history_size = std::min(cpu_.history_size + n, capacity);
        const auto* p = bytes_.data() + 4 * (n - 1);
        cpu_.current_instruction = (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
                                   (uint32_t{p[2]} << 8) | p[3];
    }

private:
    CPUContext& cpu_;
    std::span<const uint8_t> bytes_;
    uint32_t start_;
    uint64_t before_;
};

inline void guard_rpl_block(const CPUContext& cpu, GuestMemory& memory,
                            std::span<const uint8_t> bytes) {
    const auto count = static_cast<uint32_t>(bytes.size() / 4);
    const auto* live = memory.checked_span(cpu.pc, static_cast<uint32_t>(bytes.size()),
                                           cpu.pc, MemoryAccess::read);
    if (!live || std::memcmp(live, bytes.data(), bytes.size()) != 0 ||
        range_has_patch(cpu.pc, count)) {
        throw ChangedRplBlock{};
    }
    // The dispatcher only sets native_chain with an empty host patch set.
    if (!cpu.native_chain && cpu.native_executor) {
        for (uint32_t i = 1; i < count; ++i) {
            if (cpu.native_executor->is_patched(cpu.pc + i * 4)) {
                throw ChangedRplBlock{};
            }
        }
    }
}

} // namespace nwii::runtime
