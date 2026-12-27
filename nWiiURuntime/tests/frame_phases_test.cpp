// nxcore2free (fablecores Brief 1 item 4) NWIIU_NX_FRAME_PHASES=1 (runtime/frame_phases.h): a known synthetic schedule
// of the main worker (slices, parks, MP task bodies, HLE scopes) gives exact buckets; the render idle / main fork
// overlap is exact; the word off touches nothing.
#undef NDEBUG
#include "runtime/frame_phases.h"
#include "test_support.h"

#include <cstdio>
#include <string>

namespace fp = nwii::runtime::framephases;

namespace {
constexpr uint64_t kMs = 1'000'000;
constexpr uint64_t T0 = 1'000'000'000;  // arbitrary epoch
uint64_t at(double ms) { return T0 + static_cast<uint64_t>(ms * kMs); }

double field(const std::string& line, const std::string& name) {
    const auto p = line.find(" " + name + "=");
    test::require(p != std::string::npos, "field " + name + " in: " + line);
    return std::stod(line.substr(p + name.size() + 2));
}

void test_schedule() {
    fp::Overlap o;
    fp::Tracker t;
    t.overlap = &o;
    t.reset(at(0));
    t.slice_begin(true, at(0));          // guest 0-1
    const auto h0 = t.set_hle(fp::Hle::dl, at(1));  // dl 1-3
    test::require(h0 == fp::Hle::none, "outer scope none");
    t.set_hle(h0, at(3));                // guest 3-4
    t.set_task(true, at(4));             // task 4-6
    o.set_b(true, at(5));                // render idle 5-9
    t.slice_end(at(6));                  // sched 6-7
    t.park_begin(fp::Park::taskq, at(7));  // fork_taskq 7-10
    o.set_b(false, at(9));
    t.park_end(at(10));
    t.slice_begin(false, at(10));        // other_thr 10-12
    t.slice_end(at(12));
    t.park_begin(fp::Park::vsync, at(12));  // vsync 12-15
    o.set_b(true, at(14));               // render idle 14-19
    t.park_end(at(15));
    t.slice_begin(true, at(15));         // task 15-16 (still open)
    t.set_task(false, at(16));           // guest 16-17
    t.set_hle(fp::Hle::dd_swap, at(17));  // dd_swap 17-18
    t.set_hle(fp::Hle::none, at(18));    // guest 18-20
    o.set_b(false, at(19));
    t.park_begin(fp::Park::rdv, at(20));   // fork_rdv 20-21
    t.park_end(at(21));
    t.park_begin(fp::Park::join, at(21));  // fork_join 21-22
    t.park_end(at(22));
    t.park_begin(fp::Park::other, at(22));  // wait_other 22-23
    t.park_end(at(23));
    t.park_begin(fp::Park::ready, at(23));  // idle_ready 23-24
    t.park_end(at(24));
    t.flush(at(24));
    const struct {
        fp::Bucket b;
        double ms;
    } want[] = {{fp::kGuest, 5}, {fp::kDl, 2},      {fp::kTask, 3},      {fp::kSched, 1},     {fp::kForkTaskQ, 3},
                {fp::kOtherThr, 2}, {fp::kVsync, 3}, {fp::kDdSwap, 1},   {fp::kForkRdv, 1},   {fp::kForkJoin, 1},
                {fp::kWaitOther, 1}, {fp::kIdleReady, 1}};
    double sum = 0;
    for (const auto& w : want) {
        const double got = static_cast<double>(t.peek(w.b)) / kMs;
        if (got != w.ms) std::fprintf(stderr, "bucket %s: %.3f want %.3f\n", fp::kName[w.b], got, w.ms);
        test::require(got == w.ms, std::string("exact bucket ") + fp::kName[w.b]);
        sum += got;
    }
    test::require(sum == 24, "buckets add up to the wall time");
    // fork phases: task 4-6, taskq 7-10, task 15-16, rdv 20-21, join 21-22; render idle 5-9 + 14-19
    test::require(o.both_ns() == 4 * kMs, "render idle inside fork phases = 1 + 2 + 1 ms");
    test::require(o.b_ns() == 9 * kMs, "render idle total = 9 ms");
    const std::string line = fp::take_line(t, o, 300, 2, 24 * kMs, at(24));
    std::printf("%s\n", line.c_str());
    test::require(line.rfind("phases: swap=300 frames=2 ", 0) == 0, "line head");
    test::require(field(line, "wall_ms/f") == 12.0 && field(line, "guest") == 2.5 && field(line, "fork_taskq") == 1.5 &&
                      field(line, "vsync") == 1.5 && field(line, "render_idle") == 4.5 &&
                      field(line, "render_idle_fork") == 2.0,
                  "per-frame values");
    test::require(t.peek(fp::kGuest) == 0, "take_line resets the window");
    std::printf("frame_phases_test schedule ok\n");
}

void test_park_of() {
    test::require(fp::park_of("OSWaitRendezvous") == fp::Park::rdv && fp::park_of("MPWaitTaskQ") == fp::Park::taskq &&
                      fp::park_of("MPWaitTaskQWithTimeout") == fp::Park::taskq &&
                      fp::park_of("OSJoinThread") == fp::Park::join && fp::park_of("OSWaitEvent") == fp::Park::other,
                  "park kinds from the import symbol");
    std::printf("frame_phases_test park_of ok\n");
}

void test_word_off() {
    fp::on_ref() = false;
    fp::t_main_worker() = true;
    fp::t_running_main() = true;
    fp::tracker().reset(at(0));
    fp::overlap().reset();
    {
        const fp::HleScope s(fp::Hle::dl);
        const fp::RenderIdle r;
    }
    for (uint32_t b = 0; b < fp::kBuckets; ++b)
        test::require(fp::tracker().peek(static_cast<fp::Bucket>(b)) == 0, "word off: tracker untouched");
    test::require(fp::overlap().b_ns() == 0 && fp::overlap().both_ns() == 0, "word off: overlap untouched");
    // control: the same scopes with the word on do book
    fp::on_ref() = true;
    {
        const fp::HleScope s(fp::Hle::dl);
        const fp::RenderIdle r;
    }
    test::require(fp::tracker().bucket() == fp::kSched, "scope restored");
    // not the main worker: no booking even with the word on
    fp::t_main_worker() = false;
    fp::tracker().reset(at(0));
    {
        const fp::HleScope s(fp::Hle::dd_swap);
        test::require(fp::tracker().bucket() == fp::kSched, "other workers' HLE calls do not change main's bucket");
    }
    fp::on_ref() = false;
    std::printf("frame_phases_test word_off ok\n");
}
}  // namespace

int main() {
    test_schedule();
    test_park_of();
    test_word_off();
    std::printf("frame_phases_test ok\n");
    return 0;
}
