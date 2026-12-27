// nxreview24 (2026-12-24): a guest-context restore keeps the live per-dispatch host fields (cpu.import_tls of
// NWIIU_NX_TLS_CACHE, cpu.import_direct of --direct-imports). The executor publishes both for the host worker that
// runs the current dispatch; a sync / async callback snapshot holds the values of the dispatch it was taken in,
// possibly on another worker. With SYNC_DIRECT / EXIT_FAST / SYNC_CB_INLINE=2 the lean loop goes on in place after
// the restore and a direct import would use the snapshot's import_tls (another worker's ImportTls: cache, pending
// action and counters raced across host threads).
// Synthetic guest code, one thread, interpreted: test imports stand in for the executor's publish.
//   restore_host_fields_test sync    call_module_entry snapshot (A), task body moves to B, OSExitThread return: B
//   restore_host_fields_test async   queue_callback snapshot (A), callback body moves to B, return: B
//   restore_host_fields_test unit    Machine::restore_guest_context keeps count + host fields, takes the rest
#undef NDEBUG
#include "runtime/machine.h"
#include "test_support.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::Executor;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::Machine;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kTask = 0x02000800;
constexpr uint32_t kApi = 0x02100000;
constexpr uint32_t kExit = kApi, kEnter = kApi + 4, kSwitch = kApi + 8, kCheck = kApi + 12;

int g_tls_a, g_tls_b;                      // stand-ins for two host workers' ImportTls blocks
Executor* const kDirectA = reinterpret_cast<Executor*>(&g_tls_a);
Executor* const kDirectB = reinterpret_cast<Executor*>(&g_tls_b);

uint32_t bl(uint32_t from, uint32_t to) { return 18u << 26 | ((to - from) & 0x03FFFFFC) | 1; }
constexpr uint32_t kSelfLoop = 0x48000000u, kBlr = 0x4E800020u;
constexpr uint32_t mflr(uint32_t rt) { return 0x7C0802A6u | rt << 21; }
constexpr uint32_t mtlr(uint32_t rs) { return 0x7C0803A6u | rs << 21; }

void map_words(ExecutionImage& image, uint32_t address, std::vector<uint32_t> words) {
    words.resize((words.size() + 15) / 16 * 16, 0);
    std::vector<uint8_t> bytes;
    for (const uint32_t w : words)
        for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
    image.memory.map(address, static_cast<uint32_t>(bytes.size()), {true, false, true}, bytes);
}

struct Seen {
    bool checked = false;
    void* tls = nullptr;
    Executor* direct = nullptr;
};

Seen run(bool async) {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(0x4FFE0000, 0x20000, {true, true, false});
    // main: Enter (snapshot with A); [async: spin until the callback ran]; Check; park.
    // loop: Check until the callback ran (guest instructions between checks: the rounds can borrow the thread).
    map_words(image, kProg, {bl(kProg, kEnter), 0x60000000u, bl(kProg + 8, kCheck), 0x4BFFFFF8u /* b -8 */});
    // task / callback body: Switch (the thread now runs in a dispatch on worker B); return through OSExitThread.
    map_words(image, kTask, {mflr(30), bl(kTask + 4, kSwitch), mtlr(30), kBlr});
    image.imports.emplace(kExit, nwii::runtime::ImportTarget{"coreinit", "OSExitThread"});
    image.imports.emplace(kEnter, nwii::runtime::ImportTarget{"test", "Enter"});
    image.imports.emplace(kSwitch, nwii::runtime::ImportTarget{"test", "Switch"});
    image.imports.emplace(kCheck, nwii::runtime::ImportTarget{"test", "Check"});
    Machine machine(image);
    Seen seen;
    bool switched = false;
    machine.executor().register_hle(kEnter, [&](CPUContext& cpu, GuestMemory&) {
        cpu.import_tls = &g_tls_a;
        cpu.import_direct = kDirectA;
        if (async) {
            machine.queue_callback(kTask, 0, true);  // external: may borrow the running thread
            return HleAction::return_to_lr;  // the callback borrows this thread at the next round
        }
        cpu.pc = cpu.lr;
        machine.call_module_entry(cpu, kTask, 0, 0, nullptr);
        return HleAction::reschedule;
    });
    machine.executor().register_hle(kSwitch, [&](CPUContext& cpu, GuestMemory&) {
        cpu.import_tls = &g_tls_b;
        cpu.import_direct = kDirectB;
        switched = true;
        return HleAction::return_to_lr;
    });
    machine.executor().register_hle(kCheck, [&](CPUContext& cpu, GuestMemory&) {
        if (!switched) return HleAction::return_to_lr;  // async: the callback has not run yet; loop
        seen.checked = true;
        seen.tls = cpu.import_tls;
        seen.direct = cpu.import_direct;
        return HleAction::exit;
    });
    auto& cpu = machine.main_context();
    cpu.pc = kProg;
    cpu.lr = 0;
    machine.run(200000, 64);
    return seen;
}

void check(const Seen& seen, const char* what) {
    test::require(seen.checked, std::string(what) + ": the thread came back from the callback");
    test::require(seen.tls == &g_tls_b, std::string(what) + ": import_tls is the live dispatch's (B), not the snapshot's");
    test::require(seen.direct == kDirectB, std::string(what) + ": import_direct is the live dispatch's (B)");
}

void unit() {
    CPUContext live, saved;
    live.instruction_count = 777;
    live.import_tls = &g_tls_b;
    live.import_direct = kDirectB;
    live.gpr[3] = 1;
    saved.instruction_count = 5;
    saved.import_tls = &g_tls_a;
    saved.import_direct = kDirectA;
    saved.gpr[3] = 2;
    saved.pc = 0x1234;
    Machine::restore_guest_context(live, saved);
    test::require(live.instruction_count == 777 && live.import_tls == &g_tls_b && live.import_direct == kDirectB,
                  "unit: count + host fields kept");
    test::require(live.gpr[3] == 2 && live.pc == 0x1234, "unit: guest state from the snapshot");
    // nxctxkeep: with the word the live dispatch's six chain fields stay too; off, the snapshot's come back.
    static int chain_live, chain_saved;
    for (const int mode : {0, 2, 1}) {
        nwii::runtime::ctxkeep::mode() = mode;
        live.native_instruction_endpoint = 900;
        live.native_executor = kDirectB;
        live.chain_endpoint = 900;
        live.chain_pages = live.chain_pinned = &chain_live;
        live.leaf_jmp = &chain_live;
        saved.native_instruction_endpoint = 10;
        saved.native_executor = kDirectA;
        saved.chain_endpoint = 10;
        saved.chain_pages = saved.chain_pinned = &chain_saved;
        saved.leaf_jmp = &chain_saved;
        Machine::restore_guest_context(live, saved);
        const bool kept = live.native_instruction_endpoint == 900 && live.native_executor == kDirectB &&
                          live.chain_endpoint == 900 && live.chain_pages == &chain_live &&
                          live.chain_pinned == &chain_live && live.leaf_jmp == &chain_live;
        const bool taken = live.native_instruction_endpoint == 10 && live.native_executor == kDirectA &&
                           live.chain_endpoint == 10 && live.chain_pages == &chain_saved &&
                           live.chain_pinned == &chain_saved && live.leaf_jmp == &chain_saved;
        test::require(mode == 1 ? kept : taken, "unit: chain fields, mode " + std::to_string(mode));
    }
    nwii::runtime::ctxkeep::mode() = 0;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "unit" || mode == "all") unit();
    if (mode == "sync" || mode == "all") check(run(false), "sync");
    if (mode == "async" || mode == "all") check(run(true), "async");
    std::puts("restore_host_fields_test OK");
    return 0;
}
