// nxrecalloc NWIIU_NX_GX2_REC_ARENA (runtime/rec_arena.h) on the REAL GX2 handlers, three Cafe cores on host
// threads with the REC record tier (the gx2_offgate_test world: cores 0 / 2 record L0 / L2 every iteration with a
// uniform payload + a COPY_REPLAY append + a draw; core 1 re-records F and S, calls them, drops S by a guest memcpy).
//
//   hot    heap calls inside the recording hot path (record_display_list_command, the COPY_REPLAY append,
//          GX2EndDisplayList; recarena::t_hot) counted by this binary's operator new. Word off: they grow with the
//          iterations. Word on: none after warm-up (N and 2N iterations give the same count) and the arenas served
//          every payload (no cap / big fallback).
//   order  draws / End sizes / final recordings identical with the word off / 1 / check against the all-gated
//          reference, REC + SEG + DL_MEMO; with REC off the word is refused (no arena allocation at all).
//   save   save state while core 0 is mid-recording with the word on (its unfinished list holds arena payloads);
//          load into fresh machines with the word on and off: identical draws, legal sizes, identical L2.
//   cap    the smallest cap (64 KiB per core = 2 chunks): the cap fallback is taken and counted, results unchanged.
//   longlived  nxrecarena2: cores 0 and 2 (two recording threads) also record one long-lived list per iteration at
//          a new address (kept in the table for the whole run), so every chunk of their 64-KiB arenas is pinned.
//          Negative control (promotion off, the nxrecalloc behaviour): the arenas exhaust and the cap fallback
//          storms. With promotion: the pressure pump copies the survivors to the old arena, the cap fallback stays
//          bounded, every long-lived list and L2 equal the all-gated reference byte for byte, foreign 0.
// Built and run under ThreadSanitizer as well (gx2 subset).
#undef NDEBUG
#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/gate_cost.h"
#include "runtime/gx2_gate.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_runtime.h"
#include "runtime/leaf_imports.h"
#include "runtime/machine.h"
#include "runtime/rec_arena.h"
#include "runtime/savestate.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <execinfo.h>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <vector>

// Heap calls made inside the recording hot path (any thread).
static std::atomic<uint64_t> g_hot_news{0};
static std::atomic<int> g_trace_left{0};  // REC_ARENA_TRACE=N: print the stacks of N hot heap calls (debug)
static thread_local bool t_in_trace = false;
void* operator new(std::size_t n) {
    if (nwii::runtime::recarena::t_hot != 0) {
        const uint64_t k = g_hot_news.fetch_add(1, std::memory_order_relaxed);
        if (!t_in_trace && nwii::runtime::recarena::active() != 0 && g_trace_left.load(std::memory_order_relaxed) > 0 && k % 7 == 0 &&
            g_trace_left.fetch_sub(1) > 0) {
            t_in_trace = true;
            void* frames[24];
            const int depth = backtrace(frames, 24);
            std::fprintf(stderr, "hot new(%zu):\n", n);
            backtrace_symbols_fd(frames, depth, 2);
            t_in_trace = false;
        }
    }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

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
namespace recarena = nwii::runtime::recarena;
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
// nxrecarena2 longlived: per-core ranges of long-lived list addresses (stride 0x40)
constexpr uint32_t kLong = 0x70000000, kLongSpan = 0x00100000, kLongStride = 0x40;
constexpr uint32_t long_base(uint32_t core) { return kLong + core * kLongSpan; }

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
    void mr(uint32_t to, uint32_t from) { op(31u << 26 | from << 21 | to << 16 | from << 11 | 444u << 1); }
    void addi(uint32_t reg, uint32_t imm) { op(d(14, reg, reg, imm)); }
    // nxrecarena2 longlived: Begin(r30) + uniform + End(r30), r30 += stride (r30 = next long-lived address)
    void long_list(uint32_t data) {
        mr(3, 30);
        li32(4, kLongStride);
        op(18u << 26 | ((import_at(Begin) - here()) & 0x03FFFFFC) | 1);
        call(UniformReg, {0, 32, data});  // 128-B payload
        mr(3, 30);
        op(18u << 26 | ((import_at(End) - here()) & 0x03FFFFFC) | 1);
        addi(30, kLongStride);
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
    int arena = 0;  // NWIIU_NX_GX2_REC_ARENA: 0 off, 1 on, 2 check
    std::string tag() const {
        return std::string("GX2_GATE=") + (level == 0 ? "off" : level == 1 ? "own" : "draw") +
               " OFFGATE=" + std::to_string(offgate) + " REC=" + std::to_string(rec) + " SEG=" + std::to_string(seg) +
               " DL_MEMO=" + (memo ? memo : "off") + " REC_ARENA=" + std::to_string(arena);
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
    recarena::word_override().store(m.arena);
    if (m.memo != nullptr) setenv("NWIIU_NX_DL_MEMO", m.memo, 1);
    else unsetenv("NWIIU_NX_DL_MEMO");
}
void reset_words() {
    g2::set_offgate_override(-1);
    g2::set_rec_override(-1);
    g2::set_seg_override(-1);
    recarena::word_override().store(-1);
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

    bool longlived = false;
    void build(uint32_t iters, bool long_lists = false) {
        longlived = long_lists;
        image.stack_base = 0x4FF00000;
        image.stack_top = 0x50000000;
        image.memory.map(kData, 0x10000, {true, true, false});
        if (longlived) image.memory.map(kLong, 3 * kLongSpan, {true, true, false});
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
        const auto recorder = [this](Asm& a, uint32_t list, uint32_t data, uint32_t source, uint32_t check) {
            const uint32_t loop = a.here();
            if (longlived) a.long_list(data);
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
            cpu.gpr[30] = long_base(core);
        }
        takes0 = g2::offgate_takes();
        trades0 = g2::offgate_trades();
        pm40 = g2::offgate_pm4();
    }
    StopCategory run(uint64_t budget) { return machine->run(budget, 64).category; }
    std::vector<Gx2RuntimeTestAccess::Commands> long_lists;  // longlived: every long-lived list of cores 0 / 2
    Result finish() {
        auto& gx2 = machine->cafe_runtime().gx2();
        if (longlived)
            for (const uint32_t core : {0u, 2u})
                for (uint32_t i = 0;; ++i) {
                    const uint32_t at = long_base(core) + i * kLongStride;
                    if (!Gx2RuntimeTestAccess::known(gx2, at)) break;
                    long_lists.push_back(Gx2RuntimeTestAccess::commands(gx2, at));
                }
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


struct Run {
    Result r;
    uint64_t hot{};       // heap calls in the hot path
    uint64_t allocs{}, big{}, cap{}, foreign{};  // arena counters (all cores)
    uint64_t end_heap{};                         // End's heap reserves (no fitting pooled buffer)
    std::vector<Gx2RuntimeTestAccess::Commands> long_lists;  // longlived
    uint64_t promo{}, old_allocs{};                          // nxrecarena2: young -> old promotions, old arena allocs
};
uint64_t arena_sum(int what) {
    uint64_t n = 0;
    for (size_t c = 0; c < recarena::kCores; ++c) {
        const auto& s = recarena::arena(c).stats;
        n += what == 0 ? s.allocs.load() : what == 1 ? s.fallback_big.load() : what == 2 ? s.fallback_cap.load()
                                                                                    : s.foreign.load();
    }
    return n;
}
Run run_once(const Mode& m, uint32_t iters, bool long_lists = false) {
    apply(m);
    World w;
    w.build(iters, long_lists);
    const uint64_t p0 = recarena::counters().promo_young.load(), o0 = recarena::arena(recarena::kOld).stats.allocs.load();
    const uint64_t hot0 = g_hot_news.load(), a0 = arena_sum(0), b0 = arena_sum(1), c0 = arena_sum(2),
                   f0 = arena_sum(3), e0 = recarena::counters().end_heap.load();
    const auto stop = w.run(2'000'000'000);
    if (stop != StopCategory::deadlock || w.done.load() != 3) w.machine->dump_threads(std::cerr);
    test::require(stop == StopCategory::deadlock && w.done.load() == 3, m.tag() + ": all three cores finish");
    Run out;
    out.hot = g_hot_news.load() - hot0;
    out.allocs = arena_sum(0) - a0;
    out.big = arena_sum(1) - b0;
    out.cap = arena_sum(2) - c0;
    out.foreign = arena_sum(3) - f0;
    out.end_heap = recarena::counters().end_heap.load() - e0;
    out.promo = recarena::counters().promo_young.load() - p0;
    out.old_allocs = recarena::arena(recarena::kOld).stats.allocs.load() - o0;
    out.r = w.finish();
    out.long_lists = std::move(w.long_lists);
    reset_words();
    // the next World starts with fresh host threads: each arena's owner changes (sequential, joined)
    for (size_t c = 0; c < recarena::kCores; ++c) recarena::arena(c).retire_current();
    return out;
}

bool same_cmd(const Gx2RuntimeTestAccess::Commands& a, const Gx2RuntimeTestAccess::Commands& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].command != b[i].command || a[i].gpr != b[i].gpr || a[i].fpr != b[i].fpr ||
            a[i].stack != b[i].stack || a[i].data != b[i].data)
            return false;
    return true;
}

void check_same(const Result& r, const Result& ref, uint32_t iters, const std::string& tag) {
    test::require(r.draws == ref.draws, tag + ": core 1's draw sequence equals the reference");
    test::require(r.wrong == 0, tag + ": every draw carries its own path's marker");
    test::require(r.size_bad == 0, tag + ": End sizes always legal");
    test::require(r.size0[0] + r.size0[1] == iters && r.size2 == iters, tag + ": every End checked");
    test::require(same_cmd(r.list2, ref.list2), tag + ": L2 equals the reference recording byte for byte");
    test::require(r.list0.size() == 4 || r.list0.size() == 5, tag + ": L0 holds uniform + F (2|3) + draw");
}

const Mode kRec{2, 1, 1, 1, "1"};

void test_hot(uint32_t iters) {
    Mode off = kRec, on = kRec;
    on.arena = 1;
    const Run off1 = run_once(off, iters), off2 = run_once(off, 2 * iters);
    const Run on1 = run_once(on, iters), on2 = run_once(on, 2 * iters);
    std::printf("hot path heap calls: off %llu / %llu (N / 2N), on %llu / %llu; arena allocs on %llu / %llu "
                "big %llu cap %llu end_heap %llu / %llu\n",
                static_cast<unsigned long long>(off1.hot), static_cast<unsigned long long>(off2.hot),
                static_cast<unsigned long long>(on1.hot), static_cast<unsigned long long>(on2.hot),
                static_cast<unsigned long long>(on1.allocs), static_cast<unsigned long long>(on2.allocs),
                static_cast<unsigned long long>(on2.big), static_cast<unsigned long long>(on2.cap),
                static_cast<unsigned long long>(on1.end_heap), static_cast<unsigned long long>(on2.end_heap));
    test::require(off2.hot > off1.hot + iters, "word off: the hot path allocates per iteration (probe works)");
    // warm-up only: buffers / pool slots grow during the first iterations (the exact count depends on how the
    // three cores interleave); N more iterations must not add heap calls (allow 8 for interleaving noise).
    test::require(on2.hot <= on1.hot + 8, "word on: no heap call in the hot path after warm-up (N vs 2N iterations)");
    test::require(on1.hot <= 64, "word on: warm-up heap calls bounded");
    test::require(on2.allocs > 2ull * iters * 3, "word on: the arenas served the payloads");
    test::require(on2.big == 0 && on2.cap == 0, "word on: no fallback");
    test::require(off2.allocs == 0, "word off: no arena allocation");
    check_same(on2.r, off2.r, 2 * iters, "hot on vs off");
}

void test_order(uint32_t iters) {
    const Run ref = run_once({0, 0, 0, 0, nullptr}, iters);
    Mode rec_off = {2, 1, 0, 1, "1"};
    rec_off.arena = 1;
    const Run refused = run_once(rec_off, iters);
    test::require(refused.allocs == 0, "REC off: the word is refused (no arena allocation)");
    check_same(refused.r, ref.r, iters, rec_off.tag());
    for (int arena : {0, 1, 2}) {
        for (const Mode base : {Mode{2, 1, 1, 1, "1"}, Mode{1, 1, 1, 0, nullptr}, Mode{2, 0, 1, 1, "1"}}) {
            Mode m = base;
            m.arena = arena;
            const Run r = run_once(m, iters);
            std::printf("%s: draws=%zu arena allocs=%llu big=%llu cap=%llu\n", m.tag().c_str(), r.r.draws.size(),
                        static_cast<unsigned long long>(r.allocs), static_cast<unsigned long long>(r.big),
                        static_cast<unsigned long long>(r.cap));
            check_same(r.r, ref.r, iters, m.tag());
            test::require((r.allocs > 0) == (arena != 0), m.tag() + ": arena used exactly when the word is on");
            test::require(r.foreign == 0, m.tag() + ": every arena allocated by one host thread only (check)");
            test::require(r.end_heap <= 32, m.tag() + ": End's heap reserves bounded (warm-up)");
        }
    }
}

void test_cap(uint32_t iters) {
    // the arenas are process-wide and sized once: this mode runs in its own process (ctest) with the 64-KiB cap
    test::require(recarena::cap_bytes() == 64 * 1024, "cap: NWIIU_NX_GX2_REC_ARENA_KB=64 in the env");
    const Run ref = run_once({0, 0, 0, 0, nullptr}, iters);
    // hold arena payloads of core 0 across the run so its two chunks stay pinned: the cap fallback must engage
    Mode m = kRec;
    m.arena = 2;
    recarena::activate(2);
    std::vector<std::vector<uint8_t, recarena::Alloc<uint8_t>>> pins;
    {
        const recarena::Scope s(0);
        for (int i = 0; i < 2 * 4; ++i) pins.emplace_back(6000, static_cast<uint8_t>(i));
        recarena::arena(0).retire_current();
    }
    const Run r = run_once(m, iters);
    std::printf("cap 64 KiB: arena allocs=%llu cap fallback=%llu big=%llu\n", static_cast<unsigned long long>(r.allocs),
                static_cast<unsigned long long>(r.cap), static_cast<unsigned long long>(r.big));
    test::require(r.cap > 0, "cap: the fallback was taken and counted");
    check_same(r.r, ref.r, iters, "cap");
    for (size_t i = 0; i < pins.size(); ++i)
        for (uint8_t b : pins[i]) test::require(b == static_cast<uint8_t>(i), "cap: pinned payloads intact");
}

void test_longlived(uint32_t iters) {
    // own process (ctest): 64-KiB young arenas, 1-MiB old arena
    test::require(recarena::cap_bytes() == 64 * 1024 && recarena::old_cap_bytes() == 1024 * 1024,
                  "longlived: NWIIU_NX_GX2_REC_ARENA_KB=64 NWIIU_NX_GX2_REC_ARENA_OLD_KB=1024 in the env");
    const Run ref = run_once({0, 0, 0, 0, nullptr}, iters, true);
    test::require(ref.long_lists.size() == 2ull * iters, "longlived: the reference keeps every long-lived list");
    Mode m = kRec;
    m.arena = 2;
    recarena::pump_disabled_for_test().store(true);
    const Run control = run_once(m, iters, true);
    recarena::pump_disabled_for_test().store(false);
    const Run on = run_once(m, iters, true);
    const auto pct = [](const Run& r) { return 100.0 * r.allocs / double(r.allocs + r.big + r.cap); };
    std::printf("longlived: control (no promotion) allocs=%llu cap=%llu hit=%.1f%% | promotion allocs=%llu cap=%llu "
                "hit=%.1f%% promo=%llu old_allocs=%llu foreign=%llu\n",
                static_cast<unsigned long long>(control.allocs), static_cast<unsigned long long>(control.cap),
                pct(control), static_cast<unsigned long long>(on.allocs), static_cast<unsigned long long>(on.cap),
                pct(on), static_cast<unsigned long long>(on.promo), static_cast<unsigned long long>(on.old_allocs),
                static_cast<unsigned long long>(on.foreign));
    // per iteration and recording core: >= 3 payloads (uniform, copied F / Q payloads, long-lived uniform)
    test::require(control.cap > uint64_t{iters}, "control: without promotion the pinned arenas storm (test sees it)");
    test::require(on.cap * 20 < control.cap, "promotion: the cap fallback stays bounded (< 5 % of the control's)");
    test::require(pct(on) > 95.0, "promotion: arena hit > 95 %");
    test::require(on.promo > 0 && on.old_allocs > 0, "promotion: survivors were copied to the old arena");
    test::require(on.foreign == 0 && control.foreign == 0, "longlived: no overlapping arena writers");
    for (const Run* r : {&control, &on}) {
        check_same(r->r, ref.r, iters, "longlived");
        test::require(r->long_lists.size() == ref.long_lists.size(), "longlived: every long-lived list kept");
        for (size_t i = 0; i < ref.long_lists.size(); ++i)
            test::require(same_cmd(r->long_lists[i], ref.long_lists[i]),
                          "longlived: long-lived list " + std::to_string(i) + " equals the reference byte for byte");
    }
}

void test_save(uint32_t iters) {
    savestate::set_build_id_for_tests("uuid-recarena-test");
    Mode on = kRec;
    on.arena = 2;
    apply(on);
    World a;
    a.build(iters);
    std::vector<uint8_t> payload;
    size_t draws_at_save = 0;
    uint64_t arena_at_save = 0;
    const uint64_t a0 = arena_sum(0);
    for (int chunk = 0; chunk < 2000 && payload.empty(); ++chunk) {
        const auto stop = a.run(2001 + 31ull * chunk);
        if (stop != StopCategory::instruction_budget) break;
        if (chunk < 4) continue;
        const bool active = a.machine->cafe_runtime().gx2().state().display_lists[0].active;
        const auto refusal = a.machine->state_refusal();
        if (!active || refusal) continue;  // core 0 mid-recording
        payload = savestate::capture(*a.machine);
        draws_at_save = a.r.draws.size();
        arena_at_save = arena_sum(0) - a0;
    }
    test::require(!payload.empty(), "save: a run boundary with core 0 mid-recording was found");
    test::require(arena_at_save > 0, "save: arena payloads existed at the save");
    a.machine.reset();
    reset_words();
    const auto continue_from = [&](int arena) {
        Mode m = on;
        m.arena = arena;
        apply(m);
        World x;
        x.build(iters);
        savestate::restore(*x.machine, payload);
        const auto stop = x.run(2'000'000'000);
        test::require(stop == StopCategory::deadlock && x.done.load() == 3, "save: all cores finish after the load");
        Result r = x.finish();
        reset_words();
        for (size_t c = 0; c < recarena::kCores; ++c) recarena::arena(c).retire_current();
        return r;
    };
    const Result b = continue_from(1);
    const Result c = continue_from(0);
    std::printf("save: draws before %zu (arena allocs %llu), after on/off %zu/%zu\n", draws_at_save,
                static_cast<unsigned long long>(arena_at_save), b.draws.size(), c.draws.size());
    test::require(b.draws == c.draws, "save: core 1 draws identically after the load with the word on / off");
    test::require(b.wrong == 0 && c.wrong == 0 && b.size_bad == 0 && c.size_bad == 0, "save: legal sizes / markers");
    test::require(same_cmd(b.list2, c.list2), "save: L2 identical on / off");
    test::require(draws_at_save + b.draws.size() >= 3ull * iters - 3, "save: the continuation finishes the work");
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "order";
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
    if (const char* t = std::getenv("REC_ARENA_TRACE")) g_trace_left.store(std::atoi(t));
    if (mode == "hot") test_hot(kIters);
    else if (mode == "order") test_order(kIters);
    else if (mode == "save") test_save(kIters);
    else if (mode == "cap") test_cap(kIters);
    else if (mode == "longlived") test_longlived(1500);  // enough to exhaust 64 KiB (TSan too)
    else {
        std::fprintf(stderr, "usage: rec_arena_test hot|order|save|cap|longlived\n");
        return 2;
    }
    std::printf("rec_arena_test %s: ok\n", mode.c_str());
    return 0;
}
