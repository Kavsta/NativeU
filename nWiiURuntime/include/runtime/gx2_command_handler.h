#pragma once

#include "runtime/executor.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"

#include <cstdint>
#include <utility>

namespace nwii::runtime {

// fableF2 REC: in the record tier (gx2_gate.h, enter() took no lock because this core records) the wrapper marks
// itself reached; if the list is not active after all, the big gate + GX2 lock are taken before the immediate
// handler runs (rec_fallback, expected 0).
inline void record_tier_fallback() {
    if (gx2gate::t_rec != 0) gx2gate::escalate_rec_to_big();
}

// Select once at registration. The recorder only borrows the register file
// during this call. Any deferred payload must be copied by the recorder.
template<class Graphics>
HleHandler display_command_handler(Graphics& graphics, uint32_t command,
                                   HleHandler handler) {
    if (gx2lean::on(gx2lean::kRecord)) {
        return [&graphics, command, handler = std::move(handler)](
                   CPUContext& cpu, GuestMemory& memory) {
            if (gx2gate::t_rec == 1) gx2gate::t_rec = 2;
            if (graphics.record_display_list_command(command, cpu))
                return HleAction::return_to_lr;
            record_tier_fallback();
            return handler(cpu, memory);
        };
    }
    return [&graphics, command, handler = std::move(handler)](
               CPUContext& cpu, GuestMemory& memory) {
        if (gx2gate::t_rec == 1) gx2gate::t_rec = 2;
        const CPUContext recorded = cpu;
        if (graphics.record_display_list_command(command, recorded))
            return HleAction::return_to_lr;
        record_tier_fallback();
        return handler(cpu, memory);
    };
}

} // namespace nwii::runtime
