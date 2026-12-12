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
            state_.running = true;
            state_.save_callback = callback;
            state_.save_callback_arg = 0;
            state_.callbacks = {};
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
            state_.running = true;
            state_.save_callback = callback;
            state_.save_callback_arg = arg;
            state_.callbacks = {};
            return HleAction::return_to_lr;
        });
    for (const char* symbol : {"ProcUIProcessMessages",
                               "ProcUISubProcessMessages"}) {
        runtime.register_handler(
            "proc_ui", symbol, [](CPUContext& cpu, GuestMemory&) {
                cpu.gpr[3] = 0;  // The modeled application keeps foreground.
                return HleAction::return_to_lr;
            });
    }
    const auto bind_storage = [this, &runtime](const char* name,
                                              auto storage) {
        runtime.register_handler(
            "proc_ui", name, [this, storage](CPUContext& cpu, GuestMemory&) {
                const uint32_t base = cpu.gpr[3];
                const uint32_t size = cpu.gpr[4];
                if (base != 0 && size != 0) {
                    memory_.validate_range(base, size, cpu.pc,
                                           MemoryAccess::write);
                }
                state_.*storage = {base, size};
                return HleAction::return_to_lr;
            });
    };
    bind_storage("ProcUISetMEM1Storage", &ProcUiState::mem1_storage);
    bind_storage("ProcUISetBucketStorage", &ProcUiState::bucket_storage);
    runtime.register_handler(
        "proc_ui", "ProcUIDrawDoneRelease",
        [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    runtime.register_handler(
        "proc_ui", "ProcUIShutdown",
        [this](CPUContext&, GuestMemory&) {
            state_.running = false;
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "proc_ui", "ProcUIRegisterCallback",
        [this](CPUContext& cpu, GuestMemory&) {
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
                                 return r.priority > priority;
                             });
            slot.insert(position, {callback, param, priority});
            return HleAction::return_to_lr;
        });
}
} // namespace nwii::runtime
