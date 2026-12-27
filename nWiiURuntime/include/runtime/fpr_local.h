#pragma once
#define NWII_FPR_LOCAL_INCLUDED 1

// nxfpr (2026-12-24, fablefn rev 2 item 3 / nxleaf "FPR lever"): block-local
// FPRs for `nwiiu-recompile --fpr-local` (needs --leaf-blocks).
//
// A leaf-form block reads every FPR operand from the context and writes every
// result back to it (cpu.fpr[r][lane], doubles in memory). The compiler
// cannot forward a store to a later load across the views, so a single-
// precision chain pays fcvt + str + ldr + fcvt per link: on the 80 hottest
// Yoshi shards fcvt alone was 0.45 of 4.98 A64 per guest instruction.
//
// Here the FPRs of a block are locals of the context view:
//   - the first read of a lane loads it from the context (lazy);
//   - a write only sets the local and marks the lane dirty;
//   - every way out of the block writes the dirty lanes back first:
//       tail calls        NWII_PIN_PASS -> pass_real()
//       return            flush_exit()
//       host exception    flush_fault() (catch arms)
//       leaf bail         flush_gprs() (leaf_access.h bail, before the `b`)
//       psq helper arm    flush() / drop() around the real helper (hosts
//                         without unchecked accesses; leaf AArch64 bails)
// The valid / dirty masks are members of the view, a local object that never
// escapes: with constant register numbers (the generated code's literals)
// every test folds and the masks cost nothing at run time. The values are
// then ordinary doubles in host registers, so the compiler also drops the
// conversions that are exact: (float)((double)a op (double)b) -> a op b for
// + - * / (double has more than 2p+2 bits; NaNs propagate the same way), and
// (float)(double)f -> f. The latter keeps a signalling NaN signalling on an
// lfs -> stfs copy where the interpreter's two conversions quiet it (Espresso
// does not quiet there either). The leaf form already does the same within a
// block (GCC forwards the context store there too); it is the one accepted
// difference (fpr_local_test counts it). Quieting it again (an opaque fmul by
// 1.0 per float store) cost more than the whole lever saved on copy-heavy
// blocks. Everything else is the interpreter's expression: fma forms stay
// double + round, FPSCR is not modelled (fctiw reads only RN, unchanged).
// Shards are compiled with -ffp-contract=off (nxfpc, cmake/NwiiuGenerated.cmake):
// GCC's GNU default would fuse a guest fmul feeding only a guest fadd into one
// fmadd once both are locals.
//
// Within a block this is exactly the context's state at every point where
// anything else could look at it, because nothing but the block itself reads
// the FPRs while it runs (the --pinned-args contract; leaf blocks make no
// calls on their hot path).

#include "runtime/leaf_access.h"
#include "runtime/pinned_args.h"


#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace nwii::runtime::pin {
// The FPR file of a block: lane values + valid / dirty bit per register.
struct FprLocal {
    std::array<std::array<uint64_t, 2>, 32>& real;
    // Held as doubles (bit casts only, no conversion): the compiler then keeps
    // them in FP registers and writes them back with FP stores.
    mutable double value[32][2];
    mutable uint32_t valid[2];
    uint32_t dirty[2];

    NWII_PIN_ALWAYS_INLINE explicit FprLocal(std::array<std::array<uint64_t, 2>, 32>& r)
        : real(r), valid{0, 0}, dirty{0, 0} {}
    FprLocal(const FprLocal&) = delete;
    FprLocal& operator=(const FprLocal&) = delete;

    NWII_PIN_ALWAYS_INLINE uint64_t get(uint32_t reg, uint32_t lane) const {
        const uint32_t bit = uint32_t{1} << reg;
        if (!(valid[lane] & bit)) {
            value[reg][lane] = std::bit_cast<double>(real[reg][lane]);
            valid[lane] |= bit;
        }
        return std::bit_cast<uint64_t>(value[reg][lane]);
    }
    NWII_PIN_ALWAYS_INLINE void set(uint32_t reg, uint32_t lane, uint64_t bits) {
        const uint32_t bit = uint32_t{1} << reg;
        value[reg][lane] = std::bit_cast<double>(bits);
        valid[lane] |= bit;
        dirty[lane] |= bit;
    }
    // Dirty lanes back into the context (they stay valid; the context now
    // holds the same values). Written out per register so every test is a
    // constant after inlining.
    NWII_PIN_ALWAYS_INLINE void flush() const { flush_all(std::make_index_sequence<32>{}); }
    // After code outside the block changed the context's FPRs: forget.
    NWII_PIN_ALWAYS_INLINE void drop() {
        valid[0] = valid[1] = 0;
        dirty[0] = dirty[1] = 0;
    }

private:
    template <size_t... R>
    NWII_PIN_ALWAYS_INLINE void flush_all(std::index_sequence<R...>) const {
        (flush_one<R>(), ...);
    }
    template <size_t R>
    NWII_PIN_ALWAYS_INLINE void flush_one() const {
        constexpr uint32_t bit = uint32_t{1} << R;
        if (dirty[0] & bit) real[R][0] = std::bit_cast<uint64_t>(value[R][0]);
        if (dirty[1] & bit) real[R][1] = std::bit_cast<uint64_t>(value[R][1]);
    }
};

// The pinned context view with block-local FPRs. `fpr` hides the base's
// reference member, so the helpers built over this type (namespace leaff
// below) see the locals; every exit of the base is re-declared to flush them.
struct CPUContextViewF : CPUContextView {
    FprLocal fpr;

    NWII_PIN_ALWAYS_INLINE CPUContextViewF(runtime::CPUContext& r, int64_t b, uint32_t g0, uint32_t g1,
                                           uint32_t g2, uint32_t g3, uint32_t g4)
        : CPUContextView(r, b, g0, g1, g2, g3, g4), fpr(r.fpr) {}
    CPUContextViewF(const CPUContextViewF&) = delete;
    CPUContextViewF& operator=(const CPUContextViewF&) = delete;

    // The leaf bail (leaf_access.h) and every flush below.
    NWII_PIN_ALWAYS_INLINE void flush_gprs() const {
        fpr.flush();
        CPUContextView::flush_gprs();
    }
    NWII_PIN_ALWAYS_INLINE runtime::CPUContext& pass_real() const {
        fpr.flush();
        return real;
    }
    NWII_PIN_ALWAYS_INLINE void flush_fault() const {
        flush_gprs();
        flush_count(real, budget);
    }
    NWII_PIN_ALWAYS_INLINE void flush_exit(uint32_t instructions) const {
        fpr.flush();
        CPUContextView::flush_exit(instructions);
    }
};

// Helpers over (CPUContextViewF, leaf memory view over it): the generator
// retargets --fpr-local leaf bodies at nwii::runtime::pin::leaff::ppc::.
namespace leaff {
using GuestMemoryView = leaf::BasicGuestMemoryView<CPUContextViewF>;
namespace ppc {
using CPUContext = ::nwii::runtime::pin::CPUContextViewF;
using GuestMemory = ::nwii::runtime::pin::leaff::GuestMemoryView;
using namespace ::nwii::runtime;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_FPR_LOCAL 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_FPR_LOCAL
#undef NWII_PPC_INL_REINCLUDE
} // namespace ppc
} // namespace leaff
} // namespace nwii::runtime::pin
