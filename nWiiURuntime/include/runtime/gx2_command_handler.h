#pragma once

#include "runtime/executor.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_list_data.h"

#include <cstdint>
#include <utility>

namespace nwii::runtime {

// fableF2 REC: in the record tier (gx2_gate.h, enter() took no lock because this core records) the wrapper marks
// itself reached; if the list is not active after all, the big gate + GX2 lock are taken before the immediate
// handler runs (rec_fallback, expected 0).
inline void record_tier_fallback() {
    if (gx2gate::t_rec != 0) gx2gate::escalate_rec_to_big();
}

// nxpmlist NWIIU_NX_LIST_DATA=profile: the record path with 1-in-64 sampled timing (copy = the non-lean wrapper's
// CPUContext copy, timed with it). Same calls in the same order as the untimed path.
template<class Graphics>
bool listdata_record_timed(Graphics& graphics, uint32_t command, const CPUContext& cpu, bool copy = false) {
    const bool sample = listdata::sample_now();
    const uint64_t t0 = sample ? listdata::now_ticks() : 0;
    bool ok;
    if (copy) {
        const CPUContext recorded = cpu;
        ok = graphics.record_display_list_command(command, recorded);
    } else {
        ok = graphics.record_display_list_command(command, cpu);
    }
    if (ok && sample) {
        auto& st = listdata::stats();
        st.rec_ns.fetch_add(listdata::ns_since(t0), std::memory_order_relaxed);
        st.rec_sampled.fetch_add(1, std::memory_order_relaxed);
    }
    return ok;
}

// Select once at registration. The recorder only borrows the register file
// during this call. Any deferred payload must be copied by the recorder.
template<class Graphics>
HleHandler display_command_handler(Graphics& graphics, uint32_t command,
                                   HleHandler handler) {
    // nxstage: the staging recorder reads the registers in place too (no context copy)
    if (gx2lean::on(gx2lean::kRecord) || graphics.stage_active()) {
        return [&graphics, command, handler = std::move(handler)](
                   CPUContext& cpu, GuestMemory& memory) {
            if (gx2gate::t_rec == 1) gx2gate::t_rec = 2;
            if (listdata::mode() != listdata::kOff) [[unlikely]] {
                if (listdata_record_timed(graphics, command, cpu)) return HleAction::return_to_lr;
            } else if (graphics.record_display_list_command(command, cpu))
                return HleAction::return_to_lr;
            record_tier_fallback();
            return handler(cpu, memory);
        };
    }
    return [&graphics, command, handler = std::move(handler)](
               CPUContext& cpu, GuestMemory& memory) {
        if (gx2gate::t_rec == 1) gx2gate::t_rec = 2;
        if (listdata::mode() != listdata::kOff) [[unlikely]] {
            // nxpmlist profile: the sampled time includes the register-file copy below
            if (listdata_record_timed(graphics, command, cpu, true)) return HleAction::return_to_lr;
        } else {
            const CPUContext recorded = cpu;
            if (graphics.record_display_list_command(command, recorded))
                return HleAction::return_to_lr;
        }
        record_tier_fallback();
        return handler(cpu, memory);
    };
}

} // namespace nwii::runtime
