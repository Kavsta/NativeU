#pragma once

#include "runtime/machine.h"
#include "runtime/cafe_abi.h"

namespace nwii::runtime {

// Called under the scheduler gate. The wait key is the exit word in the
// validated OSThread. Leave PC and arguments intact until the retry so a
// successful join consumes exactly one generation, even with two waiters.
inline HleAction join_cafe_thread(Machine* machine, CPUContext& cpu, GuestMemory& memory) {
    const uint32_t thread = cpu.gpr[3];
    const uint32_t result = cpu.gpr[4];
    memory.validate_range(thread, abi::kOsThreadSize, cpu.pc,
                          MemoryAccess::read);
    const auto state = memory.read8(thread + abi::kOsThreadStateOffset, cpu.pc);
    constexpr uint8_t detached = 0x08;
    if (state == abi::kThreadNone ||
        (memory.read8(thread + abi::kOsThreadAttrOffset, cpu.pc) & detached)) {
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    }
    if (state == abi::kThreadMoribund) {
        const uint32_t exit_value = memory.read32(
            thread + abi::kOsThreadExitValueOffset, cpu.pc);
        memory.validate(thread + abi::kOsThreadStateOffset, 1,
                        cpu.pc, MemoryAccess::write);
        memory.validate(thread + abi::kOsThreadIdOffset, 2, cpu.pc,
                        MemoryAccess::write);
        if (result != 0) {
            memory.validate(result, 4, cpu.pc, MemoryAccess::write);
        }
        if (machine != nullptr && machine->has_thread(thread) &&
            !machine->retire_terminated_thread(thread)) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        }
        if (result != 0) {
            memory.write32(result, exit_value, cpu.pc);
        }
        memory.write8(thread + abi::kOsThreadStateOffset,
                      abi::kThreadNone, cpu.pc);
        memory.write16(thread + abi::kOsThreadIdOffset, 0x8000,
                       cpu.pc);
        cpu.gpr[3] = 1;
        return HleAction::return_to_lr;
    }
    if (!machine || !machine->has_thread(thread) ||
        machine->current_thread_address() == thread) {
        cpu.gpr[3] = 0;
        return HleAction::return_to_lr;
    }
    machine->block_current(thread + abi::kOsThreadExitValueOffset);
    return HleAction::reschedule;
}

} // namespace nwii::runtime
