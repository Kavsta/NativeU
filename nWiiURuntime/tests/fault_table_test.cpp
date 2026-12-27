// nxfault (2026-12-23): fault-site table + unchecked access view + fault-mode coherence, synthetic data only.
//
// 1. Table core (fault_table.h): normalise ELF-style relative and Mach-O-style absolute entries, sort, look up;
//    out-of-range targets and conflicting duplicates are refused; lookup agrees with a std::map on random tables.
// 2. Host fault path: this file uses runtime/fault_access.h's unchecked view directly, so the test binary itself
//    carries fault sites. The arena plays Horizon (memory_commit.h hooks: `created` protects the guest part,
//    `commit` opens 64 KiB granules); an access on an uncommitted page raises SIGBUS/SIGSEGV, the handler resumes at
//    the slow label, and the result must equal the checked accessor's (value, or GuestFault with pc/address).
// 3. Coherence: a direct write lands in a granule that checked readers see (every page of a committed granule is
//    touched); a slow read of a mapped, never-written page backs it so the next access is direct; watches refused.
#include "runtime/fault_access.h"
#include "runtime/fault_table.h"
#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "runtime/memory_watch.h"
#include "test_support.h"

#include <sys/mman.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <vector>

namespace nwii::runtime::fault {
extern std::atomic<bool> g_fault_mode;  // memory.cpp; reset per scenario so each one activates from cold
}

namespace {
using nwii::runtime::GuestFault;
using nwii::runtime::GuestMemory;
using nwii::runtime::GmemMode;
namespace fault = nwii::runtime::fault;

// ---------------------------------------------------------------- 1. table core
void test_table_core() {
    // A fake "text" of 4 KiB and a table of relative entries pointing into it.
    static uint8_t text[4096];
    const auto base = reinterpret_cast<intptr_t>(text);
    std::vector<fault::FaultSite> rel(64);
    std::map<intptr_t, intptr_t> want;
    std::mt19937 rng(7);
    for (size_t i = 0; i < rel.size(); ++i) {
        intptr_t insn, fix;
        do {
            insn = base + 4 * static_cast<intptr_t>(rng() % 1024);
        } while (want.count(insn));
        fix = base + 4 * static_cast<intptr_t>(rng() % 1024);
        want[insn] = fix;
        rel[i].insn = static_cast<int32_t>(insn - reinterpret_cast<intptr_t>(&rel[i].insn));
        rel[i].fixup = static_cast<int32_t>(fix - reinterpret_cast<intptr_t>(&rel[i].fixup));
    }
    const auto anchor = reinterpret_cast<uintptr_t>(rel.data());
    test::require(fault::normalize_rel32(rel.data(), rel.size(), anchor), "relative entries normalise");
    for (size_t i = 1; i < rel.size(); ++i) test::require(rel[i - 1].insn < rel[i].insn, "sorted by instruction");
    for (const auto& [insn, fix] : want) {
        test::require(fault::lookup(rel.data(), rel.size(), anchor, static_cast<uintptr_t>(insn)) ==
                          static_cast<uintptr_t>(fix),
                      "lookup finds every site");
    }
    for (intptr_t pc = base - 8; pc < base + 4096 + 8; pc += 2) {
        if (want.count(pc)) continue;
        test::require(fault::lookup(rel.data(), rel.size(), anchor, static_cast<uintptr_t>(pc)) == 0,
                      "lookup misses every other pc");
    }
    test::require(fault::lookup(rel.data(), 0, anchor, static_cast<uintptr_t>(want.begin()->first)) == 0,
                  "empty table misses");
    test::require(fault::lookup(nullptr, 5, anchor, 0) == 0, "null table misses");
    test::require(fault::lookup(rel.data(), rel.size(), anchor, anchor + (uintptr_t{1} << 40)) == 0,
                  "pc out of int32 range of the anchor misses");

    // Mach-O form: absolute pairs, normalised over the first half of the same memory.
    std::vector<uint64_t> abs;
    for (const auto& [insn, fix] : want) {
        abs.push_back(static_cast<uint64_t>(insn));
        abs.push_back(static_cast<uint64_t>(fix));
    }
    std::shuffle(reinterpret_cast<std::pair<uint64_t, uint64_t>*>(abs.data()),
                 reinterpret_cast<std::pair<uint64_t, uint64_t>*>(abs.data()) + want.size(), rng);
    const auto abs_anchor = reinterpret_cast<uintptr_t>(abs.data());
    test::require(fault::normalize_abs64(abs.data(), want.size(), abs_anchor), "absolute entries normalise");
    const auto* sites = reinterpret_cast<const fault::FaultSite*>(abs.data());
    for (const auto& [insn, fix] : want) {
        test::require(fault::lookup(sites, want.size(), abs_anchor, static_cast<uintptr_t>(insn)) ==
                          static_cast<uintptr_t>(fix),
                      "absolute: lookup finds every site");
    }

    // Duplicates: the same instruction twice with the same label is fine (a duplicated asm), with another is not.
    fault::FaultSite dup[3] = {{40, 100}, {8, 12}, {40, 100}};
    test::require(fault::sort_sites(dup, 3) && dup[0].insn == 8, "identical duplicate accepted");
    fault::FaultSite bad[2] = {{40, 100}, {40, 104}};
    test::require(!fault::sort_sites(bad, 2), "conflicting duplicate refused");
    // Out of range: a target more than 2 GiB from the anchor.
    uint64_t far_abs[2] = {abs_anchor + (uint64_t{3} << 30), abs_anchor};
    test::require(!fault::normalize_abs64(far_abs, 1, abs_anchor), "target out of int32 range refused");

    // Random tables vs std::map.
    for (int round = 0; round < 20; ++round) {
        const size_t n = 1 + rng() % 3000;
        std::vector<fault::FaultSite> t(n);
        std::map<int32_t, int32_t> m;
        for (auto& s : t) {
            int32_t insn;
            do insn = static_cast<int32_t>(rng() % 200000) - 100000; while (m.count(insn));
            s = {insn, static_cast<int32_t>(rng() % 1000)};
            m[insn] = s.fixup;
        }
        test::require(fault::sort_sites(t.data(), n), "random table sorts");
        for (int probe = 0; probe < 2000; ++probe) {
            const int32_t pc = static_cast<int32_t>(rng() % 200010) - 100005;
            const uintptr_t got = fault::lookup(t.data(), n, 1u << 20, (uintptr_t{1} << 20) + pc);
            const auto it = m.find(pc);
            test::require(got == (it == m.end() ? 0 : (uintptr_t{1} << 20) + it->second), "random lookup = map");
        }
    }
}

// ---------------------------------------------------------------- Horizon-like arena
constexpr uint64_t kGranule = 0x10000;
uint8_t* g_arena = nullptr;  // arena base (attribute table)
std::set<uint64_t> g_committed;
void on_created(void* base, uint64_t bytes) {
    g_arena = static_cast<uint8_t*>(base);
    g_committed.clear();
    test::require(::mprotect(g_arena + nwii::runtime::kArenaAttrBytes, bytes - nwii::runtime::kArenaAttrBytes,
                             PROT_NONE) == 0,
                  "protect the guest part");
}
bool on_commit(void* address, uint64_t bytes) {
    const auto off = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_arena);
    for (uint64_t g = off / kGranule; g <= (off + bytes - 1) / kGranule; ++g) {
        if (g_committed.insert(g).second)
            test::require(::mprotect(g_arena + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit");
    }
    return true;
}
bool committed_guest(uint32_t guest) {
    return g_committed.count((nwii::runtime::kArenaAttrBytes + guest) / kGranule) != 0;
}

constexpr uint32_t kData = 0x10000000;    // 1 MiB read/write
constexpr uint32_t kRom = 0x20000000;     // 64 KiB read-only
constexpr uint32_t kHole = 0x0F000000;    // never mapped

uint64_t hits() { return __atomic_load_n(&fault::nwii_fault_state.hits, __ATOMIC_RELAXED); }

template <class Fn>
bool faults(Fn&& fn, uint32_t* pc = nullptr, uint32_t* address = nullptr) {
    try {
        fn();
    } catch (const GuestFault& f) {
        if (pc) *pc = f.pc;
        if (address) *address = f.address;
        return true;
    }
    return false;
}

void test_fault_path(nwii::runtime::ArenaCommitPolicy policy) {
    using P = nwii::runtime::ArenaCommitPolicy;
    // nxfaultheap: policy hybrid with kData + 0x70000.. host-only: that half behaves as policy touch (fresh /
    // fresh2 below), the rest as policy map. lazy = the upper half is backed on first use.
    const bool hybrid = policy == P::hybrid;
    const bool lazy = policy == P::touch || hybrid;
    nwii::runtime::clear_host_only_ranges();
    // Each scenario starts before activation (as a boot does): the pre-activation writes below then take the
    // non-fault paths and activate() has to mark their granules.
    fault::g_fault_mode.store(false, std::memory_order_relaxed);
    if (hybrid) test::require(nwii::runtime::declare_host_only_range(kData + 0x70000, 0x90000), "declare host-only");
    nwii::runtime::ArenaCommitHooks hooks;
    hooks.commit = on_commit;
    hooks.created = on_created;
    hooks.policy = policy;
    hooks.granule = kGranule;
    nwii::runtime::set_arena_commit_hooks(hooks);
    {
        GuestMemory memory(GmemMode::fast);
        memory.map(kData, 0x100000, {true, true, false});
        memory.map(kRom, 0x10000, {true, false, false});
        // Fill some data through the checked path (touches + commits) before activation, as a loader would.
        for (uint32_t i = 0; i < 0x2000; i += 4) memory.write32(kData + i, 0xA5000000u + i, 0);
        // nxfaultheap: one checked write into the lazy half before activation (its granule is backed by touch):
        // activation must mark that whole granule, so a direct access to another page of it does not abort.
        memory.write32(kData + 0xE0000, 0x5EEDu, 0);
        test::require(!hybrid || !committed_guest(kData + 0x90000), "hybrid: host-only granule not backed at map()");
        test::require(!hybrid || committed_guest(kData + 0x40000), "hybrid: the rest of the mapping backed at map()");
        // The pinned entry would do this; here the view is used directly.
        nwii::runtime::pin::g_memory.store(&memory, std::memory_order_relaxed);
        fault::activate(memory);
        test::require(fault::fault_mode(), "fault mode on after activation");
        test::require(fault::image_sites() > 0 && fault::nwii_fault_state.count == fault::image_sites(),
                      "this test binary carries fault sites and the table holds them all");
        uint8_t* const attr = memory.pinned_attr();
        nwii::runtime::pin::fault::GuestMemoryView view(attr, attr + GuestMemory::kPinnedAttrBytes);

        // Direct: committed data, no abort.
        uint64_t h = hits();
        test::require(view.read32(kData + 8, 1) == 0xA5000008u, "direct read32");
        test::require(view.read16(kData + 10, 1) == 0x0008u, "direct read16");
        test::require(view.read8(kData + 11, 1) == 0x08u, "direct read8");
        test::require(view.read64(kData + 8, 1) == ((uint64_t{0xA5000008u} << 32) | 0xA500000Cu), "direct read64");
        view.write32(kData + 0x100, 0x11223344u, 1);
        view.write16(kData + 0x104, 0x5566u, 1);
        view.write8(kData + 0x106, 0x77u, 1);
        view.write64(kData + 0x108, 0x8899AABBCCDDEEFFull, 1);
        view.write32(kData + 0x110, 0, 1);  // a zero store (wzr form on GCC)
        test::require(memory.read32(kData + 0x100, 0) == 0x11223344u && memory.read16(kData + 0x104, 0) == 0x5566u &&
                          memory.read8(kData + 0x106, 0) == 0x77u &&
                          memory.read64(kData + 0x108, 0) == 0x8899AABBCCDDEEFFull &&
                          memory.read32(kData + 0x110, 0) == 0,
                      "direct stores seen by the checked accessors");
        test::require(hits() == h, "no abort on committed memory");
        h = hits();
        test::require(view.read32(kData + 0xE0000, 1) == 0x5EEDu, "pre-activation write seen direct");
        view.write32(kData + 0xE3000, 0x77u, 1);  // another page of the same 64 KiB granule
        test::require(memory.read32(kData + 0xE3000, 0) == 0x77u, "its granule neighbour seen by the checked reader");
        test::require(hits() == h, "activation marked the touched granule whole: no abort");
        if (hybrid) {
            test::require(view.read32(kData + 0x40000, 1) == 0, "hybrid: committed part reads zero direct");
            view.write32(kData + 0x6fffc, 0xABCDu, 1);  // last word below the host-only range
            test::require(hits() == h, "hybrid: no abort in the committed part");
        }

        // A page of kData nobody wrote, in a granule nobody committed: the first access aborts, the slow path backs
        // it (policy touch), the second is direct. Policy map committed the whole mapping: no abort at all.
        const uint32_t fresh = kData + 0x80000;
        test::require(!lazy || !committed_guest(fresh), "fresh page not committed yet (touch / hybrid host-only)");
        h = hits();
        test::require(view.read32(fresh + 4, 2) == 0, "fresh page reads zero");
        test::require(hits() - h == (lazy ? 1u : 0u), "one abort on a fresh page (touch / hybrid host-only), none (map)");
        test::require(committed_guest(fresh), "slow read backed the fresh granule");
        h = hits();
        test::require(view.read32(fresh + 8, 2) == 0, "fresh page again");
        view.write32(fresh + 0x1000 + 12, 0xCAFEF00Du, 2);  // next page of the same granule: direct too
        test::require(hits() == h, "the rest of the granule is direct");
        test::require(memory.read32(fresh + 0x1000 + 12, 0) == 0xCAFEF00Du,
                      "checked reader sees a direct write to a page nobody touched before (granule marked)");

        // A store to another fresh granule: abort, slow write (touches + commits), value visible.
        const uint32_t fresh2 = kData + 0xC0000 + 0x20;
        h = hits();
        view.write64(fresh2, 0x0102030405060708ull, 3);
        test::require(memory.read64(fresh2, 0) == 0x0102030405060708ull, "slow store landed");
        test::require(view.read64(fresh2, 3) == 0x0102030405060708ull, "and reads back direct");
        test::require(hits() - h == (lazy ? 1u : 0u), "one abort for the fresh store");

        // A straddling store from a committed page into an uncommitted granule: retried whole by the slow path.
        const uint32_t edge = kData + 0x30000 - 2;  // granule boundary at kData + 0x30000 (arena-aligned 64 KiB)
        view.write32(kData + 0x20000, 1, 4);         // commit the granule below the edge
        view.write32(edge, 0xDEADBEEFu, 4);
        test::require(memory.read32(edge, 0) == 0xDEADBEEFu, "straddling store equals the checked store");
        test::require(view.read32(edge, 4) == 0xDEADBEEFu, "straddling load");

        // Never mapped: abort, slow path, GuestFault with the caller's pc and the address.
        uint32_t fpc = 0, fad = 0;
        h = hits();
        test::require(faults([&] { (void)view.read32(kHole + 0x10, 0x02001234); }, &fpc, &fad) &&
                          fpc == 0x02001234 && fad == kHole + 0x10,
                      "unmapped read: GuestFault, pc + address");
        test::require(faults([&] { view.write16(kHole + 0x20, 1, 0x02005678); }, &fpc, &fad) &&
                          fpc == 0x02005678 && fad == kHole + 0x20,
                      "unmapped write: GuestFault");
        test::require(hits() - h == 2, "two aborts redirected");
        test::require(!committed_guest(kHole), "an unmapped access commits nothing");

        // Read-only page: inside committed memory unchecked stores are not permission-checked (the fastmem model,
        // fault_access.h); the read backs the granule, after which a store lands without a fault.
        test::require(view.read32(kRom, 9) == 0, "rom page reads (zero)");
        view.write32(kRom + 4, 0x01020304u, 9);
        test::require(memory.read32(kRom + 4, 0) == 0x01020304u, "unchecked store to committed read-only memory lands");
        test::require(faults([&] { memory.write32(kRom + 8, 1, 0); }), "the checked accessor still refuses it");

        // Watches cannot work with unchecked accesses: refused.
        test::require(!nwii::runtime::watch_guest_pages(memory, kData, 0x1000), "watch refused in fault mode");

        const auto s = fault::stats();
        test::require(s.sites == fault::nwii_fault_state.count && s.hits >= 3 && s.misses == 0, "stats");
        if (hybrid) {
            // A straddling store from the committed part into an uncommitted host-only granule (boundary kData +
            // 0x70000 is granule aligned on the arena): one abort, retried whole by the slow path.
            const uint32_t cross = kData + 0x70000 - 2;
            test::require(!committed_guest(kData + 0x70000), "host-only granule at the edge still unbacked");
            h = hits();
            view.write32(cross, 0x0BADF00Du, 5);
            test::require(memory.read32(cross, 0) == 0x0BADF00Du && hits() - h == 1, "hybrid edge store");
        }
        fault::active_memory().store(nullptr, std::memory_order_relaxed);
    }
    nwii::runtime::set_arena_commit_hooks({});
    nwii::runtime::clear_host_only_ranges();
}
}  // namespace

int main() {
    test_table_core();
    test_fault_path(nwii::runtime::ArenaCommitPolicy::touch);
    test_fault_path(nwii::runtime::ArenaCommitPolicy::map);
    test_fault_path(nwii::runtime::ArenaCommitPolicy::hybrid);
    std::puts("fault_table_test ok");
    return 0;
}
