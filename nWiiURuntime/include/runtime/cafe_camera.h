#pragma once

#include "runtime/cafe_runtime.h"

#include <cstdint>
#include <memory>

namespace nwii::runtime {

// Offline DRC camera. A title can reserve a driver instance, but there is
// no capture device. Never enqueue surfaces, invoke callbacks or use a host
// camera. The reservation size belongs to this backend, not to Cafe hardware.
inline void register_offline_camera(CafeRuntime& runtime) {
    constexpr uint32_t work_bytes = 1024;
    constexpr uint32_t stream_bytes = 12;
    constexpr uint32_t setup_bytes = 52;
    constexpr int32_t invalid_argument = -1;
    constexpr int32_t invalid_handle = -2;
    constexpr int32_t insufficient_memory = -5;
    constexpr int32_t not_ready = -6;
    constexpr int32_t uninitialized = -8;
    constexpr int32_t detached = -9;
    constexpr int32_t in_use = -12;
    constexpr int32_t segment_violation = -15;
    constexpr uint32_t handle = 0;

    const auto valid_stream = [](GuestMemory& memory, uint32_t ptr, uint32_t pc) {
        if (!ptr) return false;
        memory.validate_range(ptr, stream_bytes, pc, MemoryAccess::read);
        return memory.read32(ptr, pc) == 0 &&
               static_cast<int32_t>(memory.read32(ptr + 4, pc)) > 0 &&
               static_cast<int32_t>(memory.read32(ptr + 8, pc)) > 0;
    };
    runtime.register_handler(
        "camera", "CAMGetMemReq",
        [valid_stream](CPUContext& cpu, GuestMemory& memory) {
            cpu.gpr[3] = valid_stream(memory, cpu.gpr[3], cpu.pc)
                             ? work_bytes : static_cast<uint32_t>(invalid_argument);
            return HleAction::return_to_lr;
        });

    const auto initialized = std::make_shared<bool>(false);
    runtime.register_handler(
        "camera", "CAMInit",
        [initialized, valid_stream](CPUContext& cpu, GuestMemory& memory) {
            const auto setup = cpu.gpr[4];
            const auto out = cpu.gpr[5];
            auto finish = [&](int32_t status) {
                if (out) memory.write32(out, static_cast<uint32_t>(status), cpu.pc);
                if (status == 0) *initialized = true;
                cpu.gpr[3] = status == 0 ? handle : UINT32_MAX;
                return HleAction::return_to_lr;
            };
            if (cpu.gpr[3] != 0 || !setup || !out) return finish(invalid_argument);
            if (*initialized) return finish(in_use);
            memory.validate_range(setup, setup_bytes, cpu.pc, MemoryAccess::read);
            const auto bytes = memory.read32(setup + 12, cpu.pc);
            const auto work = memory.read32(setup + 16, cpu.pc);
            if (!valid_stream(memory, setup, cpu.pc) || !work ||
                !memory.read32(setup + 20, cpu.pc) ||
                memory.read32(setup + 24, cpu.pc) > 1 ||
                memory.read32(setup + 28, cpu.pc) > 1 ||
                memory.read32(setup + 32, cpu.pc) > 7)
                return finish(invalid_argument);
            if (static_cast<int32_t>(bytes) < static_cast<int32_t>(work_bytes))
                return finish(insufficient_memory);
            if ((work >> 28) != ((uint64_t{work} + bytes - 1) >> 28))
                return finish(segment_violation);
            memory.validate_range(work, work_bytes, cpu.pc, MemoryAccess::write);
            return finish(0);
        });
    const auto device_result = [initialized](int32_t status) {
        return [initialized, status](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = static_cast<uint32_t>(
                !*initialized ? uninitialized :
                cpu.gpr[3] != handle ? invalid_handle : status);
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("camera", "CAMOpen", device_result(detached));
    runtime.register_handler("camera", "CAMClose", device_result(uninitialized));
    runtime.register_handler("camera", "CAMSubmitTargetSurface", device_result(not_ready));
    // pushmo 12-31: CAMGetState(handle, kind, u32* out) / CAMSetState(handle,
    // kind, const u32* value). No device: a state reads as 0 and nothing is
    // stored. Pushmo's wrappers ignore the status and use *out, so it is always
    // written.
    runtime.register_handler(
        "camera", "CAMGetState",
        [result = device_result(detached)](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[5]) memory.write32(cpu.gpr[5], 0, cpu.pc);
            return result(cpu, memory);
        });
    const auto set_state = device_result(detached);
    runtime.register_handler("camera", "CAMSetState", set_state);
    runtime.register_handler(
        "camera", "CAMExit",
        [initialized](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == handle) *initialized = false;
            return HleAction::return_to_lr;
        });
}

} // namespace nwii::runtime
