// nxgate (2026-12-23): NWIIU_GX2_GATE=own (runtime/gx2_gate.h) + NWIIU_GATE_HANDOFF on the real HLE gate.
// Pure: classification of the reviewed setters. Machine level (synthetic guest programs on three Cafe cores, as
// guest_cores_test): core 1 (main) calls an own-kind GX2 setter, core 2 calls another own-kind setter (second GX2
// thread -> big gate + GX2 lock fallback), core 0 calls a gated coreinit import whose handler takes the GX2 lock
// the way Gx2Runtime::on_guest_copy does (CopyGuard). All three handlers do a NON-atomic read-modify-write of one
// host counter with a hold window, so a missing lock loses increments. Same counts in modes 1 / 2 / 3, word on and
// off, handoff on and off; with the word on in parallel mode exactly one thread's calls took the GX2-only path.
// Run as `gx2_gate_test <mode> [handoff|plain] [sleep]`.
// revB `sleep`: the own setter (GX2 lock only) and the gated draw (big gate + GX2 lock) also call
// Machine::sleep_host_until (the NWIIU_PACER_UNLOCK_HLE pacer sleep): it used to release the big gate while the GX2
// lock stayed held (relock = GX2 -> big, the reverse of the lock order; the own setter even unlocked a gate it did
// not hold). A watchdog fails the run instead of hanging.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/gate_cost.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/leaf_imports.h"
#include "runtime/machine.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
using nwii::runtime::CPUContext;
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::HleAction;
using nwii::runtime::ImportTarget;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace abi = nwii::runtime::abi;
namespace g2 = nwii::runtime::gx2gate;

void test_classify() {
    test::require(g2::classify("gx2", "GX2SetVertexUniformReg") == g2::kOwn, "uniform reg setter is own");
    test::require(g2::classify("gx2", "GX2SetPixelTexture") == g2::kOwn, "texture setter is own");
    test::require(g2::classify("gx2", "GX2SetBlendControl") == g2::kOwn, "blend setter is own");
    test::require(g2::classify("gx2", "GX2DrawIndexedEx") == g2::kOwnDraw &&
                      g2::classify("gx2", "GX2DirectCallDisplayList") == g2::kOwnDraw,
                  "draws / list calls are the draw tier (own only with NWIIU_GX2_GATE=draw + live render)");
    test::require(g2::classify("gx2", "GX2BeginDisplayListEx") == g2::kGx2 &&
                      g2::classify("gx2", "GX2EndDisplayList") == g2::kGx2,
                  "Begin/EndDisplayList pin the Cafe core: big gate");
    test::require(g2::classify("gx2", "GX2DrawDone") == g2::kGx2, "DrawDone keeps the big gate");
    test::require(g2::classify("gx2", "GX2SwapScanBuffers") == g2::kGx2, "swap keeps the big gate");
    test::require(g2::classify("gx2", "GX2CopyDisplayList") == g2::kGx2, "list copy keeps the big gate");
    test::require(g2::classify("gx2", "GX2SetContextState") == g2::kGx2, "context state keeps the big gate");
    test::require(g2::classify("gx2", "GX2SetPixelSampler") == g2::kOwn, "sampler own without SAMPLER_VALUE");
    test::require(g2::classify("gx2", "GX2SetPixelSampler", true) == g2::kGx2,
                  "sampler gated with SAMPLER_VALUE (maps memory)");
    test::require(g2::classify("coreinit", "memcpy") == g2::kNone, "coreinit is not GX2");
    test::require(g2::classify("coreinit", "GX2SetVertexUniformReg") == g2::kNone, "module decides");
    test::require(g2::classify("gx2", "NXGATE_TEST_OWN_A") == g2::kOwn && g2::classify("gx2", "NXGATE_TEST_DRAW") == g2::kGx2,
                  "test symbols");
}

// nxgate census (NWIIU_NX_LOCK_CENSUS): holder table + line format.
void test_census() {
    namespace gc = nwii::runtime::gatecost;
    test::require(gc::census_on() && gc::on(), "census word read (and implies GATE-COST)");
    std::array<gc::HolderCount, gc::kHolderSlots> t{};
    for (int i = 0; i < 3; ++i) gc::add_holder(t, 0xA, 0x100);
    gc::add_holder(t, 0xB, 0);
    for (uint32_t i = 0; i < gc::kHolderSlots + 5; ++i) gc::add_holder(t, 0xC, 0x1000 + i);
    gc::HolderCount top[3]{};
    const size_t n = gc::top_holders(t, top, 3);
    test::require(n == 3 && top[0].thread == 0xFFFFFFFFu && top[0].n == 8 && top[1].thread == 0xA &&
                      top[1].n == 3,
                  "holders: overflow bucket + top order");
    gc::take_census_line(1, nullptr, nullptr);  // reset
    gc::t_main = true;
    gc::t_thread = 0x1234;
    gc::t_import_pc = 0x2100;
    gc::note_acquired(0, false);  // this thread becomes the recorded holder
    gc::note_released();
    gc::note_contended_start();
    gc::note_contended_start();
    gc::note_slept(5, 2'000'000);
    const std::string line = gc::take_census_line(
        1, [](void*, uint32_t pc) -> const char* { return pc == 0x2100 ? "OSLockMutex" : nullptr; }, nullptr);
    test::require(line.find("main_sleeps=5.0 main_sleep_ms=2.000") != std::string::npos, "census sleeps: " + line);
    test::require(line.find("main_cont=2.0") != std::string::npos, "census contended count: " + line);
    test::require(line.find("holders=00001234:OSLockMutex:100%") != std::string::npos, "census holder: " + line);
    // fable-L4 census v2: hold time per (thread, import), scheduler holds per slot, hold total.
    test::require(line.find(" hold_top=00001234:OSLockMutex:") != std::string::npos, "census hold_top: " + line);
    test::require(line.find(" sched=c0:0.000/0.0,c1:0.000/0.0,c2:0.000/0.0,o0:0.000/0.0") != std::string::npos,
                  "census: an import hold is not a scheduler hold: " + line);
    test::require(line.find(" hold_ms=") != std::string::npos && line.find("gx2gated=") == std::string::npos,
                  "census hold total, no gx2gated without gated gx2 imports: " + line);
    gc::t_import_pc = 0;
    gc::note_acquired(0, false);
    gc::note_released();
    gc::note_contended_start();
    gc::note_gx2_gated(0, true);
    gc::note_gx2_gated(0, true);
    gc::note_gx2_gated(1, false);
    gc::note_gx2_gated(2, false);
    const std::string sched_line = gc::take_census_line(1, nullptr, nullptr);
    test::require(sched_line.find("holders=00001234:sched:100%") != std::string::npos,
                  "census: scheduler holder (pc 0)");
    test::require(sched_line.find(" hold_top=00001234:sched:") != std::string::npos &&
                      sched_line.find(",o0:0.000/0.0") == std::string::npos && sched_line.find("/1.0") != std::string::npos,
                  "census v2: scheduler hold counted in sched= and hold_top: " + sched_line);
    test::require(sched_line.find(" gx2gated=o0:own0.0+2.0,draw1.0+0.0,other1.0+0.0") != std::string::npos,
                  "census v2: gated gx2 imports, immediate + recording: " + sched_line);
    test::require(gc::take_census_line(1, nullptr, nullptr).find(" hold_top=- hold_ms=0.000") != std::string::npos,
                  "census v2: the line resets its tables");
    gc::t_main = false;
    gc::t_thread = 0;
}

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kImports = 0x02100000;
constexpr uint32_t kOwnA = kImports + 0x00, kOwnB = kImports + 0x04, kCopy = kImports + 0x08,
                   kDraw = kImports + 0x0C, kDone = kImports + 0x10;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kBlock = kData + 0x800;

constexpr uint32_t d_form(uint32_t op, uint32_t rt, uint32_t ra, int32_t d) {
    return op << 26 | rt << 21 | ra << 16 | (static_cast<uint32_t>(d) & 0xFFFF);
}
constexpr uint32_t addic_dot(uint32_t rt, uint32_t ra, int32_t v) { return d_form(13, rt, ra, v); }

struct Asm {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    void bl(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC) | 1); }
    void b(uint32_t to) { op(18u << 26 | ((to - here()) & 0x03FFFFFC)); }
    void bne(uint32_t to) { op(16u << 26 | 4u << 21 | 2u << 16 | ((to - here()) & 0xFFFC)); }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        bytes.resize(0x100, 0);
        image.memory.map(base, 0x100, {true, false, true}, bytes);
    }
};

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

uint32_t g_mode = 1;
bool g_sleep = false;

void spin_ns(uint64_t ns) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::nanoseconds(ns)) {}
}

struct Result {
    uint64_t counter = 0, expected = 0, gx2own = 0;
};

Result run_once(bool word_on, uint32_t iters) {
    g2::set_override(word_on ? 1 : 0);
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kData, 0x10000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    // synthetic names (the real ones already have runtime handlers): own prefix -> kOwn, other gx2 -> kGx2
    image.imports.emplace(kOwnA, ImportTarget{"gx2", "NXGATE_TEST_OWN_A"});
    image.imports.emplace(kOwnB, ImportTarget{"gx2", "NXGATE_TEST_OWN_B"});
    image.imports.emplace(kCopy, ImportTarget{"coreinit", "NXGATE_TEST_COPY"});
    image.imports.emplace(kDraw, ImportTarget{"gx2", "NXGATE_TEST_DRAW"});
    image.imports.emplace(kDone, ImportTarget{"test", "Done"});
    // core 1: own setter (owner); core 2: other own setter + a draw (second GX2 thread); core 0: copy hook
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x100}, Asm{kProg + 0x200}};
    const std::array<std::vector<uint32_t>, 3> calls{std::vector<uint32_t>{kCopy}, std::vector<uint32_t>{kOwnA},
                                                     std::vector<uint32_t>{kOwnB, kDraw}};
    for (uint32_t c = 0; c < 3; ++c) {
        auto& a = progs[c];
        const uint32_t loop = a.here();
        for (const uint32_t target : calls[c]) a.bl(target);
        a.op(addic_dot(31, 31, -1));
        a.bne(loop);
        a.b(kDone);
        a.map(image);
    }
    auto machine = std::make_unique<Machine>(image);
    uint64_t counter = 0;  // plain: the locks must order every access
    const auto rmw = [&counter] {
        const uint64_t v = counter;
        spin_ns(300);
        counter = v + 1;
    };
    auto& ex = machine->executor();
    const auto pacer_sleep = [&machine] {
        if (!g_sleep) return;
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        machine->sleep_host_until(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now + std::chrono::microseconds(30)).count());
    };
    ex.register_hle(kOwnA, [&](CPUContext&, GuestMemory&) {
        rmw();
        pacer_sleep();
        return HleAction::return_to_lr;
    });
    ex.register_hle(kOwnB, [&](CPUContext&, GuestMemory&) { rmw(); return HleAction::return_to_lr; });
    ex.register_hle(kDraw, [&](CPUContext&, GuestMemory&) {
        rmw();
        pacer_sleep();
        return HleAction::return_to_lr;
    });
    ex.register_hle(kCopy, [&](CPUContext&, GuestMemory&) {
        const g2::CopyGuard guard;  // as Gx2Runtime::on_guest_copy
        rmw();
        return HleAction::return_to_lr;
    });
    std::atomic<uint32_t> done{0};
    ex.register_hle(kDone, [&](CPUContext&, GuestMemory&) {
        machine->block_current(kBlock + 4 * done.fetch_add(1));
        return HleAction::reschedule;
    });
    for (uint32_t core = 0; core < 3; ++core) {
        const uint32_t thread = core == 1 ? machine->main_thread_address() : kThreadOfCore[core];
        auto& cpu = machine->context(thread);
        cpu.pc = progs[core].base;
        cpu.gpr[31] = iters;
        machine->set_thread_affinity(thread, static_cast<uint8_t>(1u << core));
        if (core != 1) machine->resume_thread(thread);
    }
    auto& totals = nwii::runtime::gatecost::totals();
    // gx2own_cum, not gx2own: the GATE-COST line (every 2 s of wall time) resets the per-slot totals mid-run.
    const uint64_t own_before = totals.gx2own_cum.load();
    const auto stop = machine->run(400'000'000, 64);
    if (stop.category != StopCategory::deadlock || done.load() != 3) machine->dump_threads(std::cerr);
    test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                  "all three cores finish (stop: " + stop.reason + ")");
    Result r;
    r.counter = counter;
    r.expected = uint64_t{iters} * 4;  // core 0: 1 call, core 1: 1, core 2: 2 per turn
    r.gx2own = totals.gx2own_cum.load() - own_before;
    machine.reset();
    return r;
}
}  // namespace

int main(int argc, char** argv) {
    g_mode = argc > 1 ? static_cast<uint32_t>(std::atoi(argv[1])) : 1;
    g2::set_offgate_override(0);  // nxgx2cap: End/Copy keep their kGx2 kind here, whatever the env says
    const bool handoff = argc > 2 && std::strcmp(argv[2], "handoff") == 0;
    g_sleep = argc > 3 && std::strcmp(argv[3], "sleep") == 0;
    if (g_sleep) {
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(60));
            std::fprintf(stderr, "FAIL: gx2_gate_test sleep: no progress in 60 s (gate / GX2 lock deadlock)\n");
            std::_Exit(1);
        }).detach();
    }
    setenv("NWIIU_GUEST_CORES", std::to_string(g_mode).c_str(), 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    setenv("NWIIU_GATE_COST", "1", 1);  // gx2own counters
    if (handoff) setenv("NWIIU_GATE_HANDOFF", "1", 1);
    nwii::runtime::gx2lean::set_mask_for_test(nwii::runtime::gx2lean::kImport);
    nwii::runtime::leafimport::set_override(0);
    setenv("NWIIU_NX_LOCK_CENSUS", "1", 1);
    test_classify();
    test_census();
    constexpr uint32_t kIters = 3000;
    for (const bool on : {false, true}) {
        const Result r = run_once(on, kIters);
        const std::string tag = std::string("mode ") + std::to_string(g_mode) + (handoff ? " handoff" : "") +
                                (on ? " GX2_GATE=own" : " GX2_GATE off");
        std::printf("%s: counter=%llu expected=%llu gx2own=%llu\n", tag.c_str(),
                    static_cast<unsigned long long>(r.counter), static_cast<unsigned long long>(r.expected),
                    static_cast<unsigned long long>(r.gx2own));
        test::require(r.counter == r.expected, tag + ": every locked increment exact");
        if (on && g_mode >= 2)
            test::require(r.gx2own == kIters, tag + ": exactly the owner thread's setter calls skip the big gate");
        else
            test::require(r.gx2own == 0, tag + ": no GX2-only path (word off or cooperative)");
    }
    std::printf("gx2_gate_test mode %u%s%s: ok\n", g_mode, handoff ? " handoff" : "", g_sleep ? " sleep" : "");
    return 0;
}
