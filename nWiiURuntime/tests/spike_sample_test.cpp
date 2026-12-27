// lock60b: NWIIU_SPIKE_SAMPLE spike-frame-only sampler. Synthetic frame accounting + (macOS arm64) a live
// sampler thread on this thread: samples land only while a guest slice is marked, and only spike frames fill S.
#include "runtime/spike_sample.h"
#include "test_support.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cstdio>
#include <string>
#include <thread>

namespace ss = nwii::runtime::spikesample;

static size_t count_rows(const std::string& r, char tag) {
    size_t n = 0, pos = 0;
    while ((pos = r.find(std::string("\n") + tag + ' ', pos)) != std::string::npos) { ++n; ++pos; }
    return n;
}

static void spin_ms(double ms) {
    const auto t0 = std::chrono::steady_clock::now();
    volatile uint64_t x = 0;
    while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < ms) x = x + 1;
}

int main() {
    test::require(ss::parse_us(nullptr) == 0 && ss::parse_us("") == 0 && ss::parse_us("50") == 0 &&
                      ss::parse_us("1000") == 1000 && ss::parse_us("20001") == 0 && ss::parse_us("1x") == 0,
                  "us parse");
    test::require(ss::parse_thresh(nullptr) == 20.0 && ss::parse_thresh("25") == 25.0 && ss::parse_thresh("0") == 20.0,
                  "thresh parse");

    ss::Accumulator a(20.0);
    a.add({0x1000, 0x2000, 0x3000, 7});
    test::require(!a.close_frame(0.0) && a.frames() == 0 && a.all_samples() == 0, "first frame primes, drops samples");
    a.add({0x1000, 0x2000, 0x3000, 7});
    a.add({0x1010, 0, 0, 7});
    test::require(!a.close_frame(16.6) && a.frames() == 1 && a.spike_frames() == 0 && a.all_samples() == 2 &&
                      a.spike_samples() == 0,
                  "normal frame: all only");
    a.add({0x1000, 0x2000, 0x3000, 7});
    a.add({0x1000, 0x2000, 0x3000, 7});
    a.add({0x5000, 0, 0, 9, 0xC0005E30, 0x02001000});
    test::require(a.close_frame(24.0) && a.spike_frames() == 1 && a.spike_samples() == 3 && a.all_samples() == 5,
                  "spike frame: both");
    test::require(a.spike().at({0x1000, 0x2000, 0x3000, 7, 0, 0, 2}) == 2 && a.all().at({0x1000, 0x2000, 0x3000, 7, 0, 0, 0}) == 3,
                  "histogram keys");
    test::require(!a.close_frame(20.0), "threshold is strict (> thresh)");
    const std::string r = a.report(0x1000, 1000);
    test::require(r.find("# spikesample slide=1000 us=1000 thresh_ms=20.0 frames=3 spike_frames=1") == 0, "header: " + r);
    test::require(r.find("\nS 0 1000 2000 00000007 2 00000000 00000000 2\n") != std::string::npos, "unslid spike row: " + r);
    test::require(r.find("\nS 4000 0 0 00000009 1 C0005E30 02001000 2\n") != std::string::npos, "zero lr stays 0: " + r);
    test::require(count_rows(r, 'S') == 2 && count_rows(r, 'A') == 3, "row counts: " + r);
    test::require(r.find("\nF 2 24.00\n") != std::string::npos && count_rows(r, 'F') == 1, "spike frame list: " + r);
    test::require(r.find("\nA 0 1000 2000 00000007 3 00000000 00000000 0\n") != std::string::npos, "all rows: frame 0");
    for (int i = 0; i < 5000; ++i) a.add({1, 0, 0, 1});
    a.close_frame(30.0);
    test::require(a.dropped() == 5000 - 4096, "open-frame cap");

    // live sampler (env read once, before the first call)
    setenv("NWIIU_SPIKE_SAMPLE", "200", 1);
    setenv("NWIIU_SPIKE_SAMPLE_FILE", "/dev/null", 1);
    setenv("NWIIU_SPIKE_SAMPLE_RT", "1", 1);
    test::require(ss::rt_wanted("1") && !ss::rt_wanted("0") && !ss::rt_wanted(nullptr) && !ss::rt_wanted("10"),
                  "rt parse");
#if defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
    test::require(ss::configured(), "configured from env");
    uint32_t gpc = 0xC00052A0, glr = 0x02BBD7FC;  // "inside GX2DirectCallDisplayList"
    ss::on_slice(0x1234, &gpc, &glr);
    ss::on_guest_swap();               // primes
    spin_ms(10); ss::on_guest_swap();  // normal frame (10 ms)
    spin_ms(40); ss::on_guest_swap();  // spike frame (40 ms)
    ss::on_slice(0);
    spin_ms(30); ss::on_guest_swap();  // spike but no guest slice: no samples
    {  // a wait inside libsystem: the in-image frame that waits is recorded as ret
        ss::on_slice(0x5678, &gpc, &glr);
        struct timespec ts{0, 30'000'000};
        nanosleep(&ts, nullptr);
        ss::on_slice(0);
    }
    spin_ms(1); ss::on_guest_swap();   // spike frame (31 ms) holding the sleep samples
    const std::string live = ss::report_now();
    test::require(live.find("frames=4 spike_frames=3") != std::string::npos, "live frames: " + live.substr(0, 200));
    const auto field = [&](const char* name) {
        const size_t p = live.find(name);
        return p == std::string::npos ? 0ull : std::strtoull(live.c_str() + p + std::strlen(name), nullptr, 10);
    };
    const auto all = field(" samples="), spike = field(" spike_samples=");
    // 200 us over 50 ms of marked slices: ~250 samples; allow a loaded CI box
    test::require(all >= 40 && spike >= 30 && spike < all && all <= 600,
                  "live sample counts all=" + std::to_string(all) + " spike=" + std::to_string(spike));
    test::require(live.find(" 00001234 ") != std::string::npos, "samples tagged with the guest thread");
    test::require(live.find(" C00052A0 02BBD7FC ") != std::string::npos, "import pc/lr read from the context");
    {  // every sleep sample (thread 5678) has a non-zero in-image ret
        size_t pos = 0, rows = 0, with_ret = 0;
        while ((pos = live.find(" 00005678 ", pos)) != std::string::npos) {
            const size_t bol = live.rfind('\n', pos) + 1;
            unsigned long long pc = 0, lr = 0, ret = 0;
            char tag = 0;
            std::sscanf(live.c_str() + bol, "%c %llx %llx %llx", &tag, &pc, &lr, &ret);
            ++rows;
            with_ret += ret != 0;
            ++pos;
        }
        test::require(rows > 0 && with_ret == rows, "sleep samples carry an in-image return address");
    }
    {  // lock60c: a render thread is sampled while busy even with no guest slice open, filed as FFFFFFFE
        test::require(live.find(" FFFFFFFE ") == std::string::npos, "no render rows before registration");
        std::thread rt([] {
            ss::on_render_service();
            spin_ms(40);
        });
        rt.join();
        ss::on_guest_swap();  // spike frame (> 40 ms) holding only render-thread samples
        const std::string r2 = ss::report_now();
        size_t pos = 0, srows = 0;
        while ((pos = r2.find(" FFFFFFFE ", pos)) != std::string::npos) {
            const size_t bol = r2.rfind('\n', pos) + 1;
            srows += r2[bol] == 'S';
            ++pos;
        }
        test::require(srows > 0, "render-thread spike rows: " + r2.substr(0, 200));
    }
#else
    test::require(!ss::configured(), "off where mach sampling is unavailable");
#endif
    return 0;
}
