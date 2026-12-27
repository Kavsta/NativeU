// nxtouchfix: in fault mode a checked access to already-backed host-only memory (policy hybrid) must not commit
// and mark its granule again. Synthetic data only. Counters: runtime/fault_census.h.
#include "runtime/fault_census.h"
#include "runtime/fault_table.h"
#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "test_support.h"

#include <sys/mman.h>

#include <cstdint>
#include <set>
#include <vector>

namespace {
using nwii::runtime::ArenaCommitHooks;
using nwii::runtime::ArenaCommitPolicy;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::MemoryAccess;
namespace fault = nwii::runtime::fault;
namespace census = nwii::runtime::faultcensus;

constexpr uint64_t kGranule = 0x10000;
constexpr uint64_t kPages = kGranule / 4096;
constexpr uint32_t kScratch = 0x50000000;
uint8_t* g_guest = nullptr;
std::set<uint64_t> g_committed;
uint64_t g_calls = 0;

void on_created(void* base, uint64_t bytes) {
    g_guest = static_cast<uint8_t*>(base) + nwii::runtime::kArenaAttrBytes;
    test::require(::mprotect(g_guest, bytes - nwii::runtime::kArenaAttrBytes, PROT_NONE) == 0, "protect arena");
}

bool on_commit(void* address, uint64_t bytes) {
    ++g_calls;
    const auto at = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_guest);
    for (uint64_t g = at / kGranule; g <= (at + bytes - 1) / kGranule; ++g) {
        if (g_committed.insert(g).second)
            test::require(::mprotect(g_guest + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit granule");
    }
    return true;
}

bool touched(const GuestMemory& m, uint32_t address) { return m.miss_class(address, 1, false) != 1; }

bool granule_touched(const GuestMemory& m, uint32_t base) {
    for (uint32_t a = base; a < base + kGranule; a += 4096)
        if (!touched(m, a)) return false;
    return true;
}

// Before activation (not fault mode): the hook is still called on every slow access, and nothing is counted.
void test_without_fault_mode_unchanged(GuestMemory& m) {
    const uint32_t a = kScratch + 0x100000;
    const census::Snapshot s = census::snapshot();
    const uint64_t calls = g_calls;
    for (int i = 0; i < 10; ++i) m.validate_range(a + 4000, 200, 0, MemoryAccess::read);
    test::require(g_calls == calls + 10, "no fault mode: hook per access, as before");
    const census::Snapshot e = census::snapshot();
    test::require(e.mark_passes == s.mark_passes && e.touch_pages == s.touch_pages &&
                      e.validate_slow == s.validate_slow,
                  "no fault mode: counters stay put");
}

void test_repeated_access_marks_once(GuestMemory& m) {
    const uint32_t a = kScratch;
    test::require(!touched(m, a), "fresh granule");
    census::Snapshot s = census::snapshot();
    std::vector<uint8_t> out(300);
    for (int i = 0; i < 1000; ++i) m.read_bytes(a + 4000, out, 0);  // crosses a page
    census::Snapshot e = census::snapshot();
    test::require(e.validate_slow - s.validate_slow == 1000, "every access took the slow validate");
    test::require(e.mark_passes - s.mark_passes == 1, "marking passes == fresh granules");
    test::require(e.touch_pages - s.touch_pages == kPages, "first touch marks the whole granule once");
    test::require(granule_touched(m, a), "whole granule touched");
    // Same through the single-access path (unaligned, page crossing).
    s = e;
    for (int i = 0; i < 100; ++i) (void)m.read32(a + 0x1ffe, 0);
    for (int i = 0; i < 100; ++i) m.validate_range(a + 0x2000, 16, 0, MemoryAccess::write);
    e = census::snapshot();
    test::require(e.mark_passes == s.mark_passes && e.touch_pages == s.touch_pages, "touched pages: no marking");
}

void test_mixed_range_marks_only_the_fresh_granule(GuestMemory& m) {
    const uint32_t a = kScratch;  // marked above
    const uint32_t b = kScratch + kGranule;
    test::require(!touched(m, b), "next granule fresh");
    const census::Snapshot s = census::snapshot();
    std::vector<uint8_t> out(8192, 0xEE);
    m.read_bytes(b - 4096, out, 0);
    census::Snapshot e = census::snapshot();
    test::require(e.mark_passes - s.mark_passes == 1, "one pass for the one fresh granule");
    test::require(e.touch_pages - s.touch_pages == kPages, "only the fresh granule is walked");
    test::require(granule_touched(m, a) && granule_touched(m, b), "both touched");
    test::require(g_committed.count(b / kGranule) == 1 && out.back() == 0, "fresh granule backed");
    // A range with fresh pages at both ends of a touched one: both get marked.
    const uint32_t c = kScratch + 3 * kGranule;
    m.validate_range(c, 16, 0, MemoryAccess::write);
    std::vector<uint8_t> wide(3 * kGranule);
    m.read_bytes(c - kGranule, wide, 0);
    test::require(granule_touched(m, c - kGranule) && granule_touched(m, c + kGranule), "both ends marked");
}

// Negative control: memory nobody accessed stays unbacked and untouched; accesses elsewhere do not mark it.
void test_untouched_stays_untouched(GuestMemory& m) {
    const uint32_t far = kScratch + 0x80000;
    m.validate_range(kScratch + 4000, 200, 0, MemoryAccess::read);
    test::require(!touched(m, far) && g_committed.count(far / kGranule) == 0, "untouched stays untouched");
}
}  // namespace

int main() {
    nwii::runtime::clear_host_only_ranges();
    test::require(nwii::runtime::declare_host_only_range(kScratch, 0x200000), "declare scratch");
    ArenaCommitHooks hooks;
    hooks.commit = on_commit;
    hooks.created = on_created;
    hooks.policy = ArenaCommitPolicy::hybrid;
    hooks.granule = kGranule;
    nwii::runtime::set_arena_commit_hooks(hooks);
    GuestMemory m(GmemMode::fast);
    m.map(kScratch, 0x200000, {true, true, false});
    test_without_fault_mode_unchanged(m);
    test::require(m.visit_bytes(0, 0, 0, fault::FaultActivate{}), "fault mode on");
    test_repeated_access_marks_once(m);
    test_mixed_range_marks_only_the_fresh_granule(m);
    test_untouched_stays_untouched(m);
    census::Snapshot last{};
    test::require(census::take_line(last, 1).find("fault_mark_passes_f=") == 0 && last.mark_passes != 0,
                  "census line");
    return 0;
}
