// yoshismooth: frame spike log tags + summary (synthetic samples).
#include "runtime/frame_spike.h"
#include "test_support.h"

namespace fs = nwii::runtime::framespike;

int main() {
    test::require(fs::parse_enabled("1") && !fs::parse_enabled("0") && !fs::parse_enabled(nullptr) && !fs::parse_enabled(""),
                  "enable parse");
    test::require(fs::parse_ms(nullptr, 20) == 20 && fs::parse_ms("33", 20) == 33 && fs::parse_ms("x", 20) == 20 &&
                      fs::parse_ms("0", 20) == 20,
                  "threshold parse");
    fs::Sample a, b;
    test::require(fs::tags(a, b) == "none", "no change = unexplained");
    b.async_skipped = 3; b.pipelines = 1; b.tex_late = 2; b.holds = 1;
    test::require(fs::tags(a, b) == "async_skip,pipe_new,tex_late,held", "tags in fixed order");
    fs::Sample c = b; c.tex_adopt_ns += 3'000'000; c.audio_underruns = 1; c.live_pipeline = 1;
    test::require(fs::tags(b, c) == "pipe_in_frame,tex_upload,audio", "upload cost and audio");

    fs::Log off;
    test::require(off.step(1, 100.0, a).empty(), "off logs nothing");
    fs::Log log(true, 20);
    test::require(log.step(1, 100.0, a).empty(), "first sample only primes");
    test::require(log.step(2, 16.7, a).empty(), "fast frame silent");
    const std::string s = log.step(3, 45.0, b);
    test::require(s.find("SPIKE swap=3 ms=45.0 cause=async_skip") == 0, "spike line");
    std::string last;
    for (uint64_t i = 4; i < 4 + fs::kSummarySwaps; ++i) {
        const std::string r = log.step(i, 16.0, b);
        if (!r.empty()) last = r;
    }
    test::require(last.find("SPIKE-SUMMARY") != std::string::npos && last.find("spikes=1 ") != std::string::npos &&
                      last.find("async_skip=1") != std::string::npos,
                  "summary after the window: " + last);
    // breakdown: render-thread bound, guest-wait bound, guest bound, idle
    fs::Sample p0, q;
    q.rt_busy_ns = 30'000'000; q.guest_wait_ns = 5'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q)) == "rt", "rt dominant");
    q = p0; q.rt_busy_ns = 5'000'000; q.guest_wait_ns = 20'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q)) == "gwait", "gwait dominant");
    q = p0; q.rt_busy_ns = 4'000'000; q.guest_wait_ns = 2'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q)) == "guest", "guest dominant");
    q = p0; q.pace_ns = 25'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q)) == "idle", "mostly sleeping = idle");
    fs::Log l2(true, 20);
    l2.step(1, 16.0, p0);
    q = p0; q.rt_busy_ns = 30'000'000; q.cmds = 7;
    const std::string s2 = l2.step(2, 33.4, q);
    test::require(s2.find("rt=30.0") != std::string::npos && s2.find("cmds=7") != std::string::npos &&
                      s2.find("dom=rt") != std::string::npos, "breakdown fields: " + s2);
    // yoshislow: vsync quantisation. USER draw2 12-22 flip: 33.4 ms, rt 21.1, gwait 14.1 -> render-thread bound
    // (rt > one vblank), was "guest". The game's own 30 fps lock (rt 8, gwait 1) stays "guest".
    const double vb = 1000.0 / 60.0;
    q = p0; q.rt_busy_ns = 21'100'000; q.guest_wait_ns = 14'100'000;
    test::require(std::string(fs::dominant(33.4, p0, q)) == "guest", "legacy rule without vblank");
    test::require(std::string(fs::dominant(33.4, p0, q, vb)) == "rt", "rt over one vblank = rt");
    test::require(std::string(fs::dominant(35.7, p0, q, vb)) == "rt", "within the vblank tolerance");
    test::require(std::string(fs::dominant(50.0, p0, q, vb)) == "guest", "a third vblank is not explained by rt");
    q = p0; q.rt_busy_ns = 8'000'000; q.guest_wait_ns = 1'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q, vb)) == "guest", "game 30 lock stays guest");
    q = p0; q.rt_busy_ns = 15'000'000; q.guest_wait_ns = 1'000'000;
    test::require(std::string(fs::dominant(33.4, p0, q, vb)) == "guest", "rt under 0.9 vblank: no rule");
    fs::Log l3(true, 20, vb);
    l3.step(1, 16.0, p0);
    q = p0; q.rt_busy_ns = 21'000'000; q.guest_wait_ns = 13'000'000; q.so_wait_ns = 14'200'000;
    const std::string s3 = l3.step(2, 33.3, q);
    test::require(s3.find("dom=rt so=14.2") != std::string::npos, "so field + rt: " + s3);
    return 0;
}
