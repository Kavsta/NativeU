#include "runtime/cafe_proc_ui.h"

#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"

#include <algorithm>

namespace nwii::runtime {
CafeProcUi::CafeProcUi(ExecutionImage& image) : memory_(image.memory) {}

void CafeProcUi::register_handlers(CafeRuntime& runtime) {
    runtime.register_handler(
        "proc_ui", "ProcUIInit", [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t callback = cpu.gpr[3];
            if (callback == 0 || callback % 4 != 0) {
                throw GuestFault("invalid ProcUI save callback", callback, 4,
                                 cpu.pc, MemoryAccess::execute);
            }
            memory_.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            state_ = {true, callback};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "proc_ui", "ProcUIInitEx",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t callback = cpu.gpr[3];
            const uint32_t arg = cpu.gpr[4];

            if (callback == 0 || callback % 4 != 0) {
                throw GuestFault("invalid ProcUI save callback", callback, 4,
                                 cpu.pc, MemoryAccess::execute);
            }

            memory_.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            state_ = {true, callback, arg};
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "proc_ui", "ProcUISetMEM1Storage",
        [this](CPUContext& cpu, GuestMemory& memory) {
            if (cpu.gpr[3] && cpu.gpr[4])
                memory.validate_range(cpu.gpr[3], cpu.gpr[4], cpu.pc, MemoryAccess::write);
            state_.mem1_storage = cpu.gpr[3];
            state_.mem1_bytes = cpu.gpr[4];
            return HleAction::return_to_lr;
        });
    // Both message pumps stay foreground for the local single-process host.
    for (const auto* name : {"ProcUIProcessMessages", "ProcUISubProcessMessages"})
    runtime.register_handler(
        "proc_ui", name,
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 0;
            return HleAction::return_to_lr;
        });
    // pushmo 12-31: the single-process host is always in the foreground (Cemu: 1).
    runtime.register_handler(
        "proc_ui", "ProcUIInForeground",
        [](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = 1;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "proc_ui", "ProcUIInShutdown",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = !state_.running;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "proc_ui", "ProcUIDrawDoneRelease",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "proc_ui", "ProcUIShutdown",
        [this](CPUContext&, GuestMemory&) {
            state_.running = false;
            return HleAction::return_to_lr;
        });
    auto register_callback = [this](bool pinned) {
        return [this, pinned](CPUContext& cpu, GuestMemory&) {
            const uint32_t core = pinned ? cpu.gpr[7] : UINT32_MAX;
            if (pinned && core >= 3) {
                throw GuestFault("invalid ProcUI core", core, 4, cpu.pc, MemoryAccess::read);
            }
            const uint32_t type = cpu.gpr[3];
            const uint32_t callback = cpu.gpr[4];
            const uint32_t param = cpu.gpr[5];
            const uint32_t priority = cpu.gpr[6];
            if (type >= kProcUiCallbackTypeCount) {
                throw GuestFault("invalid ProcUI callback type", type, 4,
                                 cpu.pc, MemoryAccess::read);
            }
            if (callback == 0 || callback % 4 != 0) {
                throw GuestFault("invalid ProcUI callback", callback, 4,
                                 cpu.pc, MemoryAccess::execute);
            }
            memory_.validate(callback, 4, cpu.pc, MemoryAccess::execute);
            auto& slot = state_.callbacks[type];
            // Ascending priority, FIFO on ties; callbacks are never invoked
            // on the reached path, so ordering is storage-only.
            const auto position =
                std::find_if(slot.begin(), slot.end(),
                             [priority](const ProcUiCallbackRegistration& r) {
                                 return static_cast<int32_t>(r.priority) > static_cast<int32_t>(priority);
                             });
            slot.insert(position, {callback, param, priority, core});
            return HleAction::return_to_lr;
        };
    };
    runtime.register_handler("proc_ui", "ProcUIRegisterCallback", register_callback(false));
    runtime.register_handler("proc_ui", "ProcUIRegisterCallbackCore", register_callback(true));
}
} // namespace nwii::runtime
