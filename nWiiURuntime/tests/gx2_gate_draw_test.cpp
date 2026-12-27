// nxL3: NWIIU_GX2_GATE=draw (gx2_gate.h, draw tier) on the REAL GX2 handlers, three Cafe cores on host threads.
// Built and run under ThreadSanitizer as well (the same binary, no special mode).
//
//   core 1 (main, GX2 owner)  records list A (uniform + draw: own/draw tier only) and list B (uniform + a gated
//                             GX2 command + draw), then loops: GX2CallDisplayList(A), GX2CallDisplayList(B),
//                             an own setter. With the draw tier A is replayed on the GX2 lock alone; B holds a
//                             command outside the tier, so the call trades up to the big gate first
//                             (gx2gate::escalate_to_big).
//   core 2 (second GX2 thread) loops: GX2SetVertexUniformReg (own kind from a foreign thread: big gate + GX2 lock,
//                             writes the same Gx2State the replays write) and coreinit memcpy of list A's bytes to
//                             another address (Gx2Runtime::on_guest_copy: inserts / erases recorded lists while
//                             core 1 looks lists up and replays them).
//   core 0                    loops two gated coreinit imports: BIG (big gate only) and COPY (big gate + the GX2
//                             lock, as on_guest_copy takes it).
//
// The renderer event of every replayed draw runs on core 1 inside the replay. It does NON-atomic read-modify-write
// of host counters with a hold window: `gx2_counter` for every draw (shared with COPY: needs the GX2 lock) and
// `big_counter` for list B's draws (shared with BIG: needs the big gate). A missing lock loses increments, and
// TSan reports the race. Checked: exact counters, the uniform registers each replay set, escalations == calls of
// B, GX2-only acquisitions as expected, in modes off / own / draw, NWIIU_NX_DL_MEMO off and on.
// `gx2_gate_draw_test negative` (not a ctest): the trade-up disabled -> big_counter must lose increments.
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/gate_cost.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_runtime.h"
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
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static uint64_t escalations(Gx2Runtime& gx2) { return gx2.dl_memo_stats_.gate_escalations; }
    static uint64_t skips(Gx2Runtime& gx2) { return gx2.dl_memo_stats_.skip_lists; }
    static uint64_t bad(Gx2Runtime& gx2) { return gx2.dl_memo_stats_.bad; }
    static bool known(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.count(list) != 0; }
    static bool gate_big(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.at(list).gate_big; }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
namespace g2 = nwii::runtime::gx2gate;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kImports = 0x02100000;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, Invalidate, Memcpy, Big, Copy, Done, Go, kImportCount };
constexpr uint32_t import_at(uint32_t id) { return kImports + id * 4; }
constexpr uint32_t kData = 0x10000000, kBlock = kData + 0x3000;
constexpr uint32_t kListA = kData + 0x4000, kListB = kListA + 0x800, kListCopy = kListA + 0x1800;
constexpr uint32_t kMarkA = 0x000A0000, kMarkB = 0x000B0000;

struct Asm {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    static uint32_t d(uint32_t op, uint32_t a, uint32_t b, uint32_t imm) {
        return op << 26 | a << 21 | b << 16 | (imm & 0xFFFF);
    }
    void li32(uint32_t reg, uint32_t value) {
        op(d(15, reg, 0, value >> 16));   // addis reg, 0, hi
        op(d(24, reg, reg, value));       // ori reg, reg, lo
    }
    void call(uint32_t id, std::initializer_list<uint32_t> args) {
        uint32_t reg = 3;
        for (const uint32_t a : args) li32(reg++, a);
        op(18u << 26 | ((import_at(id) - here()) & 0x03FFFFFC) | 1);  // bl
    }
    void loop_to(uint32_t target) {
        op(d(13, 31, 31, static_cast<uint32_t>(-1)));                 // addic. r31, r31, -1
        op(16u << 26 | 4u << 21 | 2u << 16 | ((target - here()) & 0xFFFC));  // bne
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        test::require(bytes.size() <= 0x400, "program fits");
        bytes.resize(0x400, 0);
        image.memory.map(base, 0x400, {true, false, true}, bytes);
    }
};

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

void spin_ns(uint64_t ns) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::nanoseconds(ns)) {}
}

struct Result {
    uint64_t gx2_counter{}, big_counter{}, draws_a{}, draws_b{}, wrong_marker{};
    uint64_t gx2own{}, escalations{}, skips{}, bad{};
    bool b_is_big{};
};

Result run_once(int level, uint32_t iters, const char* memo) {
    g2::set_override(level);
    if (memo != nullptr) setenv("NWIIU_NX_DL_MEMO", memo, 1);
    else unsetenv("NWIIU_NX_DL_MEMO");
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kData, 0x10000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    constexpr std::array<std::pair<const char*, const char*>, kImportCount> names{{
        {"gx2", "GX2BeginDisplayListEx"}, {"gx2", "GX2EndDisplayList"}, {"gx2", "GX2CallDisplayList"},
        {"gx2", "GX2DrawEx"}, {"gx2", "GX2SetVertexUniformReg"}, {"gx2", "GX2Invalidate"},
        {"coreinit", "memcpy"}, {"coreinit", "NXL3_TEST_BIG"}, {"coreinit", "NXL3_TEST_COPY"}, {"test", "Done"},
        {"coreinit", "NXL3_TEST_GO"}}};
    for (uint32_t i = 0; i < kImportCount; ++i)
        image.imports.emplace(import_at(i), ImportTarget{names[i].first, names[i].second});
    for (uint32_t i = 0; i < 4; ++i) {
        image.memory.write32(kData + 0x400 + i * 4, kMarkA + i, 0);
        image.memory.write32(kData + 0x500 + i * 4, kMarkB + i, 0);
        image.memory.write32(kData + 0x600 + i * 4, 0x00C00000 + i, 0);
    }

    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x400}, Asm{kProg + 0x800}};
    {   // core 0
        auto& a = progs[0];
        const uint32_t loop = a.here();
        a.call(Big, {});
        a.call(Copy, {});
        a.loop_to(loop);
        a.call(Done, {});
    }
    {   // core 1: the GX2 owner
        auto& a = progs[1];
        a.call(UniformReg, {0, 4, kData + 0x600});  // first own-kind call: this thread owns the GX2 fast path
        a.call(Go, {});                             // only now core 2 (the foreign GX2 thread) starts
        a.call(Begin, {kListA, 0x400});
        a.call(UniformReg, {0, 4, kData + 0x400});
        a.call(DrawEx, {4, 3, 0, 1});
        a.call(End, {kListA});
        a.call(Begin, {kListB, 0x400});
        a.call(UniformReg, {0, 4, kData + 0x500});
        a.call(Invalidate, {0, 0, 0});  // mode 0: a no-op, but an import outside the own/draw tier
        a.call(DrawEx, {4, 3, 0, 1});
        a.call(End, {kListB});
        const uint32_t loop = a.here();
        a.call(Call, {kListA, 0x400});
        a.call(Call, {kListB, 0x400});
        a.call(UniformReg, {4, 4, kData + 0x600});
        a.loop_to(loop);
        a.call(Done, {});
    }
    {   // core 2: a second GX2 thread + list-table edits through the copy hook
        auto& a = progs[2];
        const uint32_t loop = a.here();
        a.call(UniformReg, {8, 4, kData + 0x600});
        a.call(Memcpy, {kListCopy, kListA, 8});  // list A is two 4-byte command tokens
        a.loop_to(loop);
        a.call(Done, {});
    }
    for (const auto& a : progs) a.map(image);

    auto machine = std::make_unique<Machine>(image);
    auto& gx2 = machine->cafe_runtime().gx2();
    Result r;
    // plain counters: the locks must order every access
    const auto rmw = [](uint64_t& counter) {
        const uint64_t v = counter;
        spin_ns(200);
        counter = v + 1;
    };
    struct Events {
        Result* r;
        decltype(rmw)* rmw;
    } events{&r, &rmw};
    gx2.attach_event_callback(&events, [](void* context, Gx2Event, const Gx2State& state) {
        auto& e = *static_cast<Events*>(context);
        const uint32_t marker = state.uniforms.vertex()[0];
        (*e.rmw)(e.r->gx2_counter);
        if (marker == kMarkB) {
            (*e.rmw)(e.r->big_counter);
            ++e.r->draws_b;
        } else if (marker == kMarkA) {
            ++e.r->draws_a;
        } else {
            ++e.r->wrong_marker;
        }
    });
    std::atomic<uint64_t> submitted{0};
    gx2.set_async_render([](int) {}, [] {});
    gx2.set_render_live([&] { return submitted.load(); }, [](uint64_t, int) {},
                        [](const Gx2SurfaceOp&) { return false; });
    test::require(gx2.render_live(), "live render thread model");

    auto& ex = machine->executor();
    ex.register_hle(import_at(Big), [&](CPUContext&, GuestMemory&) {
        rmw(r.big_counter);
        return HleAction::return_to_lr;
    });
    ex.register_hle(import_at(Copy), [&](CPUContext&, GuestMemory&) {
        const g2::CopyGuard guard;  // as Gx2Runtime::on_guest_copy
        rmw(r.gx2_counter);
        return HleAction::return_to_lr;
    });
    ex.register_hle(import_at(Go), [&](CPUContext&, GuestMemory&) {
        machine->resume_thread(kThreadOfCore[2]);
        return HleAction::return_to_lr;
    });
    std::atomic<uint32_t> done{0};
    ex.register_hle(import_at(Done), [&](CPUContext&, GuestMemory&) {
        machine->block_current(kBlock + 4 * done.fetch_add(1));
        return HleAction::reschedule;
    });
    for (uint32_t core = 0; core < 3; ++core) {
        const uint32_t thread = core == 1 ? machine->main_thread_address() : kThreadOfCore[core];
        auto& cpu = machine->context(thread);
        cpu.pc = progs[core].base;
        cpu.gpr[31] = iters;
        machine->set_thread_affinity(thread, static_cast<uint8_t>(1u << core));
        if (core == 0) machine->resume_thread(thread);
    }
    auto& totals = gatecost::totals();
    // gx2own_cum, not gx2own: the GATE-COST line (every 2 s of wall time) resets the per-slot totals mid-run.
    const uint64_t own_before = totals.gx2own_cum.load();
    const auto stop = machine->run(2'000'000'000, 64);
    if (stop.category != StopCategory::deadlock || done.load() != 3) machine->dump_threads(std::cerr);
    test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                  "all three cores finish (stop: " + stop.reason + ")");
    r.gx2own = totals.gx2own_cum.load() - own_before;
    r.escalations = Gx2RuntimeTestAccess::escalations(gx2);
    r.skips = Gx2RuntimeTestAccess::skips(gx2);
    r.bad = Gx2RuntimeTestAccess::bad(gx2);
    r.b_is_big = Gx2RuntimeTestAccess::gate_big(gx2, kListB) && !Gx2RuntimeTestAccess::gate_big(gx2, kListA);
    test::require(Gx2RuntimeTestAccess::known(gx2, kListCopy), "the copy hook edited the list table (copy of list A)");
    test::require(gx2.state().uniforms.vertex()[4] == 0x00C00000 && gx2.state().uniforms.vertex()[8] == 0x00C00000,
                  "both threads' direct setters landed");
    machine.reset();
    unsetenv("NWIIU_NX_DL_MEMO");
    return r;
}
}  // namespace

int main(int argc, char** argv) {
    const bool negative = argc > 1 && std::strcmp(argv[1], "negative") == 0;
    setenv("NWIIU_GUEST_CORES", "3", 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    setenv("NWIIU_GATE_COST", "1", 1);  // gx2own counters
    setenv("NWIIU_GATE_HANDOFF", "1", 1);
    gx2lean::set_mask_for_test(gx2lean::kImport);
    leafimport::set_override(0);
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    constexpr uint32_t kIters = 400;
#else
    constexpr uint32_t kIters = 3000;
#endif
#else
    constexpr uint32_t kIters = 3000;
#endif
    if (negative) {
        g2::escalation_disabled_for_test().store(true);
        const Result r = run_once(2, kIters, nullptr);
        std::printf("negative control (no trade-up): big_counter=%llu expected=%llu escalations=%llu\n",
                    static_cast<unsigned long long>(r.big_counter), static_cast<unsigned long long>(2ull * kIters),
                    static_cast<unsigned long long>(r.escalations));
        test::require(r.escalations == 0 && r.big_counter < 2ull * kIters,
                      "without the trade-up list B's gated work races the big gate (lost increments)");
        std::printf("gx2_gate_draw_test negative: ok (the detector works)\n");
        return 0;
    }
    for (const char* memo : {(const char*)nullptr, "1", "check"}) {
        for (const int level : {0, 1, 2}) {
            const Result r = run_once(level, kIters, memo);
            const std::string tag = std::string("GX2_GATE=") + (level == 0 ? "off" : level == 1 ? "own" : "draw") +
                                    " DL_MEMO=" + (memo ? memo : "off");
            std::printf("%s: gx2_counter=%llu big_counter=%llu draws A/B=%llu/%llu gx2own=%llu escalations=%llu "
                        "skips=%llu\n", tag.c_str(), static_cast<unsigned long long>(r.gx2_counter),
                        static_cast<unsigned long long>(r.big_counter), static_cast<unsigned long long>(r.draws_a),
                        static_cast<unsigned long long>(r.draws_b), static_cast<unsigned long long>(r.gx2own),
                        static_cast<unsigned long long>(r.escalations), static_cast<unsigned long long>(r.skips));
            test::require(r.draws_a == kIters && r.draws_b == kIters && r.wrong_marker == 0,
                          tag + ": every replayed draw saw the registers its own list set");
            test::require(r.gx2_counter == 3ull * kIters, tag + ": GX2-lock work exact (replays vs copy hook)");
            test::require(r.big_counter == 2ull * kIters, tag + ": big-gate work exact (list B vs a gated import)");
            test::require(r.bad == 0, tag + ": memo compares clean");
            if (memo != nullptr) test::require(r.skips >= 2ull * kIters - 2, tag + ": replays after the first skip");
            // own calls of core 1: 1 + 2 recorded setters + kIters loop setters (+ 2 recorded draws and
            // 2 * kIters list calls with the draw tier; a call of B counts before it trades up)
            const uint64_t own = 3 + kIters;  // (recorded setters take the same gate path as executed ones)
            if (level == 0) test::require(r.gx2own == 0 && r.escalations == 0, tag + ": everything on the big gate");
            if (level == 1) test::require(r.gx2own == own && r.escalations == 0, tag + ": setters only");
            if (level == 2) {
                test::require(r.b_is_big, tag + ": list B is flagged, list A is not");
                test::require(r.escalations == kIters, tag + ": every call of B traded up");
                test::require(r.gx2own == own + 2 + 2ull * kIters, tag + ": draws and list calls on the GX2 lock");
            }
        }
    }
    std::printf("gx2_gate_draw_test: ok\n");
    return 0;
}
