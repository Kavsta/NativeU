// nxgen2 (write_gen.h, NWIIU_NX_GEN_INVAL): which GX2Invalidate calls bump the
// write generation. Synthetic data only.
//   - mode matrix: every policy x every single mode bit, CPU + bit, all bits,
//     out-of-mask bits x {no range (0, -1), a range}, against an independent spec;
//   - the GX2Invalidate HLE import follows the policy; every GPU-side writer of
//     guest RAM (DMAECopyMem / DMAEFillMem, bulk writers used by stream-out,
//     readbacks, surface copy / clear / depth fallbacks, movie frames, FS) still
//     bumps under narrow / cpu;
//   - equivalence model: random CPU writes (always made visible by DCFlush or a
//     CPU-mode GX2Invalidate, ranged or not), GPU writes through the hooks,
//     GPU-cache-only invalidates and draws; with narrow / cpu a reuse never
//     serves stale bytes, and a negative control (a GPU writer without its hook)
//     is caught;
//   - concurrent invalidates + bumps + readers (TSan).
#undef NDEBUG
#include "runtime/executor.h"
#include "runtime/machine.h"
#include "runtime/memory.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {
using nwii::runtime::ExecutionImage;
using nwii::runtime::GuestMemory;
using nwii::runtime::GmemMode;
using nwii::runtime::Machine;
using nwii::runtime::StopCategory;
namespace wgen = nwii::runtime::wgen;
using wgen::InvalAction;
using wgen::InvalPolicy;

constexpr uint32_t kReturn = 0x02000000;
constexpr uint32_t kImport = 0xC0000000;
constexpr uint32_t kData = 0x10000000;
constexpr uint32_t kFar = 0x10200000;

// Independent spec (written from WUT gx2/enum.h, not from inval_action).
InvalAction spec(InvalPolicy p, uint32_t mode, uint32_t size) {
    const uint32_t m = mode & 0x1FF;
    if (m == 0) return InvalAction::none;
    const bool no_range = size == 0 || size == 0xFFFFFFFFu;
    const bool cpu = (m & 0x40) != 0;
    switch (p) {
    case InvalPolicy::all: return no_range ? InvalAction::all : InvalAction::range;
    case InvalPolicy::narrow:
        if (cpu) return no_range ? InvalAction::all : InvalAction::range;
        return no_range ? InvalAction::none : InvalAction::range;
    case InvalPolicy::cpu:
        if (cpu) return no_range ? InvalAction::all : InvalAction::range;
        return InvalAction::none;
    }
    return InvalAction::none;
}

void test_parse() {
    test::require(wgen::parse_inval(nullptr) == InvalPolicy::all, "unset = all (nxgen behaviour)");
    test::require(wgen::parse_inval("all") == InvalPolicy::all, "all");
    test::require(wgen::parse_inval("narrow") == InvalPolicy::narrow, "narrow");
    test::require(wgen::parse_inval("cpu") == InvalPolicy::cpu, "cpu");
    test::require(wgen::parse_inval("NARROW") == InvalPolicy::all && wgen::parse_inval("") == InvalPolicy::all,
                  "unknown = all (safe)");
    test::require(wgen::Config{}.inval == InvalPolicy::all, "Config default all");
}

void test_matrix() {
    std::vector<uint32_t> modes{0, 0x200, 0x400 /*outside the mask*/, 0x1FF, 0x1BF /*all but CPU*/};
    for (uint32_t b = 0; b < 9; ++b) {
        modes.push_back(1u << b);
        modes.push_back((1u << b) | 0x40);
        modes.push_back((1u << b) | 0x200);
    }
    const uint32_t sizes[] = {0, 0xFFFFFFFFu, 0x100, 0x2000};
    int cases = 0;
    for (const auto p : {InvalPolicy::all, InvalPolicy::narrow, InvalPolicy::cpu}) {
        for (const uint32_t mode : modes) {
            for (const uint32_t size : sizes) {
                const InvalAction want = spec(p, mode, size);
                test::require(wgen::inval_action(p, mode, size) == want, "inval_action matches the spec");
                // and the map does what the action says
                wgen::Map m;
                m.set_inval_policy(p);
                m.bump(kData, 1, wgen::kSrcOther);  // some history
                const uint32_t g_in = m.range_gen(kData + 0x1000, 1), g_far = m.range_gen(kFar, 1);
                const uint32_t g_out = m.range_gen(kData + 0x8000, 1);
                const uint64_t skip = m.bumps(wgen::kSrcGx2InvalSkip);
                const uint64_t all = m.bumps(wgen::kSrcGx2InvalAll);
                const uint64_t rng = m.bumps(wgen::kSrcGx2Inval);
                test::require(m.invalidate(mode, kData + 0x1000, size) == want, "Map::invalidate returns the action");
                const bool in = m.range_gen(kData + 0x1000, 1) > g_in, far = m.range_gen(kFar, 1) > g_far,
                           out = m.range_gen(kData + 0x8000, 1) > g_out;
                switch (want) {
                case InvalAction::all:
                    test::require(in && far && out && m.bumps(wgen::kSrcGx2InvalAll) == all + 1, "all: everything moves");
                    break;
                case InvalAction::range:
                    test::require(in && !far && !out && m.bumps(wgen::kSrcGx2Inval) == rng + 1,
                                  "range: only the range moves (never everything)");
                    break;
                case InvalAction::none:
                    test::require(!in && !far && !out, "none: nothing moves");
                    test::require(m.bumps(wgen::kSrcGx2InvalSkip) == skip + ((mode & 0x1FF) != 0 ? 1 : 0),
                                  "a filtered call is counted as skipped (mode 0 is not a call)");
                    break;
                }
                ++cases;
            }
        }
    }
    test::require(cases == 3 * 32 * 4, "matrix size");
    // the headline cases spelled out
    test::require(wgen::inval_action(InvalPolicy::narrow, 0x41 /*CPU_ATTRIBUTE_BUFFER*/, 0xFFFFFFFFu) == InvalAction::all,
                  "narrow: CPU mode without range still bumps everything");
    test::require(wgen::inval_action(InvalPolicy::narrow, 0x0F, 0xFFFFFFFFu) == InvalAction::none,
                  "narrow: GPU-cache-only invalidate-all (Color Splash 0xF,-1) bumps nothing");
    test::require(wgen::inval_action(InvalPolicy::narrow, 0x02, 0x400) == InvalAction::range,
                  "narrow: GPU-cache-only with a range bumps the range");
    test::require(wgen::inval_action(InvalPolicy::cpu, 0x02, 0x400) == InvalAction::none,
                  "cpu: GPU-cache-only with a range bumps nothing");
}

void test_census() {
    wgen::Map m;
    m.set_inval_policy(InvalPolicy::narrow);
    std::array<uint64_t, wgen::kInvModeMask + 1> prev{};
    char text[256];
    test::require(wgen::format_inval_modes(m, prev, 10, text, sizeof text) == 0, "no calls, no text");
    for (int i = 0; i < 30; ++i) m.invalidate(0x2, 0, 0xFFFFFFFFu);
    for (int i = 0; i < 10; ++i) m.invalidate(0x41, 0, 0xFFFFFFFFu);
    m.invalidate(0x4, kData, 0x100);  // ranged: not in the census
    const int n = wgen::format_inval_modes(m, prev, 10, text, sizeof text);
    test::require(n > 0 && std::string(text) == " inv_all=0x2:3.0,0x41:1.0", std::string("census text: ") + text);
    test::require(wgen::format_inval_modes(m, prev, 10, text, sizeof text) == 0, "deltas: nothing new");
    test::require(m.bumps(wgen::kSrcGx2InvalSkip) == 30 && m.bumps(wgen::kSrcGx2InvalAll) == 10,
                  "skip / all counted");
    // tiny buffer never overruns
    for (int i = 0; i < 5; ++i) m.invalidate(0x8, 0, 0);
    char tiny[6];
    std::memset(tiny, 'x', sizeof tiny);
    wgen::format_inval_modes(m, prev, 1, tiny, sizeof tiny);
    test::require(tiny[sizeof tiny - 1] == '\0', "truncated, terminated");
}

// ---------------------------------------------------------------- HLE side
ExecutionImage make_image() {
    ExecutionImage image;
    image.stack_base = 0x4FF00000;
    image.stack_top = 0x50000000;
    constexpr std::array<uint8_t, 16> nops{0x60, 0, 0, 0, 0x60, 0, 0, 0, 0x60, 0, 0, 0, 0x60, 0, 0, 0};
    image.memory.map(kReturn, nops.size(), {true, false, true}, nops);
    image.memory.map(kData, 0x10000, {true, true, false});
    image.memory.map(kFar, 0x1000, {true, true, false});
    return image;
}

struct Hle {
    ExecutionImage image = make_image();
    std::vector<std::pair<std::string, std::string>> names;
    std::unique_ptr<Machine> machine;
    explicit Hle(std::vector<std::pair<std::string, std::string>> imports) : names(std::move(imports)) {
        for (size_t i = 0; i < names.size(); ++i)
            image.imports.emplace(kImport + 4 * static_cast<uint32_t>(i),
                                  nwii::runtime::ImportTarget{names[i].first, names[i].second});
        machine = std::make_unique<Machine>(image);
    }
    void call(const std::string& name, std::array<uint32_t, 4> args) {
        size_t i = 0;
        while (i < names.size() && names[i].second != name) ++i;
        test::require(i < names.size(), "import registered in the test");
        auto& cpu = machine->main_context();
        cpu.running = true;
        cpu.pc = kImport + 4 * static_cast<uint32_t>(i);
        cpu.lr = kReturn;
        for (size_t a = 0; a < args.size(); ++a) cpu.gpr[3 + a] = args[a];
        const auto stop = machine->run(1, 1);
        test::require(stop.category == StopCategory::instruction_budget, name + " returns normally");
    }
};

void test_hle(wgen::Map& map) {
    Hle h({{"gx2", "GX2Invalidate"}, {"dmae", "DMAECopyMem"}, {"dmae", "DMAEFillMem"},
           {"coreinit", "DCFlushRange"}, {"coreinit", "memcpy"}});
    const auto gen = [&](uint32_t a) { return map.range_gen(a, 1); };
    for (const auto p : {InvalPolicy::all, InvalPolicy::narrow, InvalPolicy::cpu}) {
        map.set_inval_policy(p);
        const std::string tag = std::string(" [") + wgen::kInvalPolicyNames[static_cast<int>(p)] + "]";
        struct Case {
            uint32_t mode, size;
        };
        const Case cases[] = {{0x02, 0xFFFFFFFFu}, {0x0F, 0xFFFFFFFFu}, {0x42, 0xFFFFFFFFu}, {0x41, 0},
                              {0x10, 0x200},       {0x44, 0x200},       {0x80, 0},           {0x100, 0x200}};
        for (const auto& c : cases) {
            const uint32_t g_in = gen(kData + 0x100), g_far = gen(kFar);
            h.call("GX2Invalidate", {c.mode, kData + 0x100, c.size});
            const InvalAction want = spec(p, c.mode, c.size);
            const bool in = gen(kData + 0x100) > g_in, far = gen(kFar) > g_far;
            test::require(in == (want != InvalAction::none) && far == (want == InvalAction::all),
                          "GX2Invalidate import follows the policy" + tag);
        }
        // GPU-side writers of guest RAM bump on their own, whatever the policy
        uint32_t g = gen(kData + 0x3000);
        h.call("DMAECopyMem", {kData + 0x3000, kData, 0x10, 0});
        test::require(gen(kData + 0x3000) > g, "DMAECopyMem bumps" + tag);
        g = gen(kData + 0x4000);
        h.call("DMAEFillMem", {kData + 0x4000, 0x12345678, 0x10});
        test::require(gen(kData + 0x4000) > g, "DMAEFillMem bumps" + tag);
        g = gen(kData + 0x5000);
        h.call("DCFlushRange", {kData + 0x5000, 0x40});
        test::require(gen(kData + 0x5000) > g, "DCFlushRange bumps" + tag);
        g = gen(kData + 0x6000);
        h.call("memcpy", {kData + 0x6000, kData, 0x40});
        test::require(gen(kData + 0x6000) > g, "HLE memcpy bumps" + tag);
        // the bulk writers stream-out landing / readbacks / surface copy, clear and
        // depth-convert fallbacks / movie frames use
        for (const auto mode : {GmemMode::legacy, GmemMode::arena, GmemMode::fast}) {
            GuestMemory mem(mode);
            mem.map(kData, 0x4000, {true, true, false});
            const std::array<uint8_t, 8> bytes{1, 2, 3, 4, 5, 6, 7, 8};
            g = gen(kData + 0x2000);
            mem.write_bytes(kData + 0x2000, bytes, 0);  // stream-out landing, readback, surface copy, movie frame
            test::require(gen(kData + 0x2000) > g, "write_bytes bumps" + tag);
            g = gen(kData + 0x3000);
            mem.fill(kData + 0x3000, 0x100, std::array<uint8_t, 1>{0}, 0);  // surface clear fallback
            test::require(gen(kData + 0x3000) > g, "fill bumps" + tag);
        }
    }
    map.set_inval_policy(InvalPolicy::all);
}

// ---------------------------------------------------------------- equivalence model
// Guest memory = a byte vector. A draw keeps (gen, bytes) per range and reuses the
// bytes while range_gen is unchanged. Under the Wii U contract every CPU write is
// made visible before the GPU reads it (DCFlushRange, or GX2Invalidate with the CPU
// bit, ranged or not); GPU writes land through bumping hooks. GPU-cache-only
// invalidates are sprinkled everywhere. Reuse must equal a fresh read.
struct ModelResult {
    uint64_t reuses = 0, stale = 0, draws = 0;
};
ModelResult run_model(InvalPolicy p, int seed, bool gpu_writer_without_hook) {
    constexpr uint32_t kBase = 0x10000000, kBytes = 128 * 1024;
    std::mt19937 rng(seed);
    std::vector<uint8_t> mem(kBytes);
    for (auto& b : mem) b = static_cast<uint8_t>(rng());
    wgen::Map map;
    map.set_inval_policy(p);
    struct Entry {
        uint32_t gen;
        std::vector<uint8_t> bytes;
    };
    std::map<uint32_t, Entry> cache;
    std::vector<std::pair<uint32_t, uint32_t>> dirty;  // CPU writes not yet made visible
    ModelResult r;
    const auto write_random = [&](uint32_t at, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i) mem[at + i] = static_cast<uint8_t>(rng());
    };
    for (int step = 0; step < 4000; ++step) {
        const uint32_t k = rng() % 20;
        if (k < 5) {  // CPU write (cache-resident until made visible)
            const uint32_t at = rng() % (kBytes - 600), n = 1 + rng() % 600;
            write_random(at, n);
            dirty.emplace_back(at, n);
        } else if (k < 7) {  // made visible: DCFlushRange per range
            for (const auto& [at, n] : dirty) map.bump(kBase + at, n, wgen::kSrcDcFlush);
            dirty.clear();
        } else if (k < 9) {  // made visible: GX2Invalidate(CPU | x, range) per range
            for (const auto& [at, n] : dirty) map.invalidate(0x40 | (1u << (rng() % 4)), kBase + at, n);
            dirty.clear();
        } else if (k < 10) {  // made visible: GX2Invalidate(CPU | x, 0, -1)
            map.invalidate(0x40 | (1u << (rng() % 6)), 0, rng() % 2 ? 0xFFFFFFFFu : 0);
            dirty.clear();
        } else if (k < 13) {  // GPU-cache-only invalidate (any non-CPU bits, ranged or not)
            uint32_t mode = 1 + rng() % 0x1FF;
            mode &= ~0x40u;
            if (mode == 0) mode = 0x2;
            const uint32_t at = rng() % (kBytes - 4096);
            map.invalidate(mode, kBase + at, rng() % 3 ? 0xFFFFFFFFu : 1 + rng() % 4096);
        } else if (k < 15) {  // GPU write into guest RAM (stream-out / DMA / readback / surface fallback)
            const uint32_t at = rng() % (kBytes - 2048), n = 4 + rng() % 2048;
            write_random(at, n);
            if (!gpu_writer_without_hook) {
                map.bump(kBase + at, n, rng() % 2 ? wgen::kSrcStreamOut : wgen::kSrcDma);
            }
            // the title then invalidates the GPU caches for it (no CPU bit)
            map.invalidate(rng() % 2 ? 0x01 : 0x02, kBase + at, rng() % 2 ? n : 0xFFFFFFFFu);
        } else {  // a draw reads one of 24 ranges; only ranges with no dirty CPU data
            const uint32_t which = rng() % 24;
            const uint32_t at = which * 5000, n = 256 + (which * 131) % 3000;
            bool pending = false;
            for (const auto& [da, dn] : dirty)
                if (da < at + n && at < da + dn) pending = true;
            if (pending) continue;  // contract: not visible to the GPU yet, the title won't draw it
            ++r.draws;
            const uint32_t gen = map.range_gen(kBase + at, n);
            auto it = cache.find(at);
            if (it != cache.end() && it->second.gen == gen && gen != 0) {
                ++r.reuses;
                if (std::memcmp(it->second.bytes.data(), mem.data() + at, n) != 0) ++r.stale;
            } else {
                cache[at] = {gen, std::vector<uint8_t>(mem.begin() + at, mem.begin() + at + n)};
            }
        }
    }
    return r;
}

void test_equivalence() {
    uint64_t reuse_all = 0, reuse_narrow = 0, reuse_cpu = 0, caught = 0;
    for (int seed = 1; seed <= 60; ++seed) {
        const auto a = run_model(InvalPolicy::all, seed, false);
        const auto n = run_model(InvalPolicy::narrow, seed, false);
        const auto c = run_model(InvalPolicy::cpu, seed, false);
        test::require(a.stale == 0, "policy all never serves stale bytes");
        test::require(n.stale == 0, "policy narrow never serves stale bytes");
        test::require(c.stale == 0, "policy cpu never serves stale bytes");
        reuse_all += a.reuses;
        reuse_narrow += n.reuses;
        reuse_cpu += c.reuses;
        // negative control: a GPU writer that forgets its hook is only covered by the
        // GX2Invalidate bump; narrow/cpu drop it, so stale bytes must appear
        caught += run_model(InvalPolicy::narrow, seed, true).stale + run_model(InvalPolicy::cpu, seed, true).stale;
    }
    std::printf("equivalence: reuses all=%llu narrow=%llu cpu=%llu; unhooked GPU writer stale=%llu\n",
                static_cast<unsigned long long>(reuse_all), static_cast<unsigned long long>(reuse_narrow),
                static_cast<unsigned long long>(reuse_cpu), static_cast<unsigned long long>(caught));
    test::require(reuse_narrow > reuse_all * 2 && reuse_cpu >= reuse_narrow, "narrow / cpu reuse much more than all");
    test::require(caught > 0, "negative control: the model sees a hook-less GPU writer");
}

// ---------------------------------------------------------------- concurrency (TSan)
void test_concurrent() {
    wgen::Map m;
    m.set_inval_policy(InvalPolicy::narrow);
    std::atomic<bool> stop{false};
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 3; ++t) {
        threads.emplace_back([&, t] {
            std::mt19937 rng(t + 7);
            for (int i = 0; i < 20000; ++i) {
                const uint32_t mode = 1 + rng() % 0x1FF;
                const uint32_t size = rng() % 3 == 0 ? 0xFFFFFFFFu : 0x100 + rng() % 0x2000;
                m.invalidate(mode, 0x10000000 + (rng() % 64) * 0x800, size);
                if (i % 7 == 0) m.bump(0x10000000 + (rng() % 64) * 0x800, 0x100, wgen::kSrcDcFlush);
                if (t == 0 && i == 10000) m.set_inval_policy(InvalPolicy::cpu);
            }
        });
    }
    std::thread reader([&] {
        std::array<uint32_t, 33> last{};
        std::array<uint64_t, wgen::kInvModeMask + 1> prev{};
        char text[256];
        while (!stop.load()) {
            for (uint32_t p = 0; p < 33; ++p) {
                const uint32_t g = m.range_gen(0x10000000 + p * 0x1000, 1);
                if (g < last[p] || g > m.now()) bad.fetch_add(1);
                last[p] = g;
            }
            wgen::format_inval_modes(m, prev, 1, text, sizeof text);
        }
    });
    for (auto& t : threads) t.join();
    stop = true;
    reader.join();
    const uint64_t calls = m.bumps(wgen::kSrcGx2Inval) + m.bumps(wgen::kSrcGx2InvalAll) + m.bumps(wgen::kSrcGx2InvalSkip);
    test::require(bad.load() == 0, "generations monotonic under concurrent invalidates");
    test::require(calls == 60000, "every invalidate counted exactly once");
}
}  // namespace

int main() {
    test_parse();
    test_matrix();
    test_census();
    test_hle(*wgen::activate());
    test_equivalence();
    test_concurrent();
    std::puts("write_gen_inval_test ok");
    return 0;
}
