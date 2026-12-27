// No #pragma once: the pinned part below must still be built when this
// header is seen again after runtime/pinned_args.h (one TU, both flavours).
// nxpc2 (2026-12-23, fable-nxcg T2 "pc only at exits"): pc-free helpers for
// recompiled blocks generated with `nwiiu-recompile --lean-pc2`.
//
// A batched block (--batch-accounting) stores the literal pc of every
// helper-form instruction (`cpu.pc = 0x...; ppc::lhz(cpu, ...)`) because the
// helper reads cpu.pc (memory slow path, fault) and advances it. In front of
// any out-of-line call (every memory miss is one) GCC must materialise that
// store: on the hw21 hot path it is 1.40 A64 per guest instruction.
//
// --lean-pc2 calls the SAME helper bodies of ppc_semantics_inl.h over
// PcView: every context field is a reference into the real context except
// `pc`, which is a local holding the instruction's literal address. So
//   - memory calls and GuestFault throws get the literal (as before),
//   - `cpu.pc += 4` is a dead store to a local,
//   - a branch helper's `cpu.pc = taken ? target : pc + 4` lands in the local,
//     which the block copies to its exit variable; the real cpu.pc is written
//     once, on the paths that leave chained code (block_chain.h tails read the
//     local), by the GuestFault arm (from fault.pc) and by native_bail.
// Contract (the --lean-pc one, extended): nothing inside a chain reads the
// real cpu.pc before writing it. Unconverted forms still store their literal
// first; inline forms never read it; slow paths take the pc as an argument.
//
// The view has no conversion to the real context, so a helper that would hand
// the whole context to other code does not compile against it. The generator
// converts only the forms in its allow-list (nopc_codegen.h); tests compile
// every one of them.
//
// runtime/pinned_args.h (pinned flavour) builds the same set over
// PcView<pin::CPUContextView> in nwii::runtime::pin::ppc::nopc when this
// header is included after it (the generator emits that order).

#ifndef NWII_PPC_NOPC_H
#define NWII_PPC_NOPC_H
#include "runtime/ppc_semantics.h"

#include <cstdint>
#include <utility>

namespace nwii::runtime {
template <class Base>
struct PcView {
    using Gpr = decltype((std::declval<Base&>().gpr));
    using Fpr = decltype((std::declval<Base&>().fpr));
    using Cr = decltype((std::declval<Base&>().cr));
    using Gqr = decltype((std::declval<Base&>().gqr));

    Gpr gpr;
    Fpr fpr;
    Cr cr;
    uint32_t& xer;
    uint32_t& lr;
    uint32_t& ctr;
    uint32_t& fpscr;
    uint32_t& reservation_address;
    uint32_t& reservation_value;
    bool& reservation_valid;
    Gqr gqr;
    uint32_t pc;  // the local: literal on entry, next pc after a branch

    [[gnu::always_inline]] inline PcView(Base& b, uint32_t literal)
        : gpr(b.gpr), fpr(b.fpr), cr(b.cr), xer(b.xer), lr(b.lr), ctr(b.ctr),
          fpscr(b.fpscr), reservation_address(b.reservation_address),
          reservation_value(b.reservation_value),
          reservation_valid(b.reservation_valid), gqr(b.gqr), pc(literal) {}
    PcView(const PcView&) = delete;
    PcView& operator=(const PcView&) = delete;
};
} // namespace nwii::runtime

// The helpers over PcView<CPUContext>. The emitted text is
//   { nwii::runtime::ppc::nopc::Ctx nwii_v{cpu, 0x0200ABCD}; nwii::runtime::ppc::nopc::lhz(nwii_v, memory, ...); }
namespace nwii::runtime::ppc::nopc {
using CPUContext = ::nwii::runtime::PcView<::nwii::runtime::CPUContext>;
using Ctx = CPUContext;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_NOPC_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#undef NWII_PPC_NOPC_REINCLUDE
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
#undef NWII_PPC_NOPC_REINCLUDE
} // namespace nwii::runtime::ppc::nopc
#endif // NWII_PPC_NOPC_H

#if defined(NWII_PIN_PARAMS) && !defined(NWII_PIN_NOPC_DEFINED)
#define NWII_PIN_NOPC_DEFINED 1
// Pinned flavour: pinned_codegen.h retargets nwii::runtime::ppc:: to
// nwii::runtime::pin::ppc::, so the same text names these.
namespace nwii::runtime::pin::ppc::nopc {
using CPUContext = ::nwii::runtime::PcView<::nwii::runtime::pin::CPUContextView>;
using Ctx = CPUContext;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_NOPC_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#undef NWII_PPC_NOPC_REINCLUDE
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
#undef NWII_PPC_NOPC_REINCLUDE
} // namespace nwii::runtime::pin::ppc::nopc
#endif

#if defined(NWII_FAULT_ACCESS_INCLUDED) && !defined(NWII_FAULT_NOPC_DEFINED)
#define NWII_FAULT_NOPC_DEFINED 1
// best7p: --lean-pc2 over --fault-access. pinned_codegen.h retargets the
// fault flavour at nwii::runtime::pin::fault::ppc::, so pc2 text names this
// namespace: pinned context through PcView, the fault memory view.
namespace nwii::runtime::pin::fault::ppc::nopc {
using CPUContext = ::nwii::runtime::PcView<::nwii::runtime::pin::CPUContextView>;
using Ctx = CPUContext;
using GuestMemory = ::nwii::runtime::pin::fault::GuestMemoryView;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_NOPC_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
#undef NWII_PPC_NOPC_REINCLUDE
} // namespace nwii::runtime::pin::fault::ppc::nopc
#endif

#if defined(NWII_LEAF_ACCESS_INCLUDED) && !defined(NWII_LEAF_NOPC_DEFINED)
#define NWII_LEAF_NOPC_DEFINED 1
// nxleafblk: --lean-pc2 over --leaf-blocks. pinned_codegen.h retargets leaf
// bodies at nwii::runtime::pin::leaf::ppc::: pinned context through PcView,
// the leaf memory view.
namespace nwii::runtime::pin::leaf::ppc::nopc {
using CPUContext = ::nwii::runtime::PcView<::nwii::runtime::pin::CPUContextView>;
using Ctx = CPUContext;
using GuestMemory = ::nwii::runtime::pin::leaf::GuestMemoryView;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_NOPC_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
#undef NWII_PPC_NOPC_REINCLUDE
} // namespace nwii::runtime::pin::leaf::ppc::nopc
#endif

#if defined(NWII_FPR_LOCAL_INCLUDED) && !defined(NWII_FPR_NOPC_DEFINED)
#define NWII_FPR_NOPC_DEFINED 1
// nxfpr: --lean-pc2 over --fpr-local leaf bodies (pinned_codegen.h retargets
// them at nwii::runtime::pin::leaff::ppc::): PcView over the FPR-local view.
namespace nwii::runtime::pin::leaff::ppc::nopc {
using CPUContext = ::nwii::runtime::PcView<::nwii::runtime::pin::CPUContextViewF>;
using Ctx = CPUContext;
using GuestMemory = ::nwii::runtime::pin::leaff::GuestMemoryView;
#define NWII_PPC_INL_REINCLUDE 1
#define NWII_PPC_NOPC_REINCLUDE 1
#define NWII_PPC_FPR_LOCAL 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_FPR_LOCAL
#undef NWII_PPC_INL_REINCLUDE
#undef NWII_PPC_NOPC_REINCLUDE
} // namespace nwii::runtime::pin::leaff::ppc::nopc
#endif
