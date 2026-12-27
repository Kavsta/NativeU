// fableF2 REC: NWIIU_GX2_REC (gx2_gate.h record tier) on the REAL GX2 handlers, three Cafe cores on host threads.
// Built and run under ThreadSanitizer as well (the same binary, no special mode).
//
//   core 0 and core 2  loop: GX2BeginDisplayListEx(own list), an own setter (GX2SetVertexUniformReg), a draw
//                      (GX2DrawEx), an "other"-kind command (GX2Invalidate) and a nested list call
//                      (GX2CallDisplayList), GX2EndDisplayList, then a gated test import that checks the size End
//                      returned. With the record tier the four recorded calls take NO lock.
//   core 1 (main)      records list F once, then loops: GX2CallDisplayList(F) (replay + draw), GX2SetupContextStateEx
//                      (the whole-state copy `pending = state_ ... state_ = pending` while cores 0/2 record without a
//                      lock), an own setter and a draw.
//
// Checked: the recorded lists of cores 0/2 equal (byte for byte) the recording made with every call on the big
// gate; End returned the full size every iteration; exact gx2rec counts; draws seen = draws of core 1 only, each
// with the uniform marker its own path set; 0 rec_fallback / unwrapped / foreign-slot; GX2_GATE off/own/draw ×
// REC off/1/check × DL_MEMO off/1. Static part: whole-state copies leave the recorders alone, savestate round trip.
// `gx2_gate_rec_test negative` (not a ctest): RecorderSlots copy semantics switched back to a plain copy ->
// End sizes lost (and a TSan report in the TSan build).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/gate_cost.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_runtime.h"
#include "runtime/leaf_imports.h"
#include "runtime/machine.h"
#include "runtime/state_archive.h"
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
    static uint32_t size(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.at(list).size; }
    static std::vector<uint32_t> addresses(Gx2Runtime& gx2) {
        std::vector<uint32_t> out;
        for (const auto& [a, l] : gx2.recorded_display_lists_) out.push_back(a);
        return out;
    }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
namespace g2 = nwii::runtime::gx2gate;

constexpr uint32_t kProg = 0x02000000;
constexpr uint32_t kImports = 0x02100000;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, Invalidate, SetupCtx, CheckSize, Done, Go, kImportCount };
constexpr uint32_t import_at(uint32_t id) { return kImports + id * 4; }
constexpr uint32_t kData = 0x10000000, kBlock = kData + 0x3000;
constexpr uint32_t kListF = kData + 0x4000, kList0 = kListF + 0x400, kList2 = kListF + 0x800;
constexpr uint32_t kCtx = kData + 0x5000;  // GX2SetupContextStateEx block (0xA100 bytes)
constexpr uint32_t kMarkF = 0x000F0000, kMarkC = 0x000C0000, kMark0 = 0x00D00000, kMark2 = 0x00E00000;
constexpr uint32_t kRecordedPerIter = 4;  // per core 0/2 iteration (uniform, draw, invalidate, call)
constexpr uint32_t kToken = 4;            // kDisplayListCommandTokenSize

struct Asm {
    uint32_t base;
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
        test::require(bytes.size() <= 0x400, "program fits");
        bytes.resize(0x400, 0);
        image.memory.map(base, 0x400, {true, false, true}, bytes);
    }
};

constexpr uint32_t kThreadOfCore[3] = {abi::kDefaultThreadCore0, 0 /* main */, abi::kDefaultThreadCore2};

struct Result {
    uint64_t draws_f{}, draws_c{}, wrong_marker{}, size_bad{}, size_ok{};
    uint64_t gx2rec{}, fallback{}, unwrapped{}, foreign{};
    Gx2RuntimeTestAccess::Commands list0, list2;
    std::vector<uint32_t> addresses;
};

void record_program(Asm& a, uint32_t list, uint32_t data) {
    const uint32_t loop = a.here();
    a.call(Begin, {list, 0x400});
    a.call(UniformReg, {0, 4, data});
    a.call(DrawEx, {4, 3, 0, 1});
    a.call(Invalidate, {0, 0, 0});
    a.call(Call, {kListF, 0x400});
    a.call(End, {list});
    a.call(CheckSize, {});  // r3 = End's return value
    a.loop_to(loop);
    a.call(Done, {});
}

Result run_once(int level, int rec, uint32_t iters, const char* memo) {
    g2::set_override(level);
    g2::set_rec_override(rec);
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
        {"gx2", "GX2SetupContextStateEx"}, {"coreinit", "NXREC_TEST_SIZE"}, {"test", "Done"},
        {"coreinit", "NXREC_TEST_GO"}}};
    for (uint32_t i = 0; i < kImportCount; ++i)
        image.imports.emplace(import_at(i), ImportTarget{names[i].first, names[i].second});
    for (uint32_t i = 0; i < 4; ++i) {
        image.memory.write32(kData + 0x400 + i * 4, kMarkF + i, 0);
        image.memory.write32(kData + 0x500 + i * 4, kMarkC + i, 0);
        image.memory.write32(kData + 0x600 + i * 4, kMark0 + i, 0);
        image.memory.write32(kData + 0x700 + i * 4, kMark2 + i, 0);
    }

    std::array<Asm, 3> progs{Asm{kProg}, Asm{kProg + 0x400}, Asm{kProg + 0x800}};
    record_program(progs[0], kList0, kData + 0x600);
    record_program(progs[2], kList2, kData + 0x700);
    {   // core 1: the GX2 owner
        auto& a = progs[1];
        a.call(UniformReg, {8, 4, kData + 0x500});  // first own-kind call outside a list: owns the GX2 fast path
        a.call(Begin, {kListF, 0x400});
        a.call(UniformReg, {0, 4, kData + 0x400});
        a.call(DrawEx, {4, 3, 0, 1});
        a.call(End, {kListF});
        a.call(Go, {});  // only now cores 0 and 2 start
        const uint32_t loop = a.here();
        a.call(Call, {kListF, 0x400});
        a.call(SetupCtx, {kCtx, 0});
        a.call(UniformReg, {0, 4, kData + 0x500});
        a.call(DrawEx, {4, 3, 0, 1});
        a.loop_to(loop);
        a.call(Done, {});
    }
    for (const auto& a : progs) a.map(image);

    auto machine = std::make_unique<Machine>(image);
    auto& gx2 = machine->cafe_runtime().gx2();
    Result r;
    gx2.attach_event_callback(&r, [](void* context, Gx2Event event, const Gx2State& state) {
        if (event != Gx2Event::draw) return;
        auto& res = *static_cast<Result*>(context);
        const uint32_t marker = state.uniforms.vertex()[0];
        if (marker == kMarkF) ++res.draws_f;
        else if (marker == kMarkC) ++res.draws_c;
        else ++res.wrong_marker;
    });
    std::atomic<uint64_t> submitted{0};
    gx2.set_async_render([](int) {}, [] {});
    gx2.set_render_live([&] { return submitted.load(); }, [](uint64_t, int) {},
                        [](const Gx2SurfaceOp&) { return false; });

    auto& ex = machine->executor();
    std::atomic<uint64_t> size_ok{0}, size_bad{0};
    ex.register_hle(import_at(CheckSize), [&](CPUContext& cpu, GuestMemory&) {
        (cpu.gpr[3] == kRecordedPerIter * kToken ? size_ok : size_bad).fetch_add(1, std::memory_order_relaxed);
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
    auto& totals = gatecost::totals();
    const uint64_t rec_before = totals.gx2rec_cum.load();
    const uint64_t fb_before = g2::rec_fallbacks(), uw_before = g2::rec_unwrapped(), fo_before = g2::rec_slot_foreign();
    const auto stop = machine->run(2'000'000'000, 64);
    if (stop.category != StopCategory::deadlock || done.load() != 3) machine->dump_threads(std::cerr);
    test::require(stop.category == StopCategory::deadlock && done.load() == 3,
                  "all three cores finish (stop: " + stop.reason + ")");
    r.gx2rec = totals.gx2rec_cum.load() - rec_before;
    r.fallback = g2::rec_fallbacks() - fb_before;
    r.unwrapped = g2::rec_unwrapped() - uw_before;
    r.foreign = g2::rec_slot_foreign() - fo_before;
    r.size_ok = size_ok.load();
    r.size_bad = size_bad.load();
    test::require(Gx2RuntimeTestAccess::known(gx2, kList0) && Gx2RuntimeTestAccess::known(gx2, kList2),
                  "both recording cores left a list");
    r.list0 = Gx2RuntimeTestAccess::commands(gx2, kList0);
    r.list2 = Gx2RuntimeTestAccess::commands(gx2, kList2);
    r.addresses = Gx2RuntimeTestAccess::addresses(gx2);
    machine.reset();
    unsetenv("NWIIU_NX_DL_MEMO");
    g2::set_rec_override(-1);
    return r;
}

bool same(const Gx2RuntimeTestAccess::Commands& a, const Gx2RuntimeTestAccess::Commands& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].command != b[i].command || a[i].gpr != b[i].gpr || a[i].fpr != b[i].fpr ||
            a[i].stack != b[i].stack || a[i].data != b[i].data)
            return false;
    }
    return true;
}

// Whole-state copies neither read nor write the recorders; the save state still carries them.
void static_checks() {
    // the import cache's kRecordable flag = exactly the imports CafeRuntime wraps with the recorder
    const auto ck = [](const char* m, const char* sym) { return g2::cached_kind(m, sym, false); };
    test::require(ck("gx2", "GX2SetVertexUniformReg") == (g2::kOwn | g2::kRecordable) &&
                      ck("gx2", "GX2DrawEx") == (g2::kOwnDraw | g2::kRecordable) &&
                      ck("gx2", "GX2CallDisplayList") == (g2::kOwnDraw | g2::kRecordable) &&
                      ck("gx2", "GX2Invalidate") == (g2::kGx2 | g2::kRecordable) &&
                      ck("gx2", "GX2SetColorBuffer") == (g2::kGx2 | g2::kRecordable),
                  "setters, draws, list calls and other GPU commands are recordable");
    for (const char* sym : {"GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2GetCurrentDisplayList",
                            "GX2PatchDisplayList", "GX2CopyDisplayList", "GX2DrawDone", "GX2SwapScanBuffers",
                            "GX2Init", "GX2GetContextStateDisplayList", "GX2Flush", "GX2ResolveAAColorBuffer"})
        test::require(ck("gx2", sym) == g2::kGx2, std::string(sym) + " is not recordable");
    test::require(ck("coreinit", "OSGetTime") == g2::kNone, "other modules: no kind, not recordable");
    Gx2State a, b;
    b.display_lists[1].active = true;
    b.display_lists[1].address = 0x1234;
    b.display_lists[1].size = 8;
    b.color_control = {true, {7}};
    a.display_lists[2].active = true;
    a.display_lists[2].address = 0x5678;
    const Gx2State copy = b;
    test::require(!copy.display_lists[1].active && copy.display_lists[1].address == 0,
                  "copy-construct value-initialises the recorders");
    test::require(copy.color_control == b.color_control, "copy-construct copies the rest");
    a = b;
    test::require(a.display_lists[2].active && a.display_lists[2].address == 0x5678 && !a.display_lists[1].active,
                  "copy-assign leaves the recorders of the target untouched");
    test::require(a.color_control == b.color_control, "copy-assign copies the rest");
    a = Gx2State{};
    test::require(a.display_lists[2].active, "move-assign leaves the recorders too");
    a.display_lists.reset();
    test::require(!a.display_lists[2].active && a.display_lists[2].address == 0, "reset clears them");
    test::require(alignof(RecorderSlots::Slot) == 64 && sizeof(RecorderSlots::Slot) % 64 == 0,
                  "one cache line per recorder");
    // save state: field by field, same bytes as the former std::array<Gx2DisplayListContext, 3>
    state::Archive w;
    w.io(b);
    state::Archive rd(w.buffer());
    Gx2State loaded;
    rd.io(loaded);
    test::require(rd.at_end() && loaded.display_lists[1] == b.display_lists[1] && loaded.color_control == b.color_control,
                  "savestate round trip keeps the recorders");
    state::Archive schema(state::Archive::SchemaTag{});
    Gx2State probe;
    schema.io(probe);
    std::printf("Gx2State schema hash %016llx, archive bytes %zu\n",
                static_cast<unsigned long long>(schema.schema_hash()), w.buffer().size());
}
}  // namespace

int main(int argc, char** argv) {
    const bool negative = argc > 1 && std::strcmp(argv[1], "negative") == 0;
    g2::set_offgate_override(0);  // nxgx2cap: End/Copy keep their kGx2 kind here, whatever the env says
    setenv("NWIIU_GUEST_CORES", "3", 1);
    unsetenv("NWIIU_HOST_THREADS");
    unsetenv("NWIIU_YIELD_PARK");
    unsetenv("NWIIU_STARVE_GUARD_MS");
    setenv("NWIIU_GATE_COST", "1", 1);  // gx2rec counters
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
    static_checks();
    // Reference: every call on the big gate.
    const Result ref = run_once(0, 0, kIters, nullptr);
    std::printf("ref sizes %zu %zu ok=%llu bad=%llu\n", ref.list0.size(), ref.list2.size(), (unsigned long long)ref.size_ok, (unsigned long long)ref.size_bad);
    test::require(ref.list0.size() == kRecordedPerIter && ref.list2.size() == kRecordedPerIter,
                  "reference recordings hold the four calls");
    test::require(ref.size_bad == 0 && ref.size_ok == 2ull * kIters, "reference: End sizes");
    if (negative) {
        RecorderSlots::plain_copy_for_test().store(true);
        uint64_t bad = 0;
        for (int round = 0; round < 4; ++round) {
            const Result r = run_once(1, 1, kIters, nullptr);
            bad += r.size_bad + (same(r.list0, ref.list0) ? 0 : 1) + (same(r.list2, ref.list2) ? 0 : 1) +
                   r.wrong_marker;
            std::printf("negative control (plain recorder copy) round %d: End sizes bad=%llu ok=%llu wrong_marker=%llu\n",
                        round, static_cast<unsigned long long>(r.size_bad), static_cast<unsigned long long>(r.size_ok),
                        static_cast<unsigned long long>(r.wrong_marker));
        }
        RecorderSlots::plain_copy_for_test().store(false);
        test::require(bad != 0, "with plain whole-state copies the unlocked recorders lose updates");
        std::printf("gx2_gate_rec_test negative: ok (the detector works)\n");
        return 0;
    }
    struct Mode {
        int level, rec;
        const char* memo;
    };
    const Mode modes[] = {{0, 1, nullptr}, {1, 0, nullptr}, {1, 1, nullptr}, {1, 2, nullptr}, {2, 0, nullptr},
                          {2, 1, nullptr}, {2, 2, nullptr}, {2, 1, "1"},     {1, 2, "1"}};
    for (const Mode& m : modes) {
        const Result r = run_once(m.level, m.rec, kIters, m.memo);
        const std::string tag = std::string("GX2_GATE=") + (m.level == 0 ? "off" : m.level == 1 ? "own" : "draw") +
                                " REC=" + (m.rec == 0 ? "off" : m.rec == 1 ? "1" : "check") +
                                " DL_MEMO=" + (m.memo ? m.memo : "off");
        std::printf("%s: draws F/C=%llu/%llu wrong=%llu sizes ok/bad=%llu/%llu gx2rec=%llu fallback=%llu "
                    "unwrapped=%llu foreign=%llu\n",
                    tag.c_str(), static_cast<unsigned long long>(r.draws_f), static_cast<unsigned long long>(r.draws_c),
                    static_cast<unsigned long long>(r.wrong_marker), static_cast<unsigned long long>(r.size_ok),
                    static_cast<unsigned long long>(r.size_bad), static_cast<unsigned long long>(r.gx2rec),
                    static_cast<unsigned long long>(r.fallback), static_cast<unsigned long long>(r.unwrapped),
                    static_cast<unsigned long long>(r.foreign));
        test::require(same(r.list0, ref.list0) && same(r.list2, ref.list2),
                      tag + ": recorded lists equal the all-gated recording byte for byte");
        test::require(r.size_bad == 0 && r.size_ok == 2ull * kIters, tag + ": End returned the full size every time");
        test::require(r.draws_f == kIters && r.draws_c == kIters && r.wrong_marker == 0,
                      tag + ": only core 1 drew, each draw with its own registers");
        test::require(r.addresses == std::vector<uint32_t>{kListF, kList0, kList2}, tag + ": no stray list entries");
        test::require(r.fallback == 0 && r.unwrapped == 0 && r.foreign == 0, tag + ": no fallback / unwrapped / foreign");
        // record tier: cores 0/2 four calls per iteration + core 1's two recorded calls of list F
        const uint64_t want = (m.level != 0 && m.rec != 0) ? 2ull * kRecordedPerIter * kIters + 2 : 0;
        test::require(r.gx2rec == want, tag + ": exact record-tier count");
    }
    std::printf("gx2_gate_rec_test: ok\n");
    return 0;
}
