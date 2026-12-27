// nxctxkeep NWIIU_NX_CTX_HOST_KEEP (runtime/ctx_host_keep.h), synthetic native blocks on the lean direct-entry loop.
// Handler Save copies the context in slice 1; the guest spins past the quantum; handler Restore puts that copy back
// with Machine::restore_guest_context and goes on in place; then 200 self-chaining blocks (the generated code's own
// edge test, chain_ok_lean / chain_fast) run.
//   ctx_host_keep_test word    env word parsing and the NWIIU_CTX_HOST_KEEP alias
//   ctx_host_keep_test chain   word off: every one of the 200 blocks comes back through the lean loop (stale
//                              entries > 0); word 1: <= 2 arrivals, 0 stale; verify: as off, restores counted stale
//   ctx_host_keep_test parity  quantum 1..64: final registers and the guest state at every slice end equal with the
//                              word off / 1 / verify, for both edge tests. Negative control: a restore that leaves
//                              an endpoint 1000 past the real one must break slice-end parity.
#undef NDEBUG
#include "runtime/block_chain.h"
#include "runtime/ctx_host_keep.h"
#include "runtime/exec_counters.h"
#include "runtime/executor.h"
#include "runtime/lean_import.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::Executor;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::Machine;
using nwii::runtime::SliceCategory;
namespace ck = nwii::runtime::ctxkeep;
namespace ec = nwii::runtime::execcount;

constexpr uint32_t kStart = 0x02000000;  // calls Save
constexpr uint32_t kSpin = 0x02000004;   // gpr[3] up to kSpins, then calls Restore
constexpr uint32_t kRun = 0x02000008;    // 200 chained blocks
constexpr uint32_t kDone = 0x0200000C;
constexpr uint32_t kSave = 0xC0000010, kRestore = 0xC0000020;
constexpr uint32_t kSpins = 100, kChain = 200;

uint32_t g_spins = kSpins;
bool g_fast_edge = false;   // chain_fast (chain_endpoint) instead of chain_ok_lean (native_instruction_endpoint)
uint32_t g_overshoot = 0;   // negative control
uint32_t g_run_entries = 0;  // entries of the chained block from outside itself

void block_start(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.lr = kSpin;
    cpu.pc = kSave;
}
void block_spin(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    if (++cpu.gpr[3] < g_spins) {
        cpu.pc = kSpin;
        return;
    }
    cpu.lr = kRun;
    cpu.pc = kRestore;
}
void chained(CPUContext& cpu, GuestMemory& memory) {
    cpu.instruction_count += 1;
    if (++cpu.gpr[4] >= kChain) {
        cpu.pc = kDone;
        return;
    }
    cpu.pc = kRun;
    if (g_fast_edge ? nwii::runtime::chain_fast(cpu, 1) : nwii::runtime::chain_ok_lean(cpu, kRun, 1))
        return chained(cpu, memory);
}
void block_run(CPUContext& cpu, GuestMemory& memory) {
    ++g_run_entries;
    chained(cpu, memory);
}
void block_done(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.running = false;
}

struct Result {
    std::vector<uint64_t> slices;  // per slice end: category, pc, count, gpr 3..5
    uint32_t run_entries = 0;
    uint64_t stale = 0, restores = 0, restores_stale = 0;
};

Result run(int mode, uint64_t quantum) {
    ck::mode() = mode;
    nwii::runtime::set_block_chain(true);  // generated programs run with NWIIU_BLOCK_CHAIN on
    g_run_entries = 0;
    nwii::runtime::set_lean_import_override(1);
    ExecutionImage image;
    image.imports.emplace(kSave, nwii::runtime::ImportTarget{"test", "Save"});
    image.imports.emplace(kRestore, nwii::runtime::ImportTarget{"test", "Restore"});
    Executor executor(image);
    executor.set_native_chain(2);
    executor.register_native(kStart, 1, block_start);
    executor.register_native(kSpin, 1, block_spin);
    executor.register_native(kRun, 1, block_run);
    executor.register_native(kDone, 1, block_done);
    CPUContext saved;
    executor.register_hle(kSave, [&](CPUContext& cpu, GuestMemory&) {
        saved = cpu;
        saved.pc = cpu.lr;
        return HleAction::return_to_lr;
    });
    executor.register_hle(kRestore, [&](CPUContext& cpu, GuestMemory&) {
        const uint32_t spins = cpu.gpr[3];
        Machine::restore_guest_context(cpu, saved);
        cpu.gpr[3] = spins;
        cpu.gpr[5] = 0x55;
        cpu.pc = kRun;
        if (g_overshoot != 0) cpu.native_instruction_endpoint = cpu.chain_endpoint = cpu.instruction_count + g_overshoot;
        return HleAction::resume;
    });
    const uint64_t stale0 = ec::global().stale.load();
    const uint64_t restores0 = ck::counters().restores.load(), rstale0 = ck::counters().stale.load();
    Result r;
    CPUContext cpu;
    cpu.pc = kStart;
    for (int i = 0; i < 2000 && cpu.running; ++i) {
        const auto slice = executor.run_slice(cpu, cpu.instruction_count + quantum);
        for (const uint64_t v : {static_cast<uint64_t>(slice.category), uint64_t{cpu.pc}, cpu.instruction_count,
                                 uint64_t{cpu.gpr[3]}, uint64_t{cpu.gpr[4]}, uint64_t{cpu.gpr[5]}})
            r.slices.push_back(v);
        ec::flush_slice(0, 0, 0);
        if (slice.category == SliceCategory::terminal) break;
    }
    test::require(!cpu.running && cpu.gpr[3] == g_spins && cpu.gpr[4] == kChain && cpu.gpr[5] == 0x55, "program ran");
    nwii::runtime::set_lean_import_override(-1);
    r.run_entries = g_run_entries;
    r.stale = ec::global().stale.load() - stale0;
    r.restores = ck::counters().restores.load() - restores0;
    r.restores_stale = ck::counters().stale.load() - rstale0;
    ck::mode() = ck::kOff;
    return r;
}

void test_word() {
    test::require(ck::mode_from(nullptr) == 0 && ck::mode_from("") == 0 && ck::mode_from("0") == 0 &&
                      ck::mode_from("1") == 1 && ck::mode_from("verify") == 2,
                  "word");
    unsetenv("NWIIU_NX_CTX_HOST_KEEP");
    setenv("NWIIU_CTX_HOST_KEEP", "verify", 1);
    test::require(ck::mode_from(ck::env_word()) == 2, "generic alias");
    setenv("NWIIU_NX_CTX_HOST_KEEP", "1", 1);
    test::require(ck::mode_from(ck::env_word()) == 1, "NX name wins");
}

void test_chain() {
    // quantum 80: the snapshot (slice 1) is a slice old at the restore and 60 instructions of slice 2 remain, so
    // word off runs those unchained until run_slice publishes again. quantum 2000: save and restore in one slice.
    for (const bool fast : {false, true}) {
        g_fast_edge = fast;
        const Result off = run(ck::kOff, 80);
        const Result on = run(ck::kKeep, 80);
        const Result verify = run(ck::kVerify, 80);
        std::printf("chain %s: off entries %u stale %llu; keep entries %u stale %llu; verify stale restores %llu/%llu\n",
                    fast ? "fast" : "lean", off.run_entries, static_cast<unsigned long long>(off.stale),
                    on.run_entries, static_cast<unsigned long long>(on.stale),
                    static_cast<unsigned long long>(verify.restores_stale),
                    static_cast<unsigned long long>(verify.restores));
        test::require(off.stale >= 40 && off.run_entries >= on.run_entries + 40, "word off: unchained after the restore");
        test::require(on.stale == 0, "word 1: no stale entry");
        test::require(on.run_entries <= kChain / 80 + 2, "word 1: one arrival per slice only");
        test::require(verify.run_entries == off.run_entries && verify.stale == off.stale, "verify behaves as off");
        test::require(verify.restores == 1 && verify.restores_stale == 1, "verify counts the stale restore");
        test::require(off.restores == 0 && on.restores == 0, "counters only in verify");
        // A snapshot an earlier slice old with 200+ instructions left: every block comes back without the word.
        g_spins = 1000;
        const Result far_off = run(ck::kOff, 700), far_on = run(ck::kKeep, 700);
        g_spins = kSpins;
        std::printf("chain %s far: off entries %u stale %llu; keep entries %u stale %llu\n", fast ? "fast" : "lean",
                    far_off.run_entries, static_cast<unsigned long long>(far_off.stale), far_on.run_entries,
                    static_cast<unsigned long long>(far_on.stale));
        test::require(far_off.run_entries >= kChain && far_off.stale >= kChain, "word off: >= 200 arrivals");
        test::require(far_on.run_entries <= 2 && far_on.stale == 0, "word 1: <= 2 arrivals, 0 stale");
    }
}

void test_parity() {
    for (const bool fast : {false, true}) {
        g_fast_edge = fast;
        for (uint64_t quantum = 1; quantum <= 64; ++quantum) {
            const Result off = run(ck::kOff, quantum);
            const std::string at = " quantum " + std::to_string(quantum) + (fast ? " fast" : " lean");
            test::require(run(ck::kKeep, quantum).slices == off.slices, "slice ends equal, word 1" + at);
            test::require(run(ck::kVerify, quantum).slices == off.slices, "slice ends equal, verify" + at);
        }
    }
    g_fast_edge = false;
    const Result off = run(ck::kOff, 64);
    g_overshoot = 1000;
    const Result bad = run(ck::kKeep, 64);
    g_overshoot = 0;
    test::require(bad.slices != off.slices, "negative control: an endpoint past the slice breaks parity");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "word" || mode == "all") test_word();
    if (mode == "chain" || mode == "all") test_chain();
    if (mode == "parity" || mode == "all") test_parity();
    std::puts("ctx_host_keep_test OK");
    return 0;
}
