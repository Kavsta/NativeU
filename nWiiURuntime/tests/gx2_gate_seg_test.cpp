// fableF2 SEG: NWIIU_GX2_SEG (segmented direct-list replay, gx2_gate.h) on the REAL GX2 handlers, three Cafe cores
// on host threads. Built and run under ThreadSanitizer as well (the same binary, no special mode).
//
//   core 1 (main, GX2 owner)  records list N (uniform + draw) and list D (31 commands: gated commands, own runs of
//                             7 / 8 / 9 / 1, a nested call of N, gated at both ends), then loops GX2CallDisplayList(D)
//                             + an own setter. With SEG the call stays on the GX2 lock; the replay takes the big gate
//                             only for D's three big runs (the 7-run and the 1-run merge into their gated neighbours).
//   core 2                    loops: the gated test command as an immediate import (big gate + GX2 lock), a memcpy of
//                             list N (Gx2Runtime::on_guest_copy edits the list table), and a re-recording of D with the
//                             same commands: its GX2EndDisplayList replaces the entry core 1 may be replaying in a
//                             window (the pin + detached path).
//   core 0                    loops BIG (big gate only) and COPY (big gate + GX2 lock as on_guest_copy takes it).
//
// The gated test command (gx2 NXSEG_TEST_GATED, recorded like any GPU command) does a NON-atomic read-modify-write
// of `big_counter` (shared with BIG: needs the big gate); every draw's renderer event does one of `gx2_counter`
// (shared with COPY: needs the GX2 lock). Checked: exact counters, core 1's draw-marker stream equal to the all-gated
// run, D's run table, exact trades (= big runs per replay), 0 stale memo, seg_foreign only Invalidate-free, modes
// GX2_GATE off/own/draw x SEG off/1/check x DL_MEMO off/1/check (+ REC=1).
// `gx2_gate_seg_test negative big|pin|reval` (not ctests): seg_need_big stays on the GX2 lock -> lost increments;
// pin disabled -> use after free (ASan) / wrong stream; revalidation disabled -> stale memo caught by =check.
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
    using SegStats = Gx2Runtime::SegStats;
    static constexpr uint8_t kSegOwn = Gx2Runtime::kSegOwn, kSegBig = Gx2Runtime::kSegBig,
                             kSegNested = Gx2Runtime::kSegNested;
    static void pin_disabled(bool on) { Gx2Runtime::seg_pin_disabled_for_test().store(on); }
    static void reval_disabled(bool on) { Gx2Runtime::seg_revalidate_disabled_for_test().store(on); }
    static Gx2Runtime::SegStats seg(Gx2Runtime& gx2) { return gx2.seg_stats_; }
    static std::vector<uint8_t> seg_run(Gx2Runtime& gx2, uint32_t list) {
        auto& l = gx2.recorded_display_lists_.at(list);
        if (!l.seg_checked) gx2.seg_build_runs(l);
        return l.seg_run;
    }
    static uint64_t bad(Gx2Runtime& gx2) { return gx2.dl_memo_stats_.bad; }
    static bool known(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.count(list) != 0; }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
namespace g2 = nwii::runtime::gx2gate;

constexpr uint32_t kProg = 0x02000000, kProgSize = 0x1000;
constexpr uint32_t kImports = 0x02100000;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, Gated, Memcpy, Big, Copy, Done, Go, kImportCount };
constexpr uint32_t import_at(uint32_t id) { return kImports + id * 4; }
constexpr uint32_t kData = 0x10000000, kBlock = kData + 0x3000;
constexpr uint32_t kListN = kData + 0x4000, kListD = kListN + 0x400, kListCopy = kListN + 0x1800;
constexpr uint32_t kMarkN = 0x000A0000, kMarkD = 0x000B0000, kMarkC = 0x000C0000;

struct Asm {
    uint32_t base;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    static uint32_t d(uint32_t op, uint32_t a, uint32_t b, uint32_t imm) {
        return op << 26 | a << 21 | b << 16 | (imm & 0xFFFF);
    }
    void li32(uint32_t reg, uint32_t value) {
        op(d(15, reg, 0, value >> 16));
        op(d(24, reg, reg, value));
    }
    void call(uint32_t id, std::initializer_list<uint32_t> args) {
        uint32_t reg = 3;
        for (const uint32_t a : args) li32(reg++, a);
        op(18u << 26 | ((import_at(id) - here()) & 0x03FFFFFC) | 1);
    }
    void loop_to(uint32_t target) {
        op(d(13, 31, 31, static_cast<uint32_t>(-1)));
        op(16u << 26 | 4u << 21 | 2u << 16 | ((target - here()) & 0xFFFC));
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        test::require(bytes.size() <= kProgSize, "program fits");
        bytes.resize(kProgSize, 0);
        image.memory.map(base, kProgSize, {true, false, true}, bytes);
    }
};

// D's commands: 'G' gated, 'U' uniform (own), 'D' draw (own), 'N' nested call of N.
constexpr const char kBodyD[] = "G" "UDUDUDU" "G" "DUDUDUDU" "GG" "DUDUDUDUD" "N" "D" "G";
constexpr size_t kLenD = sizeof(kBodyD) - 1;
// expected run table (merge K = 8): the 7-run and the 1-run before the last G join the gated runs
const std::vector<uint8_t>& expected_runs() {
    static const std::vector<uint8_t> v = [] {
        std::vector<uint8_t> r(kLenD, Gx2RuntimeTestAccess::kSegOwn);
        for (size_t i = 0; i <= 8; ++i) r[i] = Gx2RuntimeTestAccess::kSegBig;
        r[17] = r[18] = Gx2RuntimeTestAccess::kSegBig;
        r[28] = Gx2RuntimeTestAccess::kSegNested;
        r[29] = r[30] = Gx2RuntimeTestAccess::kSegBig;
        return r;
    }();
    return v;
}
constexpr uint32_t kRunsPerReplay = 3;
uint32_t count_in_d(char c) {
    uint32_t n = 0;
    for (size_t i = 0; i < kLenD; ++i) n += kBodyD[i] == c;
    return n;
}

void emit_body_d(Asm& a) {
    for (size_t i = 0; i < kLenD; ++i) {
        switch (kBodyD[i]) {
        case 'G': a.call(Gated, {0}); break;
        case 'U': a.call(UniformReg, {0, 4, kData + 0x500}); break;
        case 'D': a.call(DrawEx, {4, 3, 0, 1}); break;
        case 'N': a.call(Call, {kListN, 8}); break;
        }
    }
}

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

void spin_ns(uint64_t ns) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::nanoseconds(ns)) {}
}

struct Result {
    uint64_t gx2_counter{}, big_counter{}, wrong_marker{}, draws{};
    uint64_t stream_hash{1469598103934665603ull};
    Gx2RuntimeTestAccess::SegStats seg{};
    std::vector<uint8_t> runs;
    uint64_t memo_bad{};
    uint32_t final_uniform0{}, final_uniform4{};
};

struct Mode {
    int level, seg, rec;
    const char* memo;
};

Result run_once(const Mode& m, uint32_t iters) {
    g2::set_override(m.level);
    g2::set_seg_override(m.seg);
    g2::set_rec_override(m.rec);
    if (m.memo != nullptr) setenv("NWIIU_NX_DL_MEMO", m.memo, 1);
    else unsetenv("NWIIU_NX_DL_MEMO");
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    image.memory.map(kData, 0x10000, {true, true, false});
    image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
    constexpr std::array<std::pair<const char*, const char*>, kImportCount> names{{
        {"gx2", "GX2BeginDisplayListEx"}, {"gx2", "GX2EndDisplayList"}, {"gx2", "GX2CallDisplayList"},
        {"gx2", "GX2DrawEx"}, {"gx2", "GX2SetVertexUniformReg"}, {"gx2", "NXSEG_TEST_GATED"},
        {"coreinit", "memcpy"}, {"coreinit", "NXSEG_TEST_BIG"}, {"coreinit", "NXSEG_TEST_COPY"}, {"test", "Done"},
        {"coreinit", "NXSEG_TEST_GO"}}};
    for (uint32_t i = 0; i < kImportCount; ++i)
        image.imports.emplace(import_at(i), ImportTarget{names[i].first, names[i].second});
    for (uint32_t i = 0; i < 4; ++i) {
        image.memory.write32(kData + 0x400 + i * 4, kMarkN + i, 0);
        image.memory.write32(kData + 0x500 + i * 4, kMarkD + i, 0);
        image.memory.write32(kData + 0x600 + i * 4, kMarkC + i, 0);
    }
    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + kProgSize}, Asm{kProg + 2 * kProgSize}};
    {   // core 0
        auto& a = progs[0];
        const uint32_t loop = a.here();
        a.call(Big, {});
        a.call(Copy, {});
        a.loop_to(loop);
        a.call(Done, {});
    }
    {   // core 1: GX2 owner
        auto& a = progs[1];
        a.call(UniformReg, {8, 4, kData + 0x600});  // owns the GX2 fast path
        a.call(Begin, {kListN, 0x400});
        a.call(UniformReg, {0, 4, kData + 0x400});
        a.call(DrawEx, {4, 3, 0, 1});
        a.call(End, {kListN});
        a.call(Begin, {kListD, 0x400});
        emit_body_d(a);
        a.call(End, {kListD});
        a.call(Go, {});
        const uint32_t loop = a.here();
        a.call(Call, {kListD, static_cast<uint32_t>(kLenD * 4)});
        a.call(UniformReg, {4, 4, kData + 0x600});
        a.loop_to(loop);
        a.call(Done, {});
    }
    {   // core 2: gated import, table edit, re-record D (End on a list in replay)
        auto& a = progs[2];
        const uint32_t loop = a.here();
        a.call(Gated, {0});
        a.call(Memcpy, {kListCopy, kListN, 8});
        a.call(Begin, {kListD, 0x400});
        emit_body_d(a);
        a.call(End, {kListD});
        a.loop_to(loop);
        a.call(Done, {});
    }
    for (const auto& a : progs) a.map(image);

    auto machine = std::make_unique<Machine>(image);
    auto& cafe = machine->cafe_runtime();
    auto& gx2 = cafe.gx2();
    Result r;
    const auto rmw = [](uint64_t& counter) {
        const uint64_t v = counter;
        spin_ns(200);
        counter = v + 1;
    };
    // the gated GPU command: registered late through CafeRuntime (record wrapper + display-list handler)
    cafe.register_handler("gx2", "NXSEG_TEST_GATED", [&](CPUContext&, GuestMemory&) {
        rmw(r.big_counter);
        return HleAction::return_to_lr;
    });
    struct Events {
        Result* r;
        decltype(rmw)* rmw;
    } events{&r, &rmw};
    gx2.attach_event_callback(&events, [](void* context, Gx2Event event, const Gx2State& state) {
        if (event != Gx2Event::draw) return;
        auto& e = *static_cast<Events*>(context);
        const uint32_t marker = state.uniforms.vertex()[0];
        (*e.rmw)(e.r->gx2_counter);
        ++e.r->draws;
        if (marker != kMarkN && marker != kMarkD) ++e.r->wrong_marker;
        e.r->stream_hash = (e.r->stream_hash ^ marker) * 1099511628211ull;
    });
    std::atomic<uint64_t> submitted{0};
    gx2.set_async_render([](int) {}, [] {});
    gx2.set_render_live([&] { return submitted.load(); }, [](uint64_t, int) {},
                        [](const Gx2SurfaceOp&) { return false; });
    auto& ex = machine->executor();
    ex.register_hle(import_at(Gated), *cafe.find_handler("gx2", "NXSEG_TEST_GATED"));
    ex.register_hle(import_at(Big), [&](CPUContext&, GuestMemory&) {
        rmw(r.big_counter);
        return HleAction::return_to_lr;
    });
    ex.register_hle(import_at(Copy), [&](CPUContext&, GuestMemory&) {
        const g2::CopyGuard guard;
        rmw(r.gx2_counter);
        return HleAction::return_to_lr;
    });
    ex.register_hle(import_at(Go), [&](CPUContext&, GuestMemory&) {
        machine->resume_thread(kThreadOfCore[0]);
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
    }
    const auto stop = machine->run(4'000'000'000, 64);
    if (stop.category != StopCategory::deadlock || done.load() != 3) machine->dump_threads(std::cerr);
    test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                  "all three cores finish (stop: " + stop.reason + ")");
    test::require(Gx2RuntimeTestAccess::known(gx2, kListCopy), "the copy hook edited the list table");
    r.seg = Gx2RuntimeTestAccess::seg(gx2);
    r.runs = Gx2RuntimeTestAccess::seg_run(gx2, kListD);
    r.memo_bad = Gx2RuntimeTestAccess::bad(gx2);
    r.final_uniform0 = gx2.state().uniforms.vertex()[0];
    r.final_uniform4 = gx2.state().uniforms.vertex()[4];
    machine.reset();
    unsetenv("NWIIU_NX_DL_MEMO");
    g2::set_seg_override(-1);
    g2::set_rec_override(-1);
    return r;
}

std::string tag_of(const Mode& m) {
    return std::string("GX2_GATE=") + (m.level == 0 ? "off" : m.level == 1 ? "own" : "draw") +
           " SEG=" + (m.seg == 0 ? "off" : m.seg == 1 ? "1" : "check") + " REC=" + (m.rec ? "1" : "off") +
           " DL_MEMO=" + (m.memo ? m.memo : "off");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string negative = argc > 2 && std::strcmp(argv[1], "negative") == 0 ? argv[2] : "";
    setenv("NWIIU_GUEST_CORES", "3", 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    setenv("NWIIU_GATE_COST", "1", 1);
    setenv("NWIIU_GATE_HANDOFF", "1", 1);
    gx2lean::set_mask_for_test(gx2lean::kImport);
    leafimport::set_override(0);
#if defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
    constexpr uint32_t kIters = 400;
#else
    constexpr uint32_t kIters = 1500;
#endif
#else
    constexpr uint32_t kIters = 1500;
#endif
    const uint32_t gated_d = count_in_d('G'), draws_d = count_in_d('D');
    const uint64_t want_big = uint64_t{kIters} * gated_d + 2ull * kIters;  // replays + core 2 import + core 0 BIG
    const uint64_t want_draws = uint64_t{kIters} * (draws_d + 1);          // D's draws + N's draw per replay
    const uint64_t want_gx2 = want_draws + kIters;                           // + core 0 COPY
    const Result ref = run_once({0, 0, 0, nullptr}, kIters);
    test::require(ref.big_counter == want_big && ref.gx2_counter == want_gx2 && ref.draws == want_draws &&
                      ref.wrong_marker == 0,
                  "reference run exact");
    if (!negative.empty()) {
        const Mode m{2, 2, 0, "check"};
        if (negative == "big") g2::seg_big_disabled_for_test().store(true);
        else if (negative == "pin") Gx2RuntimeTestAccess::pin_disabled(true);
        else if (negative == "reval") Gx2RuntimeTestAccess::reval_disabled(true);
        else test::require(false, "negative big|pin|reval");
        uint64_t caught = 0;
        for (int round = 0; round < 3; ++round) {
            const Result r = run_once(m, kIters);
            const uint64_t c = (r.big_counter != want_big) + (r.gx2_counter != want_gx2) +
                               (r.stream_hash != ref.stream_hash) + r.seg.stale_memo + r.memo_bad;
            std::printf("negative %s round %d: big_counter=%llu/%llu gx2_counter=%llu/%llu stream %s stale_memo=%llu "
                        "detached=%llu memo_bad=%llu\n",
                        negative.c_str(), round, static_cast<unsigned long long>(r.big_counter),
                        static_cast<unsigned long long>(want_big), static_cast<unsigned long long>(r.gx2_counter),
                        static_cast<unsigned long long>(want_gx2), r.stream_hash == ref.stream_hash ? "same" : "DIFF",
                        static_cast<unsigned long long>(r.seg.stale_memo),
                        static_cast<unsigned long long>(r.seg.detached), static_cast<unsigned long long>(r.memo_bad));
            caught += c;
        }
        test::require(caught != 0, "negative " + negative + ": the detector fires");
        std::printf("gx2_gate_seg_test negative %s: ok (the detector works)\n", negative.c_str());
        return 0;
    }
    test::require(ref.runs == expected_runs(), "D's run table (merge K = 8, nested calls never merged)");
    const Mode modes[] = {
        {1, 0, 0, nullptr},  {2, 0, 0, nullptr}, {2, 1, 0, nullptr}, {2, 2, 0, nullptr}, {1, 1, 0, nullptr},
        {2, 1, 0, "1"},      {2, 2, 0, "check"}, {2, 1, 1, nullptr}, {2, 2, 1, "check"}, {0, 1, 0, "1"},
    };
    uint64_t detached_total = 0;
    for (const Mode& m : modes) {
        const Result r = run_once(m, kIters);
        const std::string tag = tag_of(m);
        const bool seg_on = m.level == 2 && m.seg != 0;
        std::printf("%s: big=%llu gx2=%llu draws=%llu stream=%s seg lists=%llu runs=%llu trades=%llu (try=%llu "
                    "window=%llu) yields=%llu detached=%llu foreign=%llu stale=%llu memo_bad=%llu\n",
                    tag.c_str(), static_cast<unsigned long long>(r.big_counter),
                    static_cast<unsigned long long>(r.gx2_counter), static_cast<unsigned long long>(r.draws),
                    r.stream_hash == ref.stream_hash ? "same" : "DIFF", static_cast<unsigned long long>(r.seg.lists),
                    static_cast<unsigned long long>(r.seg.runs), static_cast<unsigned long long>(r.seg.trades),
                    static_cast<unsigned long long>(r.seg.trade_try),
                    static_cast<unsigned long long>(r.seg.trade_window), static_cast<unsigned long long>(r.seg.yields),
                    static_cast<unsigned long long>(r.seg.detached), static_cast<unsigned long long>(r.seg.foreign),
                    static_cast<unsigned long long>(r.seg.stale_memo), static_cast<unsigned long long>(r.memo_bad));
        test::require(r.big_counter == want_big, tag + ": big-gate work exact (gated commands vs BIG)");
        test::require(r.gx2_counter == want_gx2, tag + ": GX2-lock work exact (draws vs COPY)");
        test::require(r.draws == want_draws && r.wrong_marker == 0 && r.stream_hash == ref.stream_hash,
                      tag + ": core 1's draw stream equals the all-gated run");
        test::require(r.final_uniform0 == ref.final_uniform0 && r.final_uniform4 == ref.final_uniform4,
                      tag + ": final uniform registers");
        test::require(r.memo_bad == 0 && r.seg.stale_memo == 0, tag + ": memo clean, no stale memo");
        if (seg_on) {
            test::require(r.seg.lists == uint64_t{kIters} * 2, tag + ": D and N replayed segmented");
            test::require(r.seg.runs == uint64_t{kIters} * kRunsPerReplay &&
                              r.seg.trades == r.seg.runs && r.seg.trade_try + r.seg.trade_window == r.seg.trades,
                          tag + ": trades = big runs of the run table");
            detached_total += r.seg.detached;
        } else {
            test::require(r.seg.lists == 0 && r.seg.trades == 0, tag + ": no segmented replay");
        }
    }
    std::printf("detached replays (all SEG modes): %llu\n", static_cast<unsigned long long>(detached_total));
    test::require(detached_total != 0, "the detached path (End on a list in replay) was taken");
    std::printf("gx2_gate_seg_test: ok\n");
    return 0;
}
