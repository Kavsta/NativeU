// nxL3 NWIIU_NX_DL_MEMO=1|verify|check: replays of an unchanged display-list recording skip the payload copy
// into the list's replay block. Synthetic GX2 command streams on the csrender live fixture (the "render thread"
// is a counter). Proven here:
//   - a second replay of the same recording writes nothing and leaves the block's write generation alone, while
//     the handlers still see the recorded bytes (uniform registers);
//   - every way a block can stop holding the recording invalidates the memo: re-record (same and other size),
//     block moved, block given back (retire / arena pressure) and handed to another list, guest copy of the list,
//     truncated replay, orphaned re-record;
//   - equivalence: random schedules of record / replay / truncated replay / retire / pressure / guest copy /
//     renderer progress run in four runtimes (off, fast, check, verify) give the same uniform state, the same
//     event stream, the same block addresses and the same block bytes after every step; check/verify count 0
//     mismatches;
//   - verify and check catch a write the memo cannot see (bytes of the block changed behind its back) and repair
//     it; fast does not (negative control: that is what the verify run on the rig is for).
#undef NDEBUG
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_runtime.h"
#include "runtime/render_thread.h"
#include "runtime/write_gen.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static std::vector<uint8_t> payload(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        if (it == gx2.recorded_display_lists_.end()) return {};
        std::vector<uint8_t> bytes(it->second.replay_capacity);
        if (!bytes.empty()) gx2.memory_.read_bytes(it->second.replay_address, bytes, 0);
        return bytes;
    }
    static uint32_t block(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        return it == gx2.recorded_display_lists_.end() ? 0 : it->second.replay_address;
    }
    static uint32_t capacity(Gx2Runtime& gx2, uint32_t list) {
        const auto it = gx2.recorded_display_lists_.find(list);
        return it == gx2.recorded_display_lists_.end() ? 0 : it->second.replay_capacity;
    }
    static bool known(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.count(list) != 0; }
    static bool valid(Gx2Runtime& gx2, uint32_t list) { return gx2.recorded_display_lists_.at(list).memo_valid; }
    static void set_rerecord_orphan(Gx2Runtime& gx2, bool on) { gx2.rerecord_orphan_ = on; }
    static size_t pressure(Gx2Runtime& gx2) { return gx2.release_display_list_blocks_under_pressure(0); }
    static void set_swap(Gx2Runtime& gx2, uint32_t swap) { gx2.state_.swap_count = swap; }
    static uint32_t swap(Gx2Runtime& gx2) { return gx2.state_.swap_count; }
    static void retire(Gx2Runtime& gx2) {
        gx2.last_display_list_gc_swap_ = 0;
        gx2.retire_stale_display_lists();
    }
    struct Stats {
        uint64_t skip_lists, skip_bytes, write_lists, write_bytes, checked, bad, why_new, why_moved;
    };
    static Stats stats(Gx2Runtime& gx2) {
        const auto& s = gx2.dl_memo_stats_;
        return {s.skip_lists, s.skip_bytes, s.write_lists, s.write_bytes, s.checked, s.bad, s.why_new, s.why_moved};
    }
    static int mode(Gx2Runtime& gx2) { return gx2.dl_memo_mode_; }
    static bool prefetch(Gx2Runtime& gx2) { return gx2.dl_prefetch_; }
    static void report(Gx2Runtime& gx2) { gx2.dl_memo_report(); }
};
}  // namespace nwii::runtime

namespace {
using namespace nwii::runtime;
using Access = Gx2RuntimeTestAccess;
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000;
constexpr uint32_t kListA = 0x30000000, kListB = kListA + 0x1000, kListC = kListA + 0x800, kListD = kListB + 0x800;
enum : uint32_t { Begin, End, Call, DrawEx, UniformReg, PixelUniformReg, DrawIndexed };
constexpr std::array<const char*, 7> kNames{"GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
                                            "GX2DrawEx", "GX2SetVertexUniformReg", "GX2SetPixelUniformReg",
                                            "GX2DrawIndexedEx"};

void set_mode(const char* mode) {
    if (mode == nullptr) unsetenv("NWIIU_NX_DL_MEMO");
    else setenv("NWIIU_NX_DL_MEMO", mode, 1);
}

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    uint64_t submitted{};
    std::vector<int> events;
    bool lag{};
    uint64_t executed{};

    explicit Fixture(const char* mode) {
        set_mode(mode);
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x4000, {true, true, false});
        image.memory.map(kListA, 0x2000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        runtime->gx2().attach_event_callback(this, [](void* context, Gx2Event event, const Gx2State&) {
            auto& self = *static_cast<Fixture*>(context);
            ++self.submitted;
            self.events.push_back(static_cast<int>(event));
        });
        runtime->gx2().set_render_live(
            [this] { return submitted; },
            [this](uint64_t ticket, int) { executed = std::max(executed, ticket); },
            [](const Gx2SurfaceOp&) { return false; },
            [this] { return lag ? executed : submitted; });
        set_mode(nullptr);
    }
    Gx2Runtime& gx2() { return runtime->gx2(); }
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        executor->run(cpu, 1);
        test::require(cpu.pc == kReturn, "fixture command returns");
        return cpu.gpr[3];
    }
    void fill(uint32_t address, uint32_t bytes, uint32_t seed) {
        for (uint32_t i = 0; i < bytes; i += 4) image.memory.write32(address + i, seed + i, 0);
    }
    // vertex uniforms [0, registers) from kData+0x400, a draw, pixel uniforms [0, 2) from kData+0x800, an
    // indexed draw with 6 u16 indices from kData+0xC00 (index payload), a draw.
    uint32_t record(uint32_t list, uint32_t registers, bool indexed = true) {
        issue(Begin, {list, 0x800});
        issue(UniformReg, {0, registers, kData + 0x400});
        issue(DrawEx, {4, 3, 0, 1});
        issue(PixelUniformReg, {0, 8, kData + 0x800});
        if (indexed) issue(DrawIndexed, {4, 6, 0, kData + 0xC00, 0, 1});
        issue(DrawEx, {4, 3, 0, 1});
        return issue(End, {list});
    }
    uint32_t v0() { return gx2().state().uniforms.vertex()[0]; }
    uint32_t p0() { return gx2().state().uniforms.pixel()[0]; }
};

uint32_t page_gen(uint32_t address, uint32_t size) { return wgen::activate()->range_gen(address, size); }

void test_words() {
    for (const auto& [word, mode] : {std::pair<const char*, int>{nullptr, 0}, {"0", 0}, {"1", 1}, {"verify", 2},
                                     {"check", 3}, {"yes", 0}, {"11", 0}}) {
        Fixture f(word);
        test::require(Access::mode(f.gx2()) == mode, std::string("word -> mode: ") + (word ? word : "(unset)"));
        test::require(Access::prefetch(f.gx2()) == (mode != 0), "prefetch follows the memo word");
    }
    setenv("NWIIU_NX_DL_PREFETCH", "0", 1);
    {
        Fixture f("1");
        test::require(!Access::prefetch(f.gx2()), "NWIIU_NX_DL_PREFETCH=0 switches the prefetch off");
    }
    setenv("NWIIU_NX_DL_PREFETCH", "1", 1);
    {
        Fixture f(nullptr);
        test::require(Access::prefetch(f.gx2()) && Access::mode(f.gx2()) == 0, "prefetch alone");
        f.fill(kData + 0x400, 0x40, 0x11110000);
        const uint32_t size = f.record(kListA, 4);
        f.issue(Call, {kListA, size});
        f.issue(Call, {kListA, size});
        test::require(f.v0() == 0x11110000 && f.submitted == 6, "prefetch-only replay is the plain replay");
    }
    unsetenv("NWIIU_NX_DL_PREFETCH");
}

// Second replay of the same recording: nothing written, generation unchanged, handlers see the recorded bytes.
void test_skip() {
    for (const char* mode : {(const char*)nullptr, "1", "check", "verify"}) {
        const std::string tag = std::string("mode ") + (mode ? mode : "off") + ": ";
        Fixture f(mode);
        auto& gx2 = f.gx2();
        f.fill(kData + 0x400, 0x40, 0x11110000);
        f.fill(kData + 0x800, 0x80, 0x55550000);
        f.fill(kData + 0xC00, 0x10, 0x00010002);
        const uint32_t size = f.record(kListA, 4);
        // the source bytes change after the recording: a replay must show the RECORDED values
        f.fill(kData + 0x400, 0x40, 0x99990000);
        f.issue(Call, {kListA, size});
        test::require(f.v0() == 0x11110000 && f.p0() == 0x55550000, tag + "first replay sets the recorded registers");
        const uint32_t block = Access::block(gx2, kListA), cap = Access::capacity(gx2, kListA);
        test::require(cap != 0, tag + "the list has a replay block");
        const auto bytes = Access::payload(gx2, kListA);
        const uint32_t gen1 = page_gen(block, cap);
        const auto s1 = Access::stats(gx2);
        // clobber the registers so that the second replay has to set them again
        f.fill(kData + 0x1000, 0x40, 0x77770000);
        f.issue(UniformReg, {0, 4, kData + 0x1000});
        test::require(f.v0() == 0x77770000, tag + "direct setter");
        const uint64_t events_before = f.submitted;
        f.issue(Call, {kListA, size});
        test::require(f.v0() == 0x11110000 && f.p0() == 0x55550000, tag + "second replay sets them again");
        test::require(f.submitted == events_before + 3, tag + "three draws per replay");
        test::require(Access::block(gx2, kListA) == block && Access::payload(gx2, kListA) == bytes,
                      tag + "block and bytes unchanged");
        const uint32_t gen2 = page_gen(block, cap);
        const auto s2 = Access::stats(gx2);
        if (mode == nullptr) {
            test::require(gen2 != gen1, tag + "off: every replay rewrites the block (generation moves)");
            test::require(s2.skip_lists == 0 && s2.write_lists == 0, tag + "off: no memo accounting");
        } else if (std::string(mode) == "verify") {
            test::require(gen2 != gen1, tag + "verify writes anyway");
            test::require(s2.checked == 3 && s2.bad == 0 && s2.skip_lists == 0, tag + "3 payloads compared, 0 bad");
        } else {
            test::require(gen2 == gen1, tag + "skipped replay leaves the write generation alone");
            test::require(s1.write_lists == 1 && s1.skip_lists == 0 && s1.why_new == 1, tag + "first replay wrote");
            test::require(s2.write_lists == 1 && s2.skip_lists == 1 && s2.skip_bytes == s1.write_bytes &&
                              s2.skip_bytes == 4 * 4 + 8 * 4 + 6 * 2,
                          tag + "second replay skipped all three payloads");
            test::require(s2.bad == 0 && s2.checked == (std::string(mode) == "check" ? 3u : 0u), tag + "compares");
        }
        Access::report(gx2);
    }
}

// Each way the block stops holding the recording.
void test_invalidation() {
    for (const char* mode : {"1", "check"}) {
        const std::string tag = std::string("mode ") + mode + ": ";
        // re-record, same size (caught up renderer: the block is reused)
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x40, 0x11110000);
            uint32_t size = f.record(kListA, 4);
            f.issue(Call, {kListA, size});
            f.issue(Call, {kListA, size});
            const uint32_t block = Access::block(gx2, kListA);
            f.fill(kData + 0x400, 0x40, 0x22220000);
            size = f.record(kListA, 4);
            test::require(!Access::valid(gx2, kListA), tag + "a new recording starts without a memo");
            f.issue(Call, {kListA, size});
            test::require(f.v0() == 0x22220000 && Access::block(gx2, kListA) == block,
                          tag + "re-record on the same block replays the new bytes");
            const auto s = Access::stats(gx2);
            test::require(s.write_lists == 2 && s.skip_lists == 1, tag + "re-record wrote");
            f.issue(Call, {kListA, size});
            test::require(f.v0() == 0x22220000 && Access::stats(gx2).skip_lists == 2, tag + "then skips again");
        }
        // re-record with a larger payload: block moves
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x100, 0x11110000);
            uint32_t size = f.record(kListA, 4);
            f.issue(Call, {kListA, size});
            const uint32_t block = Access::block(gx2, kListA);
            f.fill(kData + 0x400, 0x100, 0x33330000);
            size = f.record(kListA, 32);
            f.issue(Call, {kListA, size});
            test::require(Access::block(gx2, kListA) != block && f.v0() == 0x33330000, tag + "grown list moved");
            test::require(Access::stats(gx2).skip_lists == 0, tag + "no skip on a moved block");
        }
        // block given back under pressure and taken by another list of the same size; then taken back
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x40, 0x11110000);
            const uint32_t a = f.record(kListA, 4);
            f.issue(Call, {kListA, a});
            f.issue(Call, {kListA, a});
            const uint32_t block = Access::block(gx2, kListA);
            Access::set_swap(gx2, Access::swap(gx2) + 400);
            test::require(Access::pressure(gx2) >= 1 && Access::block(gx2, kListA) == 0,
                          tag + "pressure takes the idle list's block");
            f.fill(kData + 0x400, 0x40, 0x44440000);
            const uint32_t b = f.record(kListB, 4);
            f.issue(Call, {kListB, b});
            test::require(Access::block(gx2, kListB) == block, tag + "another list now owns the block");
            Access::set_swap(gx2, Access::swap(gx2) + 400);
            test::require(Access::pressure(gx2) >= 1 && Access::block(gx2, kListB) == 0, tag + "B gives it back");
            const auto before = Access::stats(gx2);
            f.issue(Call, {kListA, a});
            test::require(Access::block(gx2, kListA) == block, tag + "A got its old address back");
            test::require(f.v0() == 0x11110000, tag + "and replays its own bytes, not B's");
            const auto after = Access::stats(gx2);
            test::require(after.write_lists == before.write_lists + 1 && after.skip_lists == before.skip_lists,
                          tag + "same address after a give-back is not a memo hit");
            test::require(after.bad == 0, tag + "no compare was even attempted");
        }
        // retire (idle lists give their block back), same idea through the periodic path
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x40, 0x11110000);
            const uint32_t a = f.record(kListA, 4);
            f.issue(Call, {kListA, a});
            Access::set_swap(gx2, Access::swap(gx2) + 1000);
            Access::retire(gx2);
            if (Access::known(gx2, kListA) && Access::block(gx2, kListA) == 0) {
                const auto before = Access::stats(gx2);
                f.issue(Call, {kListA, a});
                test::require(f.v0() == 0x11110000 && Access::stats(gx2).write_lists == before.write_lists + 1,
                              tag + "retired block: the next replay writes");
            }
        }
        // guest copy of the list: the copy has no block yet and writes on its first replay
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x40, 0x11110000);
            const uint32_t a = f.record(kListA, 4);
            f.issue(Call, {kListA, a});
            f.issue(Call, {kListA, a});
            gx2.on_guest_copy(kListB, kListA, a);
            test::require(Access::known(gx2, kListB) && !Access::valid(gx2, kListB) && Access::block(gx2, kListB) == 0,
                          tag + "copied list starts without block and memo");
            const auto before = Access::stats(gx2);
            f.issue(Call, {kListB, a});
            test::require(f.v0() == 0x11110000 && Access::stats(gx2).write_lists == before.write_lists + 1,
                          tag + "the copy's first replay writes");
            test::require(Access::block(gx2, kListB) != Access::block(gx2, kListA), tag + "own block");
            f.issue(Call, {kListA, a});
            test::require(Access::stats(gx2).skip_lists == before.skip_lists + 1, tag + "the source still skips");
        }
        // truncated first replay: later payloads are not in the block yet
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            f.fill(kData + 0x400, 0x40, 0x11110000);
            f.fill(kData + 0x800, 0x80, 0x55550000);
            const uint32_t a = f.record(kListA, 4);
            f.issue(Call, {kListA, 4});  // one command: the vertex uniforms
            test::require(f.v0() == 0x11110000 && f.submitted == 0, tag + "truncated replay ran one command");
            test::require(!Access::valid(gx2, kListA), tag + "a truncated first replay does not arm the memo");
            f.issue(Call, {kListA, a});
            test::require(f.p0() == 0x55550000 && Access::stats(gx2).skip_lists == 0, tag + "full replay writes");
            f.issue(Call, {kListA, 4});
            test::require(Access::valid(gx2, kListA) && Access::stats(gx2).skip_lists == 1,
                          tag + "truncated replay of a complete block is a hit and keeps the memo");
            f.issue(Call, {kListA, a});
            test::require(Access::stats(gx2).skip_lists == 2 && f.p0() == 0x55550000, tag + "still complete");
        }
        // orphaned re-record (renderer behind): fresh block, written; the old block keeps its bytes
        {
            Fixture f(mode);
            auto& gx2 = f.gx2();
            Access::set_rerecord_orphan(gx2, true);
            f.fill(kData + 0x400, 0x40, 0x11110000);
            uint32_t a = f.record(kListA, 4);
            f.issue(Call, {kListA, a});
            f.issue(Call, {kListA, a});
            const uint32_t block = Access::block(gx2, kListA), cap = Access::capacity(gx2, kListA);
            const auto old_bytes = Access::payload(gx2, kListA);
            f.lag = true;
            f.executed = 0;
            f.fill(kData + 0x400, 0x40, 0x22220000);
            a = f.record(kListA, 4);
            f.issue(Call, {kListA, a});
            test::require(Access::block(gx2, kListA) != block && f.v0() == 0x22220000, tag + "orphan: fresh block");
            std::vector<uint8_t> still(cap);
            f.image.memory.read_bytes(block, still, 0);
            test::require(still == old_bytes, tag + "orphan: queued draws still read the old bytes");
            f.issue(Call, {kListA, a});
            test::require(f.v0() == 0x22220000 && Access::stats(gx2).skip_lists == 2, tag + "orphan: then skips");
        }
    }
}

// A write the memo cannot see. verify / check find and repair it; fast replays the foreign bytes.
void test_verify_catches_foreign_write() {
    for (const char* mode : {"verify", "check", "1"}) {
        const std::string tag = std::string("mode ") + mode + ": ";
        Fixture f(mode);
        auto& gx2 = f.gx2();
        f.fill(kData + 0x400, 0x40, 0x11110000);
        f.fill(kData + 0x800, 0x80, 0x55550000);
        const uint32_t a = f.record(kListA, 4);
        f.issue(Call, {kListA, a});
        const uint32_t block = Access::block(gx2, kListA);
        const auto good = Access::payload(gx2, kListA);
        f.image.memory.write32(block, 0xDEAD0000, 0);  // word 0 of the vertex-uniform payload
        f.issue(Call, {kListA, a});
        const auto s = Access::stats(gx2);
        if (std::string(mode) == "1") {
            test::require(f.v0() == 0xDEAD0000 && s.bad == 0,
                          tag + "negative control: fast cannot see an unnotified write into the block");
            continue;
        }
        test::require(s.bad == 1 && s.checked == 3, tag + "one of three payloads differs");
        test::require(f.v0() == 0x11110000 && Access::payload(gx2, kListA) == good, tag + "repaired before the handler ran");
        f.issue(Call, {kListA, a});
        test::require(Access::stats(gx2).bad == 1 && Access::stats(gx2).checked == 6, tag + "clean afterwards");
    }
}

// Random schedules in four runtimes; after every step all four agree.
void test_equivalence_random() {
    const std::array<uint32_t, 4> lists{kListA, kListC, kListB, kListD};
    const std::array<const char*, 4> modes{nullptr, "1", "check", "verify"};
    uint64_t total_skips = 0, total_checked = 0;
    for (uint32_t seed = 1; seed <= 60; ++seed) {
        std::array<std::unique_ptr<Fixture>, 4> fx;
        for (size_t m = 0; m < modes.size(); ++m) {
            fx[m] = std::make_unique<Fixture>(modes[m]);
            Access::set_rerecord_orphan(fx[m]->gx2(), (seed & 1) != 0);
            fx[m]->lag = (seed & 2) != 0;
        }
        uint32_t rng = seed * 2654435761u;
        const auto next = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
        std::array<uint32_t, 4> sizes{};
        uint32_t fill_seed = 0x10000000;
        for (int step = 0; step < 160; ++step) {
            const uint32_t i = next() % 4, op = next() % 16, r = next();
            const std::string tag = "seed " + std::to_string(seed) + " step " + std::to_string(step) + ": ";
            if (op < 3 || sizes[i] == 0) {
                fill_seed += 0x01000000;
                const uint32_t registers = (r & 1) ? 4 : (r & 2) ? 8 : 24;
                const bool indexed = (r & 4) != 0;
                for (auto& f : fx) {
                    f->fill(kData + 0x400, 0x80, fill_seed);
                    f->fill(kData + 0x800, 0x80, fill_seed ^ 0x00550000);
                    f->fill(kData + 0xC00, 0x10, fill_seed ^ 0x00AA0000);
                    sizes[i] = f->record(lists[i], registers, indexed);
                }
            } else if (op < 11) {
                for (auto& f : fx) f->issue(Call, {lists[i], sizes[i]});
            } else if (op == 11) {
                const uint32_t part = 4 * (1 + r % 3);
                if (part < sizes[i])
                    for (auto& f : fx) f->issue(Call, {lists[i], part});
            } else if (op == 12) {
                const uint32_t jump = 100 + r % 500;
                for (auto& f : fx) {
                    Access::set_swap(f->gx2(), Access::swap(f->gx2()) + jump);
                    Access::pressure(f->gx2());
                }
            } else if (op == 13) {
                const uint32_t jump = 100 + r % 900;
                for (auto& f : fx) {
                    Access::set_swap(f->gx2(), Access::swap(f->gx2()) + jump);
                    Access::retire(f->gx2());
                }
                for (size_t k = 0; k < lists.size(); ++k)
                    if (!Access::known(fx[0]->gx2(), lists[k])) sizes[k] = 0;
            } else if (op == 14) {
                const uint32_t j = (i + 1 + r % 3) % 4;
                for (auto& f : fx) f->gx2().on_guest_copy(lists[j], lists[i], sizes[i]);
                for (size_t k = 0; k < lists.size(); ++k)
                    if (!Access::known(fx[0]->gx2(), lists[k])) sizes[k] = 0;
                if (Access::known(fx[0]->gx2(), lists[j])) sizes[j] = sizes[i];
            } else {
                for (auto& f : fx) f->executed += (f->submitted - f->executed + 1) / 2;
            }
            auto& ref = *fx[0];
            for (size_t m = 1; m < fx.size(); ++m) {
                auto& f = *fx[m];
                const std::string mtag = tag + "mode " + modes[m] + ": ";
                test::require(f.submitted == ref.submitted && f.events == ref.events, mtag + "same event stream");
                test::require(f.gx2().state().uniforms.vertex() == ref.gx2().state().uniforms.vertex() &&
                                  f.gx2().state().uniforms.pixel() == ref.gx2().state().uniforms.pixel(),
                              mtag + "same uniform registers");
                for (const uint32_t list : lists) {
                    test::require(Access::known(f.gx2(), list) == Access::known(ref.gx2(), list), mtag + "same lists");
                    test::require(Access::block(f.gx2(), list) == Access::block(ref.gx2(), list) &&
                                      Access::capacity(f.gx2(), list) == Access::capacity(ref.gx2(), list),
                                  mtag + "same replay block");
                    test::require(Access::payload(f.gx2(), list) == Access::payload(ref.gx2(), list),
                                  mtag + "same block bytes");
                }
                test::require(Access::stats(f.gx2()).bad == 0, mtag + "no memo mismatch");
            }
        }
        total_skips += Access::stats(fx[1]->gx2()).skip_lists;
        total_checked += Access::stats(fx[2]->gx2()).checked + Access::stats(fx[3]->gx2()).checked;
        test::require(Access::stats(fx[1]->gx2()).skip_lists == Access::stats(fx[2]->gx2()).skip_lists,
                      "fast and check skip the same replays");
    }
    std::printf("equivalence: 60 schedules x 160 steps, fast skips=%llu, payload compares=%llu\n",
                static_cast<unsigned long long>(total_skips), static_cast<unsigned long long>(total_checked));
    test::require(total_skips > 500 && total_checked > 1000, "the schedules exercised the memo");
}
}  // namespace

int main() {
    unsetenv("NWIIU_NX_DL_PREFETCH");
    test_words();
    test_skip();
    test_invalidation();
    test_verify_catches_foreign_write();
    test_equivalence_random();
    std::printf("gx2_dl_memo_test: ok\n");
    return 0;
}
