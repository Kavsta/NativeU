#pragma once
#define NWII_LEAF_ACCESS_INCLUDED 1

// nxleafblk (2026-12-24, fableF3 lever 1 "leaf blocks"): the guest memory view
// of `nwiiu-recompile --pinned-args --fault-access --leaf-blocks` bodies.
//
// A --fault-access body (runtime/fault_access.h) does one unchecked host
// access per guest load / store; when it faults, the data abort resumes at the
// access's slow label, which CALLS the checked accessor and merges back into
// the block. That call is what costs on the hot path: every block with an
// access is a non-leaf function (x29/x30 frame), values live across the call
// sit in callee-saved registers or the stack, and the merge reloads context
// after it. Static walk of the 80 hottest level shards (GCC 16.1 -Os,
// nxleafblk section): 5.81 A64 per guest instruction, 0.67 of it frame.
//
// Here the slow label does not return into the block:
//   1. it flushes the pinned GPRs (everything else already lives in the
//      context: the bail asm clobbers "memory", so the compiler stores every
//      pending context write first);
//   2. it BRANCHES (an asm `b`, not a call: no x30 clobber, so no frame) to
//      nwii_leaf_bail(real, pc | access << 32, budget - 2 * done, address);
//   3. nwii_leaf_bail (fault_access.cpp) sets pc / instruction_count to the
//      faulting instruction, marks native_bail, backs the page for a read as
//      the fault slow path does, and longjmps to the armed pinned entry
//      (pin::leaf_call, pinned_args.cpp), which returns to its caller.
// The executor then runs that instruction in the interpreter (checked
// accessors: GuestFault, MMIO-free zero reads, page backing) and the rest of
// the block until the next registered block start, exactly as for
// --bail-miss. The instruction restarts from scratch, so the generator keeps
// the merge form (fault view) for blocks whose restart is not idempotent
// (lmw with rA in the loaded range) and blocks with relocated branches.
//
// The asm accesses take only registers (base, address), no memory operand:
// guest memory never aliases the context, and without the may_alias "m"
// operand the compiler keeps context values in registers across guest
// accesses. Guest accesses keep their order (volatile asm goto).
//
// Every image with leaf blocks carries the section nwii_leafx (one COMDAT
// byte); fault::activate sees it and pin::g_leaf_entry arms the entries.

#include "runtime/fault_access.h"

#include <cstdint>
#if NWII_FAULT_UNCHECKED
#include <arm_neon.h>
#endif

// Mach-O symbols carry a leading underscore.
#if defined(__APPLE__)
#define NWII_LEAF_BAIL_SYM "_nwii_leaf_bail"
#define NWII_LEAF_MARK_SECTION "__DATA,__nwii_leafx"
#else
#define NWII_LEAF_BAIL_SYM "nwii_leaf_bail"
#define NWII_LEAF_MARK_SECTION "nwii_leafx"
#endif
#if defined(__clang__)
#define NWII_LEAF_COLD_LABEL
#else
#define NWII_LEAF_COLD_LABEL __attribute__((cold))
#endif

extern "C" [[noreturn]] void nwii_leaf_bail(::nwii::runtime::CPUContext* real, uint64_t pc_access,
                                            int64_t budget, uint32_t address);

namespace nwii::runtime::pin::leaf {
// Present in every image that has a leaf block (fault_access.cpp leaf_image()). The runtime includes this header
// with NWII_LEAF_NO_MARKER.
#ifndef NWII_LEAF_NO_MARKER
[[gnu::used, gnu::section(NWII_LEAF_MARK_SECTION)]] inline const char nwii_leaf_marker = 1;
#endif

// The access byte nwii_leaf_bail gets: width | 0x80 for a store.
inline constexpr uint32_t kLeafStore = 0x80;

// nxfpr: a template on the context view, so the bail flushes whatever that
// view keeps in locals (CPUContextViewF of runtime/fpr_local.h also writes
// back its FPRs). GuestMemoryView below = the pinned context view, as before.
template <class Ctx>
class BasicGuestMemoryView {
public:
    uint8_t* attr;
    uint8_t* base;
    Ctx& cpu;
    uint32_t start;  // the block's first guest pc: done = (pc - start) / 4

    NWII_PIN_ALWAYS_INLINE BasicGuestMemoryView(uint8_t* attr_, uint8_t* base_, Ctx& cpu_, uint32_t start_)
        : attr(attr_), base(base_), cpu(cpu_), start(start_) {}

#if NWII_FAULT_UNCHECKED
    // Leave the block before the instruction at `pc`. Never returns.
    [[noreturn]] NWII_PIN_ALWAYS_INLINE void bail(uint32_t address, uint32_t pc, uint32_t access) const {
        cpu.flush_gprs();
        register uint64_t x0 asm("x0") = reinterpret_cast<uint64_t>(&cpu.real);
        register uint64_t x1 asm("x1") = static_cast<uint64_t>(pc) | (static_cast<uint64_t>(access) << 32);
        register int64_t x2 asm("x2") = cpu.budget - static_cast<int64_t>((pc - start) >> 2) * 2;
        register uint64_t x3 asm("x3") = address;
        asm volatile("b " NWII_LEAF_BAIL_SYM : : "r"(x0), "r"(x1), "r"(x2), "r"(x3) : "memory");
        __builtin_unreachable();
    }

    // A whole instruction for the interpreter (the psq GQR helper arm): no access, nothing to back.
    [[noreturn]] NWII_PIN_ALWAYS_INLINE void bail_insn(uint32_t pc) const { bail(0, pc, 0); }

    NWII_PIN_ALWAYS_INLINE uint8_t read8(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldrb %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=r"(value) : "r"(base), "r"(address) : : slow);
        return static_cast<uint8_t>(value);
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 1);
    }
    NWII_PIN_ALWAYS_INLINE uint16_t read16(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldrh %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=r"(value) : "r"(base), "r"(address) : : slow);
        return NWII_BSWAP16(static_cast<uint16_t>(value));
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 2);
    }
    NWII_PIN_ALWAYS_INLINE uint32_t read32(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldr %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=r"(value) : "r"(base), "r"(address) : : slow);
        return NWII_BSWAP32(value);
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 4);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read64(uint32_t address, uint32_t pc) const {
        uint64_t value;
        asm goto("1:\tldr %x0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=r"(value) : "r"(base), "r"(address) : : slow);
        return NWII_BSWAP64(value);
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8);
    }
    NWII_PIN_ALWAYS_INLINE void write8(uint32_t address, uint8_t value, uint32_t pc) {
        asm goto("1:\tstrb %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE
                 : : NWII_FAULT_RZ(static_cast<uint32_t>(value)), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 1 | kLeafStore);
    }
    NWII_PIN_ALWAYS_INLINE void write16(uint32_t address, uint16_t value, uint32_t pc) {
        asm goto("1:\tstrh %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE
                 : : NWII_FAULT_RZ(static_cast<uint32_t>(NWII_BSWAP16(value))), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 2 | kLeafStore);
    }
    NWII_PIN_ALWAYS_INLINE void write32(uint32_t address, uint32_t value, uint32_t pc) {
        asm goto("1:\tstr %w0, [%1, %w2, uxtw]" NWII_FAULT_SITE
                 : : NWII_FAULT_RZ(NWII_BSWAP32(value)), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 4 | kLeafStore);
    }
    NWII_PIN_ALWAYS_INLINE void write64(uint32_t address, uint64_t value, uint32_t pc) {
        asm goto("1:\tstr %x0, [%1, %w2, uxtw]" NWII_FAULT_SITE
                 : : NWII_FAULT_RZ(NWII_BSWAP64(value)), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8 | kLeafStore);
    }
    // nxmainrt --multiword-pairs (pin::store2 / load2): one 8-byte access; a fault bails as write64 / read64 do and
    // the interpreter restarts the whole lmw / stmw per register (restart-safe forms only, as for every leaf block).
    NWII_PIN_ALWAYS_INLINE void write32x2(uint32_t address, uint32_t hi, uint32_t lo, uint32_t pc) {
        write64(address, (uint64_t{hi} << 32) | lo, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read32x2(uint32_t address, uint32_t pc) const { return read64(address, pc); }
    // nxbswap (--bswap-elide, runtime/ppc_semantics_inl.h): FP loads / stores straight between guest memory and a
    // SIMD register, byte-swapped there (rev32 / rev64 .8b) instead of ldr w + rev + fmov (and fmov + rev + str).
    // Same width, address, fault site and bail as read32 / read64 / write32 / write64: only the register file the
    // value goes through differs, so faults, bails, unaligned and page-crossing accesses behave identically.
    // Pair forms (psq_l / psq_st): lane0 = the word at `address` (a little-endian 8-byte load puts it in the low
    // half; rev32 swaps each word in place). The methods exist in every TU; only shards generated with
    // --bswap-elide call them (inline namespace bs1 of ppc_semantics_inl.h), so the class is the same everywhere.
    NWII_PIN_ALWAYS_INLINE float read32f(uint32_t address, uint32_t pc) const {
        float32x2_t value;
        asm goto("1:\tldr %s0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=w"(value) : "r"(base), "r"(address) : : slow);
        return vget_lane_f32(vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_f32(value))), 0);
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 4);
    }
    NWII_PIN_ALWAYS_INLINE void read64pair(uint32_t address, uint32_t pc, float& lane0, float& lane1) const {
        float32x2_t value;
        asm goto("1:\tldr %d0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=w"(value) : "r"(base), "r"(address) : : slow);
        value = vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_f32(value)));
        lane0 = vget_lane_f32(value, 0);
        lane1 = vget_lane_f32(value, 1);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8);
    }
    NWII_PIN_ALWAYS_INLINE double read64d(uint32_t address, uint32_t pc) const {
        float64x1_t value;
        asm goto("1:\tldr %d0, [%1, %w2, uxtw]" NWII_FAULT_SITE : "=w"(value) : "r"(base), "r"(address) : : slow);
        return vget_lane_f64(vreinterpret_f64_u8(vrev64_u8(vreinterpret_u8_f64(value))), 0);
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8);
    }
    NWII_PIN_ALWAYS_INLINE void write32f(uint32_t address, float value, uint32_t pc) {
        // The value's own register as the vector's lane 0 (lane 1 is never stored): GCC emits a real dup for
        // vdup_n_f32 here. Clang refuses a float input tied to a vector output (and has no such dup).
#if defined(__clang__)
        const float32x2_t vector = vdup_n_f32(value);
#else
        float32x2_t vector;
        asm("" : "=w"(vector) : "0"(value));
#endif
        const float32x2_t swapped = vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_f32(vector)));
        asm goto("1:\tstr %s0, [%1, %w2, uxtw]" NWII_FAULT_SITE : : "w"(swapped), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 4 | kLeafStore);
    }
    NWII_PIN_ALWAYS_INLINE void write64pair(uint32_t address, float lane0, float lane1, uint32_t pc) {
        const float32x2_t pair = vset_lane_f32(lane1, vdup_n_f32(lane0), 1);
        const float32x2_t swapped = vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_f32(pair)));
        asm goto("1:\tstr %d0, [%1, %w2, uxtw]" NWII_FAULT_SITE : : "w"(swapped), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8 | kLeafStore);
    }
    NWII_PIN_ALWAYS_INLINE void write64d(uint32_t address, double value, uint32_t pc) {
        const float64x1_t swapped = vreinterpret_f64_u8(vrev64_u8(vreinterpret_u8_f64(vdup_n_f64(value))));
        asm goto("1:\tstr %d0, [%1, %w2, uxtw]" NWII_FAULT_SITE : : "w"(swapped), "r"(base), "r"(address) : : slow);
        return;
    slow: NWII_LEAF_COLD_LABEL;
        bail(address, pc, 8 | kLeafStore);
    }
#else
    // Checked: the pinned view's tests (non-AArch64 hosts, NWII_FAULT_FORCE_CHECKED). No bail.
    NWII_PIN_ALWAYS_INLINE uint8_t read8(uint32_t a, uint32_t pc) const { return view().read8(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint16_t read16(uint32_t a, uint32_t pc) const { return view().read16(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint32_t read32(uint32_t a, uint32_t pc) const { return view().read32(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint64_t read64(uint32_t a, uint32_t pc) const { return view().read64(a, pc); }
    NWII_PIN_ALWAYS_INLINE void write8(uint32_t a, uint8_t v, uint32_t pc) { view().write8(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write16(uint32_t a, uint16_t v, uint32_t pc) { view().write16(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write32(uint32_t a, uint32_t v, uint32_t pc) { view().write32(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write64(uint32_t a, uint64_t v, uint32_t pc) { view().write64(a, v, pc); }
#endif
    // nxpsq0 GQR0 fast arm: always taken (the accesses above bail when unbacked), as in the fault view.
    template <class T>
    NWII_PIN_ALWAYS_INLINE bool fast_span_ok(uint32_t, bool) const { return true; }
    // Rare helpers (dcbz, lwarx/stwcx., string moves): the real object, checked.
    void validate(uint32_t address, uint32_t width, uint32_t pc, MemoryAccess access) const {
        memory_object().validate(address, width, pc, access);
    }
    void validate_range(uint32_t address, uint32_t size, uint32_t pc, MemoryAccess access) const {
        memory_object().validate_range(address, size, pc, access);
    }
    bool compare_exchange32(uint32_t address, uint32_t expected, uint32_t desired, uint32_t pc) {
        return memory_object().compare_exchange32(address, expected, desired, pc);
    }

private:
#if !NWII_FAULT_UNCHECKED
    NWII_PIN_ALWAYS_INLINE pin::GuestMemoryView view() const { return pin::GuestMemoryView(attr, base); }
#endif
};
using GuestMemoryView = BasicGuestMemoryView<CPUContextView>;

// The helpers of ppc_semantics_inl.h over (pinned context view, leaf memory
// view): the generator retargets leaf bodies at this namespace.
namespace ppc {
using CPUContext = ::nwii::runtime::pin::CPUContextView;
using GuestMemory = ::nwii::runtime::pin::leaf::GuestMemoryView;
using namespace ::nwii::runtime;
#define NWII_PPC_INL_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
} // namespace ppc
} // namespace nwii::runtime::pin::leaf
