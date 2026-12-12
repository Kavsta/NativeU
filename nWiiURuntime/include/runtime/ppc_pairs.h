#pragma once

#include "runtime/ppc_semantics.h"
#if defined(__aarch64__) && !defined(__ARM_BIG_ENDIAN)
#include <arm_neon.h>
#endif

namespace nwii::runtime::ppc::paired {

// The general CPU can reprogram GQR0. Profiles with fixed registers use float.
template<class Context>
inline bool float_load(const Context& c) {
    if constexpr (requires { c.gqr[0]; }) return ((c.gqr[0] >> 16) & 7u) == 0;
    return true;
}

// Only for non-updating psq_l with W=0 and I=0. Keep the fast read inline
// so the compiler can feed both lanes straight into paired arithmetic.
#if defined(__aarch64__) && (defined(__clang__) || defined(__GNUC__))
__attribute__((always_inline))
#endif
inline void load_pair(CPUContext& c, GuestMemory& mem, uint32_t d, uint32_t base,
                      int32_t displacement) {
#if defined(__aarch64__) && !defined(__ARM_BIG_ENDIAN)
    if (mem.mode() == GmemMode::fast && float_load(c)) {
        const auto address = effective_address(c, base, displacement);
        try {
            // read64 returns a big-endian value. Swap the two 32-bit lanes
            // back into ascending guest-address order before widening.
            const auto pair = mem.read64(address, c.pc);
            const auto words = vrev64_u32(vreinterpret_u32_u64(vcreate_u64(pair)));
            const auto lanes = vcvt_f64_f32(vreinterpret_f32_u32(words));
            vst1q_u64(c.fpr[d].data(), vreinterpretq_u64_f64(lanes));
            c.pc += 4;
            return;
        } catch (const GuestFault&) {
            // Adjacent mappings can allow two words but reject a wide read.
            // Retry before publishing any state to preserve precise faults.
        }
    }
#endif
    ppc::psq_l(c, mem, d, base, false, 0, displacement);
}

} // namespace nwii::runtime::ppc::paired
