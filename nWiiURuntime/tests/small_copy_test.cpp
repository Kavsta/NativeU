// nxsmallcpy NWIIU_NX_SMALLCPY (runtime/small_copy.h): <= 64 B memcpy / memmove / OSBlockMove / memset in place.
//
//   unit   try_run against a byte-exact reference: sizes 0..65, unaligned, overlap forward / backward, page
//          crossing, both guest pages' fast bits required; read-only, unmapped, untouched, watched, paged memory
//          and > 64 B go to the handler with nothing written; the nxgen generation of the destination moves.
//          Controls: a forward-only byte copy and a store without the bump are caught by the same checks.
//   exec   the real handlers through the lean import loop, word off vs on (MEM_UNGATED on, gate counted): same
//          bytes, r3, generation behaviour; in-place calls only with the word; watched / list-page / > 64 B
//          calls take the handler.
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/gx2_lean.h"
#include "runtime/lean_import.h"
#include "runtime/machine.h"
#include "runtime/mem_ungated.h"
#include "runtime/memory_watch.h"
#include "runtime/small_copy.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime;
namespace sc = smallcpy;
namespace mf = memfree;

constexpr uint32_t kBase = 0x20000000, kSize = 0x6000;  // unit: 6 pages
constexpr uint32_t kRo = 0x21000000, kCold = 0x22000000, kUnmapped = 0x23000000;

std::vector<uint8_t> dump(const GuestMemory& m, uint32_t at, uint32_t n) {
    std::vector<uint8_t> v(n);
    m.read_bytes(at, v, 0);
    return v;
}

void fill_pattern(GuestMemory& m, uint32_t at, uint32_t n, uint32_t seed) {
    for (uint32_t i = 0; i < n; ++i) m.write8(at + i, static_cast<uint8_t>((i * 31 + seed) ^ (i >> 8)), 0);
}

bool run(uint8_t kind, GuestMemory& m, uint32_t dst, uint32_t src, uint32_t n, uint32_t* r3 = nullptr) {
    CPUContext cpu;
    cpu.gpr[3] = dst;
    cpu.gpr[4] = src;
    cpu.gpr[5] = n;
    const bool ok = sc::try_run(kind, cpu, m);
    if (r3) *r3 = cpu.gpr[3];
    return ok;
}

// memmove semantics on a model of the region.
void model_move(std::vector<uint8_t>& v, uint32_t dst, uint32_t src, uint32_t n) {
    std::memmove(v.data() + (dst - kBase), v.data() + (src - kBase), n);
}

int g_watch_hits = 0;
void on_watch(void*, uint32_t, uint32_t, uint32_t, bool) { ++g_watch_hits; }

void test_unit() {
    setenv("NWIIU_GMEM_FAST", "1", 1);
    wgen::Map* gen = wgen::activate();
    GuestMemory m;
    test::require(m.has_arena() && m.mode() == GmemMode::fast, "fast arena");
    m.map(kBase, kSize, {true, true, false});
    m.map(kRo, 0x1000, {true, false, false}, std::array<uint8_t, 4>{1, 2, 3, 4});
    m.map(kCold, 0x2000, {true, true, false});
    fill_pattern(m, kBase, kSize, 7);
    std::vector<uint8_t> model = dump(m, kBase, kSize);

    // sizes 0..65, unaligned, disjoint and overlapping both ways, page crossing of source / destination / both
    const std::array<uint32_t, 8> anchors{0x100, 0x101, 0x103, 0xFC0, 0xFFF, 0x1FE1, 0x2FFD, 0x3007};
    const std::array<int, 11> shifts{-64, -17, -3, -1, 0, 1, 3, 17, 63, 64, 0x1001};
    uint64_t done = 0, forward_control = 0;
    for (uint32_t n = 0; n <= 65; ++n) {
        for (uint32_t a : anchors) {
            for (int s : shifts) {
                const uint32_t src = kBase + a, dst = static_cast<uint32_t>(kBase + a + s);
                for (uint8_t kind : {sc::kMemcpy, sc::kMemmove, sc::kBlockMove}) {
                    const uint32_t now = gen->now();
                    uint32_t r3 = 0;
                    const bool ok = run(kind, m, dst, src, n, &r3);
                    test::require(ok == (n <= 64), "size limit, n=" + std::to_string(n));
                    if (!ok) continue;
                    ++done;
                    // negative control: what a forward byte loop would have produced
                    std::vector<uint8_t> forward = model;
                    for (uint32_t i = 0; i < n; ++i) forward[dst - kBase + i] = forward[src - kBase + i];
                    model_move(model, dst, src, n);
                    forward_control += forward != model;
                    test::require(r3 == dst, "r3 = destination");
                    test::require(dump(m, kBase, kSize) == model, "bytes n=" + std::to_string(n) + " a=" +
                                  std::to_string(a) + " s=" + std::to_string(s));
                    test::require(n == 0 || (gen->range_gen(dst, n) > now), "destination generation moved");
                }
            }
        }
        // memset
        const uint32_t dst = kBase + 0xFE0 + n % 7, now = gen->now();
        CPUContext cpu;
        cpu.gpr[3] = dst;
        cpu.gpr[4] = 0x1234AB;
        cpu.gpr[5] = n;
        test::require(sc::try_run(sc::kMemset, cpu, m) == (n <= 64), "memset size limit");
        if (n <= 64) {
            std::memset(model.data() + (dst - kBase), 0xAB, n);
            test::require(dump(m, kBase, kSize) == model && cpu.gpr[3] == dst, "memset bytes");
            test::require(n == 0 || gen->range_gen(dst, n) > now, "memset generation");
        }
    }
    test::require(forward_control > 100, "control: a forward-only copy differs on overlaps");
    {  // control: a store without the bump is seen by the generation check
        const uint32_t now = gen->now();
        m.write8(kBase + 0x10, 0x5A, 0);
        test::require(!(gen->range_gen(kBase + 0x10, 1) > now), "control: plain store does not move the generation");
        model = dump(m, kBase, kSize);
    }

    const auto refused = [&](uint32_t dst, uint32_t src, uint32_t n, const char* why) {
        const uint32_t now = gen->now();
        for (uint8_t kind : {sc::kMemcpy, sc::kBlockMove})
            test::require(!run(kind, m, dst, src, n), std::string("refused: ") + why);
        test::require(gen->now() == now && dump(m, kBase, kSize) == model, std::string("untouched: ") + why);
    };
    refused(kRo, kBase, 8, "read-only destination");
    refused(kUnmapped, kBase, 8, "unmapped destination");
    refused(kBase, kUnmapped, 8, "unmapped source");
    refused(kBase + kSize - 4, kBase, 8, "destination runs off the mapping");
    refused(kBase, kBase + kSize - 4, 8, "source runs off the mapping");
    refused(0xFFFFFFF0u, kBase, 32, "top of the address space");
    refused(kBase, kCold, 8, "untouched source page");
    refused(kCold + 0x10, kBase, 8, "untouched destination page");
    m.write8(kCold, 1, 0);  // first page touched, second not
    refused(kCold + 0xFF0, kBase, 0x20, "second destination page untouched");

    // read-only source is fine
    test::require(run(sc::kMemcpy, m, kBase + 0x200, kRo, 4), "read-only source");
    model[0x200] = 1, model[0x201] = 2, model[0x202] = 3, model[0x203] = 4;
    test::require(dump(m, kBase, kSize) == model, "ro source bytes");

    // write watch: a watched page on either side, or the second page of a crossing, goes to the handler
    set_guest_access_watch(on_watch, nullptr);
    test::require(watch_guest_pages(m, kBase + 0x4000, 0x1000), "watch");
    refused(kBase + 0x4010, kBase, 8, "watched destination");
    refused(kBase, kBase + 0x4010, 8, "watched source");
    refused(kBase + 0x3FF0, kBase, 0x20, "crossing into a watched page");
    refused(kBase, kBase + 0x3FF0, 0x20, "source crossing into a watched page");
    test::require(run(sc::kMemcpy, m, kBase + 0x3000, kBase, 0x20), "the page next to a watched one");
    model_move(model, kBase + 0x3000, kBase, 0x20);
    set_guest_access_watch(nullptr, nullptr);

    unsetenv("NWIIU_GMEM_FAST");
    GuestMemory paged;
    paged.map(kBase, 0x2000, {true, true, false});
    paged.write8(kBase, 1, 0);
    test::require(!run(sc::kMemcpy, paged, kBase + 0x100, kBase, 8), "paged memory: handler");
    std::printf("unit: %llu in-place calls, forward-only control differs in %llu\n",
                static_cast<unsigned long long>(done), static_cast<unsigned long long>(forward_control));
}

// ---------------------------------------------------------------- through the executor
constexpr uint32_t kCallBlk = 0x02000010, kDoneBlk = 0x02000014;
constexpr uint32_t kData = 0x20000000, kDataSize = 0x8000;
constexpr std::array<const char*, 4> kNames{"memcpy", "memmove", "OSBlockMove", "memset"};
constexpr uint32_t import_pc(uint32_t id) { return 0xC0000000 + id * 4; }

struct Args {
    uint32_t import, dst, src, count;
} g_args;
void call_block(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.gpr[3] = g_args.dst;
    cpu.gpr[4] = g_args.src;
    cpu.gpr[5] = g_args.count;
    cpu.lr = kDoneBlk;
    cpu.pc = import_pc(g_args.import);
}
void done_block(CPUContext& cpu, GuestMemory&) {
    cpu.instruction_count += 1;
    cpu.running = false;
}
struct CountGate : HleGate {
    uint64_t enters{0};
    void enter() override { ++enters; }
    void leave() override {}
};

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<Machine> machine;
    std::unique_ptr<Executor> executor;
    CountGate gate;
    bool word;
    explicit Fixture(bool word_on) : word(word_on) {
        test::require(image.memory.has_arena(), "arena image");  // main sets NWIIU_GMEM_FAST first
        // the word-off reference publishes no list-page map (two live runtimes would gate every copy)
        mf::set_override(word ? 1 : 0);
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(0x02000000, 0x100, {true, false, true}, branch);
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(import_pc(i), ImportTarget{"coreinit", kNames[i]});
        machine = std::make_unique<Machine>(image);
        executor = std::make_unique<Executor>(image);
        for (const auto& [pc, target] : image.imports) {
            const HleHandler* h = machine->cafe_runtime().find_handler(target.module, target.symbol);
            test::require(h != nullptr, "handler " + target.symbol);
            executor->register_hle(pc, *h);
        }
        executor->register_native(kCallBlk, 1, call_block);
        executor->register_native(kDoneBlk, 1, done_block);
        executor->set_native_chain(1);
        executor->set_hle_gate(&gate);
        fill_pattern(image.memory, kData, kDataSize, 3);
    }
    bool keep_map{false};  // bench: MEM_UNGATED stays on in both arms
    uint32_t call(uint32_t import, uint32_t dst, uint32_t src, uint32_t count) {
        sc::set_override(word ? 1 : 0);
        mf::set_override(word || keep_map ? 1 : 0);
        g_args = {import, dst, src, count};
        CPUContext cpu;
        cpu.pc = kCallBlk;
        for (int guard = 0; guard < 8 && cpu.running; ++guard) executor->run_slice(cpu, cpu.instruction_count + 1000);
        test::require(!cpu.running, "program completes");
        return cpu.gpr[3];
    }
};

void test_exec() {
    gx2lean::set_mask_for_test(gx2lean::kImport);
    set_lean_import_override(1);
    wgen::Map* gen = wgen::activate();
    Fixture off(false), on(true);
    std::mt19937 rng(11);
    const auto rnd = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    const uint64_t before = sc::calls();
    uint64_t expected = 0;
    for (int step = 0; step < 3000; ++step) {
        const uint32_t import = rnd(4), count = rnd(rnd(5) == 0 ? 0x300 : 66);
        const uint32_t dst = kData + 0x100 + rnd(0x3000), src = import == 3 ? rnd(256) :
                             (rnd(2) ? dst + rnd(130) - 65 : kData + 0x100 + rnd(0x3000));
        uint32_t r[2];
        bool moved[2];
        for (int side = 0; side < 2; ++side) {
            Fixture& f = side ? on : off;
            const uint32_t now = gen->now();
            r[side] = f.call(import, dst, src, count);
            moved[side] = count != 0 && gen->range_gen(dst, count) > now;
        }
        expected += count <= 64;
        test::require(r[0] == r[1] && r[1] == dst, "r3");
        test::require(dump(off.image.memory, kData, kDataSize) == dump(on.image.memory, kData, kDataSize),
                      "bytes differ at step " + std::to_string(step));
        // the byte-loop OSBlockMove never bumped; the in-place path may only add a bump
        test::require(moved[1] || !moved[0], "generation lost");
        test::require(count == 0 || moved[1] || count > 64, "in place moves the generation");
    }
    test::require(sc::calls() - before == expected && expected > 1500,
                  "in place: " + std::to_string(sc::calls() - before) + " of " + std::to_string(expected));

    const auto taken = [&](uint32_t import, uint32_t dst, uint32_t src, uint32_t n) {
        const uint64_t c = sc::calls();
        on.call(import, dst, src, n);
        return sc::calls() != c;
    };
    for (uint32_t i = 0; i < 4; ++i) test::require(taken(i, kData + 0x100, kData + 0x200, 16), "taken");
    test::require(!taken(2, kData + 0x100, kData + 0x200, 65), "65 bytes: handler");
    // a recorded display-list page: the copy takes the gated handler (table edit); memset has no table to edit
    off.machine.reset();  // one live runtime again
    on.executor.reset();
    on.machine.reset();
    Fixture one(true);
    mf::registry().active.load()->mark(kData + 0x5000, 0x100);
    const auto taken1 = [&](uint32_t import, uint32_t dst, uint32_t src, uint32_t n) {
        const uint64_t c = sc::calls(), g = one.gate.enters;
        one.call(import, dst, src, n);
        return std::pair{sc::calls() != c, one.gate.enters != g};
    };
    test::require(taken1(2, kData + 0x100, kData + 0x200, 16) == std::pair{true, false}, "clear pages: in place");
    test::require(taken1(2, kData + 0x5010, kData + 0x200, 16) == std::pair{false, true}, "list destination: gated");
    test::require(taken1(0, kData + 0x100, kData + 0x5010, 16) == std::pair{false, true}, "list source: gated");
    // write watch through the whole path
    set_guest_access_watch(on_watch, nullptr);
    test::require(watch_guest_pages(one.image.memory, kData + 0x6000, 0x1000), "watch");
    for (uint32_t i = 0; i < 4; ++i) {
        test::require(!taken1(i, kData + 0x6010, i == 3 ? 0 : kData + 0x200, 16).first, "watched: handler");
    }
    set_guest_access_watch(nullptr, nullptr);
    // MEM_UNGATED off: copies keep the handler, memset still runs in place
    one.word = false;  // MEM_UNGATED off for the call; SMALLCPY forced back on below
    {
        const uint64_t c = sc::calls();
        mf::set_override(0);
        sc::set_override(1);
        for (const uint32_t import : {2u, 3u}) {
            g_args = {import, kData + 0x100, kData + 0x200, 16};
            CPUContext cpu;
            cpu.pc = kCallBlk;
            for (int guard = 0; guard < 8 && cpu.running; ++guard)
                one.executor->run_slice(cpu, cpu.instruction_count + 1000);
            test::require(sc::calls() - c == (import == 3 ? 1u : 0u), "no MEM_UNGATED: only memset in place");
        }
    }
    std::printf("exec: %llu in-place calls, watch hits %d\n", static_cast<unsigned long long>(sc::calls() - before),
                g_watch_hits);
    sc::set_override(-1);
    mf::set_override(-1);
    set_lean_import_override(-1);
    gx2lean::set_mask_for_test(0);
}

// ---------------------------------------------------------------- ns per call (not a ctest)
void bench() {
    gx2lean::set_mask_for_test(gx2lean::kImport);
    set_lean_import_override(1);
    wgen::activate();
    Fixture f(true);
    f.keep_map = true;
    for (const uint32_t n : {4u, 16u, 63u, 64u}) {
        for (const uint32_t import : {2u, 0u, 3u}) {
            double ns[2];
            for (int word = 0; word < 2; ++word) {
                f.word = word != 0;
                double best = 1e18;
                for (int rep = 0; rep < 5; ++rep) {
                    const auto t0 = std::chrono::steady_clock::now();
                    for (int i = 0; i < 200000; ++i) f.call(import, kData + 0x101, kData + 0x2003, n);
                    const auto t1 = std::chrono::steady_clock::now();
                    best = std::min(best, std::chrono::duration<double, std::nano>(t1 - t0).count() / 200000);
                }
                ns[word] = best;
            }
            std::printf("bench %-11s n=%-2u  off %6.1f ns  on %6.1f ns (per call incl. native block + slice)\n",
                        kNames[import], n, ns[0], ns[1]);
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    setenv("NWIIU_GMEM_FAST", "1", 1);  // before any GuestMemory is built
    if (mode == "unit" || mode == "all") test_unit();
    if (mode == "exec" || mode == "all") test_exec();
    if (mode == "bench") bench();
    return 0;
}
