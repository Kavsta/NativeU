#pragma once
#include "runtime/cpu_context.h"
#include "runtime/memory.h"
#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace nwii::runtime {
// Enter only through a validated native back edge after one scalar iteration
// of lbzu rT,1(rS), stbu rT,1(rD), bdnz. The three registers must be distinct.
inline bool counted_copy(CPUContext& cpu, GuestMemory& memory,
                         unsigned tmp, unsigned src, unsigned dst) {
    static const bool enabled = [] {
        const char* opt = std::getenv("NWIIU_COPY_LOOPS");
        const char* threads = std::getenv("NWIIU_HOST_THREADS");
        return opt && std::string_view(opt) == "1" &&
               (!threads || std::string_view(threads) == "0");
    }();
    if (!enabled || !memory.bulk_write_allowed() || cpu.ctr < 16 ||
        cpu.native_instruction_endpoint <= cpu.instruction_count) return false;
    const auto available = (cpu.native_instruction_endpoint - cpu.instruction_count) / 3;
    const auto n = static_cast<uint32_t>(std::min<uint64_t>(cpu.ctr, available));
    if (n < 16 || n > UINT32_MAX - cpu.gpr[src] || n > UINT32_MAX - cpu.gpr[dst])
        return false;
    const uint32_t source = cpu.gpr[src] + 1, target = cpu.gpr[dst] + 1;
    // A forward copy that reads its own writes must remain scalar.
    if (target > source && target - source < n) return false;
    uint32_t last;
    try {
        last = memory.read8(source + n - 1, cpu.pc);
        if (!memory.move_bytes(target, source, n, cpu.pc)) return false;
    } catch (const GuestFault&) {
        // Validation failed before the move. Replay scalar for precise faults.
        return false;
    }
    cpu.gpr[tmp] = last;
    cpu.gpr[src] += n;
    cpu.gpr[dst] += n;
    cpu.ctr -= n;
    cpu.instruction_count += uint64_t{n} * 3;
    if (cpu.ctr == 0) cpu.pc += 12;
    return true;
}
}
