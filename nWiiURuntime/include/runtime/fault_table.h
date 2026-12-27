#pragma once

// nxfault (2026-12-23): runtime half of runtime/fault_access.h (unchecked
// guest accesses, data abort -> slow label). NOT included by generated shards
// (keeps the shard header closure unchanged); runtime and platform code only.
//
// The fault-site table. The section nwii_extab holds one entry per unchecked
// access instruction emitted by fault_access.h: on ELF two int32 words, each
// the distance from the word itself to its target (instruction, slow label);
// on Mach-O two absolute pointers. activate() rewrites the section in place
// into one normalised form, sorted by instruction:
//   FaultSite{insn, fixup} = int32 offsets from the table start ("anchor")
// so a lookup is a binary search needing no allocation, no lock and only a
// few registers (the Horizon exception entry does it in assembly with x0-x8).
//
// Thread safety: the table is written once, before the first pinned block of
// a fault build runs (activate under a mutex), then only read. The platform
// handlers only read it.

#include "runtime/memory.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace nwii::runtime::fault {
// memory.cpp entry points, as GuestMemory::visit_bytes specialisations (the memory_watch.h pattern: memory.h, which
// is in the generated shards' header closure, stays untouched).
struct FaultActivate {};   // visit_bytes(0, 0, 0, FaultActivate{}): fault-mode coherence; false = no arena
struct FaultTouch {};      // visit_bytes(address, width, 0, FaultTouch{}): back a mapped page of a slow access
struct FaultCommitted {};  // memory.cpp internal: mark the granules of a fresh commit touched
struct FaultMapped {};     // memory.cpp internal: mark the backed pages of a new mapping touched
}  // namespace nwii::runtime::fault

namespace nwii::runtime {
template <>
bool GuestMemory::visit_bytes<fault::FaultActivate>(uint32_t, uint64_t, uint32_t, fault::FaultActivate&&) const;
template <>
bool GuestMemory::visit_bytes<fault::FaultTouch>(uint32_t, uint64_t, uint32_t, fault::FaultTouch&&) const;
template <>
bool GuestMemory::visit_bytes<fault::FaultCommitted>(uint32_t, uint64_t, uint32_t, fault::FaultCommitted&&) const;
template <>
bool GuestMemory::visit_bytes<fault::FaultMapped>(uint32_t, uint64_t, uint32_t, fault::FaultMapped&&) const;
}  // namespace nwii::runtime

namespace nwii::runtime::fault {

struct FaultSite {
    int32_t insn;   // instruction address - anchor
    int32_t fixup;  // slow label address - anchor
};
static_assert(sizeof(FaultSite) == 8, "nx_fault_entry.S reads 8-byte entries");

// What the Horizon entry reads (nx_fault_entry.S: ldp anchor, count; hits at +16).
struct FaultState {
    uintptr_t anchor;   // table start (= &sites[0]); 0 = no table
    uint64_t count;     // number of sites
    uint64_t hits;      // aborts redirected (platform handler increments)
    uint64_t misses;    // aborts at a pc outside the table (handed on)
};
extern "C" FaultState nwii_fault_state;

// ---- table core (pure; unit-tested on synthetic data) ----
// ELF raw entries at `sites` (n of them) -> normalised + sorted. Returns false
// when a target is out of int32 range of the anchor (then nothing is usable).
bool normalize_rel32(FaultSite* sites, size_t n, uintptr_t anchor);
// Mach-O raw entries (two uint64 each, 16 bytes) at `raw` -> n normalised
// FaultSites written over the first half of the same memory, sorted.
bool normalize_abs64(void* raw, size_t n, uintptr_t anchor);
// Sorted by insn, ties impossible (one entry per instruction; a duplicated
// entry for the same instruction must carry the same fixup: checked).
bool sort_sites(FaultSite* sites, size_t n);
// Slow label for a faulting pc, or 0. Async-signal-safe.
uintptr_t lookup(const FaultSite* sites, size_t n, uintptr_t anchor, uintptr_t pc);

// ---- process wiring ----
// Number of fault sites linked into this image (0 = not a fault build).
size_t image_sites();
// Before the first pinned block on `memory` (pin::enter, Executor dispatch):
// builds the table once, installs the host signal handler (Mac/Linux), and
// switches memory.cpp to fault-mode coherence for this memory. No-op without
// sites. Cheap when already done for this memory.
void activate(GuestMemory& memory);
inline std::atomic<GuestMemory*>& active_memory() {
    static std::atomic<GuestMemory*> memory{nullptr};
    return memory;
}
inline void ensure(GuestMemory& memory) {
    if (active_memory().load(std::memory_order_acquire) != &memory) [[unlikely]]
        activate(memory);
}
// Fault mode on (an image with sites was activated): memory.cpp coherence rules.
bool fault_mode();
// Slow-path counters (fault_access.cpp), for the boot/beat lines.
struct FaultStats {
    uint64_t sites{};
    uint64_t hits{};      // aborts redirected to a slow label
    uint64_t misses{};    // aborts outside the table
    uint64_t slow_reads{};
    uint64_t slow_writes{};
    uint64_t touched{};   // slow paths that backed a guest page (next access direct)
    uint64_t bails{};     // nxleafblk: leaf-block accesses handed to the interpreter (nwii_leaf_bail)
    bool leaf{};          // nxleafblk: the image has leaf blocks (entries armed)
};
FaultStats stats();
// Test hook: install / remove the host signal handler explicitly (activate does it).
bool install_host_handler();
}  // namespace nwii::runtime::fault
