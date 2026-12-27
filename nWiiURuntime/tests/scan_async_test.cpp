#include "runtime/scan_async.h"
#include "test_support.h"

#include <cstdint>
#include <deque>
#include <algorithm>
#include <random>
#include <vector>

namespace {
using namespace nwii::runtime;

void test_direct_scan() {
    constexpr DirectScan tv{1, 1280, 720, 1, 1, true, false, false, false, false};
    constexpr DirectScan pad{4, 854, 480, 1, 1, true, false, false, false, false};
    static_assert(tv.reuse_gpu(true, 1280, 720) && pad.reuse_gpu(true, 854, 480));
    static_assert(!tv.reuse_gpu(false, 1280, 720) && !tv.reuse_gpu(true, 854, 480));
    for (auto field : {&DirectScan::transfer, &DirectScan::popup,
                       &DirectScan::movie, &DirectScan::capture}) {
        auto scan = pad;
        scan.*field = true;
        test::require(!scan.reuse_gpu(true, 854, 480), "legacy writer replaces GPU scan");
    }
    for (auto field : {&DirectScan::target, &DirectScan::scale, &DirectScan::upscale}) {
        auto scan = tv;
        scan.*field = 2;
        test::require(!scan.eligible(), "reject incompatible scan");
    }
    auto scan = tv;
    scan.plain_rgba8 = false;
    test::require(!scan.eligible(), "non-UNORM or mismatched format");
    scan = tv;
    scan.plain_rgba8 = false;
    for (unsigned mask = 0; mask != 128; ++mask) {
        for (unsigned fmt : {0x19u, 0x816u, 0x41au, 0x16u}) {
            bool enabled = DirectScan::encode_packed(fmt, mask & 1, mask & 2, mask & 4,
                mask & 8, mask & 16, mask & 32, mask & 64);
            bool expected = (mask & 28) == 12 &&
                ((fmt == 0x19 && (mask & 33) == 33) || (fmt == 0x816 && (mask & 66) == 66));
            test::require(enabled == expected, "packed scan eligibility");
        }
    }
    scan.encode_linear = true;
    test::require(!scan.eligible(), "RGB10 requires encode");
    scan.transfer = true;
    test::require(scan.eligible(), "RGB10 TV conversion");
    scan.target = 4;
    test::require(scan.eligible(), "RGB10 pad conversion");
    scan.plain_rgba8 = true;
    test::require(!scan.eligible(), "disallow ambiguous formats");
    scan.plain_rgba8 = false;
    for (auto field : {&DirectScan::popup, &DirectScan::movie, &DirectScan::capture}) {
        auto blocked = scan;
        blocked.*field = true;
        test::require(!blocked.eligible(), "RGB10 requires compatible destination");
    }
    scan = tv;
    scan.height = 0;
    test::require(!scan.eligible(), "empty scan");
}

// pmbest7 NWIIU_SCAN_DIRECT_FLOAT: R11G11B10F TV buffers (Color Splash) take the GPU encode pass only with their
// own word; RGB10A2 keeps the upstream word; plain RGBA8 and other formats never take it.
void test_gpu_encode_kind() {
    static_assert(scan_gpu_encode_kind(0x19) == ScanEncodeKind::rgb10a2);
    static_assert(scan_gpu_encode_kind(0x816) == ScanEncodeKind::r11g11b10f);
    for (uint32_t f : {0x1Au, 0x41Au, 0x81Fu, 0x823u, 0x0u, 0x16u, 0x419u})
        test::require(scan_gpu_encode_kind(f) == ScanEncodeKind::none, "only RGB10A2 / R11G11B10F encode on the GPU");
    test::require(!scan_gpu_encode_allowed(ScanEncodeKind::r11g11b10f, false, false), "float off by default");
    test::require(!scan_gpu_encode_allowed(ScanEncodeKind::r11g11b10f, true, false), "RGB10 word does not take float");
    test::require(scan_gpu_encode_allowed(ScanEncodeKind::r11g11b10f, false, true), "float word");
    test::require(scan_gpu_encode_allowed(ScanEncodeKind::rgb10a2, true, false), "RGB10 word unchanged");
    test::require(!scan_gpu_encode_allowed(ScanEncodeKind::rgb10a2, false, true), "float word does not take RGB10");
    test::require(!scan_gpu_encode_allowed(ScanEncodeKind::none, true, true), "other formats never");
    // The PM TV copy as the renderer builds it (1280x720, scale 1, sRGB transfer, not plain RGBA8).
    DirectScan pm{1, 1280, 720, 1, 1, false, true, false, false, false};
    pm.encode_linear = scan_gpu_encode_allowed(scan_gpu_encode_kind(0x816), false, true);
    test::require(pm.eligible() && pm.reuse_gpu(true, 1280, 720), "PM TV copy goes GPU-direct with the word");
    pm.encode_linear = scan_gpu_encode_allowed(scan_gpu_encode_kind(0x816), false, false);
    test::require(!pm.eligible(), "PM TV copy keeps the CPU path without the word");
}

void test_paired_swaps() {
    test::require(scan_async_level("4") == 4 && scan_async_level("40") == 1 &&
                      scan_async_plain(4, 4, false, true), "opt into paired presentation");
    ScanAsyncRing<3> ring;
    ScanPair pair;
    uint64_t blocked = 0;
    auto ready = [&](size_t) { return pair.prior(ring.resolves()); };
    auto consume = [](size_t) {};
    auto submit = [&](uint32_t target) {
        scan_async_acquire(ring, blocked, ready, consume);
        ring.submitted();
        pair.submitted(target);
    };
    auto present = [&] {
        auto hold = pair.finish(ring.submits(), ring.in_flight());
        while (ring.in_flight() > hold) scan_async_resolve_oldest(ring, true, ready, consume);
    };
    submit(1); submit(4); pair.synchronize(); present();
    test::require(ring.empty(), "first swap presents synchronously");
    for (unsigned i = 0; i < 9; ++i) {
        submit(i % 2 ? 4 : 1); submit(i % 2 ? 1 : 4);
        present();
        test::require(ring.in_flight() == 2 && ring.resolves() == 2 * (i + 1),
                      "both displays lag together across wraparound");
    }
    present();
    test::require(ring.empty(), "a swap without copies presents the last pair");
    submit(4); submit(4); present();
    test::require(ring.empty(), "duplicate screen cannot count as a pair");
    submit(1); submit(4); submit(1); present();
    test::require(ring.empty(), "multiple copies force synchronization");
    submit(1); submit(4); present(); submit(4); present();
    test::require(ring.empty(), "switch to one display drains both screens");
}

void test_pair_fence_timing() {
    // GPU completion can fall on either side of acquisition. Exercise the
    // three-slot ring under back pressure and verify the actual visible pair.
    for (unsigned mode = 0; mode < 3; ++mode) {
        ScanAsyncRing<3> ring;
        ScanPair pair;
        uint64_t blocked = 0;
        std::mt19937 rng(42);
        struct Copy { unsigned frame; uint32_t target; };
        std::array<Copy, 3> slots{};
        unsigned tv = 0, pad = 0;
        auto consume = [&](size_t i) {
            const auto copy = slots[i];
            (copy.target == 1 ? tv : pad) = copy.frame;
        };
        auto ready = [&](size_t) {
            return pair.prior(ring.resolves()) && (mode == 1 || (mode == 2 && rng() % 2));
        };
        for (unsigned frame = 1; frame <= 500; ++frame) {
            const uint32_t first = rng() % 2 ? 1 : 4;
            for (auto target : {first, 5u - first}) {
                const auto index = scan_async_acquire(ring, blocked, ready, consume);
                slots[index] = {frame, target};
                ring.submitted();
                pair.submitted(target);
                if (frame == 1 && target == first) {
                    pair.synchronize();
                    scan_async_drain(ring, ready, consume);
                }
            }
            const auto hold = pair.finish(ring.submits(), ring.in_flight());
            while (ring.in_flight() > hold) scan_async_resolve_oldest(ring, true, ready, consume);
            const auto expected = frame == 1 || (frame - 1) % 37 == 0 ? frame : frame - 1;
            test::require(tv == expected && pad == expected, "same frame on TV and GamePad");
            if (frame % 37 == 0) {
                pair.synchronize();
                scan_async_drain(ring, ready, consume);
                test::require(tv == frame && pad == frame, "dumps include the latest pair");
            }
        }
        test::require(mode == 1 ? blocked == 0 : blocked > 0, "exercise ring pressure");
    }
}

void test_present_sequence() {
    ScanAsyncRing<2> ring;
    uint64_t previous = 0;
    uint64_t blocked = 0;
    std::vector<uint64_t> shown;
    bool done = true;
    auto ready = [&](size_t) { return done; };
    auto resolve = [&](size_t) { shown.push_back(ring.resolves() + 1); };
    auto submit = [&] {
        scan_async_acquire(ring, blocked, ready, resolve);
        ring.submitted();
    };
    auto present = [&] { scan_async_present(ring, previous, true, ready, resolve); };
    submit();
    scan_async_drain(ring, ready, resolve);
    present();
    test::require(shown.size() == 1, "first frame available immediately");
    for (int i = 2; i <= 10; ++i) {
        done = true;
        submit();
        done = i % 2 == 0;
        present();
        test::require(shown.back() == i - 1 && ring.lag() == 1, "stable scan sequence");
    }
    present();
    test::require(shown.back() == 10 && ring.empty(), "last image without another copy");
    done = false;
    submit();
    submit();
    present();
    test::require(shown.back() == 10, "do not wait on unfinished readback");
    done = true;
    scan_async_present(ring, previous, false, ready, resolve);
    test::require(shown.back() == 12 && blocked == 0, "drain ready slots in order");
    submit();
    scan_async_present(ring, previous, false, ready, resolve);
    test::require(shown.back() == 13 && ring.empty(), "immediate opt-out");
}

void test_parse() {
    test::require(!scan_async_enabled(nullptr), "!scan_async_enabled(nullptr)");
    test::require(!scan_async_enabled(""), "!scan_async_enabled(\"\")");
    test::require(!scan_async_enabled("0"), "!scan_async_enabled(\"0\")");
    test::require(scan_async_enabled("1"), "scan_async_enabled(\"1\")");
}

void test_fill_and_resolve_in_order() {
    ScanAsyncRing<3> ring;
    test::require(ring.empty(), "ring.empty()");
    test::require(!ring.oldest().has_value(), "!ring.oldest().has_value()");
    for (std::size_t i = 0; i < 3; ++i) {
        const auto slot = ring.free_slot();
        test::require(slot.has_value() && *slot == i, "slot.has_value() && *slot == i");
        ring.submitted();
    }
    test::require(!ring.free_slot().has_value(), "!ring.free_slot().has_value()");  // full: caller must resolve
    test::require(*ring.oldest() == 0 && *ring.newest() == 2, "*ring.oldest() == 0 && *ring.newest() == 2");
    ring.resolved();
    test::require(*ring.oldest() == 1, "*ring.oldest() == 1");
    test::require(*ring.free_slot() == 0, "*ring.free_slot() == 0");  // wraps onto the resolved slot
    ring.submitted();
    test::require(*ring.newest() == 0 && ring.in_flight() == 3, "*ring.newest() == 0 && ring.in_flight() == 3");
    test::require(ring.lag() == 3 + 1 - 1, "ring.lag() == 3 + 1 - 1");
}

void test_random_matches_queue_model() {
    ScanAsyncRing<4> ring;
    std::deque<uint64_t> model;
    std::mt19937 rng(7);
    uint64_t next = 0;
    std::size_t slot_of[1024]{};
    for (int step = 0; step < 5000; ++step) {
        if (rng() % 2 == 0) {
            if (const auto slot = ring.free_slot()) {
                slot_of[next % 1024] = *slot;
                ring.submitted();
                model.push_back(next++);
            } else {
                test::require(model.size() == 4, "model.size() == 4");
            }
        } else if (!model.empty()) {
            test::require(*ring.oldest() == slot_of[model.front() % 1024], "*ring.oldest() == slot_of[model.front() % 1024]");
            test::require(*ring.newest() == slot_of[model.back() % 1024], "*ring.newest() == slot_of[model.back() % 1024]");
            ring.resolved();
            model.pop_front();
        }
        test::require(ring.in_flight() == model.size(), "ring.in_flight() == model.size()");
        test::require(ring.lag() == model.size(), "ring.lag() == model.size()");
    }
    while (!ring.empty()) {
        ring.resolved();
    }
    test::require(ring.submits() == ring.resolves(), "ring.submits() == ring.resolves()");
}

// ---- pmharden: policy around the ring ----
struct Model {
    ScanAsyncRing<3> ring;
    std::vector<bool> ready = std::vector<bool>(3, false);
    std::vector<uint64_t> frame_in_slot = std::vector<uint64_t>(3, 0);
    std::vector<uint64_t> presented;  // frames in the order they reached the screen
    uint64_t blocked = 0, next = 1;
    auto ready_fn() { return [this](std::size_t i) { return ready[i]; }; }
    auto resolve_fn() {
        return [this](std::size_t i) { presented.push_back(frame_in_slot[i]); ready[i] = false; };
    }
    void submit(bool first_frame_sync) {
        const auto slot = scan_async_acquire(ring, blocked, ready_fn(), resolve_fn());
        frame_in_slot[slot] = next++;
        ring.submitted();
        if (first_frame_sync) scan_async_drain(ring, ready_fn(), resolve_fn());
    }
};

void test_eligibility() {
    test::require(scan_async_eligible(1, 1, true, false), "TV encode non-rgba8 goes async");
    test::require(!scan_async_eligible(0, 1, true, false), "gate off = legacy sync path");
    test::require(!scan_async_eligible(1, 4, true, false), "GamePad target stays sync");
    test::require(!scan_async_eligible(2, 4, true, false),
                  "TV-only async modes retain synchronous DRC");
    for (int level : {3, 4}) {
        test::require(scan_async_eligible(level, 1, true, false) &&
                          scan_async_eligible(level, 4, true, false),
                      "paired modes queue both encoded RGB10A2 scans");
        test::require(!scan_async_eligible(level, 4, false, false) &&
                          !scan_async_eligible(level, 4, true, true) &&
                          !scan_async_eligible(level, 2, true, false),
                      "only non-RGBA8 sRGB encoding enters the raw conversion path");
    }
    test::require(!scan_async_eligible(1, 0, true, false), "other scan targets stay sync");
    test::require(!scan_async_eligible(1, 1, false, false), "no sRGB encode = sync");
    test::require(!scan_async_eligible(1, 1, true, true), "rgba8 source = sync");
}

// tphd-perf NWIIU_SCAN_ASYNC=2: level parsing, and the plain RGBA8 TV copy
// (no transfer) joins the ring only at level 2.
void test_level_two_plain_rgba8() {
    test::require(scan_async_level(nullptr) == 0 && scan_async_level("") == 0 &&
                      scan_async_level("0") == 0,
                  "unset / empty / 0 = level 0");
    test::require(scan_async_level("1") == 1 && scan_async_level("yes") == 1 &&
                      scan_async_level("22") == 1,
                  "any other on value keeps level 1 (the existing meaning)");
    test::require(scan_async_level("2") == 2, "2 = level 2");
    test::require(scan_async_plain(2, 1, false, true), "level 2: plain RGBA8 TV copy goes async");
    test::require(!scan_async_plain(1, 1, false, true), "level 1 keeps plain copies sync");
    test::require(!scan_async_plain(0, 1, false, true), "off keeps plain copies sync");
    test::require(!scan_async_plain(2, 4, false, true), "level 2 keeps GamePad sync");
    test::require(scan_async_level("3") == 3 && scan_async_level("30") == 1,
                  "only the exact level 3 opts into paired readbacks");
    test::require(scan_async_plain(3, 1, false, true) && scan_async_plain(3, 4, false, true),
                  "level 3 queues both plain RGBA8 displays");
    test::require(!scan_async_plain(3, 4, true, true) && !scan_async_plain(3, 4, false, false) &&
                      !scan_async_plain(3, 2, false, true),
                  "no plain readback for conversion, float or non-display targets");
    test::require(!scan_async_plain(2, 1, true, true), "a copy with a transfer is not plain");
    test::require(!scan_async_plain(2, 1, false, false), "a non-RGBA8 source is not plain");
}

void test_first_frame_is_synchronous() {
    Model m;
    m.submit(true);  // nothing to show yet: the renderer drains right away
    test::require(m.ring.empty() && m.presented == std::vector<uint64_t>{1}, "first frame drained on submit");
    test::require(m.blocked == 0, "draining the first frame is not a ring-full block");
}

void test_ring_full_blocks_and_keeps_order() {
    Model m;
    for (int i = 0; i < 3; ++i) m.submit(false);  // GPU never finishes: ring fills
    test::require(m.ring.in_flight() == 3 && m.presented.empty() && m.blocked == 0, "three in flight, no block yet");
    m.submit(false);  // fourth: must wait for the oldest
    test::require(m.blocked == 1 && m.presented == std::vector<uint64_t>{1}, "ring full blocks once, oldest first");
    test::require(m.ring.in_flight() == 3, "still three in flight afterwards");
    // GPU catches up on everything: non-blocking acquire resolves in order and never blocks
    std::fill(m.ready.begin(), m.ready.end(), true);
    m.submit(false);
    test::require(m.blocked == 1, "ready slots resolve without blocking");
    test::require((m.presented == std::vector<uint64_t>{1, 2, 3, 4}), "frames reach the screen in submit order");
}

void test_not_ready_stops_at_oldest() {
    Model m;
    for (int i = 0; i < 3; ++i) m.submit(false);
    m.ready[1] = m.ready[2] = true;  // newer ones done, oldest not
    test::require(!scan_async_resolve_oldest(m.ring, false, m.ready_fn(), m.resolve_fn()),
                  "an unfinished oldest slot holds back newer finished ones");
    test::require(m.presented.empty(), "nothing overtakes the oldest");
    test::require(scan_async_resolve_oldest(m.ring, true, m.ready_fn(), m.resolve_fn()) && m.presented.size() == 1,
                  "wait=true resolves regardless of readiness");
}

void test_dump_and_sync_writer_drain() {
    Model m;
    for (int i = 0; i < 3; ++i) m.submit(false);
    scan_async_drain(m.ring, m.ready_fn(), m.resolve_fn());  // frame dump / shutdown / sync scan writer
    test::require(m.ring.empty() && m.ring.lag() == 0, "drain leaves nothing in flight (dump shows the current swap)");
    test::require((m.presented == std::vector<uint64_t>{1, 2, 3}), "drain resolves oldest to newest");
    scan_async_drain(m.ring, m.ready_fn(), m.resolve_fn());
    test::require(m.presented.size() == 3, "draining an empty ring is a no-op");
    test::require(!scan_async_resolve_oldest(m.ring, true, m.ready_fn(), m.resolve_fn()), "resolve on empty ring = false");
}

void test_malformed_gate_values() {
    for (const char* v : {"", "0", "00", "0x1"}) test::require(!scan_async_enabled(v), "off value");
    for (const char* v : {"1", "2", "yes", " 1", "-1"}) test::require(scan_async_enabled(v), "on value");
}
}  // namespace

int main() {
    test_parse();
    test_direct_scan();
    test_gpu_encode_kind();
    test_paired_swaps();
    test_pair_fence_timing();
    test_present_sequence();
    test_fill_and_resolve_in_order();
    test_random_matches_queue_model();
    test_eligibility();
    test_level_two_plain_rgba8();
    test_first_frame_is_synchronous();
    test_ring_full_blocks_and_keeps_order();
    test_not_ready_stops_at_oldest();
    test_dump_and_sync_writer_drain();
    test_malformed_gate_values();
    return 0;
}
