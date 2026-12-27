// nxcadence: NWIIU_NX_CADENCE governor (runtime/frame_target.h Cadence / CadenceWindow) on synthetic busy traces.
#include "runtime/frame_target.h"
#include "test_support.h"

#include <cmath>
#include <string>

namespace {
namespace ft = nwii::runtime::frametarget;
constexpr double kV = ft::Cadence::kVblankMs;

struct Run {
    int switches = 0;
    double game_s = 0, wall_s = 0;
};

// Drive the governor like the runtime does: a frame lasts max(busy, N vblanks) (late frames never wait), and the
// game step is that of the row for N.
template <class Busy>
Run drive(ft::Cadence& c, int frames, Busy busy) {
    Run r;
    for (int i = 0; i < frames; ++i) {
        const double b = busy(i);
        const double wall = std::max(b, c.n() * kV);
        r.game_s += static_cast<double>(c.n()) / 60.0;
        r.wall_s += wall / 1000.0;
        r.switches += c.on_frame(b, wall) ? 1 : 0;
    }
    return r;
}

void test_parse() {
    test::require(ft::parse_cadence(nullptr).mode == 0 && ft::parse_cadence("").mode == 0, "unset = off");
    test::require(ft::parse_cadence("0").mode == 0 && ft::parse_cadence("30").mode == 0 &&
                      ft::parse_cadence("autox").mode == 0, "junk = off");
    test::require(ft::parse_cadence("auto").mode == 1, "auto");
    test::require(ft::parse_cadence("20").mode == 2 && ft::parse_cadence("20").n == 3, "fixed 20");
    test::require(ft::parse_cadence("15").mode == 2 && ft::parse_cadence("15").n == 4, "fixed 15");
}

void test_steady_picks_interval() {
    const std::pair<double, unsigned> cases[] = {{25.0, 2}, {45.0, 3}, {55.0, 4}};
    for (const auto& [busy, want] : cases) {
        ft::Cadence c(2, 4, 2);
        const Run r = drive(c, 900, [b = busy](int) { return b; });
        test::require(c.n() == want, "steady busy picks its interval");
        test::require(r.switches == static_cast<int>(want) - 2, "one switch per step, no flapping");
    }
    // back down when the scene gets light
    ft::Cadence c(2, 4, 2);
    drive(c, 600, [](int) { return 55.0; });
    drive(c, 600, [](int) { return 25.0; });
    test::require(c.n() == 2, "light scene returns to 30");
}

void test_hysteresis_no_flapping() {
    ft::Cadence c(2, 4, 3);
    const Run r = drive(c, 3000, [](int i) { return i & 1 ? 52.0 : 48.0; });
    test::require(r.switches <= static_cast<int>(r.wall_s / 3.0), "48<->52: at most one switch per 3 s");
    test::require(r.switches <= 1 && c.n() == 4, "48<->52 settles at 15");
    // slow flapping (blocks of 20 frames): still bounded
    ft::Cadence d(2, 4, 3);
    const Run r2 = drive(d, 3000, [](int i) { return (i / 20) & 1 ? 52.0 : 44.0; });
    test::require(r2.switches <= static_cast<int>(r2.wall_s / 3.0), "block flapping bounded");
    // control: the same trace under a memoryless rule flips on every frame
    int naive = 0;
    unsigned last = 3;
    for (int i = 0; i < 3000; ++i) {
        const unsigned n = static_cast<unsigned>(std::ceil(((i & 1 ? 52.0 : 48.0) + 1.0) / kV));
        naive += n != last;
        last = n;
    }
    test::require(naive > 1000, "control: without hysteresis the trace flaps");
}

void test_one_slow_frame_and_loads_do_nothing() {
    ft::Cadence c(2, 4, 3);
    drive(c, 300, [](int) { return 45.0; });
    test::require(!c.on_frame(400.0, 400.0) && !c.on_frame(400.0, 400.0) && !c.on_frame(400.0, 400.0) &&
                      !c.on_frame(400.0, 400.0) && c.n() == 3, "load stalls ignored");
    drive(c, 300, [](int i) { return i % 100 == 0 ? 80.0 : 45.0; });
    test::require(c.n() == 3, "a single spike does not switch");
    // control: the same spikes under the load limit and dense do switch
    drive(c, 30, [](int) { return 80.0; });
    test::require(c.n() == 4, "control: sustained slow frames switch");
}

void test_dwell() {
    ft::Cadence c(2, 4, 2);
    double t = 0;
    while (c.n() == 2) {
        c.on_frame(80.0, 80.0);
        t += 80.0;
    }
    test::require(t >= 2000.0, "no switch before 2 s");
    const double t1 = t;
    while (c.n() == 3) {
        c.on_frame(80.0, 80.0);
        t += 80.0;
    }
    test::require(t - t1 >= 2000.0, "2 s between switches");
}

void test_fixed_and_clamped() {
    ft::Cadence c(4, 4, 4);
    drive(c, 900, [](int) { return 20.0; });
    test::require(c.n() == 4, "fixed stays");
    ft::Cadence d(2, 2, 2);  // no 20 row loaded
    drive(d, 900, [](int) { return 80.0; });
    test::require(d.n() == 2, "no row for a slower rate: stays at 30");
}

void test_pace_is_real_time_at_every_interval() {
    for (unsigned n : {2u, 3u, 4u}) {
        ft::Cadence c(n, n, n);
        const Run r = drive(c, 600, [n](int) { return n * kV - 5.0; });
        const double pace = r.game_s / r.wall_s;
        test::require(pace > 0.98 && pace < 1.02, "pace 1.0 at every N with a row");
    }
}

void test_window_line() {
    ft::CadenceWindow w;
    for (int i = 0; i < 6; ++i) w.add(2 * kV, 20.0, 1.0 / 30.0);
    w.add(3 * kV + 1.0, 49.0, 1.0 / 20.0);
    w.add(4 * kV, 55.0, 1.0 / 15.0);
    w.add(400.0, 390.0, 1.0 / 20.0);
    const std::string s = w.line(9, 3, 4, 1, 2);
    test::require(s ==
                      "cadence: swap=9 N=3 flips@2=6 @3=1 @4=1 @5+=1 late_skip=4 up=1 down=2 busy_p50=20.0 "
                      "busy_p95=390.0 pace=0.51",
                  "line: " + s);
    w.reset();
    test::require(w.frames() == 0, "reset");
}

void test_multi_row_apply() {
    const auto r30 = ft::parse_pin("10000000:0>1;10000004:3F800000>40000000");
    const auto r20 = ft::parse_pin("10000000:0>2;10000004:3F800000>40400000");
    const std::vector<const std::vector<ft::Word>*> known{&r30, &r20};
    uint32_t mem[2] = {1, 0x40000000};  // the game's own 30 mode
    auto read = [&](uint32_t a, uint32_t& v) { v = mem[(a & 4) / 4]; return true; };
    auto write = [&](uint32_t a, uint32_t v) { mem[(a & 4) / 4] = v; };
    ft::Stats st;
    test::require(ft::apply(r20, read, write, st) == ft::Outcome::foreign, "control: one row calls 30 mode foreign");
    test::require(ft::apply(r20, read, write, st, known) == ft::Outcome::pinned && mem[0] == 2 &&
                      mem[1] == 0x40400000, "a value of another loaded row is re-pinned");
    test::require(ft::apply(r30, read, write, st, known) == ft::Outcome::pinned && mem[0] == 1, "and back");
    mem[1] = 0x12345678;
    test::require(ft::apply(r20, read, write, st, known) == ft::Outcome::foreign && mem[0] == 1,
                  "unknown value: nothing written");
}

}  // namespace

int main() {
    test_parse();
    test_steady_picks_interval();
    test_hysteresis_no_flapping();
    test_one_slow_frame_and_loads_do_nothing();
    test_dwell();
    test_fixed_and_clamped();
    test_pace_is_real_time_at_every_interval();
    test_window_line();
    test_multi_row_apply();
    return 0;
}
