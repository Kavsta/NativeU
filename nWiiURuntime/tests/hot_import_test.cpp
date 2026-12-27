// pmstall NWIIU_HOT_IMPORT (hot_imports.h): gate-free fast paths for memcpy / memmove / OSBlockMove and
// uncontended OSFastMutex_Lock / _Unlock.
//
// 1. Word parsing, DlPageMap (page counts, saturation, ranges), YieldPark's O(1) parked count, Registry::has_key.
// 2. Copy differential (paged store = the Switch NRO, and the arena): random destination / source / count (0..1200,
//    overlapping, page crossing, read-only and unmapped pages): the fast path, when it completes, leaves exactly the
//    bytes, r3 and fault of the gated handler on a twin machine; when it declines nothing changed.
// 3. Display lists: a recorded list marks its pages; a copy touching them declines (the gated handler then drops the
//    overwritten list and the page clears); a copy of a whole list marks the destination's pages.
// 4. Fast mutex: lock / recursive lock / unlock sequences give the gated handler's guest words; contended, hand-off,
//    unknown (lazy init) and misaligned mutexes decline untouched.
// 6. pmcs25 one fast path per import: with NWIIU_NX_MEM_UNGATED on, memcpy takes the nx word's ungated path and
//    never the HOT_IMPORT fast handler (bytes identical); with it off the fast handler takes it.
// 5. Programs on three Cafe cores (argv[1] = NWIIU_GUEST_CORES 1/2/3), native blocks on the lean import path:
//    locked non-atomic counter increments + an 8-byte memcpy per iteration + a yield poller (YieldPark) on the same
//    fast mutex; counts exact with the word off and on, and the fast paths taken when on.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_coreinit.h"
#include "runtime/cafe_runtime.h"
#include "runtime/gx2_lean.h"
#include "runtime/hot_imports.h"
#include "runtime/lean_import.h"
#include "runtime/mem_ungated.h"
#include "runtime/machine.h"
#include "runtime/task_wait.h"
#include "runtime/yield_park.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::DlPageMap;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GmemMode;
using nwii::runtime::GuestFault;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace hot = nwii::runtime::hotimport;

uint32_t g_mode = 1;

// ---- 1. pure parts ----
void test_parse() {
    test::require(hot::parse(nullptr) == 0 && hot::parse("") == 0 && hot::parse("0") == 0, "off values");
    test::require(hot::parse("1") == hot::kAll && hot::parse("all") == hot::kAll, "all");
    test::require(hot::parse("copy") == hot::kCopy && hot::parse("fastmutex") == hot::kFastMutex, "single parts");
    test::require(hot::parse("fastmutex,bogus,,copy") == hot::kAll, "lists; unknown names ignored");
}

void test_page_map() {
    DlPageMap map;
    test::require(!map.clear_range(0x1000, 4), "disabled map knows nothing");
    map.enable();
    test::require(map.clear_range(0x1000, 4) && map.clear_range(0xFFFFF000, 0x1000) && map.clear_range(5, 0),
                  "empty map is clear");
    map.add(0x30000FF0, 0x20);  // pages 0x30000 and 0x30001
    test::require(map.count(0x30000) == 1 && map.count(0x30001) == 1 && map.count(0x30002) == 0, "crossing list");
    test::require(!map.clear_range(0x30000000, 1) && !map.clear_range(0x30001FFF, 1) &&
                      map.clear_range(0x30002000, 0x1000) && map.clear_range(0x2FFFF000, 0x1000),
                  "page granularity");
    test::require(!map.clear_range(0x2FFFFFFF, 2), "a range ending on a marked page");
    map.add(0x30001000, 0x10);
    map.remove(0x30000FF0, 0x20);
    test::require(map.count(0x30000) == 0 && map.count(0x30001) == 1, "counts, not bits");
    map.remove(0x30001000, 0x10);
    test::require(map.clear_range(0x30000000, 0x3000), "all removed");
    test::require(!map.clear_range(0x10000000, 65 * 0x1000 + 1), "more than 64 pages: exact (gated) path");
    test::require(!map.clear_range(0xFFFFFFF0, 0x20), "wrap: not clear");
    for (int i = 0; i < 0x10000; ++i) map.add(0x40000000, 4);
    test::require(map.count(0x40000) == 0xFFFF, "saturates");
    map.remove(0x40000000, 4);
    test::require(map.count(0x40000) == 0xFFFF && !map.clear_range(0x40000000, 4), "saturated page stays marked");
    map.clear();
    test::require(map.clear_range(0x40000000, 4), "clear");
}

void test_park_counts() {
    nwii::runtime::YieldPark::Config c;
    c.streak = 2;
    nwii::runtime::YieldPark park(c);
    park.on_lock(0xA, 0x100);
    park.on_yield(0xA, 0x2000, 10);
    park.on_lock(0xA, 0x100);
    park.on_yield(0xA, 0x2000, 20);
    park.on_lock(0xA, 0x100);
    const bool parked = park.on_yield(0xA, 0x2000, 30);
    test::require(parked && park.parked_count() == 1, "parked count after a park");
    test::require(park.parked_on(0x100, 0xB) && !park.parked_on(0x100, 0xA) && !park.parked_on(0x104, 0xB),
                  "parked_on: other threads, the poll's mutexes only");
    const auto woken = park.on_unlock(0xB, 0x100);
    test::require(woken.size() == 1 && park.parked_count() == 0 && !park.parked_on(0x100, 0xB), "wake clears");
    park.on_lock(0xC, 0x200);
    for (uint64_t i = 1; i <= 3; ++i) park.on_yield(0xC, 0x3000, i * 10);
    test::require(park.parked_count() == 1, "second park");
    park.forget(0xC);
    test::require(park.parked_count() == 0, "forget clears");
    nwii::runtime::taskwait::Registry reg;
    test::require(!reg.has_key(0x50), "empty registry");
    reg.park(0x1, 0x50);
    reg.park(0x2, 0x60);
    test::require(reg.has_key(0x50) && reg.has_key(0x60) && !reg.has_key(0x70), "has_key");
    (void)reg.wake(0x50);
    test::require(!reg.has_key(0x50) && reg.has_key(0x60), "has_key after wake");
}

// ---- 2-4. machines with the coreinit / GX2 handlers ----
constexpr uint32_t kRw = 0x10000000;     // 4 pages read/write
constexpr uint32_t kRo = kRw + 0x4000;   // 1 page read-only
constexpr uint32_t kGap = kRo + 0x1000;  // unmapped
constexpr uint32_t kList = 0x10008000;   // display-list buffers (3 pages)
constexpr uint32_t kRet = 0x02000000;
constexpr uint32_t kImp = 0xC0000000;
constexpr std::array<const char*, 12> kImports{
    "memcpy", "memmove", "OSBlockMove", "OSFastMutex_Lock", "OSFastMutex_Unlock", "OSFastMutex_Init",
    "GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2SetVertexUniformReg", "OSYieldThread", "OSFastMutex_TryLock",
    "GX2DrawEx"};
uint32_t imp(const char* name) {
    for (uint32_t i = 0; i < kImports.size(); ++i)
        if (std::strcmp(kImports[i], name) == 0) return kImp + 4 * i;
    std::abort();
}

ExecutionImage make_image(GmemMode mode) {
    ExecutionImage image;
    image.memory = GuestMemory(mode);
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
    image.memory.map(kRet, 0x1000, {true, false, true}, branch);
    image.memory.map(kRw, 0x4000, {true, true, false});
    image.memory.map(kRo, 0x1000, {true, false, false});
    image.memory.map(kList, 0x3000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    for (uint32_t i = 0; i < kImports.size(); ++i)
        image.imports.emplace(kImp + 4 * i, ImportTarget{i < 6 || i == 9 || i == 10 ? "coreinit" : "gx2", kImports[i]});
    return image;
}

void fill_pattern(GuestMemory& m, uint32_t seed) {
    for (uint32_t i = 0; i < 0x4000; i += 4) m.write32(kRw + i, seed * 0x9E3779B9u ^ (i * 0x01000193u), 0);
}

struct CallResult {
    uint32_t r3{};
    std::string fault;
    uint32_t fault_address{};
    bool operator==(const CallResult&) const = default;
};

// The gated handler: one step of the full import path (no native block, so never the lean path).
CallResult call_gated(Machine& machine, uint32_t import, std::array<uint32_t, 3> args) {
    auto& cpu = machine.main_context();
    cpu.pc = import;
    cpu.lr = kRet;
    cpu.gpr[3] = args[0];
    cpu.gpr[4] = args[1];
    cpu.gpr[5] = args[2];
    cpu.instruction_count = 0;  // run()'s budget is absolute
    const auto stop = machine.executor().run(cpu, 1);
    if (std::getenv("HOT_DEBUG"))
        std::fprintf(stderr, "gated %08X cat=%d reason=%s pc=%08X\n", import, static_cast<int>(stop.category),
                     stop.reason.c_str(), cpu.pc);
    CallResult r;
    r.r3 = cpu.gpr[3];
    if (stop.category == StopCategory::guest_fault) {
        r.fault = stop.reason;
        r.fault_address = stop.fault_address;
    }
    return r;
}

std::vector<uint8_t> snapshot(GuestMemory& m) {
    std::vector<uint8_t> out(0x4000 + 0x3000);
    m.read_bytes(kRw, std::span(out.data(), 0x4000), 0);
    m.read_bytes(kList, std::span(out.data() + 0x4000, 0x3000), 0);
    return out;
}

void test_copy_differential(GmemMode mode, const char* label) {
    std::mt19937 rng(1234);
    auto image_a = make_image(mode), image_b = make_image(mode);
    Machine a(image_a), b(image_b);
    test::require(image_a.memory.has_arena() == (mode != GmemMode::legacy), std::string(label) + ": memory mode");
    uint32_t completed = 0, declined = 0, faults = 0;
    const std::array<const char*, 3> names{"memcpy", "memmove", "OSBlockMove"};
    for (uint32_t round = 0; round < 3000; ++round) {
        fill_pattern(image_a.memory, round);
        fill_pattern(image_b.memory, round);
        const auto pick = [&](bool src) -> uint32_t {
            const uint32_t k = rng() % 16;
            if (k == 0) return kRo + rng() % 0x1000;                // read-only (writes fault)
            if (k == 1) return kGap - 1 - rng() % 16;               // runs into the unmapped page
            if (k == 2 && src) return kRo - 8 + rng() % 16;          // straddles rw / ro
            return kRw + rng() % 0x4000;
        };
        const uint32_t dst = pick(false);
        uint32_t src = pick(true);
        if (rng() % 4 == 0) src = dst + (rng() % 64) - 32;  // overlap, both directions
        const uint32_t count = rng() % 8 == 0 ? rng() % 1200 : rng() % 40;
        const char* name = names[rng() % 3];
        CallResult fast;
        bool done = false;
        auto& cpu = a.main_context();
        cpu.pc = imp(name);
        cpu.lr = kRet;
        cpu.gpr[3] = dst;
        cpu.gpr[4] = src;
        cpu.gpr[5] = count;
        const auto before = snapshot(image_a.memory);
        try {
            done = a.coreinit().hot_copy(cpu, image_a.memory);
            fast.r3 = cpu.gpr[3];
        } catch (const GuestFault& f) {
            done = true;
            fast.fault = f.what();
            fast.fault_address = f.address;
        }
        if (!done) {
            ++declined;
            test::require(snapshot(image_a.memory) == before && cpu.gpr[3] == dst, "decline touches nothing");
            fast = call_gated(a, imp(name), {dst, src, count});
        } else {
            ++completed;
        }
        const auto gated = call_gated(b, imp(name), {dst, src, count});
        if (!gated.fault.empty()) ++faults;
        const bool same_result = fast.fault.empty() == gated.fault.empty() &&
                                 fast.fault_address == gated.fault_address &&
                                 (!fast.fault.empty() || fast.r3 == gated.r3);
        if (!same_result || snapshot(image_a.memory) != snapshot(image_b.memory)) {
            std::fprintf(stderr, "%s round %u %s dst=%08X src=%08X n=%u fast(r3=%08X f='%s' %08X) gated(r3=%08X f='%s' %08X)\n",
                         label, round, name, dst, src, count, fast.r3, fast.fault.c_str(), fast.fault_address,
                         gated.r3, gated.fault.c_str(), gated.fault_address);
        }
        test::require(fast.fault.empty() == gated.fault.empty() && fast.fault_address == gated.fault_address &&
                          (!fast.fault.empty() || fast.r3 == gated.r3),
                      std::string(label) + ": same r3 / fault as the gated handler");
        test::require(snapshot(image_a.memory) == snapshot(image_b.memory),
                      std::string(label) + ": same guest bytes as the gated handler");
    }
    std::printf("%s copy differential: %u completed, %u declined, %u faulting rounds\n", label, completed, declined,
                faults);
    test::require(completed > 2000 && faults > 50, std::string(label) + ": the fast path ran, faults covered");
}

// pmcs13: a completed fast copy bumps the destination's write generation (nxgen), on the paged store and the arena,
// as the gated handler does: a stale texture / shader keyed on the old generation would otherwise stay resident.
void test_copy_write_gen(GmemMode mode, const char* label) {
    namespace wgen = nwii::runtime::wgen;
    wgen::Map* map = wgen::activate();
    auto image = make_image(mode);
    Machine machine(image);
    fill_pattern(image.memory, 7);
    auto& cpu = machine.main_context();
    const uint32_t dst = kRw + 0x2100, src = kRw + 0x10, count = 64;
    const uint32_t before = map->range_gen(dst, count);
    cpu.pc = imp("memcpy");
    cpu.lr = kRet;
    cpu.gpr[3] = dst;
    cpu.gpr[4] = src;
    cpu.gpr[5] = count;
    test::require(machine.coreinit().hot_copy(cpu, image.memory), std::string(label) + ": write-gen copy completes");
    test::require(map->range_gen(dst, count) > before, std::string(label) + ": fast copy bumps the write generation");
}

// A main-thread program of import calls (native blocks, lean import path) inside Machine::run, so handlers see a
// current Cafe thread. `before(step)` runs in the block before op `step` is issued (and once after the last).
struct Op {
    uint32_t import;
    std::array<uint32_t, 3> args;
};
constexpr uint32_t kOpsBase = 0x02300000, kOpsDone = 0xC0000A00;
std::vector<Op> g_ops;
std::function<void(uint32_t, CPUContext&, GuestMemory&)> g_before;
std::vector<uint32_t> g_r3;  // r3 after every op
void ops_block(CPUContext& cpu, GuestMemory& m) {
    const uint32_t step = (cpu.pc - kOpsBase) / 4;
    if (step > 0) g_r3.push_back(cpu.gpr[3]);
    cpu.instruction_count += 1;
    if (g_before) g_before(step, cpu, m);
    if (step == g_ops.size()) {
        cpu.pc = kOpsDone;
        return;
    }
    cpu.gpr[1] = kRw + 0x3F00;
    for (uint32_t i = 0; i < 3; ++i) cpu.gpr[3 + i] = g_ops[step].args[i];
    cpu.lr = kOpsBase + 4 * (step + 1);
    cpu.pc = g_ops[step].import;
}
// MEM_UNGATED copies of the last run_ops, sampled like the fast-call count: the counters are per host thread.
uint64_t g_ungated_run = 0;
uint64_t run_ops(Machine& machine, ExecutionImage& image) {
    image.memory.map(kOpsBase, 0x1000, {true, false, true});
    image.imports.emplace(kOpsDone, ImportTarget{"test", "OpsDone"});
    auto& ex = machine.executor();
    ex.set_native_chain(1);
    for (uint32_t i = 0; i <= g_ops.size(); ++i) ex.register_native(kOpsBase + 4 * i, 1, ops_block);
    uint64_t fast = 0;
    const uint64_t fast_before = hot::fast_calls();
    g_ungated_run = 0;
    const uint64_t ungated_before = nwii::runtime::mem_ungated_calls();
    ex.register_hle(kOpsDone, [&](CPUContext&, GuestMemory&) {
        fast = hot::fast_calls() - fast_before;
        g_ungated_run = nwii::runtime::mem_ungated_calls() - ungated_before;
        machine.block_current(kRw + 0x3800);
        return HleAction::reschedule;
    });
    g_r3.clear();
    machine.main_context().pc = kOpsBase;
    const auto stop = machine.run(1'000'000, 64);
    test::require(stop.category == StopCategory::deadlock, "op program ends at its done import: " + stop.reason);
    return fast;
}

void test_display_lists() {
    nwii::runtime::set_lean_import_override(1);
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    hot::set_mask_for_test(hot::kAll);
    auto image = make_image(GmemMode::legacy);
    // imports must exist before the Machine binds them
    image.imports.emplace(kOpsDone, ImportTarget{"test", "OpsDone"});
    Machine m(image);
    const auto& gx2 = m.cafe_runtime().gx2();
    const uint32_t a = kList + 0x800, b = kList + 0x1000, c = kList + 0x2000;
    const uint32_t begin = imp("GX2BeginDisplayListEx"), end = imp("GX2EndDisplayList"),
                   reg = imp("GX2SetVertexUniformReg"), copy = imp("memcpy");
    g_ops = {{begin, {a, 0x800, 0}},       {reg, {0, 4, kRw + 0x100}}, {end, {a, 0, 0}},
             {copy, {a, kRw, 8}},  // into list a: must decline, the gated handler drops a
             {copy, {kRw + 0x800, kRw, 8}},    // clear pages: fast
             {begin, {b, 0x800, 0}},       {reg, {0, 4, kRw + 0x100}}, {end, {b, 0, 0}},
             {copy, {c, b, 0}}};           // patched below with b's size: whole-list copy to c
    bool checked_a = false, checked_drop = false;
    uint32_t size_b = 0;
    g_before = [&](uint32_t step, CPUContext&, GuestMemory&) {
        if (step == 3) {
            checked_a = !gx2.dl_copy_clear(kList + 0x900, kRw, 8) && !gx2.dl_copy_clear(kRw, a + 4, 4) &&
                        gx2.dl_copy_clear(kList + 0x2000, kRw, 8);
        }
        if (step == 4 && std::getenv("HOT_DEBUG"))
            std::fprintf(stderr, "list a size=%u count=%u\n", g_r3[2], gx2.dl_page_map().count(a >> 12));
        if (step == 4) checked_drop = gx2.dl_copy_clear(a, kRw, 8) && gx2.dl_page_map().count(a >> 12) == 0;
        if (step == 8) {
            size_b = g_r3.back();
            g_ops[8].args[2] = size_b;
        }
    };
    const uint64_t fast = run_ops(m, image);
    g_before = nullptr;
    test::require(checked_a, "a recorded list marks its page; other pages clear");
    test::require(checked_drop, "the gated copy into the list drops it and unmarks the page");
    test::require(size_b > 0 && !gx2.dl_copy_clear(c, kRw, 4) && !gx2.dl_copy_clear(b, kRw, 4),
                  "a whole-list copy marks the destination; the source stays");
    test::require(fast == 1, "only the copy to clear pages took the fast path: " + std::to_string(fast));
    std::printf("display lists: page map follows record / invalidate / copy (list size %u)\n", size_b);
}

// Guest words of the fast mutex at `address` (tag ... queue tail).
std::array<uint32_t, abi::kOsMutexSize / 4> words(GuestMemory& m, uint32_t address) {
    std::array<uint32_t, abi::kOsMutexSize / 4> w{};
    for (uint32_t i = 0; i < w.size(); ++i) w[i] = m.read32(address + 4 * i, 0);
    return w;
}

// One thread runs: Lock, Lock (recursive), Unlock, Unlock, Unlock (not the owner: ignored), Lock of a never
// initialised zero mutex (lazy init), Unlock of it; the guest words after every step must match the word off.
constexpr uint32_t kSeq = 0x02200000;
constexpr uint32_t kM = kRw + 0x200, kZ = kRw + 0x300;
constexpr uint32_t kSeqDone = 0xC0000900;
Machine* g_seq = nullptr;
std::vector<std::array<uint32_t, abi::kOsMutexSize / 4>> g_seq_words;
uint32_t g_seq_declines = 0;
void seq_block(CPUContext& cpu, GuestMemory& m) {
    static constexpr std::array<std::pair<const char*, uint32_t>, 7> kOps{{
        {"OSFastMutex_Lock", kM}, {"OSFastMutex_Lock", kM}, {"OSFastMutex_Unlock", kM},
        {"OSFastMutex_Unlock", kM}, {"OSFastMutex_Unlock", kM}, {"OSFastMutex_Lock", kZ},
        {"OSFastMutex_Unlock", kZ}}};
    const uint32_t step = (cpu.pc - kSeq) / 4;
    if (step > 0) {
        g_seq_words.push_back(words(m, kM));
        g_seq_words.push_back(words(m, kZ));
    }
    cpu.instruction_count += 1;
    if (step == 0) {
        // Declines (current thread known here): misaligned / unmapped / unknown, nothing touched.
        auto& co = g_seq->coreinit();
        CPUContext probe = cpu;
        for (const uint32_t bad : {kM + 2, kGap, kZ}) {
            probe.gpr[3] = bad;
            const auto before = words(m, kZ);
            g_seq_declines += !co.hot_fast_lock(probe) && !co.hot_fast_unlock(probe) && words(m, kZ) == before;
        }
    }
    if (step == kOps.size()) {
        cpu.pc = kSeqDone;
        return;
    }
    cpu.gpr[3] = kOps[step].second;
    cpu.lr = kSeq + 4 * (step + 1);
    cpu.pc = imp(kOps[step].first);
}

std::pair<std::vector<std::array<uint32_t, abi::kOsMutexSize / 4>>, uint64_t> run_sequence(uint32_t mask) {
    hot::set_mask_for_test(mask);
    auto image = make_image(GmemMode::legacy);
    image.memory.map(kSeq, 0x1000, {true, false, true});
    image.imports.emplace(kSeqDone, ImportTarget{"test", "SeqDone"});
    Machine machine(image);
    g_seq = &machine;
    g_seq_words.clear();
    auto& ex = machine.executor();
    ex.set_native_chain(1);
    for (uint32_t i = 0; i <= 7; ++i) ex.register_native(kSeq + 4 * i, 1, seq_block);
    uint64_t fast = 0;
    ex.register_hle(kSeqDone, [&](CPUContext&, GuestMemory&) {
        fast = hot::fast_calls();
        machine.block_current(kRw + 0x3800);
        return HleAction::reschedule;
    });
    machine.coreinit().init_fast_mutex(kM, 0x1234, 0);
    machine.main_context().pc = kSeq;
    const uint64_t fast_before = hot::fast_calls();
    const auto stop = machine.run(1'000'000, 64);
    test::require(stop.category == StopCategory::deadlock, "sequence ends at its done import: " + stop.reason);
    g_seq = nullptr;
    return {g_seq_words, fast - fast_before};
}

void test_fast_mutex() {
    nwii::runtime::set_lean_import_override(1);
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    g_seq_declines = 0;
    const auto off = run_sequence(0);
    const auto on = run_sequence(hot::kFastMutex);
    test::require(off.first.size() == 14 && off.first == on.first, "every step leaves the gated handler's guest words");
    // fast: lock, lock, unlock, unlock (4); the non-owner unlock and the lazy-init lock decline; the zero mutex's
    // unlock after the gated init is fast again.
    test::require(off.second == 0 && on.second == 5, "fast calls: " + std::to_string(on.second));
    test::require(g_seq_declines == 6, "misaligned / unmapped / unknown decline untouched (both runs)");
    test::require(on.first[6][abi::kFastMutexOwnerOffset / 4] == 0 && on.first[11][0] == abi::kOsFastMutexTag,
                  "released; lazy init wrote the tag");
    std::printf("fast mutex: %zu steps identical to the gated handler, %llu fast calls\n", on.first.size() / 2,
                static_cast<unsigned long long>(on.second));
}

// ---- 5. three cores, native blocks, lean import path ----
constexpr uint32_t kProg = 0x02100000;  // blocks (not executed as PPC: native thunks)
constexpr uint32_t kB0 = kProg, kB1 = kProg + 4, kB2 = kProg + 8, kB3 = kProg + 12;
constexpr uint32_t kP0 = kProg + 0x40, kP1 = kProg + 0x44, kP2 = kProg + 0x48, kP3 = kProg + 0x4C;
constexpr uint32_t kDone = 0xC0000800;
constexpr uint32_t kMutex = kRw + 0x000, kCounter = kRw + 0x100, kFlag = kRw + 0x104, kPolls = kRw + 0x108,
                   kSrc = kRw + 0x180, kBlock = kRw + 0x400;
std::atomic<uint32_t> g_done{0};
Machine* g_machine = nullptr;

// worker: for r31 iterations { lock; counter++; memcpy(r28, kSrc, 8); unlock; every 64th: yield } -> done;
// the last worker to finish (r27 = 1) sets the flag under the lock.
void b0(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[3] = kMutex;
    cpu.lr = kB1;
    cpu.pc = imp("OSFastMutex_Lock");
    cpu.instruction_count += 3;
}
void b1(CPUContext& cpu, GuestMemory& m) {
    const uint32_t v = m.read32(kCounter, cpu.pc);
    m.write32(kCounter, v + 1, cpu.pc);
    if (cpu.gpr[31] == 1 && cpu.gpr[27] == 1) m.write32(kFlag, 1, cpu.pc);
    cpu.gpr[3] = cpu.gpr[28];
    cpu.gpr[4] = kSrc;
    cpu.gpr[5] = 8;
    cpu.lr = kB2;
    cpu.pc = imp("memcpy");
    cpu.instruction_count += 6;
}
void b2(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[3] = kMutex;
    cpu.lr = kB3;
    cpu.pc = imp("OSFastMutex_Unlock");
    cpu.instruction_count += 3;
}
void b3(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[31] -= 1;
    cpu.instruction_count += 3;
    if (cpu.gpr[31] == 0) {
        cpu.pc = kDone;
    } else if ((cpu.gpr[31] & 63) == 0) {
        cpu.lr = kB0;
        cpu.pc = imp("OSYieldThread");
    } else {
        cpu.pc = kB0;
    }
}
// poller: { lock; r26 = flag; unlock; polls++; flag ? done : yield }
void p0(CPUContext& cpu, GuestMemory&) {
    cpu.gpr[3] = kMutex;
    cpu.lr = kP1;
    cpu.pc = imp("OSFastMutex_Lock");
    cpu.instruction_count += 3;
}
void p1(CPUContext& cpu, GuestMemory& m) {
    cpu.gpr[26] = m.read32(kFlag, cpu.pc);
    cpu.gpr[3] = kMutex;
    cpu.lr = kP2;
    cpu.pc = imp("OSFastMutex_Unlock");
    cpu.instruction_count += 3;
}
void p2(CPUContext& cpu, GuestMemory& m) {
    m.write32(kPolls, m.read32(kPolls, cpu.pc) + 1, cpu.pc);
    cpu.instruction_count += 3;
    if (cpu.gpr[26] != 0) {
        cpu.pc = kDone;
    } else {
        cpu.lr = kP0;
        cpu.pc = imp("OSYieldThread");
    }
}

struct ProgramResult {
    uint32_t counter{}, polls{};
    uint64_t fast{};
    std::array<uint64_t, 3> dst{};
};

ProgramResult run_programs(uint32_t hot_mask, uint32_t iters) {
    hot::set_mask_for_test(hot_mask);
    auto image = make_image(GmemMode::legacy);
    image.memory.map(kProg, 0x1000, {true, false, true});
    image.imports.emplace(kDone, ImportTarget{"test", "Done"});
    auto machine = std::make_unique<Machine>(image);
    g_machine = machine.get();
    g_done = 0;
    auto& ex = machine->executor();
    ex.set_native_chain(1);
    ex.register_native(kB0, 1, b0);
    ex.register_native(kB1, 1, b1);
    ex.register_native(kB2, 1, b2);
    ex.register_native(kB3, 1, b3);
    ex.register_native(kP0, 1, p0);
    ex.register_native(kP1, 1, p1);
    ex.register_native(kP2, 1, p2);
    std::atomic<uint64_t> fast_total{0};
    ex.register_hle(kDone, [&](CPUContext&, GuestMemory&) {
        fast_total += hot::fast_calls();
        g_machine->block_current(kBlock + 4 * g_done.fetch_add(1));
        return HleAction::reschedule;
    });
    machine->coreinit().init_fast_mutex(kMutex, 0, 0);
    image.memory.write32(kCounter, 0, 0);
    image.memory.write32(kFlag, 0, 0);
    image.memory.write32(kPolls, 0, 0);
    image.memory.write32(kSrc, 0x11223344, 0);
    image.memory.write32(kSrc + 4, 0x55667788, 0);
    // core 0 and core 2 count (core 2 last: r27 = 1 sets the flag), the main thread on core 1 polls.
    const uint32_t threads[3] = {abi::kDefaultThreadCore0, machine->main_thread_address(), abi::kDefaultThreadCore2};
    for (uint32_t core = 0; core < 3; ++core) {
        auto& cpu = machine->context(threads[core]);
        if (core == 1) {
            cpu.pc = kP0;
        } else {
            cpu.pc = kB0;
            cpu.gpr[31] = core == 0 ? iters : iters + iters / 2;
            cpu.gpr[27] = core == 2 ? 1 : 0;
            cpu.gpr[28] = kRw + 0x200 + 0x40 * core;
        }
        machine->set_thread_affinity(threads[core], static_cast<uint8_t>(1u << core));
        if (core != 1) machine->resume_thread(threads[core]);
    }
    const auto stop = machine->run(400'000'000, 64);
    if (stop.category != StopCategory::deadlock || g_done.load() != 3) {
        std::fprintf(stderr, "programs: stop=%s pc=%08X lr=%08X done=%u counter=%u hist:", stop.reason.c_str(),
                     stop.pc, stop.lr, g_done.load(), image.memory.read32(kCounter, 0));
        for (size_t i = 0; i < stop.history_size; ++i) std::fprintf(stderr, " %08X", stop.history[i]);
        std::fprintf(stderr, "\n");
        machine->dump_threads(std::cerr);
    }
    test::require(stop.category == StopCategory::deadlock && g_done.load() == 3, "all three cores finish");
    ProgramResult r;
    r.counter = image.memory.read32(kCounter, 0);
    r.polls = image.memory.read32(kPolls, 0);
    r.fast = fast_total.load();
    for (uint32_t c = 0; c < 3; c += 2) r.dst[c] = image.memory.read64(kRw + 0x200 + 0x40 * c, 0);
    g_machine = nullptr;
    return r;
}

void test_programs() {
    nwii::runtime::set_lean_import_override(1);
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    constexpr uint32_t kIters = 3000;
    const auto off = run_programs(0, kIters);
    const auto on = run_programs(hot::kAll, kIters);
    const uint32_t expect = kIters + kIters + kIters / 2;
    std::printf("programs mode %u: off counter=%u polls=%u fast=%llu | on counter=%u polls=%u fast=%llu\n", g_mode,
                off.counter, off.polls, static_cast<unsigned long long>(off.fast), on.counter, on.polls,
                static_cast<unsigned long long>(on.fast));
    test::require(off.counter == expect && on.counter == expect, "locked increments exact, word off and on");
    test::require(off.dst[0] == on.dst[0] && on.dst[0] == 0x1122334455667788ull && on.dst[2] == on.dst[0],
                  "memcpy bytes");
    test::require(off.fast == 0 && on.fast > expect, "fast paths taken only with the word on");
    test::require(on.polls > 0 && off.polls > 0, "the poller ran and saw the flag");
}
// ---- 6. pmcs25: one fast path per import (MEM_UNGATED wins over HOT_IMPORT=copy) ----
void test_word_precedence() {
    namespace mf = nwii::runtime::memfree;
    nwii::runtime::set_lean_import_override(1);
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    hot::set_mask_for_test(hot::kAll);
    const uint32_t copy = imp("memcpy");
    for (const int word : {1, 0}) {
        mf::set_override(word);
        auto image = make_image(GmemMode::legacy);
        image.imports.emplace(kOpsDone, ImportTarget{"test", "OpsDone"});
        Machine m(image);
        for (uint32_t i = 0; i < 16; ++i) image.memory.write8(kRw + i, static_cast<uint8_t>(0xA0 + i), 0);
        g_ops = {{copy, {kRw + 0x800, kRw, 8}}, {copy, {kRw + 0x900, kRw + 8, 8}}};
        const uint64_t fast = run_ops(m, image);
        const uint64_t ungated = g_ungated_run;
        bool bytes = true;
        for (uint32_t i = 0; i < 8; ++i) {
            bytes = bytes && image.memory.read8(kRw + 0x800 + i, 0) == 0xA0 + i &&
                    image.memory.read8(kRw + 0x900 + i, 0) == 0xA8 + i;
        }
        test::require(bytes && g_r3.size() == 2 && g_r3[0] == kRw + 0x800 && g_r3[1] == kRw + 0x900,
                      "copies done, r3 = destination");
        if (word == 1) {
            test::require(fast == 0 && ungated == 2,
                          "MEM_UNGATED on: the nx word takes memcpy, HOT_IMPORT does not (fast=" +
                              std::to_string(fast) + " ungated=" + std::to_string(ungated) + ")");
        } else {
            test::require(fast == 2 && ungated == 0,
                          "MEM_UNGATED off: HOT_IMPORT=copy takes memcpy (fast=" + std::to_string(fast) + ")");
        }
    }
    mf::set_override(-1);
    g_ops.clear();
    std::printf("word precedence: MEM_UNGATED wins memcpy over HOT_IMPORT=copy\n");
}
}  // namespace

int main(int argc, char** argv) {
    g_mode = argc >= 2 ? static_cast<uint32_t>(std::atoi(argv[1])) : 1;
    setenv("NWIIU_GUEST_CORES", std::to_string(g_mode).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    setenv("NWIIU_YIELD_PARK", "200", 1);
    setenv("NWIIU_MEMCPY_FAST", "1", 1);
    unsetenv("NWIIU_GMEM_FAST");
    test_parse();
    test_page_map();
    test_park_counts();
    test_programs();  // first: the fast-call counters are per host thread (the off run must start at zero)
    hot::set_mask_for_test(hot::kAll);
    test_copy_differential(GmemMode::legacy, "paged");
    test_copy_differential(GmemMode::fast, "arena");
    test_copy_write_gen(GmemMode::legacy, "paged");
    test_copy_write_gen(GmemMode::fast, "arena");
    test_display_lists();
    test_fast_mutex();
    test_word_precedence();
    std::printf("hot_import_test mode %u: ok\n", g_mode);
    return 0;
}
