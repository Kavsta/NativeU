#pragma once

#include "runtime/cafe_runtime.h"

#include <atomic>
#include <memory>

namespace nwii::runtime {

// The non-Ex API controls reuse of the guest's last TV and GamePad
// frames together. This is process state, never a host permission request.
inline void register_capture_policy(CafeRuntime& runtime) {
    auto allowed = std::make_shared<std::atomic<bool>>(true);
    runtime.register_handler(
        "coreinit", "OSSetScreenCapturePermission",
        [allowed](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = allowed->exchange(cpu.gpr[3] != 0);
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "OSGetScreenCapturePermission",
        [allowed](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = allowed->load();
            return HleAction::return_to_lr;
        });
}

} // namespace nwii::runtime
