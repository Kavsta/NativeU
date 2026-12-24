// nxlatch: NWIIU_PAD_LATCH_FRAMES frame-based press latch. Synthetic pad timeline (taps, double taps, holds) against a
// synthetic slow game loop (R reads per frame, frame length F ms; 200 ms = the 5 fps Switch hub, 16 ms = 60 fps),
// with the pad thread modelled as a 1 ms poller that counts press edges. Checks: no lost taps, no double taps,
// holds stay holds, the release is seen. Also off (0) = passthrough.
#undef NDEBUG
#include "runtime/pad_latch.h"
#include "test_support.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace nwii::runtime;

namespace {
constexpr uint32_t A = vpad_button::a, B = vpad_button::b;

struct Seg { int start, dur; uint32_t mask; };

uint32_t held_at(const std::vector<Seg>& segs, int t) {
    uint32_t h = 0;
    for (const Seg& s : segs) if (t >= s.start && t < s.start + s.dur) h |= s.mask;
    return h;
}

struct Result {
    int read_triggers{0};   // press edges as VPADRead reports them (out & ~previous read)
    int frame_presses{0};   // press edges as a game polling once per frame (last read) sees them
    int frames_held{0};     // frames whose last read had the button held
    int release_edges{0};   // read-level release edges
    uint32_t last_out{0};
};

// frame_ms per game frame, reads reads per frame, run for total_ms.
Result sim(const std::vector<Seg>& segs, uint32_t mask, int frame_ms, int reads, int total_ms, unsigned min_frames,
           bool use_counts = true) {
    FrameLatch latch;
    uint8_t counts[32]{};
    uint32_t poll_last = 0, prev_read = 0, prev_frame = 0;
    Result r;
    const int step = frame_ms / reads;
    for (int t = 0; t < total_ms; ++t) {
        const uint32_t h = held_at(segs, t);
        for (int b = 0; b < 32; ++b)
            if ((h & ~poll_last) & (1u << b)) ++counts[b];
        poll_last = h;
        const int frame = t / frame_ms;
        const int off = t - frame * frame_ms;
        if (off % step != 0 || off / step >= reads) continue;
        const uint32_t out = latch.apply(h, use_counts ? counts : nullptr, static_cast<uint32_t>(frame), min_frames);
        for (auto& c : counts) c = 0;
        r.read_triggers += ((out & ~prev_read) & mask) ? 1 : 0;
        r.release_edges += ((prev_read & ~out) & mask) ? 1 : 0;
        prev_read = out;
        r.last_out = out;
        if (off / step == reads - 1) {
            if ((out & mask) && !(prev_frame & mask)) ++r.frame_presses;
            if (out & mask) ++r.frames_held;
            prev_frame = out;
        }
    }
    return r;
}

void tap_matrix() {
    for (int frame_ms : {200, 16, 100}) {
        for (int reads : {1, 3}) {
            for (int phase : {0, 7, 61, 133, 190}) {
                // taps of 50 and 80 ms, well separated (>= 4 slow frames), 4 taps
                const std::vector<Seg> segs{{50 + phase, 50, A}, {1500 + phase, 80, A}, {3000 + phase, 60, A},
                                            {4500 + phase, 55, A}};
                const Result r = sim(segs, A, frame_ms, reads, 6500, 1);
                char msg[160];
                std::snprintf(msg, sizeof msg, "taps F=%d R=%d ph=%d: read triggers %d frame presses %d", frame_ms, reads,
                              phase, r.read_triggers, r.frame_presses);
                test::require(r.read_triggers == 4, msg);
                test::require(r.frame_presses == 4, msg);
                test::require((r.last_out & A) == 0, "released at the end");
                // the same taps without the pad-thread counts (held edges only): taps that are visible to a read
                // still work; no double taps ever
                const Result n = sim(segs, A, frame_ms, reads, 6500, 1, false);
                test::require(n.read_triggers <= 4 && n.frame_presses <= 4, "no double taps without counts");
            }
        }
    }
    std::puts("tap matrix ok");
}

void double_tap_in_one_slow_frame() {
    for (int reads : {1, 3}) {
        // press-release-press inside one 200 ms frame: two presses over successive frames
        const std::vector<Seg> segs{{20, 20, A}, {60, 20, A}};
        const Result r = sim(segs, A, 200, reads, 1600, 1);
        test::require(r.read_triggers == 2, "double tap: 2 read triggers");
        test::require(r.frame_presses == 2, "double tap: 2 frame presses");
        // three taps in one slow frame
        const std::vector<Seg> three{{10, 10, A}, {40, 10, A}, {70, 10, A}};
        const Result t = sim(three, A, 200, reads, 2400, 1);
        test::require(t.frame_presses == 3 && t.read_triggers == 3, "triple tap: 3 presses");
    }
    std::puts("double tap ok");
}

void holds_stay_holds() {
    for (int frame_ms : {200, 16}) {
        for (int reads : {1, 3}) {
            const std::vector<Seg> segs{{100, 1500, A}};
            const Result r = sim(segs, A, frame_ms, reads, 3000, 1);
            test::require(r.read_triggers == 1 && r.frame_presses == 1, "hold: one trigger");
            test::require(r.release_edges == 1 && (r.last_out & A) == 0, "hold: release seen");
            // the output follows the physical hold: held for about 1500 ms (+- one frame), not stretched further
            const int expect_frames = 1500 / frame_ms;
            test::require(r.frames_held >= expect_frames - 1 && r.frames_held <= expect_frames + 2, "hold length kept");
        }
    }
    std::puts("holds ok");
}

void two_buttons_and_min_frames() {
    // A and B tapped at overlapping times: each counted once
    const std::vector<Seg> segs{{30, 40, A}, {50, 40, B}, {1000, 3000, B}};
    const Result a = sim(segs, A, 200, 3, 5000, 1);
    const Result b = sim(segs, B, 200, 3, 5000, 1);
    test::require(a.frame_presses == 1 && b.frame_presses == 2, "independent buttons");
    // min_frames 3: a tap is held for 3 frames
    const std::vector<Seg> tap{{50, 40, A}};
    const Result m = sim(tap, A, 100, 1, 2000, 3);
    test::require(m.frames_held == 3 && m.read_triggers == 1, "min_frames=3 holds 3 frames");
    std::puts("two buttons ok");
}

void off_and_fallback() {
    FrameLatch off;
    test::require(off.apply(A, nullptr, 1, 0) == A && off.apply(0, nullptr, 2, 0) == 0, "off: passthrough");
    // a loop that never swaps: the read-count fallback still releases a latched tap
    FrameLatch f;
    uint8_t c[32]{};
    c[0] = 0;
    test::require(f.apply(A, nullptr, 5, 1) == A, "no swap: press");
    uint32_t out = A;
    int reads = 0;
    while (out != 0 && reads < 100) { out = f.apply(0, nullptr, 5, 1); ++reads; }
    test::require(out == 0 && reads <= static_cast<int>(FrameLatch::kMaxReadsPerFrame) + 2, "no swap: fallback releases");
    std::puts("off/fallback ok");
}

void late_count_not_double() {
    // the press is visible in the host sample one read before the pad-thread count is taken: one press, not two
    FrameLatch l;
    uint8_t none[32]{}, one[32]{};
    one[__builtin_ctz(A)] = 1;
    int trig = 0;
    uint32_t prev = 0;
    auto step = [&](uint32_t held, const uint8_t* c, uint32_t frame) {
        const uint32_t out = l.apply(held, c, frame, 1);
        if ((out & ~prev) & A) ++trig;
        prev = out;
    };
    step(A, none, 1);  // held edge, count not yet taken
    step(A, one, 1);   // late count
    step(0, none, 2);
    step(0, none, 3);
    step(0, none, 4);
    test::require(trig == 1, "late count is not a second press");
    std::puts("late count ok");
}

void late_count_after_release_not_double() {
    // nxreview: the main-thread sample shows the press one read before the pad thread's count arrives, and the tap is
    // already released at that next read (a tap shorter than a 5 fps frame): still one press, not two. And a late
    // count of 2 (the edge already seen + one more full tap between the reads) is exactly one more press.
    for (int extra = 0; extra <= 1; ++extra) {
        FrameLatch l;
        uint8_t none[32]{}, late[32]{};
        late[__builtin_ctz(A)] = static_cast<uint8_t>(1 + extra);
        int trig = 0;
        uint32_t prev = 0;
        auto step = [&](uint32_t held, const uint8_t* c, uint32_t frame) {
            const uint32_t out = l.apply(held, c, frame, 1);
            if ((out & ~prev) & A) ++trig;
            prev = out;
        };
        step(A, none, 1);  // held edge, count not yet taken
        step(0, late, 2);  // late count, button already up
        for (uint32_t f = 3; f < 12; ++f) step(0, none, f);
        test::require(trig == 1 + extra, extra == 0 ? "late count after release is not a second press"
                                                    : "late count 2 = the seen edge + one more press");
    }
    // the count arrives several reads late (the game reads VPAD 3x within microseconds): still one press
    for (int lag = 1; lag <= 4; ++lag) {
        FrameLatch l;
        uint8_t none[32]{}, one[32]{};
        one[__builtin_ctz(A)] = 1;
        int trig = 0;
        uint32_t prev = 0;
        auto step = [&](uint32_t held, const uint8_t* c, uint32_t frame) {
            const uint32_t out = l.apply(held, c, frame, 1);
            if ((out & ~prev) & A) ++trig;
            prev = out;
        };
        step(A, none, 1);
        for (int i = 1; i < lag; ++i) step(i == 1 ? A : 0, none, 1);  // more reads in the same frame, no count yet
        step(0, one, 1);                                               // the count
        for (uint32_t f = 2; f < 12; ++f) step(0, none, f);
        test::require(trig == 1, "count " + std::to_string(lag) + " reads late is not a second press");
    }
    // an edge whose count never comes (tap shorter than the pad thread's poll) does not swallow a later real press
    {
        FrameLatch l;
        uint8_t none[32]{}, one[32]{};
        one[__builtin_ctz(A)] = 1;
        int trig = 0;
        uint32_t prev = 0;
        auto step = [&](uint32_t held, const uint8_t* c, uint32_t frame) {
            const uint32_t out = l.apply(held, c, frame, 1);
            if ((out & ~prev) & A) ++trig;
            prev = out;
        };
        step(A, none, 1);
        uint32_t f = 2;
        for (unsigned i = 0; i < FrameLatch::kUncountedReads + 4; ++i, ++f) step(0, none, f);
        step(A, one, f++);  // a new, counted press
        for (int i = 0; i < 10; ++i, ++f) step(0, none, f);
        test::require(trig == 2, "an uncounted edge expires; the next counted press is a press");
    }
    std::puts("late count after release ok");
}
}  // namespace

int main() {
    tap_matrix();
    double_tap_in_one_slow_frame();
    holds_stay_holds();
    two_buttons_and_min_frames();
    off_and_fallback();
    late_count_not_double();
    late_count_after_release_not_double();
    std::puts("pad_frame_latch_test OK");
    return 0;
}
