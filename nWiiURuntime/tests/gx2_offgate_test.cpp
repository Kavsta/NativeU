// nxgx2cap NWIIU_NX_GX2_OFFGATE (gx2_gate.h): GX2EndDisplayList / GX2CopyDisplayList of any thread on the GX2 lock
// alone, on the REAL GX2 handlers, three Cafe cores on host threads. Built and run under ThreadSanitizer as well.
//
//   core 0   loop: Begin(L0), own setter, GX2CopyDisplayList(F) (COPY_REPLAY: appends F's commands into L0), draw,
//            End(L0), check End's size (F is 2 or 3 commands: never a torn mix).
//   core 2   same with list Q, whose GUEST buffer holds a PM4 IT_SET_RESOURCE uniform-block packet: the Copy's PM4
//            patch (NWIIU_DL_PATCH_SHADERS) records a GX2SetVertexUniformBlock first, so this Copy must trade up.
//   core 1   (GX2 owner) loop: Call(F); re-record F as version B (3 commands); Call(F); re-record F as version A
//            (2 commands); record S, overwrite S's guest buffer with coreinit memcpy (on_guest_copy drops S),
//            Call(S) (must replay nothing); own setter + draw.
//
// Checked against the all-gated reference: core 1's draw sequence (markers) is identical; End sizes are always one
// of the legal values; the final L0 / L2 recordings have the legal shape (L2 byte-identical to the reference);
// no draw of the dropped list S; offgate counters (takes, trades = Ends that unpin + traded Copies, pm4 = core 2's
// Copies only). Modes: GX2_GATE off/own/draw × OFFGATE off/1 × REC / SEG / DL_MEMO. `save`: save state at a run
// boundary while core 0 records, continue with the word on and off: identical draws, legal sizes.
// `negative`: the PM4 trade-up skipped (offgate_skip_pm4_for_test) -> L2 sizes / content differ (the detector).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/gate_cost.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_runtime.h"
#include "runtime/leaf_imports.h"
#include "runtime/machine.h"
#include "runtime/savestate.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    using Commands = std::vector<Gx2Runtime::RecordedDisplayListCommand>;
    static bool known(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.count(list) != 0; }
    static Commands commands(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.at(list).commands; }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
namespace g2 = nwii::runtime::gx2gate;
namespace savestate = nwii::runtime::savestate;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kImports = 0x02100000;
enum : uint32_t { Begin, End, Call, Copy, DrawEx, UniformReg, Memcpy, Check0, Check2, Done, Go, Yield, kImportCount };
constexpr uint32_t import_at(uint32_t id) { return kImports + id * 4; }
constexpr uint32_t kData = 0x10000000, kBlock = kData + 0x3000;
constexpr uint32_t kListF = kData + 0x4000, kListQ = kData + 0x4400, kListS = kData + 0x4800;
constexpr uint32_t kList0 = kData + 0x4C00, kList2 = kData + 0x5000;
constexpr uint32_t kUbo = kData + 0xA00;  // the PM4 packet's uniform block
constexpr uint32_t kMarkF = 0x000F0000, kMarkC = 0x000C0000, kMark0 = 0x00D00000, kMark2 = 0x00E00000,
                   kMarkS = 0x00500000;
constexpr uint32_t kToken = 4;  // kDisplayListCommandTokenSize

struct Asm {
    uint32_t base, cap;
    std::vector<uint32_t> words;
    uint32_t here() const { return base + static_cast<uint32_t>(words.size()) * 4; }
    void op(uint32_t w) { words.push_back(w); }
    static uint32_t d(uint32_t op, uint32_t a, uint32_t b, uint32_t imm) {
        return op << 26 | a << 21 | b << 16 | (imm & 0xFFFF);
    }
    void li32(uint32_t reg, uint32_t value) {
        op(d(15, reg, 0, value >> 16));  // addis reg, 0, hi
        op(d(24, reg, reg, value));      // ori reg, reg, lo
    }
    void call(uint32_t id, std::initializer_list<uint32_t> args) {
        uint32_t reg = 3;
        for (const uint32_t a : args) li32(reg++, a);
        op(18u << 26 | ((import_at(id) - here()) & 0x03FFFFFC) | 1);  // bl
    }
    void loop_to(uint32_t target) {
        op(d(13, 31, 31, static_cast<uint32_t>(-1)));                         // addic. r31, r31, -1
        op(16u << 26 | 4u << 21 | 2u << 16 | ((target - here()) & 0xFFFC));  // bne
    }
    void map(ExecutionImage& image) const {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words)
            for (int s = 24; s >= 0; s -= 8) bytes.push_back(static_cast<uint8_t>(w >> s));
        test::require(bytes.size() <= cap, "program fits");
        bytes.resize(cap, 0);
        image.memory.map(base, cap, {true, false, true}, bytes);
    }
};

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

struct Mode {
    int level, offgate, rec, seg;
    const char* memo;
    std::string tag() const {
        return std::string("GX2_GATE=") + (level == 0 ? "off" : level == 1 ? "own" : "draw") +
               " OFFGATE=" + std::to_string(offgate) + " REC=" + std::to_string(rec) + " SEG=" + std::to_string(seg) +
               " DL_MEMO=" + (memo ? memo : "off");
    }
};

struct Result {
    std::vector<uint32_t> draws;  // core 1's draw markers in order
    uint64_t wrong{}, size_bad{}, size0[2]{}, size2{};
    uint64_t takes{}, trades{}, pm4{};
    Gx2RuntimeTestAccess::Commands list0, list2;
    bool done{};
};

void apply(const Mode& m) {
    g2::set_override(m.level);
    g2::set_offgate_override(m.offgate);
    g2::set_rec_override(m.rec);
    g2::set_seg_override(m.seg);
    if (m.memo != nullptr) setenv("NWIIU_NX_DL_MEMO", m.memo, 1);
    else unsetenv("NWIIU_NX_DL_MEMO");
}
void reset_words() {
    g2::set_offgate_override(-1);
    g2::set_rec_override(-1);
    g2::set_seg_override(-1);
    unsetenv("NWIIU_NX_DL_MEMO");
}

struct World {
    ExecutionImage image;  // the Machine keeps a reference
    std::unique_ptr<Machine> machine;
    Result r;
    std::atomic<uint64_t> size_bad{0}, size0_a{0}, size0_b{0}, size2{0};
    std::atomic<uint32_t> done{0};
    std::atomic<uint64_t> submitted{0};
    uint64_t takes0{}, trades0{}, pm40{};

    void build(uint32_t iters) {
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kData, 0x10000, {true, true, false});
        image.memory.map(0x4FFF0000, 0x10000, {true, true, false});
        constexpr std::array<std::pair<const char*, const char*>, kImportCount> names{{
            {"gx2", "GX2BeginDisplayListEx"}, {"gx2", "GX2EndDisplayList"}, {"gx2", "GX2CallDisplayList"},
            {"gx2", "GX2CopyDisplayList"}, {"gx2", "GX2DrawEx"}, {"gx2", "GX2SetVertexUniformReg"},
            {"coreinit", "memcpy"}, {"coreinit", "NXOFF_TEST_SIZE0"}, {"coreinit", "NXOFF_TEST_SIZE2"},
            {"test", "Done"}, {"coreinit", "NXOFF_TEST_GO"}, {"coreinit", "NXOFF_TEST_YIELD"}}};
        for (uint32_t i = 0; i < kImportCount; ++i)
            image.imports.emplace(import_at(i), ImportTarget{names[i].first, names[i].second});
        for (uint32_t i = 0; i < 4; ++i) {
            image.memory.write32(kData + 0x400 + i * 4, kMarkF + i, 0);
            image.memory.write32(kData + 0x500 + i * 4, kMarkC + i, 0);
            image.memory.write32(kData + 0x600 + i * 4, kMark0 + i, 0);
            image.memory.write32(kData + 0x700 + i * 4, kMark2 + i, 0);
            image.memory.write32(kData + 0x800 + i * 4, kMarkS + i, 0);
            image.memory.write32(kUbo + i * 4, 0x11110000 + i, 0);
        }
        // Q's guest buffer: IT_SET_RESOURCE (type 3, op 0x6D, 8 payload words), VS uniform block 0 at kUbo, 16 B.
        const uint32_t pm4[9] = {3u << 30 | 7u << 16 | 0x6Du << 8, 0x7E0, kUbo, 15, 0, 0, 0, 0, 0};
        for (uint32_t i = 0; i < 9; ++i) image.memory.write32(kListQ + i * 4, pm4[i], 0);

        std::array<Asm, 3> progs{Asm{kProg, 0x400, {}}, Asm{kProg + 0x400, 0x800, {}}, Asm{kProg + 0xC00, 0x400, {}}};
        const auto recorder = [](Asm& a, uint32_t list, uint32_t data, uint32_t source, uint32_t check) {
            const uint32_t loop = a.here();
            a.call(Begin, {list, 0x400});
            a.call(UniformReg, {0, 4, data});
            a.call(Copy, {source, 0x40});
            a.call(Yield, {});  // a slice end mid-recording (save-state boundary)
            a.call(DrawEx, {4, 3, 0, 1});
            a.call(End, {list});
            a.call(check, {});  // r3 = End's return value
            a.loop_to(loop);
            a.call(Done, {});
        };
        recorder(progs[0], kList0, kData + 0x600, kListF, Check0);
        recorder(progs[2], kList2, kData + 0x700, kListQ, Check2);
        {
            auto& a = progs[1];
            const auto record_f = [&](bool b) {
                a.call(Begin, {kListF, 0x400});
                a.call(UniformReg, {0, 4, kData + 0x400});
                a.call(DrawEx, {4, 3, 0, 1});
                if (b) a.call(UniformReg, {1, 4, kData + 0x400});
                a.call(End, {kListF});
            };
            a.call(UniformReg, {8, 4, kData + 0x500});  // the GX2 owner
            a.call(Begin, {kListQ, 0x400});
            a.call(DrawEx, {4, 3, 0, 1});
            a.call(End, {kListQ});
            record_f(false);
            a.call(Go, {});
            const uint32_t loop = a.here();
            a.call(Call, {kListF, 0x400});
            record_f(true);
            a.call(Call, {kListF, 0x400});
            record_f(false);
            a.call(Begin, {kListS, 0x400});
            a.call(UniformReg, {0, 4, kData + 0x800});
            a.call(DrawEx, {4, 3, 0, 1});
            a.call(End, {kListS});
            a.call(Memcpy, {kListS, kData + 0x900, 16});
            a.call(Call, {kListS, 0x400});
            a.call(UniformReg, {0, 4, kData + 0x500});
            a.call(DrawEx, {4, 3, 0, 1});
            a.loop_to(loop);
            a.call(Done, {});
        }
        for (const auto& a : progs) a.map(image);

        machine = std::make_unique<Machine>(image);
        auto& gx2 = machine->cafe_runtime().gx2();
        gx2.attach_event_callback(&r, [](void* context, Gx2Event event, const Gx2State& state) {
            if (event != Gx2Event::draw) return;
            auto& res = *static_cast<Result*>(context);
            const uint32_t marker = state.uniforms.vertex()[0];
            if (marker == kMarkF || marker == kMarkC || marker == kMarkS) res.draws.push_back(marker);
            else ++res.wrong;
        });
        gx2.set_async_render([](int) {}, [] {});
        gx2.set_render_live([this] { return submitted.load(); }, [](uint64_t, int) {},
                            [](const Gx2SurfaceOp&) { return false; });
        auto& ex = machine->executor();
        // core 0: uniform + F (2 or 3) + draw; core 2: uniform + PM4 uniform block + Q (1) + draw
        ex.register_hle(import_at(Check0), [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] == 4 * kToken) size0_a.fetch_add(1);
            else if (cpu.gpr[3] == 5 * kToken) size0_b.fetch_add(1);
            else size_bad.fetch_add(1);
            return HleAction::return_to_lr;
        });
        ex.register_hle(import_at(Check2), [this](CPUContext& cpu, GuestMemory&) {
            (cpu.gpr[3] == 4 * kToken ? size2 : size_bad).fetch_add(1);
            return HleAction::return_to_lr;
        });
        ex.register_hle(import_at(Go), [this](CPUContext&, GuestMemory&) {
            machine->resume_thread(kThreadOfCore[0]);
            machine->resume_thread(kThreadOfCore[2]);
            return HleAction::return_to_lr;
        });
        ex.register_hle(import_at(Yield), [](CPUContext& cpu, GuestMemory&) {
            cpu.pc = cpu.lr;
            return HleAction::reschedule;
        });
        ex.register_hle(import_at(Done), [this](CPUContext&, GuestMemory&) {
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
        takes0 = g2::offgate_takes();
        trades0 = g2::offgate_trades();
        pm40 = g2::offgate_pm4();
    }
    StopCategory run(uint64_t budget) { return machine->run(budget, 64).category; }
    Result finish() {
        auto& gx2 = machine->cafe_runtime().gx2();
        r.done = done.load() == 3;
        r.size_bad = size_bad.load();
        r.size0[0] = size0_a.load();
        r.size0[1] = size0_b.load();
        r.size2 = size2.load();
        r.takes = g2::offgate_takes() - takes0;
        r.trades = g2::offgate_trades() - trades0;
        r.pm4 = g2::offgate_pm4() - pm40;
        if (Gx2RuntimeTestAccess::known(gx2, kList0)) r.list0 = Gx2RuntimeTestAccess::commands(gx2, kList0);
        if (Gx2RuntimeTestAccess::known(gx2, kList2)) r.list2 = Gx2RuntimeTestAccess::commands(gx2, kList2);
        test::require(!Gx2RuntimeTestAccess::known(gx2, kListS), "S was dropped by the guest memcpy");
        machine.reset();
        return std::move(r);
    }
};

Result run_once(const Mode& m, uint32_t iters) {
    apply(m);
    World w;
    w.build(iters);
    const auto stop = w.run(2'000'000'000);
    if (stop != StopCategory::deadlock || w.done.load() != 3) w.machine->dump_threads(std::cerr);
    test::require(stop == StopCategory::deadlock && w.done.load() == 3, m.tag() + ": all three cores finish");
    Result r = w.finish();
    reset_words();
    return r;
}

bool same_cmd(const Gx2RuntimeTestAccess::Commands& a, const Gx2RuntimeTestAccess::Commands& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].command != b[i].command || a[i].gpr != b[i].gpr || a[i].fpr != b[i].fpr ||
            a[i].stack != b[i].stack || a[i].data != b[i].data)
            return false;
    return true;
}

void check_legal(const Result& r, const Result& ref, uint32_t iters, const std::string& tag) {
    test::require(r.draws == ref.draws, tag + ": core 1's draw sequence equals the all-gated reference");
    test::require(r.wrong == 0, tag + ": every draw carries its own path's marker");
    for (uint32_t m : r.draws) test::require(m != kMarkS, tag + ": no draw of the dropped list S");
    test::require(r.size_bad == 0, tag + ": End sizes always legal (no torn copy, PM4 block recorded)");
    test::require(r.size0[0] + r.size0[1] == iters && r.size2 == iters, tag + ": every End checked");
    test::require(same_cmd(r.list2, ref.list2), tag + ": L2 equals the reference recording byte for byte");
    test::require(r.list0.size() == 4 || r.list0.size() == 5, tag + ": L0 holds uniform + F (2|3) + draw");
}

void test_modes(uint32_t iters) {
    const Result ref = run_once({0, 0, 0, 0, nullptr}, iters);
    test::require(ref.draws.size() == 3ull * iters, "reference: 3 draws per main iteration");
    test::require(ref.size_bad == 0 && ref.size2 == iters, "reference: End sizes");
    test::require(ref.list2.size() == 4, "reference: L2 = uniform + PM4 uniform block + Q + draw");
    std::printf("reference: draws=%zu size0 A/B=%llu/%llu\n", ref.draws.size(),
                static_cast<unsigned long long>(ref.size0[0]), static_cast<unsigned long long>(ref.size0[1]));
    const Mode modes[] = {{0, 1, 0, 0, nullptr}, {1, 0, 0, 0, nullptr}, {1, 1, 0, 0, nullptr}, {2, 1, 0, 0, nullptr},
                          {2, 1, 1, 0, nullptr}, {2, 1, 0, 1, nullptr}, {2, 1, 1, 1, nullptr}, {1, 1, 0, 0, "1"},
                          {2, 1, 1, 1, "1"},     {2, 0, 1, 1, "1"}};
    for (const Mode& m : modes) {
        const Result r = run_once(m, iters);
        std::printf("%s: draws=%zu size0 A/B=%llu/%llu takes=%llu trades=%llu pm4=%llu\n", m.tag().c_str(),
                    r.draws.size(), static_cast<unsigned long long>(r.size0[0]),
                    static_cast<unsigned long long>(r.size0[1]), static_cast<unsigned long long>(r.takes),
                    static_cast<unsigned long long>(r.trades), static_cast<unsigned long long>(r.pm4));
        check_legal(r, ref, iters, m.tag());
        const bool active = m.offgate != 0 && m.level != 0;
        // Ends: core 0 + core 2 per iteration, core 1: Q + F once, then F, F, S per iteration. Copies: 2 per iter.
        const uint64_t ends = 2ull * iters + 2 + 3ull * iters;
        const uint64_t copies = 2ull * iters;
        test::require(r.takes == (active ? ends + copies : 0), m.tag() + ": every End / Copy enters on the GX2 lock");
        // every End here is outermost (unpin trade); core 2's Copies trade for the PM4 patch, core 0's do not
        test::require(r.trades == (active ? ends + iters : 0), m.tag() + ": trades = Ends + core 2's Copies");
        test::require(r.pm4 == (active ? iters : 0), m.tag() + ": PM4 trade-ups = core 2's Copies only");
    }
}

void test_save(uint32_t iters) {
    savestate::set_build_id_for_tests("uuid-gx2offgate-test");
    const Mode on{2, 1, 0, 1, "1"};
    apply(on);
    World a;
    a.build(iters);
    std::vector<uint8_t> payload;
    size_t draws_at_save = 0;
    for (int chunk = 0; chunk < 2000 && payload.empty(); ++chunk) {
        const auto stop = a.run(2001 + 31ull * chunk);
        if (stop != StopCategory::instruction_budget) break;
        if (chunk < 4) continue;
        const bool active = a.machine->cafe_runtime().gx2().state().display_lists[0].active;
        const auto refusal = a.machine->state_refusal();
        if (!active || refusal) continue;  // core 0 mid-recording
        payload = savestate::capture(*a.machine);
        draws_at_save = a.r.draws.size();
    }
    test::require(!payload.empty(), "save: a run boundary with core 0 mid-recording was found");
    a.machine.reset();
    reset_words();
    const auto continue_from = [&](int offgate) {
        Mode m = on;
        m.offgate = offgate;
        apply(m);
        World x;
        x.build(iters);
        savestate::restore(*x.machine, payload);
        const auto stop = x.run(2'000'000'000);
        test::require(stop == StopCategory::deadlock && x.done.load() == 3, "save: all cores finish after the load");
        Result r = x.finish();
        reset_words();
        return r;
    };
    const Result b = continue_from(1);
    const Result c = continue_from(0);
    std::printf("save: draws before %zu, after on/off %zu/%zu, takes on %llu\n", draws_at_save, b.draws.size(),
                c.draws.size(), static_cast<unsigned long long>(b.takes));
    test::require(b.draws == c.draws, "save: core 1 draws identically after the load with the word on / off");
    test::require(b.wrong == 0 && c.wrong == 0 && b.size_bad == 0 && c.size_bad == 0, "save: legal sizes / markers");
    test::require(same_cmd(b.list2, c.list2), "save: L2 identical on / off");
    test::require(b.takes > 0 && c.takes == 0, "save: the word decides after the load");
    test::require(draws_at_save + b.draws.size() >= 3ull * iters - 3, "save: the continuation finishes the frame work");
}

void test_negative(uint32_t iters) {
    const Result ref = run_once({0, 0, 0, 0, nullptr}, iters);
    g2::offgate_skip_pm4_for_test().store(true);
    const Result r = run_once({2, 1, 0, 0, nullptr}, iters);
    g2::offgate_skip_pm4_for_test().store(false);
    const bool caught = r.size_bad != 0 || !same_cmd(r.list2, ref.list2);
    std::printf("negative (PM4 patch skipped): size_bad=%llu L2 %zu vs %zu commands\n",
                static_cast<unsigned long long>(r.size_bad), r.list2.size(), ref.list2.size());
    test::require(caught, "negative: skipping the PM4 trade-up is detected");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "modes";
    setenv("NWIIU_GUEST_CORES", "3", 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    setenv("NWIIU_GATE_HANDOFF", "1", 1);
    setenv("NWIIU_DL_COPY_REPLAY", "1", 1);
    setenv("NWIIU_DL_PATCH_SHADERS", "1", 1);
    gx2lean::set_mask_for_test(gx2lean::kImport);
    leafimport::set_override(0);
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
    constexpr uint32_t kIters = 200;
#else
    constexpr uint32_t kIters = 1500;
#endif
#else
    constexpr uint32_t kIters = 1500;
#endif
    if (mode == "modes") test_modes(kIters);
    else if (mode == "save") test_save(kIters);
    else if (mode == "negative") test_negative(kIters);
    else {
        std::fprintf(stderr, "usage: gx2_offgate_test modes|save|negative\n");
        return 2;
    }
    std::printf("gx2_offgate_test %s: ok\n", mode.c_str());
    return 0;
}
