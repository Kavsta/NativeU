// nxmemfree NWIIU_NX_MEM_UNGATED (runtime/mem_ungated.h): guest memcpy / memmove / OSBlockMove off the big gate
// when no recorded display list can be touched.
//
//   unit     ListPages bit math (page edges, size 0, word spans, top of the address space), rebuild, classify,
//            registry (no map / two live runtimes = gate).
//   diff     random schedules of list recordings, replays (DL_MEMO on) and the three copies (disjoint, over a
//            list, list as source with its size = clone, overlapping memmove) run in two runtimes, word off and
//            on: after every step the guest bytes, the list table (address, size, capacity, memo), the replay
//            result, the nxgen bump count + pages bumped of the step and "destination generation moved" are
//            identical. With the word on, copies with clear pages ran without the gate, the others with it.
//   controls the same differential FAILS when (a) the list pages are never marked (ungated copy over a list
//            keeps a stale list) and (b) the copy handler moves the bytes without the nxgen bump.
//   stress   4 host threads, one runtime, one real gate: one records / replays / retires lists, three copy
//            (mostly disjoint = ungated, some over lists = gated). Clean under TSan; `stress_noskip` (an ungated
//            copy that still edits the table) is the TSan negative control (TSan must report it).
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/gx2_lean.h"
#include "runtime/gx2_runtime.h"
#include "runtime/lean_import.h"
#include "runtime/machine.h"
#include "runtime/mem_ungated.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

// TSan tree: no per-test suppressions since nxtsantri: g_table_pinned is a relaxed atomic, and the guest-level races
// (guest instructions, TaskWait's advisory check) are suppressed tree-wide in memory.cpp __tsan_default_suppressions.

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static std::string table(Gx2Runtime& gx2) {
        std::ostringstream o;
        for (const auto& [address, list] : gx2.recorded_display_lists_)
            o << std::hex << address << ":" << list.size << ":" << list.capacity << ":" << list.memo_valid << " ";
        return o.str();
    }
    static std::vector<std::pair<uint32_t, uint32_t>> lists(Gx2Runtime& gx2) {
        std::vector<std::pair<uint32_t, uint32_t>> v;
        for (const auto& [address, list] : gx2.recorded_display_lists_) v.emplace_back(address, list.size);
        return v;
    }
    static void retire(Gx2Runtime& gx2) {
        gx2.last_display_list_gc_swap_ = 0;
        gx2.state_.swap_count += 200;
        gx2.retire_stale_display_lists();
    }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
using Access = Gx2RuntimeTestAccess;
namespace mf = memfree;

constexpr uint32_t kReturn = 0x02000000;   // GX2 fixture calls return here
constexpr uint32_t kCallBlk = 0x02000010;  // native block: load the copy args, call the copy import
constexpr uint32_t kDoneBlk = 0x02000014;  // native block: stop
constexpr uint32_t kData = 0x20000000, kDataSize = 0x10000;  // uniforms at +0x400/+0x800/+0xC00, copies above +0x2000
constexpr uint32_t kLists = 0x30000000, kListsSize = 0x10000;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, PixelUniformReg, DrawIndexed, Memcpy, Memmove, BlockMove };
constexpr std::array<std::pair<const char*, const char*>, 10> kImports{{
    {"gx2", "GX2BeginDisplayListEx"}, {"gx2", "GX2EndDisplayList"}, {"gx2", "GX2CallDisplayList"},
    {"gx2", "GX2DrawEx"}, {"gx2", "GX2SetVertexUniformReg"}, {"gx2", "GX2SetPixelUniformReg"},
    {"gx2", "GX2DrawIndexedEx"}, {"coreinit", "memcpy"}, {"coreinit", "memmove"}, {"coreinit", "OSBlockMove"}}};
constexpr uint32_t import_pc(uint32_t id) { return 0xC0000000 + id * 4; }

// The copy the native block issues (per host thread).
struct CopyArgs {
    uint32_t import, dst, src, count;
};
thread_local CopyArgs t_args;
void call_block(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.gpr[3] = t_args.dst;
    cpu.gpr[4] = t_args.src;
    cpu.gpr[5] = t_args.count;
    cpu.lr = kDoneBlk;
    cpu.pc = import_pc(t_args.import);
}
void done_block(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.running = false;
}

struct CountGate : HleGate {
    std::recursive_mutex m;
    std::atomic<uint64_t> enters{0};
    thread_local static int depth;
    void enter() override {
        m.lock();
        ++depth;
        enters.fetch_add(1, std::memory_order_relaxed);
    }
    void leave() override {
        --depth;
        m.unlock();
    }
};
thread_local int CountGate::depth = 0;

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;  // registers the coreinit handlers (memcpy family) into its CafeRuntime
    CafeRuntime* runtime{};
    std::unique_ptr<Executor> executor;
    CountGate gate;
    bool word;
    uint64_t submitted{};

    explicit Fixture(bool word_on, HleHandler copy_override = {}) : word(word_on) {
        setenv("NWIIU_NX_DL_MEMO", "1", 1);
        mf::set_override(word_on ? 1 : 0);
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 0x100, {true, false, true}, branch);
        // kData / kLists lie in the guest heap Machine maps (0x10520000 + ...)
        for (uint32_t i = 0; i < kImports.size(); ++i)
            image.imports.emplace(import_pc(i), ImportTarget{kImports[i].first, kImports[i].second});
        machine = std::make_unique<Machine>(image);
        runtime = &machine->cafe_runtime();
        override_ = std::move(copy_override);
        executor = make_executor();
        runtime->gx2().attach_event_callback(this, [](void* context, Gx2Event, const Gx2State&) {
            ++static_cast<Fixture*>(context)->submitted;
        });
        unsetenv("NWIIU_NX_DL_MEMO");
    }
    HleHandler override_;  // control no_gen: replaces the three copy handlers in our executors
    std::unique_ptr<Executor> make_executor() {
        auto e = std::make_unique<Executor>(image);
        for (const auto& [pc, target] : image.imports) {
            const HleHandler* h = runtime->find_handler(target.module, target.symbol);
            test::require(h != nullptr, "fixture handler " + target.symbol);
            e->register_hle(pc, override_ && memfree::classify(target.module, target.symbol) == memfree::kCopy
                                    ? override_ : *h);
        }
        e->register_native(kCallBlk, 1, call_block);
        e->register_native(kDoneBlk, 1, done_block);
        e->set_native_chain(1);
        e->set_hle_gate(&gate);
        return e;
    }
    Gx2Runtime& gx2() { return runtime->gx2(); }
    // GX2 calls: through the Machine (a current Cafe thread), always inside our gate (as on the device: GX2
    // handlers that edit the list table hold the big gate / GX2 lock).
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args) {
        gate.enter();
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = import_pc(id);
        cpu.lr = kReturn;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        machine->run(1, 1);
        const bool ok = cpu.pc == kReturn;
        const uint32_t r3 = cpu.gpr[3];
        gate.leave();
        test::require(ok, "fixture command returns");
        return r3;
    }
    uint32_t record(uint32_t list, uint32_t registers) {
        issue(Begin, {list, 0x800});
        issue(UniformReg, {0, registers, kData + 0x400});
        issue(DrawEx, {4, 3, 0, 1});
        issue(PixelUniformReg, {0, 8, kData + 0x800});
        issue(DrawIndexed, {4, 6, 0, kData + 0xC00, 0, 1});
        return issue(End, {list});
    }
    void retire() {
        gate.enter();
        Access::retire(gx2());
        gate.leave();
    }
    // A copy through the lean import loop (after a native block), as recompiled code calls it.
    void copy(Executor& e, uint32_t import, uint32_t dst, uint32_t src, uint32_t count) {
        mf::set_override(word ? 1 : 0);
        t_args = {import, dst, src, count};
        CPUContext cpu;
        cpu.pc = kCallBlk;
        for (int guard = 0; guard < 8 && cpu.running; ++guard) e.run_slice(cpu, cpu.instruction_count + 1000);
        test::require(!cpu.running, "copy program completes");
    }
    void copy(uint32_t import, uint32_t dst, uint32_t src, uint32_t count) { copy(*executor, import, dst, src, count); }
    std::vector<uint8_t> bytes() {
        std::vector<uint8_t> v(kDataSize + kListsSize);
        image.memory.read_bytes(kData, std::span(v.data(), kDataSize), 0);
        image.memory.read_bytes(kLists, std::span(v.data() + kDataSize, kListsSize), 0);
        return v;
    }
    uint32_t v0() { return gx2().state().uniforms.vertex()[0]; }
};

// ---------------------------------------------------------------- unit
void test_unit() {
    test::require(mf::classify("coreinit", "memcpy") == mf::kCopy && mf::classify("coreinit", "memmove") == mf::kCopy &&
                      mf::classify("coreinit", "OSBlockMove") == mf::kCopy,
                  "the three copies");
    test::require(mf::classify("coreinit", "memset") == mf::kNone && mf::classify("nn_ac", "memcpy") == mf::kNone &&
                      mf::classify("coreinit", "OSLockMutex") == mf::kNone,
                  "nothing else");
    mf::ListPages p;
    test::require(!p.any(0, 0xFFFFFFFFu) && p.pages_set() == 0, "empty");
    p.mark(0x30000FFF, 2);  // straddles two pages
    test::require(p.pages_set() == 2 && p.any(0x30000000, 1) && p.any(0x30001FFF, 1) && !p.any(0x30002000, 0x1000) &&
                      !p.any(0x2FFFF000, 0x1000),
                  "page edges");
    test::require(!p.any(0x30000000, 0), "count 0 never hits (on_guest_copy returns early)");
    mf::ListPages q;
    q.mark(0x40000000, 0);  // size 0 still owns its first page (the overlap walk erases it)
    test::require(q.pages_set() == 1 && q.any(0x40000FFF, 1), "size 0 = one page");
    mf::ListPages r;
    r.mark(0x50000000 - 0x1000, 0x42000);  // spans several 64-page words
    test::require(r.pages_set() == 0x42, "word spans");
    test::require(r.any(0x5003FFFF, 1) && !r.any(0x50041000, 0x100000), "word span ends");
    mf::ListPages top;
    top.mark(0xFFFFF000, 0x2000);  // clipped at 2^32
    test::require(top.pages_set() == 1 && top.any(0xFFFFFFF0, 0x10) && !top.any(0, 0x1000), "top of space, no wrap");
    struct L {
        uint32_t size;
    };
    std::map<uint32_t, L> lists;
    lists[0x30000000].size = 0x100;
    lists[0x30008000].size = 0x2000;
    p.mark(0x60000000, 0x1000);
    p.rebuild(lists);
    test::require(p.pages_set() == 3 && p.any(0x30000000, 1) && p.any(0x30009FFF, 1) && !p.any(0x60000000, 1) &&
                      !p.any(0x30001000, 1),
                  "rebuild = exactly the table");
    // registry: no map, or two live runtimes -> gate
    mf::set_override(0);
    {
        mf::Publication none;
        test::require(none.pages() == nullptr && mf::copy_needs_gate(kData, kData + 0x100, 4), "word off: gate");
    }
    mf::set_override(1);
    {
        mf::Publication a;
        test::require(a.pages() != nullptr && !mf::copy_needs_gate(kData, kData + 0x100, 4), "one runtime, clear");
        a.pages()->mark(kData, 1);
        test::require(mf::copy_needs_gate(kData + 0x10, kData + 0x2000, 4), "destination page set");
        test::require(mf::copy_needs_gate(kData + 0x2000, kData + 0x10, 4), "source page set");
        {
            mf::Publication b;
            test::require(mf::copy_needs_gate(0x70000000, 0x71000000, 4), "two live runtimes: gate");
        }
        test::require(!mf::copy_needs_gate(0x70000000, 0x71000000, 4) || mf::registry().active.load() == nullptr,
                      "back to one");
    }
    test::require(mf::copy_needs_gate(0x70000000, 0x71000000, 4), "none live: gate");
    mf::set_override(-1);
}

// ---------------------------------------------------------------- differential
struct StepResult {
    std::vector<uint8_t> bytes;
    std::string table;
    uint64_t bumps{}, pages{};
    bool moved{};
    uint32_t v0{};
    uint64_t submitted{};
};

enum class Control { none, no_mark, no_gen };

// The buggy copy of control no_gen: the same bytes and the same table update, but no nxgen bump (write8 = the
// store path recompiled code uses) -- the "fast memcpy path that missed the gen bump".
Gx2Runtime* g_buggy_gx2 = nullptr;
HleAction copy_without_bump(CPUContext& cpu, GuestMemory& memory) {
    std::vector<uint8_t> tmp(cpu.gpr[5]);
    memory.read_bytes(cpu.gpr[4], tmp, cpu.pc);
    for (uint32_t i = 0; i < tmp.size(); ++i) memory.write8(cpu.gpr[3] + i, tmp[i], cpu.pc);
    g_buggy_gx2->on_guest_copy(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5]);
    return HleAction::return_to_lr;
}

// Runs one schedule; returns "" when off and on agree at every step, else the first difference.
std::string differential(uint32_t seed, Control control, uint64_t* ungated_out = nullptr, uint64_t* fallback_out = nullptr) {
    wgen::Map* gen = wgen::activate();
    Fixture off(false);
    Fixture on(true, control == Control::no_gen ? HleHandler(copy_without_bump) : HleHandler{});
    g_buggy_gx2 = &on.gx2();
    test::require(off.gx2().list_pages_for_test() == nullptr && on.gx2().list_pages_for_test() != nullptr,
                  "only the word-on runtime publishes a map");
    mf::no_mark_for_test().store(control == Control::no_mark);
    for (Fixture* f : {&off, &on}) {
        for (uint32_t i = 0; i < 0x1000; i += 4) f->image.memory.write32(kData + i, 0xA0000000 + i * 3, 0);
        for (uint32_t i = 0x2000; i < kDataSize; i += 4) f->image.memory.write32(kData + i, seed * 7 + i, 0);
    }
    std::mt19937 rng(seed);
    const auto rnd = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const uint64_t ungated0 = mf::registry().ungated.load(), fallback0 = mf::registry().fallback.load();
    std::string diff;
    for (int step = 0; step < 160 && diff.empty(); ++step) {
        // choose the step once (both runtimes get the same one)
        const uint32_t kind = rnd(12);
        const uint32_t import = Memcpy + rnd(3);
        const uint32_t list_slot = rnd(16);
        const uint32_t list_addr = kLists + list_slot * 0x1000 + (rnd(2) ? 0 : 0x800);
        const uint32_t regs = 1 + rnd(8);
        const uint32_t count = 1 + rnd(rnd(4) == 0 ? 0x2400 : 0x200);
        const uint32_t data_off = 0x2000 + rnd(kDataSize - 0x2000 - 0x2400);
        const uint32_t data_off2 = 0x2000 + rnd(kDataSize - 0x2000 - 0x2400);
        const uint32_t list_off = rnd(kListsSize - 0x2400);
        const uint32_t shift = 1 + rnd(64);
        const uint32_t pick = rng();
        const uint32_t seed_val = rng();
        StepResult res[2];
        for (int side = 0; side < 2; ++side) {
            Fixture& f = side == 0 ? off : on;
            const uint64_t b0 = gen->bumps(wgen::kSrcMemWrite), p0 = gen->pages_bumped();
            const uint32_t now0 = gen->now();
            uint32_t dst = 0, cnt = 0;
            switch (kind) {
            case 0:
            case 1: {  // re-fill uniforms, record a list
                for (uint32_t i = 0; i < 0x40; i += 4) f.image.memory.write32(kData + 0x400 + i, seed_val + i, 0);
                f.record(list_addr, regs);
                break;
            }
            case 2: {  // replay a recorded list (memo), if any
                const auto lists = Access::lists(f.gx2());
                if (!lists.empty()) {
                    const auto& [a, s] = lists[pick % lists.size()];
                    f.issue(Call, {a, s});
                }
                break;
            }
            case 3:
            case 4:
            case 5:
            case 6: {  // disjoint data copy (ungated with the word, unless a clone put a list there)
                dst = kData + data_off;
                cnt = count;
                f.copy(import, dst, kData + data_off2, cnt);
                break;
            }
            case 7: {  // overlapping memmove inside the data area
                dst = kData + data_off + shift;
                cnt = count;
                f.copy(Memmove, dst, kData + data_off, cnt);
                break;
            }
            case 8: {  // data over the list area (drops overlapped lists)
                dst = kLists + list_off;
                cnt = count;
                f.copy(import, dst, kData + data_off, cnt);
                break;
            }
            case 9:
            case 10: {  // a recorded list as the source with its size: clone (to the data or the list area)
                const auto lists = Access::lists(f.gx2());
                if (!lists.empty()) {
                    const auto& [a, s] = lists[pick % lists.size()];
                    dst = (pick & 0x100) ? kData + data_off : kLists + list_off;
                    cnt = s;
                    if (cnt != 0 && dst != a) f.copy(import, dst, a, cnt);
                    else dst = cnt = 0;
                }
                break;
            }
            default:  // retire (rebuilds the page map)
                f.retire();
                break;
            }
            res[side].bytes = f.bytes();
            res[side].table = Access::table(f.gx2());
            res[side].bumps = gen->bumps(wgen::kSrcMemWrite) - b0;
            res[side].pages = gen->pages_bumped() - p0;
            res[side].moved = cnt == 0 || gen->range_gen(dst, cnt) > now0;
            res[side].v0 = f.v0();
            res[side].submitted = f.submitted;
        }
        const std::string at = "seed " + std::to_string(seed) + " step " + std::to_string(step) + " kind " +
                               std::to_string(kind) + ": ";
        if (res[0].bytes != res[1].bytes) diff = at + "guest bytes differ";
        else if (res[0].table != res[1].table)
            diff = at + "list table differs\n off " + res[0].table + "\n on  " + res[1].table;
        else if (res[0].bumps != res[1].bumps || res[0].pages != res[1].pages)
            diff = at + "nxgen bumps differ (" + std::to_string(res[0].bumps) + "/" + std::to_string(res[0].pages) +
                   " vs " + std::to_string(res[1].bumps) + "/" + std::to_string(res[1].pages) + ")";
        else if (res[0].moved != res[1].moved || !res[1].moved) diff = at + "destination generation did not move";
        else if (res[0].v0 != res[1].v0 || res[0].submitted != res[1].submitted) diff = at + "replay result differs";
    }
    mf::no_mark_for_test().store(false);
    if (ungated_out) *ungated_out = mf::registry().ungated.load() - ungated0;
    if (fallback_out) *fallback_out = mf::registry().fallback.load() - fallback0;
    // gate accounting: the word-on runtime entered the gate once less per ungated copy
    if (diff.empty() && control == Control::none) {
        const uint64_t saved = mf::registry().ungated.load() - ungated0;
        if (off.gate.enters.load() != on.gate.enters.load() + saved)
            diff = "gate entries: off " + std::to_string(off.gate.enters.load()) + " on " +
                   std::to_string(on.gate.enters.load()) + " ungated " + std::to_string(saved);
    }
    mf::set_override(-1);
    return diff;
}

void test_differential() {
    gx2lean::set_mask_for_test(gx2lean::kImport);
    set_lean_import_override(1);
    uint64_t ungated = 0, fallback = 0;
    for (uint32_t seed = 1; seed <= 24; ++seed) {
        uint64_t u = 0, fb = 0;
        const std::string d = differential(seed, Control::none, &u, &fb);
        test::require(d.empty(), d);
        ungated += u;
        fallback += fb;
    }
    test::require(ungated > 500 && fallback > 50,
                  "both paths exercised: ungated " + std::to_string(ungated) + " fallback " + std::to_string(fallback));
    std::printf("differential: 24 schedules identical, ungated %llu, gated fallback %llu\n",
                static_cast<unsigned long long>(ungated), static_cast<unsigned long long>(fallback));
    // controls: each must be caught by some schedule
    for (const auto& [control, name] : {std::pair{Control::no_mark, "no_mark"}, std::pair{Control::no_gen, "no_gen"}}) {
        std::string caught;
        for (uint32_t seed = 1; seed <= 24 && caught.empty(); ++seed) caught = differential(seed, control);
        test::require(!caught.empty(), std::string("negative control not caught: ") + name);
        if (control == Control::no_gen)
            test::require(caught.find("nxgen") != std::string::npos || caught.find("generation") != std::string::npos,
                          "no_gen is caught by the generation checks: " + caught);
        std::printf("control %s caught: %s\n", name, caught.substr(0, 120).c_str());
    }
    // the word needs the import cache (the copy bit is cached per slot)
    gx2lean::set_mask_for_test(0);
    {
        Fixture f(true);
        const uint64_t before = mem_ungated_calls();
        f.copy(Memcpy, kData + 0x3000, kData + 0x5000, 64);
        test::require(mem_ungated_calls() == before, "no import cache: gated");
    }
    gx2lean::set_mask_for_test(gx2lean::kImport);
    {
        Fixture f(true);
        const uint64_t before = mem_ungated_calls();
        f.copy(Memcpy, kData + 0x3000, kData + 0x5000, 64);
        test::require(mem_ungated_calls() == before + 1, "import cache: ungated");
    }
    mf::set_override(-1);
    set_lean_import_override(-1);
    gx2lean::set_mask_for_test(0);
}

// ---------------------------------------------------------------- stress (TSan)
void test_stress(bool noskip) {
    gx2lean::set_mask_for_test(gx2lean::kImport);
    set_lean_import_override(1);
    wgen::activate();
    Fixture f(true);
    std::vector<std::unique_ptr<Executor>> ex;
    for (int i = 0; i < 4; ++i) ex.push_back(f.make_executor());
    mf::no_skip_for_test().store(noskip);
    // nxtsantri: `stop` and `started` are relaxed (no happens-before under TSan), and the GX2 thread edits the table
    // only once every copier is copying. Before, a seq_cst stop let copier edits after it happen-after all of the GX2
    // thread's edits, and on a loaded box (copiers starting late) the noskip control raced unseen by TSan.
    std::atomic<bool> stop{false};
    std::atomic<int> started{0};
    std::atomic<uint64_t> copies{0};
    const uint64_t ungated0 = mf::registry().ungated.load();
    std::thread gx2_thread([&] {
        std::mt19937 rng(99);
        while (started.load(std::memory_order_relaxed) < 3) std::this_thread::yield();
        for (int i = 0; i < 400; ++i) {
            const uint32_t list = kLists + (rng() % 16) * 0x1000;
            const uint32_t size = f.record(list, 1 + rng() % 8);
            f.issue(Call, {list, size});
            if (i % 50 == 49) f.retire();  // retire runs under the gate on the device (GX2 handlers)
        }
        stop.store(true, std::memory_order_relaxed);
    });
    std::vector<std::thread> copiers;
    for (int t = 1; t < 4; ++t) {
        copiers.emplace_back([&, t] {
            std::mt19937 rng(t);
            // each copier its own data slice (disjoint guest buffers = no guest race)
            const uint32_t base = kData + 0x2000 + (t - 1) * 0x4000;
            uint32_t mine = 0;
            while (!stop.load(std::memory_order_relaxed) || mine < 150) {
                ++mine;
                const uint32_t import = Memcpy + rng() % 3;
                const uint32_t n = 1 + rng() % 0x800;
                if (noskip || rng() % 8 != 0) {
                    f.copy(*ex[t], import, base + rng() % 0x1000, base + 0x2000 + rng() % 0x1000, n);
                } else {
                    // over a list page (gated fallback: the table edit is serialised by the gate)
                    f.copy(*ex[t], import, kLists + (rng() % 16) * 0x1000 + rng() % 0x100, base + rng() % 0x1000,
                           1 + rng() % 0x100);
                }
                copies.fetch_add(1);
                if (mine == 1) started.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    gx2_thread.join();
    for (auto& c : copiers) c.join();
    mf::no_skip_for_test().store(false);
    const uint64_t ungated = mf::registry().ungated.load() - ungated0;
    std::printf("stress%s: %llu copies, %llu ungated\n", noskip ? "_noskip" : "",
                static_cast<unsigned long long>(copies.load()), static_cast<unsigned long long>(ungated));
    test::require(ungated > 100, "copies ran ungated");
    mf::set_override(-1);
    set_lean_import_override(-1);
    gx2lean::set_mask_for_test(0);
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "unit" || mode == "all") test_unit();
    if (mode == "diff" || mode == "all") test_differential();
    if (mode == "stress" || mode == "all") test_stress(false);
    if (mode == "stress_noskip") test_stress(true);
    std::printf("mem_ungated_test %s ok\n", mode.c_str());
    return 0;
}
