#pragma once

#include "runtime/cafe_runtime.h"

#include <cstdint>

namespace nwii::runtime {

inline void register_offline_task_results(CafeRuntime& runtime) {
    // No tasks are registered with an external service by the local runtime.
    constexpr uint32_t missing_task = (5u << 29) | (2u << 20) | 129280u;
    runtime.register_handler(
        "nn_boss", "Run__Q3_2nn4boss4TaskFb",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = missing_task;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "nn_boss", "__ct__Q3_2nn4boss10TaskResultFQ2_2nn6Result",
        [](CPUContext& cpu, GuestMemory& memory) {
            // The Cafe C++ ABI passes the Result wrapper indirectly.
            // TaskResult is two big-endian halfwords, result and subresult.
            const auto source = memory.read32(cpu.gpr[4], cpu.pc);
            constexpr uint32_t success = 1;
            constexpr uint32_t not_found = 7;
            constexpr uint32_t unknown = 0;
            const auto task_result = source == missing_task ? not_found
                                     : source == 0 ? success : unknown;
            memory.write32(cpu.gpr[3], task_result << 16, cpu.pc);
            return HleAction::return_to_lr;
        });
}

} // namespace nwii::runtime
