// macdirect NWIIU_MTL_DRAW_DIRECT: the pure half of runtime/mtl_draw_direct.h (synthetic data, no Metal).
#include "runtime/mtl_draw_direct.h"
#include "test_support.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace nwii::runtime::mtldd;

void test_words() {
    auto w = parse(nullptr, nullptr, nullptr);
    test::require(w.mode == Mode::Off && !w.uni && !w.idx && !w.verify && !w.any(), "unset = all off");
    w = parse("", "", "");
    test::require(!w.any(), "empty = off");
    w = parse("0", nullptr, nullptr);
    test::require(!w.any(), "0 = off");
    w = parse("yes", nullptr, nullptr);
    test::require(!w.any() && w.mode == Mode::Off, "only 1 / verify turn the umbrella on");
    w = parse("1", nullptr, nullptr);
    test::require(w.mode == Mode::On && w.uni && w.idx && !w.verify, "umbrella = both sub-words");
    w = parse("verify", nullptr, nullptr);
    test::require(w.mode == Mode::Verify && w.uni && w.idx && w.verify, "umbrella verify = uni in verify");
    w = parse("1", "0", nullptr);
    test::require(!w.uni && w.idx && !w.verify, "sub-word 0 under the umbrella");
    w = parse("1", nullptr, "0");
    test::require(w.uni && !w.idx, "idx 0 under the umbrella");
    w = parse(nullptr, "1", nullptr);
    test::require(w.uni && !w.idx && !w.verify && w.mode == Mode::Off, "sub-word alone");
    w = parse(nullptr, "verify", nullptr);
    test::require(w.uni && w.verify, "uni verify alone");
    w = parse("verify", "1", nullptr);
    test::require(w.uni && !w.verify, "explicit uni=1 wins over umbrella verify");
    w = parse("1", "verify", nullptr);
    test::require(w.uni && w.verify, "explicit uni=verify under umbrella 1");
    w = parse(nullptr, nullptr, "1");
    test::require(!w.uni && w.idx, "idx alone");
    test::require(boot_line(parse("1", nullptr, nullptr), true, "") == "mtldd: umbrella=1 uni=1 idx=1 metal=1",
                  "boot line on");
    test::require(boot_line(parse("verify", nullptr, "0"), false, "(uni off: no Metal hook)") ==
                      "mtldd: umbrella=verify uni=verify idx=0 metal=0 (uni off: no Metal hook)",
                  "boot line verify + reason");
}

struct Backing {
    std::vector<std::unique_ptr<uint8_t[]>> blocks;
    uint32_t fail_after{UINT32_MAX};
    Ring::Create create() {
        return [this](uint32_t bytes, void*& handle, uint8_t*& cpu) {
            if (blocks.size() >= fail_after) return false;
            blocks.push_back(std::make_unique<uint8_t[]>(bytes));
            cpu = blocks.back().get();
            handle = cpu;
            return true;
        };
    }
};

void test_ring_basic() {
    Backing b;
    RingConfig cfg;
    cfg.seg_bytes = 4096;
    cfg.slack = 1024;
    cfg.align = 64;
    cfg.cap_bytes = 4096 * 3;
    Ring ring(cfg, b.create());
    test::require(ring.batch() == 1 && ring.segments() == 0, "empty ring");
    const Ref a = ring.alloc(100);
    test::require(a.ok() && a.seg == 0 && a.offset == 0, "first image at 0");
    const Ref c = ring.alloc(1);
    test::require(c.ok() && c.seg == 0 && c.offset == 128, "aligned up to 64");
    const Ref d = ring.alloc(64);
    test::require(d.offset == 192, "exact multiple keeps its size");
    test::require(ring.cpu(c) == b.blocks[0].get() + 128 && ring.handle(c) == b.blocks[0].get(), "cpu / handle");
    test::require(!ring.alloc(0).ok(), "empty image declined");
    test::require(!ring.alloc(3073).ok(), "larger than a segment minus slack declined");
    test::require(ring.stats().declined == 2, "declines counted");
    // fill the segment: usable = 3072, used = 256
    const Ref e = ring.alloc(2816);
    test::require(e.ok() && e.seg == 0 && e.offset == 256, "fits exactly up to the slack");
    const Ref f = ring.alloc(64);
    test::require(f.ok() && f.seg == 1 && f.offset == 0, "next segment (current batch data is never rewritten)");
    test::require(ring.segments() == 2 && ring.stats().created == 2 && ring.stats().recycled == 0, "created 2");
}

void test_ring_inflight_rule() {
    Backing b;
    RingConfig cfg;
    cfg.seg_bytes = 4096;
    cfg.slack = 0;
    cfg.cap_bytes = 4096 * 8;
    Ring ring(cfg, b.create());
    // batch 1 fills segment 0 and is bound by a command buffer
    test::require(ring.alloc(4096).seg == 0, "b1 seg0");
    ring.end_batch(true);
    test::require(ring.batch() == 2 && ring.inflight() == 1, "b1 in flight");
    // batch 2: segment 0 is still read by the GPU
    test::require(ring.alloc(4096).seg == 1, "b2 must not reuse seg0 while b1 is in flight");
    ring.end_batch(true);
    // batch 3: both in flight
    test::require(ring.alloc(2048).seg == 2, "b3 new segment");
    ring.completed(1);  // b1 done
    test::require(ring.inflight() == 1, "b1 completed");
    const Ref r = ring.alloc(4096);
    test::require(r.seg == 0 && r.offset == 0 && ring.stats().recycled == 1, "seg0 recycled after b1 completed");
    // seg1 (b2) is still in flight, seg0 and seg2 carry b3
    test::require(ring.alloc(4096).seg == 3, "seg1 in flight, seg0/2 hold the batch being recorded");
    ring.end_batch(false);  // b3 never bound anything: nothing on the GPU refers to it
    test::require(ring.inflight() == 1 && ring.batch() == 4, "unbound batch is not in flight");
    // batch 4: seg0, seg2, seg3 (b3, unbound, older than... b2 is the oldest in flight = 2; b3 = 3 > 2)
    // a segment whose last batch is NEWER than the oldest in-flight one stays (serial order = completion order)
    test::require(ring.alloc(4096).seg == 4, "segments of b3 wait for b2 (ordering by serial)");
    ring.completed(2);
    test::require(ring.inflight() == 0, "all done");
    const Ref again = ring.alloc(4096);
    test::require(again.seg != 4 && again.offset == 0, "any older segment is free now");
    // a late / repeated completion is harmless
    ring.completed(1);
    ring.completed(100);
    test::require(ring.inflight() == 0, "idempotent");
}

void test_ring_shared_segment_across_batches() {
    Backing b;
    RingConfig cfg;
    cfg.seg_bytes = 8192;
    cfg.slack = 0;
    cfg.cap_bytes = 8192 * 4;
    Ring ring(cfg, b.create());
    const Ref a = ring.alloc(1024);  // batch 1
    ring.end_batch(true);
    const Ref c = ring.alloc(1024);  // batch 2 appends behind batch 1 (never overwrites it)
    test::require(c.seg == a.seg && c.offset == 1024, "batches share a segment by appending");
    test::require(ring.seg(0).last_serial == 2, "segment tagged with its newest batch");
    ring.end_batch(true);
    ring.completed(1);
    // segment 0 also carries batch 2 (in flight): a full image must go elsewhere
    const Ref big = ring.alloc(8192);
    test::require(big.seg == 1, "segment with in-flight data is not rewritten");
    ring.end_batch(true);
    ring.completed(3);
    test::require(ring.alloc(8192).seg == 0, "free after its newest batch completed");
}

void test_ring_cap_and_create_failure() {
    Backing b;
    RingConfig cfg;
    cfg.seg_bytes = 4096;
    cfg.slack = 0;
    cfg.cap_bytes = 4096 * 2;
    Ring ring(cfg, b.create());
    test::require(ring.alloc(4096).ok() && ring.alloc(4096).ok(), "two segments");
    test::require(!ring.alloc(64).ok(), "over the cap: declined (legacy path takes the image)");
    test::require(ring.stats().declined == 1 && ring.segments() == 2, "cap holds");
    ring.end_batch(true);
    test::require(!ring.alloc(64).ok(), "still in flight");
    ring.completed(1);
    test::require(ring.alloc(64).ok(), "room again after completion");

    Backing nb;
    nb.fail_after = 0;
    Ring none(cfg, nb.create());
    test::require(!none.alloc(64).ok() && none.segments() == 0, "create failure = declined");
    Ring empty;
    test::require(!empty.alloc(64).ok(), "default ring declines");
}

// Model: batches complete out of step with recording (lag 0..3). Every image a batch bound must still hold its bytes
// when the batch completes.
void test_ring_model() {
    std::mt19937 rng(20261226);
    for (int round = 0; round < 40; ++round) {
        Backing b;
        RingConfig cfg;
        cfg.seg_bytes = 2048;
        cfg.slack = 256;
        cfg.align = 16 << (round % 3);
        cfg.cap_bytes = 2048 * (2 + round % 6);
        Ring ring(cfg, b.create());
        struct Image {
            Ref ref;
            std::vector<uint8_t> bytes;
        };
        std::map<uint64_t, std::vector<Image>> flying;
        uint64_t done = 0;
        for (int batch = 0; batch < 200; ++batch) {
            std::vector<Image> mine;
            const int n = static_cast<int>(rng() % 12);
            for (int i = 0; i < n; ++i) {
                const uint32_t bytes = 1 + rng() % 700;
                const Ref r = ring.alloc(bytes);
                if (!r.ok()) continue;
                test::require(r.offset % cfg.align == 0, "aligned");
                test::require(r.offset + bytes <= cfg.seg_bytes - cfg.slack, "inside the usable part");
                Image im{r, std::vector<uint8_t>(bytes)};
                for (auto& x : im.bytes) x = static_cast<uint8_t>(rng());
                std::memcpy(ring.cpu(r), im.bytes.data(), bytes);
                mine.push_back(std::move(im));
            }
            const uint64_t serial = ring.batch();
            const bool bound = !mine.empty() && rng() % 8 != 0;
            if (bound) flying[serial] = std::move(mine);
            ring.end_batch(bound);
            // the GPU finishes some batches, in order
            const uint32_t finish = rng() % 3;
            for (uint32_t k = 0; k < finish && !flying.empty(); ++k) {
                auto it = flying.begin();
                for (const auto& im : it->second)
                    test::require(std::memcmp(ring.cpu(im.ref), im.bytes.data(), im.bytes.size()) == 0,
                                  "an in-flight image was overwritten");
                done = it->first;
                flying.erase(it);
            }
            ring.completed(done);
            test::require(ring.inflight() == flying.size(), "in-flight set matches the model");
            test::require(ring.total_bytes() <= cfg.cap_bytes, "cap");
        }
    }
}

void test_last_image() {
    Backing b;
    Ring ring(RingConfig{}, b.create());
    LastImage last;
    const uint32_t a[4] = {1, 2, 3, 4};
    test::require(!last.same(ring, a, sizeof(a)), "nothing before");
    const Ref r = ring.alloc(sizeof(a));
    std::memcpy(ring.cpu(r), a, sizeof(a));
    last = {r, sizeof(a), 7};
    test::require(last.same(ring, a, sizeof(a)) && last.slot == 7, "byte-equal = same image");
    const uint32_t c[4] = {1, 2, 3, 5};
    test::require(!last.same(ring, c, sizeof(c)), "different bytes");
    test::require(!last.same(ring, a, sizeof(a) - 4), "different length");
    last.reset();
    test::require(!last.same(ring, a, sizeof(a)), "reset at the batch end");
}

void test_bind_shadow() {
    BindShadow s;
    int ring_a = 0, ring_b = 0, sdl = 0;
    test::require(s.bind(0, &ring_a, 0) == BindOp::Full, "first bind of a pass is a full bind");
    test::require(s.bind(0, &ring_a, 0) == BindOp::None, "same image: nothing");
    test::require(s.bind(0, &ring_a, 256) == BindOp::Offset, "same buffer: offset only");
    test::require(s.bind(1, &ring_a, 256) == BindOp::Full, "stages are separate");
    test::require(s.bind(0, &ring_b, 256) == BindOp::Full, "other segment: full bind");
    test::require(s.drops_foreign(0) && s.drops_foreign(1), "SDL's binds are dropped while the ring owns the index");
    // legacy draw on the vertex stage
    test::require(s.release(0), "release reports the ring owned it");
    test::require(!s.release(0), "second release: already SDL's");
    test::require(!s.drops_foreign(0) && s.drops_foreign(1), "only that stage goes back");
    s.foreign(0, &sdl, 512);  // SDL's bind seen by the hook
    test::require(s.bind(0, &ring_b, 256) == BindOp::Full, "after SDL bound its buffer: full bind again");
    // SDL bound the ring's own buffer? (cannot happen, but the shadow must not skip a needed bind)
    s.release(0);
    s.foreign(0, &ring_b, 256);
    test::require(s.bind(0, &ring_b, 256) == BindOp::Offset, "not direct before: offset is re-sent");
    s.reset();
    test::require(!s.drops_foreign(0) && s.bind(1, &ring_a, 256) == BindOp::Full, "reset at the pass begin");
}

void test_report_line() {
    Backing b;
    RingConfig cfg;
    cfg.seg_bytes = 1u << 20;
    Ring ring(cfg, b.create());
    ring.alloc(1024);
    Stats s;
    s.images = 600, s.ring = 300, s.ring_bytes = 300 * 2048, s.same = 300, s.bind_full = 30, s.bind_offset = 270;
    s.bind_none = 300, s.legacy_push = 3, s.dropped = 60, s.idx_resident = 290, s.idx_staged = 10, s.checked = 5;
    const std::string line = report_line(900, 300, parse("1", nullptr, nullptr), s, ring);
    test::require(line.rfind("mtldd: swap=900 uni=1 idx=1 images/f=2.0 ring/f=1.0 ring_kb/f=2.0 same/f=1.0 ", 0) == 0,
                  "report line head");
    test::require(line.find(" bind_full/f=0.1 bind_offset/f=0.9 bind_none/f=1.0 legacy_push/f=0.0 dropped/f=0.2 "
                            "segs=1 seg_mb=1.0 inflight=0 ") != std::string::npos,
                  "report line binds");
    test::require(line.find(" checked=5 bad=0") != std::string::npos && line.size() < 600, "report line tail");
    const std::string v = report_line(1, 0, parse("verify", nullptr, "0"), Stats{}, ring);
    test::require(v.find("uni=verify idx=0") != std::string::npos, "verify + frames 0 does not divide by zero");
}

void test_default_off() {
    // the process words come from the environment only on macOS; with nothing set every word is off
    if (std::getenv("NWIIU_MTL_DRAW_DIRECT") == nullptr && std::getenv("NWIIU_MTL_DD_UNI") == nullptr &&
        std::getenv("NWIIU_MTL_DD_IDX") == nullptr) {
        test::require(!words().any() && words().mode == Mode::Off, "default off");
    }
    Words w = parse("1", nullptr, nullptr);
    set_words_for_test(w);
    test::require(words().uni && words().idx, "test override");
    set_words_for_test(Words{});
}
}  // namespace

int main() {
    test_words();
    test_ring_basic();
    test_ring_inflight_rule();
    test_ring_shared_segment_across_batches();
    test_ring_cap_and_create_failure();
    test_ring_model();
    test_last_image();
    test_bind_shadow();
    test_report_line();
    test_default_off();
    std::puts("mtl_draw_direct_test ok");
    return 0;
}
