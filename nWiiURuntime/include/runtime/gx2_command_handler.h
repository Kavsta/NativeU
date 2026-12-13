#pragma once

#include "runtime/executor.h"
#include "runtime/gx2_lean.h"

#include <cstdint>
#include <utility>

namespace nwii::runtime {

// Select once at registration. The recorder only borrows the register file
// during this call. Any deferred payload must be copied by the recorder.
template<class Graphics>
HleHandler display_command_handler(Graphics& graphics, uint32_t command,
                                   HleHandler handler) {
    if (gx2lean::on(gx2lean::kRecord)) {
        return [&graphics, command, handler = std::move(handler)](
                   CPUContext& cpu, GuestMemory& memory) {
            if (graphics.record_display_list_command(command, cpu))
                return HleAction::return_to_lr;
            return handler(cpu, memory);
        };
    }
    return [&graphics, command, handler = std::move(handler)](
               CPUContext& cpu, GuestMemory& memory) {
        const CPUContext recorded = cpu;
        if (graphics.record_display_list_command(command, recorded))
            return HleAction::return_to_lr;
        return handler(cpu, memory);
    };
}

} // namespace nwii::runtime
