// nxcnt: exact counts from synthetic sequences (runtime/nx_count.h and the counters wired into the runtime).
#include "runtime/fault_table.h"
#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "runtime/nx_count.h"
#include "runtime/rec_arena.h"
#include "test_support.h"

#include <sys/mman.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace cnt = nwii::runtime::cnt;
using nwii::runtime::ArenaCommitHooks;
using nwii::runtime::ArenaCommitPolicy;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestMemory;
using nwii::runtime::MemoryAccess;

namespace {
uint64_t since(const cnt::Snapshot& s, cnt::Id id) { return cnt::snapshot().v[id] - s.v[id]; }

void expect(const cnt::Snapshot& s, cnt::Id id, uint64_t want) {
    const uint64_t got = since(s, id);
    if (got != want)
        std::fprintf(stderr, "counter %s: got %llu want %llu\n", cnt::name(id), static_cast<unsigned long long>(got),
                     static_cast<unsigned long long>(want));
    test::require(got == want, cnt::name(id));
}

// Threads count into their own blocks; the sum is exact, including threads beyond the pool.
void test_threads() {
    const auto s = cnt::snapshot();
    for (int round = 0; round < 3; ++round) {
        std::vector<std::thread> t;
        for (int i = 0; i < 40; ++i)
            t.emplace_back([] {
                for (int k = 0; k < 1000; ++k) cnt::add(cnt::k_cv_wait);
            });
        for (auto& x : t) x.join();
    }
    expect(s, cnt::k_cv_wait, 120000);
}

void test_line_and_copy_classes() {
    const auto s = cnt::snapshot();
    cnt::Snapshot last = s;
    cnt::note_copy(cnt::Copy::memcpy_, 64, true);
    cnt::note_copy(cnt::Copy::memmove_, 65, false);
    cnt::note_copy(cnt::Copy::blockmove, 1025, true);
    cnt::note_copy(cnt::Copy::dczero, 65537, true);
    expect(s, cnt::k_memcpy_n, 1);
    expect(s, cnt::k_memcpy_b, 64);
    expect(s, cnt::k_memmove_n, 1);
    expect(s, cnt::k_blockmove_b, 1025);
    expect(s, cnt::k_dczero_n, 1);
    expect(s, cnt::k_dczero_b, 65537);
    expect(s, cnt::k_cp_le64, 1);
    expect(s, cnt::k_cp_le1k, 1);
    expect(s, cnt::k_cp_le64k, 1);
    expect(s, cnt::k_cp_gt64k, 1);
    expect(s, cnt::k_cp_gated_n, 3);
    expect(s, cnt::k_cp_gated_b, 64 + 1025 + 65537);
    const std::string line = cnt::take_line(last, 2);
    test::require(line.find("memcpy_b=32.0 ") != std::string::npos, "per frame value");
    test::require(line.find("cp_gated_n=1.5 ") != std::string::npos, "per frame fraction");
    test::require(line.find("replay_cmds=0.0") != std::string::npos, "zero counters are printed");
    test::require(cnt::take_line(last, 1).find("memcpy_b=0.0 ") != std::string::npos, "window advances");
    test::require(cnt::heap_id("coreinit", "MEMAllocFromExpHeapEx") == cnt::k_galloc, "alloc");
    test::require(cnt::heap_id("coreinit", "MEMFreeToDefaultHeap") == cnt::k_gfree, "free");
    test::require(cnt::heap_id("coreinit", "OSBlockMove") == cnt::kCount, "not a heap call");
    test::require(cnt::heap_id("gx2", "MEMAllocFromX") == cnt::kCount, "module");
}

void test_guest_cas() {
    GuestMemory m;
    m.map(0x10000000, 0x1000, {true, true, false});
    const auto s = cnt::snapshot();
    test::require(m.compare_exchange32(0x10000010, 0, 7, 0), "swap");
    test::require(!m.compare_exchange32(0x10000010, 0, 9, 0), "stale");
    test::require(!m.compare_exchange32(0x10000010, 1, 9, 0), "stale");
    expect(s, cnt::k_cas32, 3);
    expect(s, cnt::k_cas32_fail, 2);
}

void test_arena_refill() {
    namespace ra = nwii::runtime::recarena;
    static ra::Arena a;
    a.init(4 * ra::kChunk);
    const auto s = cnt::snapshot();
    for (int i = 0; i < 9; ++i) test::require(a.alloc(ra::kBigLimit) != nullptr, "alloc");  // 4 per chunk
    expect(s, cnt::k_arena_refill, 3);
}

constexpr uint64_t kGranule = 0x10000;
constexpr uint32_t kScratch = 0x50000000;
uint8_t* g_guest = nullptr;

void on_created(void* base, uint64_t bytes) {
    g_guest = static_cast<uint8_t*>(base) + nwii::runtime::kArenaAttrBytes;
    test::require(::mprotect(g_guest, bytes - nwii::runtime::kArenaAttrBytes, PROT_NONE) == 0, "protect arena");
}
bool on_commit(void* address, uint64_t bytes) {
    const auto at = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_guest);
    for (uint64_t g = at / kGranule; g <= (at + bytes - 1) / kGranule; ++g)
        test::require(::mprotect(g_guest + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit granule");
    return true;
}

// Policy hybrid: every checked access to a host-only range asks the hook (cot_true + commit_guest + bytes).
void test_commit_counts() {
    ArenaCommitHooks hooks{};
    hooks.created = &on_created;
    hooks.commit = &on_commit;
    hooks.policy = ArenaCommitPolicy::hybrid;
    hooks.granule = kGranule;
    nwii::runtime::set_arena_commit_hooks(hooks);
    test::require(nwii::runtime::declare_host_only_range(kScratch, 0x200000), "declare");
    GuestMemory m(GmemMode::fast);
    m.map(kScratch, 0x200000, {true, true, false});
    const auto s = cnt::snapshot();
    for (int i = 0; i < 10; ++i) m.validate_range(kScratch + 4000, 200, 0, MemoryAccess::read);
    expect(s, cnt::k_vrange_slow, 10);
    expect(s, cnt::k_cot_true, 10);
    expect(s, cnt::k_commit_guest, 10);
    expect(s, cnt::k_commit_b, 2000);
    expect(s, cnt::k_mark_pages, 0);  // not fault mode
    const auto t = cnt::snapshot();
    m.mark_pages_written(kScratch + 0x20000, 3 * 4096);
    test::require(since(t, cnt::k_attr_atomic) >= 3, "attribute atomics");
    // Fault mode: one marking pass over a fresh granule walks its 16 pages.
    test::require(m.visit_bytes(0, 0, 0, nwii::runtime::fault::FaultActivate{}), "fault mode on");
    const auto f = cnt::snapshot();
    m.validate_range(kScratch + 4 * kGranule, 16, 0, MemoryAccess::write);
    expect(f, cnt::k_mark_pages, kGranule / 4096);
}
}  // namespace

// nxmainrt NWIIU_NX_FAST_TLS: the block pointer in a fast TLS slot (runtime/fast_tls.h; hosts emulate the libnx
// slot with a thread_local array). Sums stay exact; a thread that counted before the switch keeps its block (no
// second block per thread); every thread gets its own block (single writer) until the shared last block.
void test_fast_slot() {
    namespace ft = nwii::runtime::fasttls;
    cnt::add(cnt::k_waitsync);  // this thread has a t_block before the switch
    cnt::Block* const before = cnt::t_block;
    test::require(before != nullptr, "thread_local block before the switch");
    const auto s = cnt::snapshot();
    const unsigned claimed0 = cnt::g_claimed.load();
    test::require(cnt::enable_fast_slot(), "fast slot enabled");
    test::require(cnt::enable_fast_slot(), "enable is idempotent");
    const int slot = cnt::g_fast_slot.load();
    test::require(slot >= 0, "slot index");
    for (int k = 0; k < 1000; ++k) cnt::add(cnt::k_waitsync);
    test::require(ft::get(slot) == before, "the existing block is reused through the slot");
    test::require(cnt::g_claimed.load() == claimed0, "no new block for a thread that had one");
    std::vector<std::thread> t;
    std::vector<cnt::Block*> blocks(8, nullptr);
    for (int i = 0; i < 8; ++i)
        t.emplace_back([i, slot, &blocks] {
            test::require(ft::get(slot) == nullptr, "a new thread's slot starts empty");
            for (int k = 0; k < 5000; ++k) cnt::add(cnt::k_waitsync, 2);
            blocks[static_cast<size_t>(i)] = static_cast<cnt::Block*>(ft::get(slot));
            test::require(blocks[static_cast<size_t>(i)] == cnt::t_block, "slot and thread_local agree");
        });
    for (auto& x : t) x.join();
    expect(s, cnt::k_waitsync, 1000 + 8 * 5000 * 2);
    for (int i = 0; i < 8; ++i)
        for (int j = i + 1; j < 8; ++j)
            test::require(blocks[static_cast<size_t>(i)] != blocks[static_cast<size_t>(j)] ||
                              blocks[static_cast<size_t>(i)] == &cnt::g_blocks[cnt::kBlocks - 1],
                          "one block per thread (or the shared overflow block)");
    // A refused slot (exhausted) leaves the thread_local path: counting still exact.
    cnt::g_fast_slot.store(-1);
    ft::g_emul_fail.store(1);
    test::require(!cnt::enable_fast_slot(), "no slot: refused");
    test::require(cnt::g_fast_slot.load() == -1, "refused leaves -1");
    const auto s2 = cnt::snapshot();
    for (int k = 0; k < 10; ++k) cnt::add(cnt::k_waitsync);
    expect(s2, cnt::k_waitsync, 10);
}

int main() {
    test_threads();
    test_line_and_copy_classes();
    test_guest_cas();
    test_arena_refill();
    test_commit_counts();
    test_fast_slot();
    std::puts("nx_count_test OK");
}
