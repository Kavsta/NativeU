#pragma once
#define NWII_FAULT_ACCESS_INCLUDED 1

// nxfault (2026-12-23, fable-nxcg T7): unchecked guest memory accesses for
// pinned-form blocks, with a resumable data abort as the slow path.
//
// Shards generated with `nwiiu-recompile --pinned-args --fault-access` include
// this header and run their pinned-form bodies over pin::fault::GuestMemoryView
// instead of pin::GuestMemoryView. A load or store is then ONE host access on
// the pinned arena base (no attribute byte, no bit test, no in-page test):
//
//     asm goto("1: ldr w0, [base, addr, uxtw]" + an extable entry : ... : slow)
//     return bswap(w0);
//   slow:
//     return fault_read32(addr, pc);      // checked accessor, may throw GuestFault
//
// Every such instruction gets an entry {instruction, slow label} in the
// section nwii_extab (ELF: two pc-relative words; Mach-O: two absolute
// pointers), the Linux kernel's __ex_table scheme. When the access hits a page
// of the window that has no backing (an uncommitted granule, a guest-unmapped
// range outside every committed granule, the slack past 4 GiB), the CPU raises
// a data abort; the platform handler (Horizon: our __libnx_exception_entry
// wrapper, platform/switch/src/nx_fault_entry.S; Mac/Linux: a SIGSEGV/SIGBUS
// handler, src/fault_access.cpp) looks the faulting pc up in the sorted table
// and resumes at the slow label. Nothing else changes: the faulting
// instruction did not complete, the kernel restores every register, so the
// label sees exactly the state the asm's own branch would have produced. The
// slow path is ordinary compiled code (C++ exceptions, pinned registers, the
// block's GuestFault arm all as before).
//
// What the page test used to do and how the runtime keeps it true without it
// (runtime/fault_table.h, memory.cpp "nxfault"):
//   * untouched pages read as zero through the checked path: in fault mode
//     every page of a committed granule is marked touched at commit, so a
//     direct write is always seen by checked readers;
//   * guest permissions (read-only text, partial pages) are not enforced for
//     unchecked accesses inside committed memory (the Cemu fastmem model);
//     accesses outside committed memory still raise the interpreter's
//     GuestFault through the slow path;
//   * page watches (memory_watch.h, NWIIU_SO_GUEST_SYNC / SO_AUDIT) cannot be
//     seen by unchecked accesses: the runtime refuses to install them.
//
// Fallback-form blocks, the plain flavour and every runtime accessor keep the
// checked paths. Hosts other than AArch64 ELF / Mach-O get the checked view
// (same text compiles, no fault sites).

#include "runtime/pinned_args.h"

#include <cstdint>

#if defined(__aarch64__) && (defined(__ELF__) || defined(__APPLE__)) && !defined(NWII_FAULT_FORCE_CHECKED)
#define NWII_FAULT_UNCHECKED 1
#else
#define NWII_FAULT_UNCHECKED 0
#endif

#if NWII_FAULT_UNCHECKED
// One extable entry for the instruction at local label 1 and the C label `slow`.
#if defined(__APPLE__)
#define NWII_FAULT_SITE                                                       \
    "\n\t.pushsection __DATA,__nwii_extab\n\t.p2align 3\n\t.quad 1b\n"        \
    "\t.quad %l[slow]\n\t.popsection"
#else
#define NWII_FAULT_SITE                                                       \
    "\n\t.pushsection nwii_extab,\"aw\"\n\t.balign 4\n\t.long 1b - .\n"       \
    "\t.long %l[slow] - .\n\t.popsection"
#endif
// GCC prints wzr / xzr for a zero store with "rZ"; clang takes plain "r".
#if defined(__clang__)
#define NWII_FAULT_RZ "r"
#else
#define NWII_FAULT_RZ "rZ"
#endif
#endif

namespace nwii::runtime::pin::fault {

// The slow paths (fault_access.cpp): count, back the page if the guest mapped
// it (so the next access is direct), then the real checked accessor.
[[gnu::cold]] uint8_t fault_read8(uint32_t address, uint32_t pc);
[[gnu::cold]] uint16_t fault_read16(uint32_t address, uint32_t pc);
[[gnu::cold]] uint32_t fault_read32(uint32_t address, uint32_t pc);
[[gnu::cold]] uint64_t fault_read64(uint32_t address, uint32_t pc);
[[gnu::cold]] void fault_write8(uint32_t address, uint8_t value, uint32_t pc);
[[gnu::cold]] void fault_write16(uint32_t address, uint16_t value, uint32_t pc);
[[gnu::cold]] void fault_write32(uint32_t address, uint32_t value, uint32_t pc);
[[gnu::cold]] void fault_write64(uint32_t address, uint64_t value, uint32_t pc);

// The guest memory of a pinned-form fault block. Same interface as
// pin::GuestMemoryView; `attr` is carried for the tail calls only.
class GuestMemoryView {
public:
    uint8_t* attr;
    uint8_t* base;

    NWII_PIN_ALWAYS_INLINE GuestMemoryView(uint8_t* attr_, uint8_t* base_)
        : attr(attr_), base(base_) {}

#if NWII_FAULT_UNCHECKED
    template <class T>
    using U = ::nwii::runtime::GuestMemory::unaligned_t<T>;

    NWII_PIN_ALWAYS_INLINE uint8_t read8(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldrb %w0, %1" NWII_FAULT_SITE
                 : "=r"(value)
                 : "m"(*reinterpret_cast<const uint8_t*>(base + address))
                 :
                 : slow);
        return static_cast<uint8_t>(value);
    slow:
        return fault_read8(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint16_t read16(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldrh %w0, %1" NWII_FAULT_SITE
                 : "=r"(value)
                 : "m"(*reinterpret_cast<const U<uint16_t>*>(base + address))
                 :
                 : slow);
        return NWII_BSWAP16(static_cast<uint16_t>(value));
    slow:
        return fault_read16(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint32_t read32(uint32_t address, uint32_t pc) const {
        uint32_t value;
        asm goto("1:\tldr %w0, %1" NWII_FAULT_SITE
                 : "=r"(value)
                 : "m"(*reinterpret_cast<const U<uint32_t>*>(base + address))
                 :
                 : slow);
        return NWII_BSWAP32(value);
    slow:
        return fault_read32(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read64(uint32_t address, uint32_t pc) const {
        uint64_t value;
        asm goto("1:\tldr %x0, %1" NWII_FAULT_SITE
                 : "=r"(value)
                 : "m"(*reinterpret_cast<const U<uint64_t>*>(base + address))
                 :
                 : slow);
        return NWII_BSWAP64(value);
    slow:
        return fault_read64(address, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write8(uint32_t address, uint8_t value, uint32_t pc) {
        asm goto("1:\tstrb %w1, %0" NWII_FAULT_SITE
                 : "=m"(*reinterpret_cast<uint8_t*>(base + address))
                 : NWII_FAULT_RZ(static_cast<uint32_t>(value))
                 :
                 : slow);
        return;
    slow:
        fault_write8(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write16(uint32_t address, uint16_t value, uint32_t pc) {
        asm goto("1:\tstrh %w1, %0" NWII_FAULT_SITE
                 : "=m"(*reinterpret_cast<U<uint16_t>*>(base + address))
                 : NWII_FAULT_RZ(static_cast<uint32_t>(NWII_BSWAP16(value)))
                 :
                 : slow);
        return;
    slow:
        fault_write16(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write32(uint32_t address, uint32_t value, uint32_t pc) {
        asm goto("1:\tstr %w1, %0" NWII_FAULT_SITE
                 : "=m"(*reinterpret_cast<U<uint32_t>*>(base + address))
                 : NWII_FAULT_RZ(NWII_BSWAP32(value))
                 :
                 : slow);
        return;
    slow:
        fault_write32(address, value, pc);
    }
    NWII_PIN_ALWAYS_INLINE void write64(uint32_t address, uint64_t value, uint32_t pc) {
        asm goto("1:\tstr %x1, %0" NWII_FAULT_SITE
                 : "=m"(*reinterpret_cast<U<uint64_t>*>(base + address))
                 : NWII_FAULT_RZ(NWII_BSWAP64(value))
                 :
                 : slow);
        return;
    slow:
        fault_write64(address, value, pc);
    }
    // nxmainrt --multiword-pairs (pin::store2 / load2): one 8-byte access; when it faults (e.g. the second word on
    // an unbacked page) the two checked 4-byte accesses in order, as the per-register form does.
    NWII_PIN_ALWAYS_INLINE void write32x2(uint32_t address, uint32_t hi, uint32_t lo, uint32_t pc) {
        asm goto("1:\tstr %x1, %0" NWII_FAULT_SITE
                 : "=m"(*reinterpret_cast<U<uint64_t>*>(base + address))
                 : NWII_FAULT_RZ(NWII_BSWAP64((uint64_t{hi} << 32) | lo))
                 :
                 : slow);
        return;
    slow:
        fault_write32(address, hi, pc);
        fault_write32(address + 4u, lo, pc);
    }
    NWII_PIN_ALWAYS_INLINE uint64_t read32x2(uint32_t address, uint32_t pc) const {
        uint64_t value;
        asm goto("1:\tldr %x0, %1" NWII_FAULT_SITE
                 : "=r"(value)
                 : "m"(*reinterpret_cast<const U<uint64_t>*>(base + address))
                 :
                 : slow);
        return NWII_BSWAP64(value);
    slow:
        const uint64_t hi = fault_read32(address, pc);
        return (hi << 32) | fault_read32(address + 4u, pc);
    }
#else
    // Checked: the pinned view's tests (non-AArch64 hosts, NWII_FAULT_FORCE_CHECKED).
    NWII_PIN_ALWAYS_INLINE uint8_t read8(uint32_t a, uint32_t pc) const { return view().read8(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint16_t read16(uint32_t a, uint32_t pc) const { return view().read16(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint32_t read32(uint32_t a, uint32_t pc) const { return view().read32(a, pc); }
    NWII_PIN_ALWAYS_INLINE uint64_t read64(uint32_t a, uint32_t pc) const { return view().read64(a, pc); }
    NWII_PIN_ALWAYS_INLINE void write8(uint32_t a, uint8_t v, uint32_t pc) { view().write8(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write16(uint32_t a, uint16_t v, uint32_t pc) { view().write16(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write32(uint32_t a, uint32_t v, uint32_t pc) { view().write32(a, v, pc); }
    NWII_PIN_ALWAYS_INLINE void write64(uint32_t a, uint64_t v, uint32_t pc) { view().write64(a, v, pc); }
#endif
    // nxpsq0 GQR0 fast arm (ppc_semantics_inl.h psq_*_gqr0): always taken here. Its read64/write64 are the
    // unchecked accesses above, so a span that is not backed faults into the checked read64/write64 (same pc,
    // address, width 8 as the generic helper); permissions inside committed memory follow the Cemu model above.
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

// The helpers of ppc_semantics_inl.h over (pinned context view, fault memory
// view): the third copy, next to nwii::runtime::ppc and pin::ppc. The
// generator retargets pinned-form bodies at this namespace.
namespace ppc {
using CPUContext = ::nwii::runtime::pin::CPUContextView;
using GuestMemory = ::nwii::runtime::pin::fault::GuestMemoryView;
using namespace ::nwii::runtime;
#define NWII_PPC_INL_REINCLUDE 1
#pragma push_macro("inline")
#define inline inline __attribute__((always_inline))
#include "runtime/ppc_semantics_inl.h"
#pragma pop_macro("inline")
#undef NWII_PPC_INL_REINCLUDE
} // namespace ppc
} // namespace nwii::runtime::pin::fault
