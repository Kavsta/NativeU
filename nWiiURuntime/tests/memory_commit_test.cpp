// nxmem (2026-12-22): arena commit hook (memory_commit.h), synthetic data only.
//
// The test plays Horizon on the host: the `created` hook turns the whole guest part of the arena PROT_NONE and the
// `commit` hook makes 64 KiB granules readable/writable again. Any arena pointer memory.cpp hands out before the
// range is committed therefore crashes the test (SIGSEGV = ctest failure), which is exactly the Horizon failure.
// Every access path that ends in an arena pointer is exercised on pages nobody wrote yet, in both policies, and the
// results are compared with the legacy paged store (bytes and faults).
#include "runtime/memory.h"
#include "runtime/memory_commit.h"
#include "test_support.h"

#include <sys/mman.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {
using nwii::runtime::ArenaCommitHooks;
using nwii::runtime::ArenaCommitPolicy;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestFault;
using nwii::runtime::GuestMemory;
using nwii::runtime::MemoryAccess;

constexpr uint64_t kGranule = 0x10000;  // 64 KiB: a multiple of the host page (16 KiB on Apple, 4 KiB elsewhere)
uint8_t* g_guest = nullptr;              // guest byte 0 of the current arena
std::set<uint64_t> g_committed;          // granule indices
uint64_t g_calls = 0;
bool g_fail = false;                     // the next commit fails (out of memory)

void on_created(void* base, uint64_t bytes) {
    g_guest = static_cast<uint8_t*>(base) + nwii::runtime::kArenaAttrBytes;
    g_committed.clear();
    g_calls = 0;
    test::require(::mprotect(g_guest, bytes - nwii::runtime::kArenaAttrBytes, PROT_NONE) == 0, "protect arena");
}

bool on_commit(void* address, uint64_t bytes) {
    ++g_calls;
    if (g_fail) return false;
    const auto at = static_cast<uint64_t>(static_cast<uint8_t*>(address) - g_guest);
    test::require(bytes != 0 && at + bytes <= (uint64_t{1} << 32), "commit range inside the guest space");
    for (uint64_t g = at / kGranule; g <= (at + bytes - 1) / kGranule; ++g) {
        if (g_committed.insert(g).second) {
            test::require(::mprotect(g_guest + g * kGranule, kGranule, PROT_READ | PROT_WRITE) == 0, "commit granule");
        }
    }
    return true;
}

void install(ArenaCommitPolicy policy) {
    ArenaCommitHooks hooks;
    hooks.commit = on_commit;
    hooks.created = on_created;
    hooks.policy = policy;
    nwii::runtime::set_arena_commit_hooks(hooks);
}

void uninstall() { nwii::runtime::set_arena_commit_hooks({}); }

bool committed(uint32_t address) { return g_committed.count(address / kGranule) != 0; }

template <class Fn>
bool faults(Fn&& fn) {
    try {
        fn();
    } catch (const GuestFault&) {
        return true;
    }
    return false;
}

constexpr uint32_t kData = 0x10000000;   // 4 MiB read/write
constexpr uint32_t kRom = 0x20000000;    // 1 MiB read-only
constexpr uint32_t kHole = 0x30000000;   // never mapped

void map_layout(GuestMemory& m) {
    m.map(kData, 0x400000, {true, true, false});
    std::vector<uint8_t> rom(0x1000);
    for (size_t i = 0; i < rom.size(); ++i) rom[i] = static_cast<uint8_t>(i * 13 + 1);
    m.map(kRom, 0x100000, {true, false, true}, rom);
}

void test_touch_policy_commits_nothing_at_map() {
    install(ArenaCommitPolicy::touch);
    GuestMemory m(GmemMode::fast);
    test::require(m.has_arena(), "host arena");
    m.map(kData, 0x400000, {true, true, false});
    test::require(g_calls == 0 && g_committed.empty(), "touch policy: map() backs nothing");
    // A read of a never-written page is the slow path and returns zero without any arena pointer.
    test::require(m.read32(kData + 0x123450, 0) == 0, "untouched page reads zero");
    test::require(g_committed.empty(), "plain read of an untouched page backs nothing");
    // First write: touch_page backs the granule before the fast bits go up; then the inline path works.
    m.write32(kData + 0x200000, 0xA1B2C3D4u, 0);
    test::require(committed(kData + 0x200000), "write backs its granule");
    test::require(g_committed.size() == 1, "exactly one granule");
    test::require(m.read32(kData + 0x200000, 0) == 0xA1B2C3D4u, "read back (inline path)");
    m.write64(kData + 0x200ffc, 0x1122334455667788ull, 0);  // page-crossing store in the same granule
    test::require(m.read64(kData + 0x200ffc, 0) == 0x1122334455667788ull, "page-crossing read back");
    uninstall();
}

void test_map_policy_commits_whole_mapping() {
    install(ArenaCommitPolicy::map);
    GuestMemory m(GmemMode::fast);
    m.map(kData, 0x400000, {true, true, false});
    test::require(g_calls == 1, "map policy: one commit per map()");
    test::require(g_committed.size() == 0x400000 / kGranule, "map policy: the whole mapping");
    m.write32(kData + 0x3ffffc, 7, 0);
    test::require(m.read32(kData + 0x3ffffc, 0) == 7, "map policy read back");
    test::require(g_calls == 1, "map policy: no commit on touch");
    uninstall();
}

// Every pointer-producing path, each on its own fresh granule.
void test_every_pointer_path_backs_first() {
    install(ArenaCommitPolicy::touch);
    GuestMemory m(GmemMode::fast);
    map_layout(m);
    uint32_t at = kData;
    const auto fresh = [&] { at += 2 * kGranule; test::require(!committed(at), "fresh granule"); return at; };

    // read_bytes over untouched pages: zeros (validate_range_slow backs the range).
    {
        const uint32_t a = fresh();
        std::vector<uint8_t> out(3 * 4096 + 17, 0xEE);
        m.read_bytes(a + 5, out, 0);
        for (uint8_t b : out) test::require(b == 0, "read_bytes of untouched pages = 0");
    }
    // write_bytes (multi page) then read_bytes.
    {
        const uint32_t a = fresh();
        std::vector<uint8_t> in(9000);
        for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<uint8_t>(i * 3);
        m.write_bytes(a + 100, in, 0);
        std::vector<uint8_t> out(in.size());
        m.read_bytes(a + 100, out, 0);
        test::require(out == in, "write_bytes / read_bytes");
    }
    // fill
    {
        const uint32_t a = fresh();
        const std::array<uint8_t, 3> pat{1, 2, 3};
        m.fill(a + 1, 10000, pat, 0);
        test::require(m.read8(a + 1, 0) == 1 && m.read8(a + 3, 0) == 3 && m.read8(a + 4, 0) == 1, "fill pattern");
    }
    // move_bytes from untouched (zeros) and from written source
    {
        const uint32_t src = fresh();
        const uint32_t dst = fresh();
        m.write32(src + 8, 0xDEADBEEFu, 0);
        test::require(m.move_bytes(dst, src, 8192, 0), "move_bytes on the arena");
        test::require(m.read32(dst + 8, 0) == 0xDEADBEEFu && m.read32(dst + 4096, 0) == 0, "move_bytes bytes");
        const uint32_t untouched = fresh();
        const uint32_t dst2 = fresh();
        test::require(m.move_bytes(dst2, untouched, 5000, 0), "move from untouched");
        test::require(m.read32(dst2 + 4092, 0) == 0, "moved zeros");
    }
    // write_bytes_bulk
    {
        const uint32_t a = fresh();
        std::vector<uint8_t> in(6000, 0x5A);
        test::require(m.write_bytes_bulk(a + 3, in, 0), "bulk write on the arena");
        test::require(m.read8(a + 3 + 5999, 0) == 0x5A, "bulk bytes");
    }
    // checked_span read over untouched + write span
    {
        const uint32_t a = fresh();
        const uint8_t* r = m.checked_span(a, 20000, 0, MemoryAccess::read);
        test::require(r != nullptr && r[19999] == 0, "checked_span read of untouched pages");
        uint8_t* w = m.checked_span(a + 20000, 8192, 0, MemoryAccess::write);
        w[8191] = 0x42;
        m.mark_written(a + 20000, 8192);
        test::require(m.read8(a + 20000 + 8191, 0) == 0x42, "checked_span write + mark_written");
    }
    // visit_bytes over untouched pages
    {
        const uint32_t a = fresh();
        uint64_t sum = 0, n = 0;
        test::require(m.visit_bytes(a + 7, 3 * 4096, 0, [&](const uint8_t* p, size_t len) {
            for (size_t i = 0; i < len; ++i) sum += p[i];
            n += len;
        }), "visit_bytes on the arena");
        test::require(sum == 0 && n == 3 * 4096, "visit zeros");
    }
    // fast_read_span / region_span need fast pages (touched = backed)
    {
        const uint32_t a = fresh();
        test::require(m.fast_read_span(a, 64) == nullptr, "fast_read_span refuses an untouched page");
        test::require((m.region_span<true, false>(a, 64)) == nullptr, "region_span refuses an untouched page");
        m.write32(a, 0x01020304u, 0);
        const uint8_t* p = m.fast_read_span(a, 64);
        test::require(p != nullptr && p[0] == 1 && p[3] == 4, "fast_read_span after a write");
    }
    // compare_exchange32 on an untouched page
    {
        const uint32_t a = fresh();
        test::require(m.compare_exchange32(a, 0, 99, 0), "cas on zero");
        test::require(m.read32(a, 0) == 99, "cas stored");
    }
    // mark_written (the HLE bulk path) on an untouched page
    {
        const uint32_t a = fresh();
        m.mark_written(a, 3 * 4096);
        test::require(committed(a), "mark_written backs");
        test::require(m.read32(a + 4096, 0) == 0, "zero after mark");
    }
    // read-only mapping with initial bytes (backed at map() through page(); read inline later)
    test::require(m.read8(kRom + 5, 0) == static_cast<uint8_t>(5 * 13 + 1), "initial bytes of a read-only mapping");
    test::require(m.fetch32(kRom) == 0x010E1B28u && m.read32(kRom, 0) == 0x010E1B28u, "fetch / read of rom");
    uninstall();
}

void test_faults_do_not_commit() {
    install(ArenaCommitPolicy::touch);
    GuestMemory m(GmemMode::fast);
    map_layout(m);
    const size_t before = g_committed.size();
    const uint64_t calls = g_calls;
    test::require(faults([&] { (void)m.read32(kHole, 0x1234); }), "unmapped read faults");
    test::require(faults([&] { m.write32(kHole + 8, 1, 0x1234); }), "unmapped write faults");
    test::require(faults([&] { m.write32(kRom + 0x40000, 1, 0); }), "write to read-only faults");
    std::vector<uint8_t> out(16);
    test::require(faults([&] { m.read_bytes(kHole, out, 0); }), "unmapped read_bytes faults");
    test::require(faults([&] { m.read_bytes(kData + 0x400000 - 8, out, 0); }), "read_bytes past the end faults");
    test::require(faults([&] { (void)m.checked_span(kHole, 64, 0, MemoryAccess::read); }), "unmapped span faults");
    test::require(faults([&] { (void)m.checked_span(kRom, 64, 0, MemoryAccess::write); }), "read-only span write faults");
    test::require(g_committed.size() == before, "faulting accesses back nothing");
    // (a permission-faulting write may not reach the hook; an out-of-range one never does)
    test::require(g_calls == calls, "the hook is not even called for faulting accesses");
    try {
        (void)m.read32(kHole, 0x1234);
    } catch (const GuestFault& f) {
        test::require(f.address == kHole && f.pc == 0x1234 && f.access == MemoryAccess::read, "fault details");
    }
    uninstall();
}

void test_commit_failure_throws_and_leaves_page_untouched() {
    install(ArenaCommitPolicy::touch);
    GuestMemory m(GmemMode::fast);
    map_layout(m);
    g_fail = true;
    bool threw = false;
    try {
        m.write32(kData + 0x300000, 5, 0);
    } catch (const std::runtime_error& e) {
        threw = std::string(e.what()).find("commit failed") != std::string::npos;
    }
    g_fail = false;
    test::require(threw, "a failed commit throws out of memory");
    test::require(m.miss_class(kData + 0x300000, 4, false) == 1, "the page stays untouched (no fast bits)");
    m.write32(kData + 0x300000, 6, 0);  // retry succeeds
    test::require(m.read32(kData + 0x300000, 0) == 6, "retry after the failure");
    uninstall();
}

// Random mixed accesses: the committed arena gives the same bytes and the same faults as the legacy paged store.
void test_fuzz_against_paged_store() {
    for (const ArenaCommitPolicy policy : {ArenaCommitPolicy::touch, ArenaCommitPolicy::map}) {
        install(policy);
        GuestMemory a(GmemMode::fast);
        uninstall();
        GuestMemory b(GmemMode::legacy);
        install(policy);
        test::require(a.has_arena() && !b.has_arena(), "one arena, one paged store");
        map_layout(a);
        map_layout(b);
        std::mt19937 rng(policy == ArenaCommitPolicy::touch ? 7 : 11);
        const std::array<uint32_t, 5> bases{kData, kData + 0x1ff000, kData + 0x3ff000, kRom, kHole};
        for (int i = 0; i < 20000; ++i) {
            const uint32_t addr = bases[rng() % bases.size()] + (rng() % 0x3000);
            const uint32_t op = rng() % 8;
            const uint64_t value = (uint64_t{rng()} << 32) | rng();
            uint64_t ra = 0, rb = 0;
            const auto run = [&](GuestMemory& m, uint64_t& r) {
                return faults([&] {
                    switch (op) {
                    case 0: r = m.read8(addr, 1); break;
                    case 1: r = m.read16(addr, 1); break;
                    case 2: r = m.read32(addr, 1); break;
                    case 3: r = m.read64(addr, 1); break;
                    case 4: m.write8(addr, static_cast<uint8_t>(value), 1); break;
                    case 5: m.write16(addr, static_cast<uint16_t>(value), 1); break;
                    case 6: m.write32(addr, static_cast<uint32_t>(value), 1); break;
                    default: {
                        std::vector<uint8_t> buf(1 + value % 6000);
                        m.read_bytes(addr, buf, 1);
                        for (uint8_t x : buf) r = r * 31 + x;
                    }
                    }
                });
            };
            const bool fa = run(a, ra);
            const bool fb = run(b, rb);
            test::require(fa == fb, "same fault as the paged store");
            test::require(ra == rb, "same value as the paged store");
        }
        uninstall();
    }
}
}  // namespace

int main() {
    test_touch_policy_commits_nothing_at_map();
    test_map_policy_commits_whole_mapping();
    test_every_pointer_path_backs_first();
    test_faults_do_not_commit();
    test_commit_failure_throws_and_leaves_page_untouched();
    test_fuzz_against_paged_store();
    return 0;
}
