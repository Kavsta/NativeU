// pmwin (2026-12-23): validation-only HLE calls back nothing under commit policy touch (memory_commit.h ArenaCheckOnly),
// synthetic data only.
//
// Color Splash on the Switch codemem window: MEMCreateExpHeapEx over its ~1 GiB MEM2 arena validated the whole range
// for write, and validate backed every byte (+1054 MiB in one guest run; std::bad_alloc in the 2304 MiB heap later).
// The paged store backs nothing there. As in memory_commit_test the arena is PROT_NONE and the hook opens 64 KiB
// granules, so any arena pointer into a range that was skipped but then dereferenced crashes the test.
#include "runtime/cafe_abi.h"
#include "runtime/cafe_coreinit.h"
#include "runtime/execution_image.h"
#include "runtime/machine.h"
#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "test_support.h"

#include <sys/mman.h>

#include <array>
#include <cstdint>
#include <set>
#include <vector>

namespace {
using nwii::runtime::ArenaCheckOnly;
using nwii::runtime::ArenaCommitHooks;
using nwii::runtime::ArenaCommitPolicy;
using nwii::runtime::CafeCoreinit;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestFault;
using nwii::runtime::GuestMemory;
using nwii::runtime::Machine;
using nwii::runtime::MemoryAccess;
namespace abi = nwii::runtime::abi;

constexpr uint64_t kGranule = 0x10000;
uint8_t* g_guest = nullptr;
std::set<uint64_t> g_committed;

void on_created(void* base, uint64_t bytes) {
    g_guest = static_cast<uint8_t*>(base) + nwii::runtime::kArenaAttrBytes;
    g_committed.clear();
    test::require(::mprotect(g_guest, bytes - nwii::runtime::kArenaAttrBytes, PROT_NONE) == 0, "protect arena");
}

bool on_commit(void* address, uint64_t bytes) {
    const auto at = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_guest);
    for (uint64_t g = at / kGranule; g <= (at + bytes - 1) / kGranule; ++g)
        if (g_committed.insert(g).second)
            test::require(::mprotect(g_guest + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit");
    return true;
}

void install(bool check_only) {
    ArenaCommitHooks hooks;
    hooks.commit = on_commit;
    hooks.created = on_created;
    hooks.policy = ArenaCommitPolicy::touch;
    hooks.check_only_scopes = check_only;
    nwii::runtime::set_arena_commit_hooks(hooks);
    nwii::runtime::reset_arena_commit_stats();
}

void uninstall() { nwii::runtime::set_arena_commit_hooks({}); }

uint64_t committed_bytes() { return g_committed.size() * kGranule; }

constexpr uint32_t kPc = 0x02000000;
constexpr uint32_t kImportBase = 0xC0002000;
constexpr uint32_t kArena = 0x60000000;       // a 256 MiB "MEM2"-like arena (clear of the Machine maps)
constexpr uint32_t kArenaSize = 0x10000000;

ExecutionImage make_image(bool map_arena = true) {
    ExecutionImage image;
    image.memory = GuestMemory(GmemMode::fast);
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    constexpr std::array<uint8_t, 4> nop{0x60, 0, 0, 0};
    image.memory.map(kPc, nop.size(), {true, false, true}, nop);
    if (map_arena) image.memory.map(kArena, kArenaSize, {true, true, false});
    return image;
}

nwii::runtime::ExecutionStop invoke(Machine& machine, uint32_t address, std::array<uint32_t, 8> arguments = {}) {
    auto& cpu = machine.main_context();
    cpu.running = true;
    cpu.pc = address;
    cpu.lr = kPc;
    for (size_t i = 0; i < arguments.size(); ++i) cpu.gpr[i + 3] = arguments[i];
    return machine.run(1, 1);
}

// The scope itself: no backing inside, bounds/permission faults unchanged, old behaviour with the word off.
void test_scope_on_raw_memory() {
    install(true);
    GuestMemory m(GmemMode::fast);
    m.map(kArena, 0x01000000, {true, true, false});
    m.map(0x30000000, 0x100000, {true, false, false});
    {
        const ArenaCheckOnly check_only;
        m.validate_range(kArena, 0x01000000, 0, MemoryAccess::write);
        m.validate(kArena + 0x10, 0x00800000, 0, MemoryAccess::read);
        bool fault = false;
        try { m.validate_range(kArena + 0x00FFF000, 0x2000, 0, MemoryAccess::write); } catch (const GuestFault&) { fault = true; }
        test::require(fault, "check-only still faults past the mapping");
        fault = false;
        try { m.validate_range(0x30000000, 0x1000, 0, MemoryAccess::write); } catch (const GuestFault&) { fault = true; }
        test::require(fault, "check-only still faults on a read-only mapping");
        {
            const ArenaCheckOnly nested;
        }
        m.validate_range(kArena, 0x1000, 0, MemoryAccess::write);
        test::require(g_committed.empty(), "nested scope end keeps the outer scope");
    }
    test::require(g_committed.empty(), "check-only validates back nothing");
    auto s = nwii::runtime::arena_commit_stats();
    test::require(s.check_only_skips == 3 && s.check_only_skipped_bytes == 0x01000000 + 0x00800000 + 0x1000,
                  "skips are counted with their bytes");
    test::require(s.validate_commits == 0 && s.validate_bytes == 0, "no validate commit inside the scope");
    // Untouched bytes still read zero, and a write backs its own granule.
    test::require(m.read32(kArena + 0x123450, 0) == 0, "untouched reads zero");
    m.write32(kArena + 0x200000, 0xCAFEF00Du, 0);
    test::require(g_committed.size() == 1 && m.read32(kArena + 0x200000, 0) == 0xCAFEF00Du, "write backs one granule");
    // Outside the scope validate backs the range (callers dereference it next).
    m.validate_range(kArena + 0x400000, 0x30000, 0, MemoryAccess::read);
    s = nwii::runtime::arena_commit_stats();
    test::require(s.validate_commits == 1 && s.validate_bytes == 0x30000 && s.largest_validate == 0x30000,
                  "validate outside the scope backs and is counted");
    test::require(s.touch_commits == 1, "one touch commit (the write)");
    std::vector<uint8_t> got(0x30000);
    m.read_bytes(kArena + 0x400000, got, 0);  // arena pointer: would crash if not backed
    uninstall();

    install(false);  // NWIIU_NX_WINDOW_CHECK_ONLY=0: the nxmem behaviour
    GuestMemory old(GmemMode::fast);
    old.map(kArena, 0x01000000, {true, true, false});
    {
        const ArenaCheckOnly check_only;
        old.validate_range(kArena, 0x01000000, 0, MemoryAccess::write);
    }
    test::require(committed_bytes() == 0x01000000, "word off: the scope backs the whole range again");
    uninstall();
}

// Heap creation over a big arena backs only the header pages it writes (all heap kinds), and the heaps still work.
void test_heap_creation_backs_headers_only() {
    install(true);
    {
        auto image = make_image();
        CafeCoreinit os(image);
        const uint64_t base = committed_bytes();  // CafeCoreinit start-up
        const uint32_t exp = os.create_expanded_heap(kArena, 0x0C000000, 0, kPc);

        test::require(exp != 0, "expanded heap over 192 MiB");
        test::require(committed_bytes() - base <= 2 * kGranule, "expanded heap: header granule(s) only");
        const uint32_t frame = os.create_frame_heap(kArena + 0x0C000000, 0x02000000, 0, kPc);
        test::require(frame != 0 && committed_bytes() - base <= 4 * kGranule, "frame heap: header granule(s) only");
        const uint64_t before_alloc = committed_bytes();
        const uint32_t block = os.allocate_expanded(exp, 0x04000000, 0x40, kPc);  // 64 MiB block
        test::require(block != 0, "64 MiB allocation");
        test::require(committed_bytes() - before_alloc <= 2 * kGranule, "allocation backs its block header only");
        image.memory.write32(block + 0x03FFFFF0, 0x12345678u, kPc);
        test::require(image.memory.read32(block + 0x03FFFFF0, kPc) == 0x12345678u, "allocated memory works");
        test::require(image.memory.read32(block + 0x01000000, kPc) == 0, "never-written heap bytes read zero");
        os.free_expanded(exp, block, kPc);
        test::require(committed_bytes() - base < (uint64_t{1} << 20), "whole session under 1 MiB of backing");
    }
    uninstall();

    install(false);  // word off: the 192 MiB validate backs it all (the Color Splash failure mode)
    {
        auto image = make_image();
        CafeCoreinit os(image);
        test::require(os.create_expanded_heap(kArena, 0x0C000000, 0, kPc) != 0, "expanded heap (word off)");
        test::require(committed_bytes() >= 0x0C000000, "word off: heap creation backs the whole arena");
        test::require(nwii::runtime::arena_commit_stats().largest_validate >= 0x0C000000, "largest validate counted");
    }
    uninstall();
}

// HLE bindings: MEMCreateExpHeapEx / MEMCreateFrmHeapEx / MEMCreateUserHeapHandle / DCFlushRange / DCInvalidateRange.
void test_hle_bindings() {
    install(true);
    {
        auto image = make_image(false);  // the Machine maps its own MEM2 (0x10520000+); use 256 MiB of it
        constexpr uint32_t a = 0x20000000;
        constexpr std::array<const char*, 5> symbols{"MEMCreateExpHeapEx", "MEMCreateFrmHeapEx",
                                                     "MEMCreateUserHeapHandle", "DCFlushRange", "DCInvalidateRange"};
        for (size_t i = 0; i < symbols.size(); ++i)
            image.imports.emplace(kImportBase + static_cast<uint32_t>(i) * 4,
                                  nwii::runtime::ImportTarget{"coreinit", symbols[i]});
        Machine machine(image);
        const uint64_t base = committed_bytes();  // machine start-up (stacks, OS structs)
        test::require(base < (uint64_t{64} << 20), "machine start-up backs < 64 MiB (MEM2 heap created check-only)");
        invoke(machine, kImportBase, {a, 0x08000000, 0});
        test::require(machine.main_context().gpr[3] != 0, "MEMCreateExpHeapEx");
        invoke(machine, kImportBase + 4, {a + 0x08000000, 0x04000000, 0});
        test::require(machine.main_context().gpr[3] != 0, "MEMCreateFrmHeapEx");
        invoke(machine, kImportBase + 8, {a + 0x0C000000, 0x02000000});
        test::require(machine.main_context().gpr[3] != 0, "MEMCreateUserHeapHandle");
        invoke(machine, kImportBase + 12, {a + 0x0E000000, 0x01000000});
        invoke(machine, kImportBase + 16, {a + 0x0E000000, 0x01000000});
        test::require(committed_bytes() - base <= 8 * kGranule, "HLE heap creation + cache hints: headers only");
        test::require(nwii::runtime::arena_commit_stats().check_only_skipped_bytes >= 0x0F000000,
                      "the skipped ranges are accounted");
    }
    uninstall();
}
}  // namespace

int main() {
    test_scope_on_raw_memory();
    test_heap_creation_backs_headers_only();
    test_hle_bindings();
    return 0;
}
