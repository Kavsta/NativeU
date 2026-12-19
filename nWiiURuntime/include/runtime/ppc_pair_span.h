#pragma once

#include "runtime/ppc_region.h"
#include "runtime/env_cache.h"
#include <string_view>

namespace nwii::runtime::ppc {

// Only for non-updating W=0 I=0 transfers. Recheck the live GQR on every
// instruction. A failed probe has no side effects, including on a fault.
template<unsigned Op>
inline void pair_span(CPUContext& cpu, GuestMemory& memory, uint32_t reg,
                      uint32_t base, int32_t displacement) {
    static_assert(Op == 56 || Op == 60);
    static const char* const setting = NWII_CACHED_GETENV("NWIIU_PAIR_SPANS");
    static const bool enabled = !setting || std::string_view(setting) == "1";
    if (enabled && cpu.gqr[0] == 0) {
        const auto address = effective_address(cpu, base, displacement);
        if (auto* p = memory.region_span<Op == 56, Op == 60>(address, 8)) {
            region::transfer<Op, false>(cpu, reg, p);
            return;
        }
    }
    if constexpr (Op == 56) {
        psq_l(cpu, memory, reg, base, false, 0, displacement);
    } else {
        psq_st(cpu, memory, reg, base, false, 0, displacement);
    }
}

} // namespace nwii::runtime::ppc
