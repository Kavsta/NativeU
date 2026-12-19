// cscombo3 NWIIU_GPU_TIME: per-frame GPU-time aggregation (gpu_time.h) on
// synthetic command-buffer intervals (no Metal).
#include "runtime/gpu_time.h"
#include "runtime/frame_timeline.h"
#include <thread>
#include "test_support.h"

#include <cmath>
#include <string>
#include <vector>

namespace gt = nwii::runtime::gputime;
using test::require;

static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

static void test_mode() {
    require(gt::parse_mode(nullptr) == 0, "unset off");
    require(gt::parse_mode("0") == 0, "0 off");
    require(gt::parse_mode("1") == 1, "1");
    require(gt::parse_mode("2") == 2, "2");
    require(gt::parse_mode("12") == 0, "12 off");
    require(gt::parse_mode("") == 0, "empty off");
}

static void test_union() {
    require(near(gt::union_ms({}), 0.0), "empty");
    // disjoint 1 ms + 2 ms
    require(near(gt::union_ms({{1.000, 1.001}, {2.000, 2.002}}), 3.0), "disjoint");
    // overlap: [0,4) and [2,6) ms -> 6 ms; contained [1,2) adds nothing
    require(near(gt::union_ms({{0.002, 0.006}, {0.000, 0.004}, {0.001, 0.002}}), 6.0),
            "overlap");
    // touching intervals merge, zero / negative length ignored
    require(near(gt::union_ms({{0.0, 0.001}, {0.001, 0.002}, {0.005, 0.005}, {0.009, 0.008}}),
                 2.0),
            "touch");
}

static void test_drain() {
    gt::Agg a;
    require(a.drain_before(100).empty(), "nothing before first add");
    // frame 10: two overlapping buffers (sum 7, busy 5); frame 12: one 3 ms;
    // frame 11 has none
    a.add(10, 0.000, 0.004);
    a.add(10, 0.002, 0.005);
    a.add(12, 0.100, 0.103);
    a.add(14, 0.200, 0.201);
    auto r = a.drain_before(13);
    require(r.size() == 3, "frames 10..12");
    require(r[0].frame == 10 && r[0].cbs == 2 && near(r[0].sum_ms, 7.0) &&
                near(r[0].busy_ms, 5.0),
            "frame 10");
    require(r[1].frame == 11 && r[1].cbs == 0 && near(r[1].sum_ms, 0.0), "empty frame 11");
    require(r[2].frame == 12 && r[2].cbs == 1 && near(r[2].busy_ms, 3.0), "frame 12");
    // late completion for frame 12 is counted, not reported
    a.add(12, 0.3, 0.4);
    require(a.late() == 1, "late");
    require(a.drain_before(13).empty(), "no repeat");
    r = a.drain_before(15);
    require(r.size() == 2 && r[0].frame == 13 && r[1].frame == 14 && near(r[1].sum_ms, 1.0),
            "13..14");
    require(a.late() == 1, "late unchanged");
}

static void test_window() {
    // 30 frames: 10 ms each except the last two (40 ms): mean 12, p95 40
    gt::Window w;
    for (uint32_t i = 0; i < 30; ++i) {
        gt::FrameGpu f;
        f.frame = 100 + i;
        f.cbs = 3;
        f.sum_ms = i >= 28 ? 40.0 : 10.0;
        f.busy_ms = f.sum_ms / 2;
        w.frames.push_back(f);
    }
    require(w.full(), "full");
    const std::string s = w.report(4);
    require(s == "GPU-TIME-WIN swap=129 frames=30 gpu_ms=12.00 gpu_p95=40.00 busy_ms=6.00 "
                 "busy_p95=20.00 cbs=3.0 late=4",
            "report: " + s);
    require(near(gt::percentile({1, 2, 3, 4}, 0.5), 2.0), "p50");
    require(near(gt::percentile({5}, 0.95), 5.0), "p95 single");
    gt::FrameGpu f;
    f.frame = 7;
    f.cbs = 2;
    f.sum_ms = 1.5;
    f.busy_ms = 1.25;
    require(gt::gt_line(f) == "GT swap=7 gpu_ms=1.500 busy_ms=1.250 cbs=2", "gt line");
}

static void test_timeline() {
    namespace tl = nwii::runtime::timeline;
    require(tl::current.frame == 0, "outside a command");
    {
        tl::Scope a({10, 30});
        { tl::Scope b({10, 31}); require(tl::current.ticket == 31, "inner ticket"); }
        require(tl::current.ticket == 30, "restored ticket");
    }
    require(tl::current.ticket == 0, "unowned after scope");
    tl::Slot slots[64]{};
    tl::Trace t(slots, 64);
    auto write = [&](uint64_t serial) {
        for (uint64_t i = 0; i < 50; ++i)
            t.push({"gpu", {serial, i}, 10, serial, 20, 21});
    };
    std::thread other(write, 1);
    write(2);
    other.join();
    auto* fp = std::tmpfile();
    require(fp != nullptr, "scratch trace");
    t.dump(fp);
    auto size = std::ftell(fp);
    t.dump(fp);
    require(std::ftell(fp) == size, "flush only once");
    std::rewind(fp);
    char buf[160];
    size_t lines = 0;
    std::string last;
    while (std::fgets(buf, sizeof(buf), fp)) {
        ++lines;
        last = buf;
    }
    std::fclose(fp);
    require(lines == 66 && last == "end,0,0,0,64,36,0\n", "bounded loss accounting");
    for (const auto& slot : slots)
        require(slot.ready.load() && slot.data.x == slot.data.tag.frame, "published complete row");
}

int main() {
    test_timeline();
    test_mode();
    test_union();
    test_drain();
    test_window();
    std::puts("gpu_time_test ok");
    return 0;
}
