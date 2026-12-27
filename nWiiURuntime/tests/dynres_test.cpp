// nxscalectl: NWIIU_NX_RENDER_SCALE=auto controller, UI-at-native decision and shared intervals
// (runtime/dynres.h) on synthetic per-swap timings.
#include "runtime/dynres.h"
#include "runtime/rt_scale.h"
#include "test_support.h"

#include <cmath>

using namespace nwii::runtime;
using dynres::Controller;
using dynres::Sample;

namespace {
constexpr double kV = dynres::kVblankMs;

bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// Feeds `swaps` identical swaps; returns the number of scale changes.
int run(Controller& c, int swaps, double gpu, double main, uint32_t now = 2, uint32_t base = 2,
        double wall = 0.0) {
    int changes = 0;
    for (int i = 0; i < swaps; ++i) {
        Sample s;
        s.gpu_ms = gpu;
        s.main_ms = main;
        s.interval_now = now;
        s.interval_base = base;
        s.wall_ms = wall > 0.0 ? wall : std::fmax(std::fmax(gpu, main), now * kV);
        if (c.on_swap(s)) ++changes;
    }
    return changes;
}

void test_word() {
    test::require(!dynres::parse(nullptr).on && !dynres::parse("0.75").on && !dynres::parse("automatic").on &&
                      !dynres::parse("auto:").on && !dynres::parse("auto:2").on &&
                      !dynres::parse("auto:1:0.625").on,
                  "off unless auto[:min[:max]] with notches and min <= max");
    auto w = dynres::parse("auto");
    test::require(w.on && near(w.min, 0.625) && near(w.max, 1.0), "defaults");
    w = dynres::parse("auto:0.75");
    test::require(w.on && near(w.min, 0.75) && near(w.max, 1.0), "min");
    w = dynres::parse("auto:0.625:0.875");
    test::require(w.on && near(w.max, 0.875), "min and max");
}

void test_start_and_steps() {
    Controller c(0.625, 1.0);
    test::require(near(c.scale(), 0.75), "starts at 0.75");
    test::require(near(Controller(0.875, 1.0).scale(), 0.875) && near(Controller(0.625, 0.625).scale(), 0.625),
                  "start clamped to the range");
    // GPU wall: 32 ms of a 33.4 ms budget, main 20
    test::require(run(c, 29, 32.0, 20.0) == 0, "no step before a full window");
    test::require(run(c, 1, 32.0, 20.0) == 1 && near(c.scale(), 0.625), "steps down at the first window");
    test::require(run(c, 3000, 32.0, 20.0) == 0 && near(c.scale(), 0.625), "floor");
    // light: 8 ms of GPU. Up after 300 swaps below 0.6, one notch at a time, 10 s apart
    test::require(run(c, 300, 8.0, 20.0) == 1 && near(c.scale(), 0.75), "steps up after 300 light swaps");
    test::require(run(c, 270, 8.0, 20.0) == 0, "10 s between steps");
    test::require(run(c, 3000, 8.0, 20.0) == 2 && near(c.scale(), 1.0), "up to the ceiling");
}

void test_not_when_main_is_wall() {
    Controller c(0.625, 1.0);
    test::require(run(c, 1200, 40.0, 48.0) == 0 && near(c.scale(), 0.75), "main is the wall: hold");
}

void test_spacing_and_square_wave() {
    Controller c(0.625, 1.0);
    // 60-swap square wave of load: at most one step per 10 s
    int changes = 0;
    double ms = 0.0, last = -1e9;
    bool spaced = true;
    for (int k = 0; k < 40; ++k) {
        const double gpu = (k & 1) ? 8.0 : 32.0;
        for (int i = 0; i < 60; ++i) {
            ms += 2 * kV;
            if (run(c, 1, gpu, 20.0, 2, 2, 2 * kV) == 1) {
                spaced = spaced && ms - last >= 10000.0 - 1e-3;
                last = ms;
                ++changes;
            }
        }
    }
    test::require(spaced, "steps at least 10 s apart");
    test::require(changes <= 1, "a 60-swap square wave makes at most one step");
}

// Cost that follows the scale: the loop must settle, not oscillate.
void test_hysteresis_closed_loop() {
    Controller c(0.625, 1.0);
    int changes = 0;
    for (int i = 0; i < 20000; ++i) {
        const double s = c.scale() / 0.75;
        const double gpu = 30.0 * (1.0 / 3.0 + 2.0 / 3.0 * s * s);
        changes += run(c, 1, gpu, 20.0);
    }
    test::require(changes <= 1, "30 ms at 0.75 settles (one step down, no return)");
    test::require(near(c.scale(), 0.625), "at the notch that fits");
}

// The frame target (interval) belongs to the game / cadence governor. The controller only reads it.
void test_cadence_coordination() {
    // governor at 20 fps (N=3, budget 50 ms): 38 ms of GPU fits, no step down
    Controller c(0.625, 1.0);
    test::require(run(c, 1200, 38.0, 45.0, 3, 2) == 0, "fits the current target");
    test::require(run(c, 1200, 45.0, 30.0, 3, 2) == 1 && near(c.scale(), 0.625), "steps down to hold N=3");
    // main-bound at N=3, GPU light against 50 ms but too heavy for the governor's way back to N=2 at the next
    // notch: stay, so the governor can return
    Controller u(0.625, 1.0);
    test::require(run(u, 1200, 26.0, 45.0, 3, 2) == 0 && near(u.scale(), 0.75),
                  "no step up that would block the return to the game's interval");
    test::require(run(u, 900, 14.0, 45.0, 3, 2) >= 1, "steps up when the next notch still fits N=2");
    // a governor switch restarts the window and the light-swap count
    Controller g(0.625, 1.0);
    run(g, 290, 10.0, 20.0, 2, 2);
    test::require(run(g, 290, 10.0, 20.0, 3, 2) == 0, "interval change resets the count");
    test::require(run(g, 20, 10.0, 20.0, 3, 2) == 1, "then counts again from zero");
}

void test_bad_samples() {
    Controller c(0.625, 1.0);
    test::require(run(c, 600, 0.0, 20.0) == 0 && near(c.scale(), 0.75), "no GPU reading: hold");
    test::require(run(c, 100, 300.0, 20.0) == 0, "loads (> 250 ms) are ignored");
}

void test_up_backoff() {
    Controller c(0.625, 1.0);
    run(c, 300, 8.0, 20.0);  // up to 0.875
    test::require(near(c.scale(), 0.875), "up once");
    run(c, 330, 33.0, 20.0);  // straight back down: the up was wrong
    test::require(near(c.scale(), 0.75), "down again");
    test::require(run(c, 330, 8.0, 20.0) == 0, "the next up waits longer");
    test::require(run(c, 330, 8.0, 20.0) == 1, "and then happens");
}

void test_rules() {
    for (const double s : {0.625, 0.75, 0.875, 1.0}) {
        std::vector<rtscale::Rule> r;
        dynres::set_scene_rule(r, s);
        const auto m = rtscale::match(r, 1280, 720, 0x1A, rtscale::Usage::color);
        test::require(near(1280.0 * m.up / m.down, 1280.0 * s) && near(720.0 * m.up / m.down, 720.0 * s),
                      "rule gives the notch");
        dynres::set_scene_rule(r, 0.75);
        test::require(r.size() == 1 && rtscale::match(r, 1280, 720, -1, rtscale::Usage::depth).down == 4,
                      "replaced, not appended");
    }
    std::vector<rtscale::Rule> r = rtscale::parse_rules("1280x720:*:0.5");
    dynres::set_scene_rule(r, 0.875);
    test::require(rtscale::match(r, 1280, 720, 0x1A, rtscale::Usage::color).down == 2, "NWIIU_RT_SCALE wins");
    r.clear();
    rtscale::add_render_scale(r, "0.875");
    rtscale::add_render_scale(r, "0.625");
    test::require(r.size() == 2 && r[0].down == 8 && r[0].up == 7 && r[1].up == 5, "fixed notches");
}

void test_ui_native() {
    using dynres::UiNative;
    UiNative u;
    int scan = 0, scene = 0;
    const void* k = &scan;
    test::require(!u.is_native(k), "scaled until decided");
    for (int i = 0; i < 60; ++i) {
        u.note_draw(&scan, false);
        u.note_draw(&scene, true);
        test::require(u.on_scan(k) == UiNative::Change::none, "needs a window of scan copies");
    }
    for (int i = 0; i < 59; ++i) u.on_scan(k);
    test::require(u.on_scan(k) == UiNative::Change::native && u.is_native(k), "composite + HUD target: native");
    test::require(u.on_scan(k) == UiNative::Change::none, "said once");
    // later the scene's depth is bound to it: back to scaled, for good
    u.note_draw(&scan, true);
    test::require(u.on_scan(k) == UiNative::Change::scaled && !u.is_native(k), "revoked");
    for (int i = 0; i < 300; ++i) u.on_scan(k);
    test::require(!u.is_native(k), "stays scaled");
    UiNative scene_is_scan;
    for (int i = 0; i < 200; ++i) {
        scene_is_scan.note_draw(&scene, true);
        scene_is_scan.on_scan(&scene);
    }
    test::require(!scene_is_scan.is_native(&scene), "the scene itself is scanned: scaled");
    UiNative copied;
    for (int i = 0; i < 200; ++i) copied.on_scan(&scan);
    test::require(!copied.is_native(&scan), "never drawn (filled by copy): scaled");
}
}  // namespace

int main() {
    test_word();
    test_start_and_steps();
    test_not_when_main_is_wall();
    test_spacing_and_square_wave();
    test_hysteresis_closed_loop();
    test_cadence_coordination();
    test_bad_samples();
    test_up_backoff();
    test_rules();
    test_ui_native();
    return 0;
}
