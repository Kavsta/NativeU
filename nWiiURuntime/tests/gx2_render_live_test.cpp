// csrender NWIIU_RENDER_THREAD: the fences Gx2Runtime issues for a live-read
// render thread (set_render_live), on a synthetic GX2 command stream. The
// "render thread" here is a counter: every notified event is one submitted
// command, and each wait is recorded together with what guest memory held
// at that moment.
#include "runtime/cafe_runtime.h"
#include "runtime/execution_image.h"
#include "runtime/gx2_clear_fill.h"
#include "runtime/gx2_runtime.h"
#include "runtime/render_thread.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <span>
#include <initializer_list>
#include <vector>

namespace nwii::runtime {
struct Gx2RuntimeTestAccess {
    static bool indexed(Gx2Runtime& gx2) { return bool(gx2.list_index_); }
    static bool cached(Gx2Runtime& gx2, uint32_t address) {
        const auto& slot = gx2.list_index_->slot(address);
        return slot.address == address && slot.list;
    }
    static bool missing(Gx2Runtime& gx2, uint32_t address) {
        return gx2.find_list(address) == nullptr;
    }
    static void test_collision(Gx2Runtime& gx2, uint32_t address) {
        auto& slot = gx2.list_index_->slot(address);
        for (uint32_t offset = 0x2000; offset < 0x100000; offset += 4) {
            const auto other = address + offset;
            if (&slot != &gx2.list_index_->slot(other)) continue;
            auto it = gx2.recorded_display_lists_.try_emplace(other).first;
            test::require(gx2.find_list(other) == &it->second &&
                          gx2.find_list(address) == &gx2.recorded_display_lists_.at(address),
                          "colliding addresses require exact key equality");
            gx2.erase_list(it);
            test::require(cached(gx2, address), "erasing a collision preserves the newer hit");
            return;
        }
        test::require(false, "fixture found no colliding display list");
    }
    static std::vector<uint8_t> payload(Gx2Runtime& gx2, uint32_t list) {
        const auto& rec = gx2.recorded_display_lists_.at(list);
        std::vector<uint8_t> bytes(rec.replay_capacity);
        if (!bytes.empty()) gx2.memory_.read_bytes(rec.replay_address, bytes, 0);
        return bytes;
    }
    static uint32_t block(Gx2Runtime& gx2, uint32_t list) {
        return gx2.recorded_display_lists_.at(list).replay_address;
    }
    static uint32_t capacity(Gx2Runtime& gx2, uint32_t list) {
        return gx2.recorded_display_lists_.at(list).replay_capacity;
    }
    static void set_rerecord_orphan(Gx2Runtime& gx2, bool on) { gx2.rerecord_orphan_ = on; }
    static uint64_t orphans(Gx2Runtime& gx2) { return gx2.stat_rerecord_orphans_; }
};
}

namespace {
using namespace nwii::runtime;
namespace rt = nwii::runtime::rthread;
constexpr uint32_t kReturn = 0x02000000, kData = 0x10000000;
constexpr uint32_t kListA = 0x30000000, kListB = kListA + 0x1000;
enum : uint32_t { Begin, End, Call, PixelTexture, DrawEx, DrawDone, Swap, Invalidate, UniformReg,
                  ClearColor, CopySurface, QueryBegin, QueryEnd, QueryGet };
constexpr std::array<const char*, 14> kNames{
    "GX2BeginDisplayListEx", "GX2EndDisplayList", "GX2CallDisplayList",
    "GX2SetPixelTexture", "GX2DrawEx", "GX2DrawDone", "GX2SwapScanBuffers",
    "GX2Invalidate", "GX2SetVertexUniformReg", "GX2ClearColor", "GX2CopySurface",
    "GX2QueryBegin", "GX2QueryEnd", "GX2QueryGetOcclusionResult"};

struct Wait {
    uint64_t ticket;
    int kind;
    uint64_t submitted;            // events notified when the wait was issued
    std::vector<uint8_t> payload;  // list A's replay block at that moment
};

struct Fixture {
    ExecutionImage image;
    std::unique_ptr<CafeRuntime> runtime;
    std::unique_ptr<Executor> executor;
    uint64_t submitted{};
    std::vector<Gx2Event> events;
    std::vector<Wait> waits;
    std::vector<Gx2SurfaceOp> requests;
    bool lag{};             // true: the renderer has executed only `executed`
    uint64_t executed{};
    bool wait_catches_up{};  // a wait advances `executed` to its ticket (blocking model)

    explicit Fixture(bool live) {
        const std::array<uint8_t, 4> branch{0x48, 0, 0, 0};
        image.memory.map(kReturn, 4, {true, false, true}, branch);
        image.memory.map(kData, 0x2000, {true, true, false});
        image.memory.map(kListA, 0x2000, {true, true, false});
        for (uint32_t i = 0; i < kNames.size(); ++i)
            image.imports.emplace(0xC0000000 + i * 4, ImportTarget{"gx2", kNames[i]});
        runtime = std::make_unique<CafeRuntime>(image);
        executor = std::make_unique<Executor>(image);
        runtime->register_imports(*executor);
        runtime->gx2().attach_event_callback(this,
            [](void* context, Gx2Event event, const Gx2State&) {
                auto& self = *static_cast<Fixture*>(context);
                ++self.submitted;
                self.events.push_back(event);
            });
        if (live) {
            runtime->gx2().set_render_live(
                [this] { return submitted; },
                [this](uint64_t ticket, int kind) {
                    std::vector<uint8_t> bytes;
                    try {
                        bytes = Gx2RuntimeTestAccess::payload(runtime->gx2(), kListA);
                    } catch (...) {
                    }
                    waits.push_back({ticket, kind, submitted, std::move(bytes)});
                    if (wait_catches_up) executed = std::max(executed, ticket);
                },
                [this](const Gx2SurfaceOp& op) {
                    requests.push_back(op);
                    return op.kind == Gx2SurfaceOp::Kind::query;
                },
                [this] { return lag ? executed : submitted; });
        }
    }
    uint32_t issue(uint32_t id, std::initializer_list<uint32_t> args,
                   std::initializer_list<float> floats = {}) {
        CPUContext cpu;
        cpu.pc = 0xC0000000 + id * 4;
        cpu.lr = kReturn;
        uint32_t i = 3;
        for (auto a : args) cpu.gpr[i++] = a;
        uint32_t f = 1;
        for (float v : floats)
            cpu.fpr[f++][0] = std::bit_cast<uint64_t>(static_cast<double>(v));
        executor->run(cpu, 1);
        test::require(cpu.pc == kReturn, "fixture command returns");
        return cpu.gpr[3];
    }
    void fill(uint32_t address, uint32_t bytes, uint32_t seed) {
        for (uint32_t i = 0; i < bytes; i += 4)
            image.memory.write32(address + i, seed + i, 0);
    }
    // A list with `registers` uniform words of payload (taken from kData
    // + 0x400) and one draw.
    uint32_t record(uint32_t list, uint32_t registers) {
        issue(Begin, {list, 0x1000});
        issue(UniformReg, {0, registers, kData + 0x400});
        issue(DrawEx, {4, 3, 0, 1});
        return issue(End, {list});
    }
    size_t count(int kind) const {
        size_t n = 0;
        for (const auto& w : waits) n += w.kind == kind;
        return n;
    }
};

void test_front_index() {
    using Access = Gx2RuntimeTestAccess;
    Fixture f(true);
    auto& gx2 = f.runtime->gx2();
    test::require(Access::indexed(gx2), "front index enabled for this runtime");
    test::require(Access::missing(gx2, kListA), "miss before recording");
    f.fill(kData + 0x400, 16, 0x33330000);
    const uint32_t size = f.record(kListA, 4);
    f.issue(Call, {kListA, size});
    test::require(f.submitted == 1 && Access::cached(gx2, kListA),
                  "first call after a miss finds the new recording");
    Access::test_collision(gx2, kListA);
    // Invalidate via the interior of the list, then reuse its original address.
    f.image.memory.write32(kListA + 4, 0, 0);
    gx2.on_guest_copy(kListA + 4, kData, 4);
    test::require(!Access::cached(gx2, kListA) && Access::missing(gx2, kListA),
                  "partial overwrite evicts the front entry before freeing its node");
    f.fill(kData + 0x400, 16, 0x44440000);
    const auto next = f.record(kListA, 4);
    f.issue(Call, {kListA, next});
    test::require(f.submitted == 2 && gx2.state().uniforms.vertex()[0] == 0x44440000,
                  "reused address replays new bytes");
}

// F1 / F2: GX2DrawDone and GX2SwapScanBuffers wait for everything submitted
// so far; the swap's wait comes before the swap event itself is queued.
void test_drawdone_and_swap() {
    Fixture f(true);
    const uint32_t size = f.record(kListA, 4);
    f.issue(Call, {kListA, size});
    f.issue(Call, {kListA, size});
    test::require(f.submitted == 2 && f.waits.empty(), "two draws queued, no fence yet");
    f.issue(DrawDone, {});
    test::require(f.waits.size() == 1 && f.waits[0].kind == rt::kFenceDrawDone &&
                      f.waits[0].ticket == 2, "DrawDone waits for both draws");
    f.issue(Call, {kListA, size});
    f.issue(Swap, {});
    test::require(f.count(rt::kFenceSwap) == 1, "swap fences once");
    const auto& swap = f.waits.back();
    test::require(swap.kind == rt::kFenceSwap && swap.ticket == 3 && swap.submitted == 3,
                  "swap waits for the frame's three draws before the swap event is queued");
    test::require(f.events.back() == Gx2Event::swap_scan_buffers && f.submitted == 4,
                  "swap event is queued after its fence");
}

// Stage 3, one frame in flight: the frame fence waits for the PREVIOUS
// frame's commands only; a frame without DrawDone is fenced by its swap,
// a frame with one is not fenced twice.
void test_one_frame_in_flight() {
    Fixture f(true);
    f.runtime->gx2().set_render_live_frames(1);
    const uint32_t size = f.record(kListA, 4);
    // frame 1: 2 draws, DrawDone, swap
    f.issue(Call, {kListA, size});
    f.issue(Call, {kListA, size});
    f.issue(DrawDone, {});
    test::require(f.waits.size() == 1 && f.waits[0].ticket == 0,
                  "first frame: nothing older to wait for");
    f.issue(Swap, {});
    test::require(f.waits.size() == 1, "swap after DrawDone adds no fence");
    // frame 2: 1 draw, DrawDone waits for frame 1's two draws only
    f.issue(Call, {kListA, size});
    f.issue(DrawDone, {});
    test::require(f.waits.size() == 2 && f.waits[1].ticket == 2 &&
                      f.waits[1].kind == rt::kFenceDrawDone && f.waits[1].submitted == 4,
                  "frame 2 waits for frame 1 (2 draws), not for its own draw or the swap");
    f.issue(Swap, {});
    // frame 3: no DrawDone, the swap is the frame fence (waits for frame 2's end)
    f.issue(Call, {kListA, size});
    f.issue(Swap, {});
    test::require(f.waits.size() == 3 && f.waits[2].kind == rt::kFenceSwap &&
                      f.waits[2].ticket == 4, "swap fences a frame without DrawDone");
    // frame 4: again no DrawDone
    f.issue(Swap, {});
    test::require(f.waits.size() == 4 && f.waits[3].ticket == 6,
                  "each frame waits for the ticket of the previous frame fence");
    // back to draining
    f.runtime->gx2().set_render_live_frames(0);
    f.issue(DrawDone, {});
    test::require(f.waits.back().ticket == f.submitted, "frames 0 drains");
}

// gx2async NWIIU_DD_SWAP: with a swap fence installed (DD_FAST=3 only), the
// swap calls it instead of draining through live_wait; DrawDone is untouched
// (no DrawDone hook here: it still drains), and frames 1 ignores the hook.
void test_dd_swap_hook() {
    Fixture f(true);
    auto& gx2 = f.runtime->gx2();
    size_t swap_hook = 0;
    uint64_t submitted_at_hook = 0;
    gx2.set_render_live_dd_swap([&] { ++swap_hook; submitted_at_hook = f.submitted; });
    test::require(gx2.render_live_dd_swap(), "hook installed");
    const uint32_t size = f.record(kListA, 4);
    f.issue(Call, {kListA, size});
    f.issue(Swap, {});
    test::require(swap_hook == 1 && f.count(rt::kFenceSwap) == 0,
                  "swap goes through the DD-SWAP fence, no drain");
    test::require(submitted_at_hook == 1 && f.events.back() == Gx2Event::swap_scan_buffers && f.submitted == 2,
                  "hook runs before the swap event is queued");
    f.issue(Call, {kListA, size});
    f.issue(DrawDone, {});
    test::require(f.count(rt::kFenceDrawDone) == 1 && f.waits.back().ticket == 3,
                  "DrawDone without its own hook still drains");
    f.issue(Swap, {});
    test::require(swap_hook == 2 && f.count(rt::kFenceSwap) == 0, "second swap: hook again");
    gx2.set_render_live_frames(1);
    f.issue(Call, {kListA, size});
    f.issue(Swap, {});
    test::require(swap_hook == 2 && f.count(rt::kFenceSwap) == 1, "frames 1 keeps its own fence rule");
    gx2.set_render_live_frames(0);
    gx2.set_render_live_dd_swap({});
    f.issue(Swap, {});
    test::require(f.count(rt::kFenceSwap) == 2 && f.waits.back().ticket == f.submitted - 1,
                  "hook removed: swap drains again");
}

// F4: a list re-recorded with different payload over its replay block waits
// for the draws queued before the re-record, BEFORE the block is rewritten.
void test_rerecord_barrier() {
    Fixture f(true);
    f.fill(kData + 0x400, 0x40, 0x11110000);
    uint32_t size = f.record(kListA, 4);
    f.issue(Call, {kListA, size});
    f.issue(Call, {kListA, size});
    const auto old_payload = Gx2RuntimeTestAccess::payload(f.runtime->gx2(), kListA);
    test::require(!old_payload.empty(), "list has a replay block with payload");
    test::require(f.count(rt::kFenceListRerecord) == 0,
                  "replaying unchanged payload needs no fence");
    f.fill(kData + 0x400, 0x40, 0x22220000);
    size = f.record(kListA, 4);  // same size: same block, new bytes
    test::require(f.count(rt::kFenceListRerecord) == 0, "recording alone does not wait");
    f.issue(Call, {kListA, size});
    test::require(f.count(rt::kFenceListRerecord) == 1, "first replay after re-record waits");
    const Wait* wait = nullptr;
    for (const auto& w : f.waits)
        if (w.kind == rt::kFenceListRerecord) wait = &w;
    test::require(wait->ticket == 2, "barrier = draws submitted before the re-record");
    test::require(wait->payload == old_payload,
                  "the block still holds the old payload while the fence waits");
    test::require(Gx2RuntimeTestAccess::payload(f.runtime->gx2(), kListA) != old_payload,
                  "the replay then writes the new payload");
    f.issue(Call, {kListA, size});
    test::require(f.count(rt::kFenceListRerecord) == 1, "barrier is consumed once");
}

// nxrerec NWIIU_DL_RERECORD_ORPHAN=1: a list re-recorded while the renderer
// is still behind its old block moves to a fresh block without a fence; the
// old block keeps its bytes for the queued draws and is reused only after
// they are executed. Renderer already past the barrier: same block (the wait
// is then immediate). Off: unchanged F4 fence.
void test_rerecord_orphan() {
    using Access = Gx2RuntimeTestAccess;
    for (const bool on : {false, true}) {
        Fixture f(true);
        auto& gx2 = f.runtime->gx2();
        Access::set_rerecord_orphan(gx2, on);
        f.fill(kData + 0x400, 0x40, 0x11110000);
        uint32_t size = f.record(kListA, 4);
        f.issue(Call, {kListA, size});
        const uint32_t block_a = Access::block(gx2, kListA);
        const auto old_payload = Access::payload(gx2, kListA);
        f.lag = true;
        f.executed = 0;  // the draw of A is still queued
        f.fill(kData + 0x400, 0x40, 0x22220000);
        size = f.record(kListA, 4);  // same size: F4 would reuse the block
        f.issue(Call, {kListA, size});
        test::require(gx2.state().uniforms.vertex()[0] == 0x22220000, "new payload replayed");
        if (!on) {
            test::require(f.count(rt::kFenceListRerecord) == 1 && Access::block(gx2, kListA) == block_a,
                          "off: F4 fence, same block");
            continue;
        }
        test::require(f.count(rt::kFenceListRerecord) == 0, "on: no rerecord fence while behind");
        test::require(Access::orphans(gx2) == 1, "one orphan counted");
        const uint32_t block_new = Access::block(gx2, kListA);
        test::require(block_new != block_a, "re-recorded list moved to a fresh block");
        std::vector<uint8_t> still(old_payload.size());
        f.image.memory.read_bytes(block_a, still, 0);
        test::require(still == old_payload, "old block keeps the bytes the queued draw reads");
        test::require(Access::payload(gx2, kListA) != old_payload, "fresh block holds the new bytes");
        // Another list of that size must not get the old block while the
        // renderer is behind; it may once the queued draws are executed.
        const uint32_t b = f.record(kListB, 4);
        f.issue(Call, {kListB, b});
        test::require(Access::block(gx2, kListB) != block_a, "old block quarantined while behind");
        f.executed = f.submitted;
        const uint32_t c = f.record(kListA + 0x800, 4);
        f.issue(Call, {kListA + 0x800, c});
        test::require(Access::block(gx2, kListA + 0x800) == block_a,
                      "old block reusable after the renderer caught up");
        // Caught up: a re-record keeps its block (no churn), wait is immediate.
        f.fill(kData + 0x400, 0x40, 0x33330000);
        size = f.record(kListA, 4);
        f.executed = f.submitted;  // everything before the re-record is executed
        f.issue(Call, {kListA, size});
        test::require(Access::block(gx2, kListA) == block_new && Access::orphans(gx2) == 1,
                      "renderer past the barrier: block reused, no orphan");
        test::require(f.count(rt::kFenceListRerecord) == 1 &&
                          f.waits.back().ticket <= f.executed, "that wait is already satisfied");
        test::require(f.count(rt::kFenceBlockReuse) == 0, "no block-reuse fence either");
    }
}

// nxrerec: random schedules of re-records / replays / renderer progress over
// three lists. Invariant (both modes): bytes of a replay block that a queued,
// not yet executed draw still reads are never changed. On: no rerecord fence
// is ever issued while the renderer is behind the barrier.
void test_rerecord_orphan_random() {
    using Access = Gx2RuntimeTestAccess;
    const std::array<uint32_t, 3> lists{kListA, kListA + 0x800, kListB};
    for (const bool on : {false, true}) {
        for (uint32_t seed = 1; seed <= 40; ++seed) {
            Fixture f(true);
            auto& gx2 = f.runtime->gx2();
            Access::set_rerecord_orphan(gx2, on);
            f.lag = true;
            f.wait_catches_up = true;
            uint32_t rng = seed * 2654435761u;
            const auto next = [&] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
            struct Ref { uint32_t address, capacity; uint64_t ticket; std::vector<uint8_t> bytes; };
            std::vector<Ref> refs;  // block contents each queued draw reads
            std::array<uint32_t, 3> sizes{};
            uint32_t fill_seed = 0x10000000;
            for (int step = 0; step < 120; ++step) {
                const uint32_t i = next() % 3;
                const uint32_t op = next() % 8;
                if (op < 3 || sizes[i] == 0) {
                    fill_seed += 0x01000000;
                    f.fill(kData + 0x400, 0x80, fill_seed);
                    sizes[i] = f.record(lists[i], (next() % 2) ? 4 : 8);
                } else if (op < 7) {
                    const auto waits_before = f.count(rt::kFenceListRerecord);
                    const uint64_t behind = f.executed;
                    f.issue(Call, {lists[i], sizes[i]});
                    if (on && f.count(rt::kFenceListRerecord) != waits_before)
                        test::require(f.waits.back().ticket <= behind,
                                      "on: a rerecord fence only when already satisfied");
                    for (const auto& r : refs) {
                        if (r.ticket <= f.executed) continue;
                        std::vector<uint8_t> now(r.capacity);
                        f.image.memory.read_bytes(r.address, now, 0);
                        test::require(now == r.bytes, "in-flight block bytes never change");
                    }
                    const uint32_t cap = Access::capacity(gx2, lists[i]);
                    if (cap != 0) {
                        Ref r{Access::block(gx2, lists[i]), cap, f.submitted, {}};
                        r.bytes.resize(cap);
                        f.image.memory.read_bytes(r.address, r.bytes, 0);
                        refs.push_back(std::move(r));
                    }
                } else {
                    f.executed += (f.submitted - f.executed + 1) / 2;  // renderer progresses
                }
                std::erase_if(refs, [&](const Ref& r) { return r.ticket <= f.executed; });
            }
        }
    }
}

// F5: a released replay block is quarantined until the commands submitted
// before the release are executed; only then may another list take it. No
// fence on that path.
void test_block_quarantine() {
    for (const bool lag : {true, false}) {
        Fixture f(true);
        uint32_t a = f.record(kListA, 4);
        f.issue(Call, {kListA, a});
        const uint32_t block_a = Gx2RuntimeTestAccess::block(f.runtime->gx2(), kListA);
        f.lag = lag;
        f.executed = 0;  // lagging renderer: the draw of A is still queued
        a = f.record(kListA, 64);  // larger payload: A leaves its block
        f.issue(Call, {kListA, a});
        test::require(Gx2RuntimeTestAccess::block(f.runtime->gx2(), kListA) != block_a,
                      "the grown list moved to another block");
        const uint32_t b = f.record(kListB, 4);  // fits A's old block exactly
        f.issue(Call, {kListB, b});
        const uint32_t block_b = Gx2RuntimeTestAccess::block(f.runtime->gx2(), kListB);
        if (lag) {
            test::require(block_b != block_a,
                          "a block released under queued draws is not handed out");
            f.executed = f.submitted;  // the renderer caught up
            const uint32_t c = f.record(kListA + 0x800, 4);
            f.issue(Call, {kListA + 0x800, c});
            test::require(Gx2RuntimeTestAccess::block(f.runtime->gx2(), kListA + 0x800) == block_a,
                          "the block is reusable once those draws are executed");
        } else {
            test::require(block_b == block_a,
                          "renderer not behind: the released block is reused at once");
        }
        test::require(f.count(rt::kFenceBlockReuse) == 0, "no fence on the reuse path");
    }
}

// Surface operations are routed to the render thread request in live mode.
void test_surface_request() {
    Fixture f(true);
    f.issue(Invalidate, {0x1, kData, 0x100});
    test::require(f.requests.size() == 1 &&
                      f.requests[0].kind == Gx2SurfaceOp::Kind::invalidate &&
                      f.requests[0].a == kData && f.requests[0].b == 0x100 &&
                      f.requests[0].mode == 0x1, "invalidate reaches the live request");
    f.issue(Invalidate, {0x0, kData, 0x100});
    test::require(f.requests.size() == 1, "mode 0 is still a no-op");
}


// A GX2Surface-style descriptor (format, size, image, mode, pitch) in guest
// memory; returns its by-value copy.
Gx2DescriptorCopy write_descriptor(Fixture& f, uint32_t at, uint32_t size, uint32_t width,
                                   uint32_t height, uint32_t image, uint32_t image_size) {
    for (uint32_t i = 0; i < size; i += 4) f.image.memory.write32(at + i, 0, 0);
    f.image.memory.write32(at + 0x04, width, 0);
    f.image.memory.write32(at + 0x08, height, 0);
    f.image.memory.write32(at + 0x0C, 1, 0);       // depth
    f.image.memory.write32(at + 0x14, 0x1A, 0);    // RGBA8 unorm
    f.image.memory.write32(at + 0x20, image_size, 0);
    f.image.memory.write32(at + 0x24, image, 0);
    f.image.memory.write32(at + 0x30, 1, 0);       // linear aligned
    f.image.memory.write32(at + 0x3C, width, 0);   // pitch
    Gx2DescriptorCopy copy;
    copy.address = at;
    copy.size = size;
    f.image.memory.read_bytes(at, std::span<uint8_t>(copy.bytes.data(), size), 0);
    return copy;
}

// stage 2b: the handlers hand the clear colour and the call's pc to the
// request, so the render thread can run the guest-RAM fallback later.
void test_surface_request_carries_fallback_args() {
    Fixture f(true);
    write_descriptor(f, kData + 0x100, 0x9C, 4, 2, kData + 0x800, 0x20);
    f.issue(ClearColor, {kData + 0x100}, {1.0f, 0.0f, 0.5f, 1.0f});
    test::require(f.requests.size() == 1 && f.requests[0].kind == Gx2SurfaceOp::Kind::clear,
                  "clear reaches the live request");
    test::require(f.requests[0].color[0] == std::bit_cast<uint32_t>(1.0f) &&
                      f.requests[0].color[2] == std::bit_cast<uint32_t>(0.5f),
                  "clear colour travels with the request");
    test::require(f.requests[0].pc == 0xC0000000 + ClearColor * 4, "pc travels with the request");
    const auto sizes = gx2_surface_op_descriptor_sizes(f.requests[0]);
    test::require(sizes[0] == 0x9C && sizes[1] == 0, "clear: one colour-buffer descriptor");
}

void test_clear_ownership_query() {
    Fixture f(true);
    constexpr uint32_t desc = kData + 0x100, image = kData + 0x800;
    auto copy = write_descriptor(f, desc, 0x9C, 4, 2, image, 0x20);
    Gx2SurfaceOp op{Gx2SurfaceOp::Kind::clear, desc, 0, 0, 0,
                    {0, 0, 0, std::bit_cast<uint32_t>(1.0f)}, 0x1234};
    for (uint32_t format : {0x01u, 0x07u, 0x16u, 0x19u, 0x41Au, 0x80Eu}) {
        copy.bytes[0x16] = static_cast<uint8_t>(format >> 8);
        copy.bytes[0x17] = static_cast<uint8_t>(format);
        test::require(!clear_has_no_ram_fallback(op, copy),
                      "packed nonzero clear still needs ownership");
    }
    copy.bytes[0x16] = 8;
    copy.bytes[0x17] = 0x23;
    test::require(clear_has_no_ram_fallback(op, copy), "nonzero unsupported clear has no RAM fill");
    test::require(!clear_has_no_ram_fallback(op, {}), "no descriptor cannot bypass");
    auto short_copy = copy;
    --short_copy.size;
    test::require(!clear_has_no_ram_fallback(op, short_copy), "partial descriptor cannot bypass");
    auto other = op;
    other.kind = Gx2SurfaceOp::Kind::copy;
    test::require(!clear_has_no_ram_fallback(other, copy), "copy still needs ownership");
    f.image.memory.write32(image, 0x12345678, 0);
    f.runtime->gx2().apply_surface_fallback(op, {copy, {}});
    test::require(f.image.memory.read32(image, 0) == 0x12345678, "nonzero fallback preserves RAM");
    op.color = {};
    test::require(!clear_has_no_ram_fallback(op, copy), "zero clear on same target needs ownership");
    f.runtime->gx2().apply_surface_fallback(op, {copy, {}});
    test::require(f.image.memory.read32(image, 0) == 0, "zero fallback still clears RAM");
}

// stage 2b misprediction: the fallback reads the by-value descriptor copy,
// not the guest bytes that changed after the request was queued.
void test_surface_fallback_by_value() {
    Fixture f(true);
    const uint32_t desc = kData + 0x100, image = kData + 0x800, other = kData + 0xC00;
    auto copy = write_descriptor(f, desc, 0x9C, 4, 2, image, 0x20);
    // the guest reuses its stack temporary for another surface
    f.image.memory.write32(desc + 0x24, other, 0);
    Gx2SurfaceOp op{Gx2SurfaceOp::Kind::clear, desc, 0, 0, 0,
                    {std::bit_cast<uint32_t>(1.0f), 0, 0, std::bit_cast<uint32_t>(1.0f)}, 0x1234};
    test::require(f.runtime->gx2().apply_surface_fallback(op, {copy, {}}), "clear fallback runs");
    for (uint32_t i = 0; i < 0x20; i += 4)
        test::require(f.image.memory.read32(image + i, 0) == 0xFF0000FFu,
                      "clear fills the image of the copied descriptor");
    test::require(f.image.memory.read32(other, 0) == 0, "the changed guest descriptor is not used");

    // GX2CopySurface fallback: 4x2 RGBA8 linear -> 4x2, descriptors by value
    const uint32_t src = kData + 0x200, dst = kData + 0x300;
    const uint32_t src_image = kData + 0x900, dst_image = kData + 0xA00;
    auto src_copy = write_descriptor(f, src, 0x74, 4, 2, src_image, 0x20);
    auto dst_copy = write_descriptor(f, dst, 0x74, 4, 2, dst_image, 0x20);
    for (uint32_t i = 0; i < 0x20; i += 4) f.image.memory.write32(src_image + i, 0xA0B0C000u + i, 0);
    f.image.memory.write32(src + 0x24, 0, 0);  // both guest descriptors are stale now
    f.image.memory.write32(dst + 0x04, 0, 0);
    Gx2SurfaceOp copy_op{Gx2SurfaceOp::Kind::copy, src, dst, 0, 0, {}, 0x1238};
    test::require(f.runtime->gx2().apply_surface_fallback(copy_op, {src_copy, dst_copy}),
                  "copy fallback runs");
    for (uint32_t i = 0; i < 0x20; i += 4)
        test::require(f.image.memory.read32(dst_image + i, 0) == 0xA0B0C000u + i,
                      "copy uses the by-value descriptors");
    Gx2SurfaceOp invalidate{Gx2SurfaceOp::Kind::invalidate, kData, 0x100, 1, 0};
    test::require(!f.runtime->gx2().apply_surface_fallback(invalidate, {}),
                  "invalidate has no fallback");
}

// pmfix: a GX2CopySurface recorded in a display list (upstream e012ae8)
// reaches the live surface request with copies of its two descriptors in the
// list's replay block, behind the payload recorded in front of it, so their
// address moves when that payload changes. The request key the renderer's
// predictor uses (rthread::surface_op_key over the descriptor bytes) must
// not move: it equals the key of the same copy issued directly. The
// address-based key it replaces changed with the payload, so the replayed
// copy was never predicted and waited for the render thread every time.
void test_replayed_copy_request_key_is_stable() {
    Fixture f(true);
    const uint32_t src = kData + 0x200, dst = kData + 0x300;
    const uint32_t src_image = kData + 0x900, dst_image = kData + 0xA00;
    write_descriptor(f, src, 0x74, 4, 2, src_image, 0x20);
    write_descriptor(f, dst, 0x74, 4, 2, dst_image, 0x20);
    const auto bytes_of = [&](const Gx2SurfaceOp& op) {
        std::array<uint8_t, 2 * 0x74> bytes{};
        f.image.memory.read_bytes(op.a, std::span<uint8_t>(bytes.data(), 0x74), 0);
        f.image.memory.read_bytes(op.b, std::span<uint8_t>(bytes.data() + 0x74, 0x74), 0);
        return bytes;
    };
    const auto key_of = [&](const Gx2SurfaceOp& op) {
        const auto bytes = bytes_of(op);
        return rt::surface_op_key(static_cast<uint32_t>(op.kind), op.mode,
                                  op.sub_resource_args, true, true, bytes.data(),
                                  bytes.size());
    };
    f.issue(CopySurface, {src, 0, 0, dst, 0, 0});
    test::require(f.requests.size() == 1 && f.requests[0].kind == Gx2SurfaceOp::Kind::copy &&
                      f.requests[0].a == src && f.requests[0].b == dst,
                  "a direct copy requests with the guest descriptors");
    const uint64_t direct = key_of(f.requests[0]);
    std::vector<uint32_t> sources;
    std::vector<uint64_t> address_keys;
    uint32_t frame = 0;
    for (const uint32_t registers : {4u, 8u, 12u, 4u, 16u}) {
        f.requests.clear();
        for (uint32_t i = 0; i < 0x20; i += 4)
            f.image.memory.write32(src_image + i, 0x5A000000u + frame * 0x100 + i, 0);
        f.issue(Begin, {kListA, 0x1000});
        f.issue(UniformReg, {0, registers, kData + 0x400});
        f.issue(DrawEx, {4, 3, 0, 1});
        f.issue(CopySurface, {src, 0, 0, dst, 0, 0});
        const uint32_t size = f.issue(End, {kListA});
        test::require(f.requests.empty(), "recording the copy issues no request");
        f.issue(Call, {kListA, size});
        test::require(f.requests.size() == 1 &&
                          f.requests[0].kind == Gx2SurfaceOp::Kind::copy,
                      "the replay issues the copy request");
        const auto& op = f.requests[0];
        test::require(op.a != src && op.b == op.a + 0x90,
                      "the replayed copy passes the replay-block descriptor copies");
        test::require(key_of(op) == direct,
                      "the replayed copy has the key of the same direct copy");
        // not handled by this fixture's renderer: the guest-RAM copy ran in
        // replay order with the recorded descriptors
        test::require(f.image.memory.read32(dst_image, 0) == 0x5A000000u + frame * 0x100,
                      "the replayed copy copies this frame's source pixels");
        sources.push_back(op.a);
        const auto bytes = bytes_of(op);
        const std::array<uint32_t, 4> words{op.a, op.b, op.mode, op.sub_resource_args};
        address_keys.push_back(rt::surface_request_key(static_cast<uint32_t>(op.kind),
                                                       words.data(), words.size(),
                                                       bytes.data(), bytes.size()));
        ++frame;
    }
    std::sort(sources.begin(), sources.end());
    std::sort(address_keys.begin(), address_keys.end());
    test::require(std::unique(sources.begin(), sources.end()) - sources.begin() >= 3,
                  "the descriptor copies move with the payload in front of them");
    test::require(std::unique(address_keys.begin(), address_keys.end()) -
                          address_keys.begin() >= 3,
                  "an address-based key would move with them");
}

// Default off: no fence, no request, same events.
void test_off_is_unchanged() {
    Fixture off(false), on(true);
    for (Fixture* f : {&off, &on}) {
        uint32_t size = f->record(kListA, 4);
        f->issue(Call, {kListA, size});
        f->fill(kData + 0x400, 0x40, 0x33330000);
        size = f->record(kListA, 8);
        f->issue(Call, {kListA, size});
        f->issue(DrawDone, {});
        f->issue(Invalidate, {0x1, kData, 0x100});
        f->issue(Swap, {});
    }
    test::require(off.waits.empty() && off.requests.empty(), "off: no fences, no requests");
    test::require(!off.runtime->gx2().render_live() && on.runtime->gx2().render_live(),
                  "render_live flag");
    test::require(off.events == on.events, "same event stream with and without live mode");
    test::require(off.runtime->gx2().state() == on.runtime->gx2().state(),
                  "same GX2 state with and without live mode");
    test::require(Gx2RuntimeTestAccess::payload(off.runtime->gx2(), kListA) ==
                      Gx2RuntimeTestAccess::payload(on.runtime->gx2(), kListA),
                  "same replay payload with and without live mode");
    on.runtime->gx2().set_render_live({}, {}, {});
    test::require(!on.runtime->gx2().render_live(), "clearing the callbacks turns live mode off");
}
}

int main() {
#if defined(__APPLE__)
    setenv("NWIIU_OCCLUSION_QUERY", "1", 1);
    setenv("NWIIU_GPU_BATCH", "2", 1);
    {
        Fixture f(true);
        constexpr uint32_t q = kData, out = kData + 128;
        auto& mem = f.image.memory;
        mem.write64(out, 0x1234, 0);
        f.issue(QueryBegin, {0, q});
        f.issue(DrawEx, {4, 3, 0, 1});
        f.issue(QueryEnd, {0, q});
        test::require(f.requests.size() == 2 && f.requests[0].query &&
                      !f.requests[1].query, "query brackets submitted draws");
        auto part = f.requests.front().query;
        f.requests.front().query->add(0x100000000ull);
        f.requests.clear();
        test::require(f.issue(QueryGet, {q, out}) == 0 && mem.read64(out, 0) == 0x1234,
                      "pending result leaves output untouched");
        part->add(7);
        part.reset();
        test::require(f.issue(QueryGet, {q, out}) == 1 && mem.read64(out, 0) == 0x100000007ull,
                      "all passes counted in guest byte order");
        f.issue(QueryBegin, {0, q});
        f.issue(QueryEnd, {0, q});
        auto late = f.requests.front().query;
        f.requests.clear();
        f.issue(QueryBegin, {0, q});
        f.issue(QueryEnd, {0, q});
        f.requests.clear();
        late->add(88);
        late.reset();
        test::require(f.issue(QueryGet, {q, out}) == 1 && mem.read64(out, 0) == 0,
                      "late callback cannot corrupt reused empty result");
    }
#endif
    test_drawdone_and_swap();
    test_one_frame_in_flight();
    test_dd_swap_hook();
    test_rerecord_barrier();
    test_rerecord_orphan();
    test_rerecord_orphan_random();
    test_block_quarantine();
    test_surface_request();
    test_surface_request_carries_fallback_args();
    test_clear_ownership_query();
    test_surface_fallback_by_value();
    test_replayed_copy_request_key_is_stable();
    test_off_is_unchanged();
#if defined(_WIN32)
    _putenv_s("NWIIU_DL_FRONT_INDEX", "1x");
#else
    setenv("NWIIU_DL_FRONT_INDEX", "1x", 1);
#endif
    {
        Fixture f(true);
        test::require(!Gx2RuntimeTestAccess::indexed(f.runtime->gx2()),
                      "malformed index flag keeps the ordered lookup");
    }
#if defined(_WIN32)
    _putenv_s("NWIIU_DL_FRONT_INDEX", "1");
#else
    setenv("NWIIU_DL_FRONT_INDEX", "1", 1);
#endif
    test_front_index();
    test_rerecord_barrier();
}
