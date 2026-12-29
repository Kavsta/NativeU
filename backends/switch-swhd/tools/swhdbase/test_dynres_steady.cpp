// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/steady) licence TBD by USER. Host unit test of runtime/src/gfx/deko/dynres_steady.h (YEXP_DYNRES_STEADY):
// the controller driven by synthetic GPU-time traces (a plant: busy = fixed + pixel part x scale^2, optional noise,
// spikes, ramps), plus the words. Run: tools/swhdbase/test_dynres_steady.sh
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

#include "dynres_steady.h"

static int g_fail = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_fail++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

using namespace steadyres;

// deterministic noise in [-1, 1]
struct Rng {
    uint32_t s = 12345;
    double next() {
        s = s * 1664525u + 1013904223u;
        return double(s >> 8) / double(1u << 24) * 2.0 - 1.0;
    }
};

struct Run {
    std::vector<float> scale;  // the scale in use at each sample (before the decision)
    std::vector<double> busy;  // what the plant gave at that sample
    std::vector<Decision> d;
    int downs = 0, ups = 0, flips = 0;  // flips: a down within 12 samples of an up, or an up within 12 of a down
    bool onGrid = true, inRange = true, stepOk = true;
    int lastChange = -1000;
    Why lastWhy = Why::None;
};

// plant(i, scale) -> GPU busy ms of sample i at that scale
static Run drive(Controller& c, float start, int samples, const std::function<double(int, float)>& plant, uint32_t interval = 1,
                 const std::function<uint32_t(int)>& intervalAt = nullptr) {
    Run r;
    float s = start;
    for (int i = 0; i < samples; i++) {
        const double b = plant(i, s);
        const uint32_t iv = intervalAt ? intervalAt(i) : interval;
        const Decision d = c.sample(b, iv, s);
        r.scale.push_back(s);
        r.busy.push_back(b);
        r.d.push_back(d);
        if (d.scale != s) {
            const bool down = d.scale < s;
            if (down) r.downs++; else r.ups++;
            if (i - r.lastChange <= 12 && ((down && r.lastWhy == Why::Up) || (!down && r.lastWhy == Why::Down))) r.flips++;
            if (down && s - d.scale > c.config().maxDown + 1e-4f) r.stepOk = false;
            if (!down && d.scale - s > c.config().upStep + 1e-4f) r.stepOk = false;
            const double q = double(d.scale) / double(c.config().grid);
            if (std::fabs(q - std::round(q)) > 1e-3 && d.scale != c.config().lo && d.scale != c.config().hi) r.onGrid = false;
            r.lastChange = i;
            r.lastWhy = d.why;
        }
        if (d.scale < c.config().lo - 1e-4f || d.scale > c.config().hi + 1e-4f) r.inRange = false;
        s = d.scale;
    }
    return r;
}

static Config cfg() {
    Config c;
    c.lo = 0.6f;
    c.hi = 0.875f;
    return c;
}
// fixed + pixel part, the pixel part given at scale 0.875
static std::function<double(int, float)> plant(double fixedMs, double pixelMsAtHi, double noise = 0, uint32_t seed = 1) {
    auto rng = std::make_shared<Rng>();
    rng->s = seed;
    return [=](int, float s) {
        const double r = double(s) / 0.875;
        double b = fixedMs + pixelMsAtHi * r * r;
        if (noise > 0) b *= 1.0 + noise * rng->next();
        return b;
    };
}

int main() {
    // ---- the words
    CHECK(!on_from_env(nullptr));
    CHECK(!on_from_env(""));
    CHECK(!on_from_env("0"));
    CHECK(on_from_env("1"));
    CHECK(!on_from_env("10"));
    CHECK(!on_from_env("yes"));
    CHECK(sample_period_from_env(nullptr) == 11);
    CHECK(sample_period_from_env("") == 11);
    CHECK(sample_period_from_env("x") == 11);
    CHECK(sample_period_from_env("7") == 7);
    CHECK(sample_period_from_env("4") == 5);  // at least kFrames + 1 (frames in flight)
    CHECK(sample_period_from_env("5") == 5);
    CHECK(sample_period_from_env("1") == 5);
    CHECK(sample_period_from_env("60") == 60);
    CHECK(sample_period_from_env("61") == 60);
    CHECK(sample_period_from_env("5x") == 11);
    CHECK(kSampleDefault % 2 == 1);
    CHECK(std::fabs(frame_ms_from_env(nullptr) - 1000.0 / 60.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("3") - 3.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("1") - 1.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("0.1") - 0.5) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("0.5") - 0.5) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("40") - 40.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("99") - 40.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("abc") - 1000.0 / 60.0) < 1e-9);
    CHECK(std::fabs(frame_ms_from_env("nan") - 1000.0 / 60.0) < 1e-9);

    // ---- helpers
    CHECK(std::fabs(predict(10.0, 0.5f, 1.0f, 0.8) - 10.0 * (0.2 + 0.8 * 4.0)) < 1e-9);
    CHECK(std::fabs(predict(10.0, 1.0f, 1.0f, 0.8) - 10.0) < 1e-9);
    CHECK(std::fabs(predict(10.0, 0.0f, 1.0f, 0.8) - 10.0) < 1e-9);
    CHECK(std::fabs(on_grid(0.8124f, 0.025f) - 0.8f) < 1e-6);
    CHECK(std::fabs(on_grid(0.8126f, 0.025f) - 0.825f) < 1e-6);

    // ---- the first sample only starts; invalid samples change nothing
    {
        Controller c(cfg());
        Decision d = c.sample(30.0, 1, 0.875f);
        CHECK(d.why == Why::Restart && d.scale == 0.875f);
        d = c.sample(0.0, 1, 0.875f);
        CHECK(d.why == Why::Invalid && d.scale == 0.875f);
        d = c.sample(-3.0, 1, 0.875f);
        CHECK(d.why == Why::Invalid);
        d = c.sample(NAN, 1, 0.875f);
        CHECK(d.why == Why::Invalid);
        d = c.sample(INFINITY, 1, 0.875f);
        CHECK(d.why == Why::Invalid);
        // settle after the restart: two samples never decide, however heavy
        d = c.sample(40.0, 1, 0.875f);
        CHECK(d.why == Why::Settling && d.scale == 0.875f);
        d = c.sample(40.0, 1, 0.875f);
        CHECK(d.why == Why::Settling && d.scale == 0.875f);
        d = c.sample(40.0, 1, 0.875f);  // over 1
        CHECK(d.scale == 0.875f);
        d = c.sample(40.0, 1, 0.875f);  // over 2 -> down, at most 0.10
        CHECK(d.why == Why::Down);
        CHECK(std::fabs(d.scale - 0.775f) < 1e-4);
        // the average is carried to the new scale (predicted), not left at the old one
        CHECK(d.avgMs < 40.0);
        // settle again
        d = c.sample(40.0, 1, d.scale);
        CHECK(d.why == Why::Settling);
    }

    // ---- steady light: climbs one step at a time to the top, never down
    {
        Controller c(cfg());
        Run r = drive(c, 0.6f, 400, plant(2.0, 6.0));
        CHECK(r.downs == 0);
        CHECK(r.ups == 11);  // 0.600 -> 0.875 in 0.025 steps
        CHECK(std::fabs(r.d.back().scale - 0.875f) < 1e-4);
        CHECK(r.d.back().why == Why::AtTop);
        CHECK(r.onGrid && r.inRange && r.stepOk);
        // a step up waits upNeed samples with room after the settle
        int firstUp = -1;
        for (size_t i = 0; i < r.d.size(); i++)
            if (r.d[i].why == Why::Up) { firstUp = int(i); break; }
        CHECK(firstUp == 1 + 2 + 4 - 1);  // restart, 2 settling, 4 with room (the 4th decides)
    }

    // ---- steady heavy (24 ms at 0.875: 4 fixed + 20 pixel): down to a scale that fits, then holds
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 600, plant(4.0, 20.0));
        const float last = r.d.back().scale;
        CHECK(r.downs >= 1 && r.downs <= 4);
        CHECK(r.flips == 0);
        CHECK(r.onGrid && r.inRange && r.stepOk);
        // the plant at the final scale fits the budget with the down line's margin
        const double atLast = 4.0 + 20.0 * (last / 0.875) * (last / 0.875);
        CHECK(atLast <= 1000.0 / 60.0 * 0.95);
        // and no change in the last 400 samples (settled, no oscillation)
        int changes = 0;
        for (size_t i = 200; i < r.d.size(); i++) changes += r.d[i].scale != r.scale[i];
        CHECK(changes == 0);
        // reached within ~2 s of samples (at 10-frame sampling, 60 fps: 6 samples a second)
        int settledAt = -1;
        for (size_t i = 0; i < r.d.size(); i++)
            if (r.d[i].scale == last) { settledAt = int(i); break; }
        CHECK(settledAt >= 0 && settledAt < 20);
    }

    // ---- too heavy even at the floor: goes to lo and says so, never below
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 300, plant(14.0, 30.0));
        CHECK(std::fabs(r.d.back().scale - 0.6f) < 1e-4);
        CHECK(r.inRange);
        bool floorSeen = false;
        for (auto& d : r.d) floorSeen |= d.why == Why::AtFloor;
        CHECK(floorSeen);
        CHECK(r.ups == 0);
    }

    // ---- isolated spikes (one 45 ms sample every 15) on a 12 ms frame: never a step down
    {
        Controller c(cfg());
        auto base = plant(3.0, 9.0);
        Run r = drive(c, 0.875f, 600, [&](int i, float s) { return i % 15 == 7 ? 45.0 : base(i, s); });
        CHECK(r.downs == 0);
        CHECK(std::fabs(r.d.back().scale - 0.875f) < 1e-4);
    }
    // ---- double spikes (two in a row every 20) on 12 ms: still no step down
    {
        Controller c(cfg());
        auto base = plant(3.0, 9.0);
        Run r = drive(c, 0.875f, 600, [&](int i, float s) { return (i % 20 == 7 || i % 20 == 8) ? 60.0 : base(i, s); });
        CHECK(r.downs == 0);
    }
    // ---- a burst of heavy frames (8 in a row): does step down (a real load change, not a spike)
    {
        Controller c(cfg());
        auto base = plant(3.0, 9.0);
        Run r = drive(c, 0.875f, 60, [&](int i, float s) { return (i >= 20 && i < 28) ? base(i, s) * 2.0 : base(i, s); });
        CHECK(r.downs >= 1);
    }

    // ---- ramp: the scene gets heavier (10 -> 26 ms at 0.875 over 300 samples), holds, then lighter again
    {
        Controller c(cfg());
        auto rampMs = [](int i) {
            if (i < 50) return 10.0;
            if (i < 350) return 10.0 + 16.0 * double(i - 50) / 300.0;
            if (i < 650) return 26.0;
            if (i < 950) return 26.0 - 16.0 * double(i - 650) / 300.0;
            return 10.0;
        };
        Run r = drive(c, 0.875f, 1400, [&](int i, float s) {
            const double total = rampMs(i), r2 = double(s) / 0.875;
            return total * (0.2 + 0.8 * r2 * r2);
        });
        CHECK(r.downs >= 2);
        CHECK(r.ups >= 2);
        CHECK(r.flips == 0);
        CHECK(r.onGrid && r.inRange && r.stepOk);
        // during the heavy plateau (after the controller settled) the GPU time fits the budget
        int over = 0;
        for (int i = 450; i < 650; i++) over += r.busy[i] > 1000.0 / 60.0;
        CHECK(over == 0);
        // back at the top at the end
        CHECK(std::fabs(r.d.back().scale - 0.875f) < 1e-4);
        // no direction change while the ramp only goes one way (downs only in 50..650, ups only after 650)
        for (int i = 0; i < 650; i++) CHECK(!(r.d[i].why == Why::Up && i > 60));
        for (int i = 650; i < 1400; i++) CHECK(r.d[i].why != Why::Down);
    }

    // ---- noisy plant right at the edge (+-10 % noise): bounded changes, no fast flip-flop storm
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 3000, plant(3.0, 13.0, 0.10, 7));
        CHECK(r.downs + r.ups <= 20);
        CHECK(r.flips <= 3);
        CHECK(r.inRange && r.onGrid && r.stepOk);
    }
    // ---- a plant that undoes every step up (a cliff just above 0.8): the hold doubles, changes become rare
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 3000, [](int, float s) { return s > 0.81f ? 22.0 : 10.0; });
        CHECK(r.inRange);
        // most samples at the scale that fits
        int fit = 0;
        for (size_t i = 0; i < r.scale.size(); i++) fit += r.scale[i] <= 0.81f;
        CHECK(fit > int(r.scale.size() * 9 / 10));
        // the later half has far fewer changes than flip-flopping every hold would give
        int late = 0;
        for (size_t i = 1500; i < r.d.size(); i++) late += r.d[i].scale != r.scale[i];
        CHECK(late <= 5 * (1500 / cfg().ceilingHold) + 5);
        CHECK(std::fabs(c.ceiling() - 0.825f) < 1e-4);
        CHECK(r.flips >= 1);
        // an undone step up goes at least back to where it came from (0.825 -> 0.800 or lower)
        for (size_t i = 0; i < r.d.size(); i++)
            if (r.d[i].why == Why::Down && i > 10) CHECK(r.d[i].scale <= 0.8f + 1e-4f);
    }
    // ---- the hold doubles after a flip and comes back after calmReset samples without a step down
    {
        Controller c(cfg());
        float s = 0.8f;
        int holdAfterFlip = 0;
        bool flipped = false;
        for (int i = 0; i < 400; i++) {
            const double b = s > 0.81f ? 22.0 : 10.0;
            const Decision d = c.sample(b, 1, s);
            if (d.why == Why::Down && !flipped) { flipped = true; holdAfterFlip = c.up_hold(); }
            s = d.scale;
        }
        CHECK(flipped);
        CHECK(holdAfterFlip == 2 * cfg().upHoldMin);
        CHECK(c.up_hold() == cfg().upHoldMin);  // 400 samples > calmReset after the last flip
    }

    // ---- CPU-bound frame (GPU busy only 9 ms, the frame 25 ms): the controller never steps down (it only sees GPU time)
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 300, plant(2.0, 7.0));
        CHECK(r.downs == 0);
    }

    // ---- the game's swap interval: at 2 (30 fps) a 24 ms frame fits; switching 1 -> 2 restarts
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 200, plant(4.0, 20.0), 2);
        CHECK(r.downs == 0);
        Controller c2(cfg());
        Run r2 = drive(c2, 0.875f, 200, plant(4.0, 20.0), 1, [](int i) { return i < 100 ? 2u : 1u; });
        CHECK(r2.d[100].why == Why::Restart);
        int downsBefore = 0;
        for (int i = 0; i < 100; i++) downsBefore += r2.d[i].why == Why::Down;
        CHECK(downsBefore == 0);
        CHECK(r2.downs >= 1);
        // interval clamped to 1..4: 0 counts as 1, 9 as 4
        Controller c3(cfg());
        Decision d = c3.sample(10.0, 0, 0.875f);
        CHECK(std::fabs(d.budgetMs - 1000.0 / 60.0) < 1e-9);
        d = c3.sample(10.0, 9, 0.875f);
        CHECK(std::fabs(d.budgetMs - 4000.0 / 60.0) < 1e-9);
    }

    // ---- a scale set from outside (a profile) restarts the controller
    {
        Controller c(cfg());
        for (int i = 0; i < 10; i++) c.sample(10.0, 1, 0.75f);
        Decision d = c.sample(10.0, 1, 0.8f);
        CHECK(d.why == Why::Restart && d.scale == 0.8f);
    }

    // ---- set_range: hi moves, the controller follows; lo above hi is clamped to hi
    {
        Controller c(cfg());
        c.set_range(0.6f, 0.75f);
        Run r = drive(c, 0.6f, 300, plant(2.0, 4.0));
        CHECK(std::fabs(r.d.back().scale - 0.75f) < 1e-4);
        c.set_range(0.9f, 0.7f);
        CHECK(c.config().lo == 0.7f && c.config().hi == 0.7f);
    }

    // ---- a step down lands near landFrac of the budget (not just one grid step when far over)
    {
        Controller c(cfg());
        c.sample(30.0, 1, 0.875f);  // restart
        c.sample(30.0, 1, 0.875f);
        c.sample(30.0, 1, 0.875f);  // settle x2
        c.sample(30.0, 1, 0.875f);
        Decision d = c.sample(30.0, 1, 0.875f);
        CHECK(d.why == Why::Down);
        CHECK(std::fabs(d.scale - 0.775f) < 1e-4);  // limited by maxDown 0.10
        Controller c2(cfg());
        for (int i = 0; i < 4; i++) c2.sample(17.0, 1, 0.875f);
        d = c2.sample(17.0, 1, 0.875f);
        CHECK(d.why == Why::Down);
        // 17 -> 14.33 (0.86 x 16.67): f = (14.33/17 - 0.2)/0.8 = 0.804, sqrt 0.897 -> 0.785 -> grid 0.775
        CHECK(std::fabs(d.scale - 0.775f) < 1e-4);
        Controller c3(cfg());
        for (int i = 0; i < 4; i++) c3.sample(16.2, 1, 0.875f);
        d = c3.sample(16.2, 1, 0.875f);
        CHECK(d.why == Why::Down);
        CHECK(std::fabs(d.scale - 0.8f) < 1e-4);  // 16.2 -> 14.33: f 0.856, sqrt 0.925 -> 0.810 -> grid 0.800
    }


    // ---- a step down needs the raw sample over the line too (an average still high from before is not enough)
    {
        Controller c(cfg());
        c.sample(30.0, 1, 0.875f);  // restart, average 30
        c.sample(30.0, 1, 0.875f);
        c.sample(30.0, 1, 0.875f);  // settled
        Decision d1 = c.sample(10.0, 1, 0.875f);
        Decision d2 = c.sample(10.0, 1, 0.875f);
        CHECK(d1.avgMs > 1000.0 / 60.0 * 0.95 && d2.avgMs > 1000.0 / 60.0 * 0.95);  // the average still over
        CHECK(d1.scale == 0.875f && d2.scale == 0.875f);
    }
    // ---- the average is carried to the new scale with the pixel model
    {
        Controller c(cfg());
        for (int i = 0; i < 4; i++) c.sample(20.0, 1, 0.875f);
        Decision d = c.sample(20.0, 1, 0.875f);
        CHECK(d.why == Why::Down);
        CHECK(std::fabs(d.avgMs - predict(20.0, 0.875f, d.scale, 0.8)) < 1e-9);
    }
    // ---- landFrac above the line (a config that would not move): a step down is still at least one grid step
    {
        Config k = cfg();
        k.landFrac = 1.2;
        Controller c(k);
        for (int i = 0; i < 4; i++) c.sample(17.0, 1, 0.875f);
        Decision d = c.sample(17.0, 1, 0.875f);
        CHECK(d.why == Why::Down);
        CHECK(std::fabs(d.scale - 0.85f) < 1e-4);
    }
    // ---- a step up waits upHold samples after a step down
    {
        Config k = cfg();
        k.upHoldMin = 20;
        Controller c(k);
        Run r = drive(c, 0.875f, 200, [](int i, float) { return i < 10 ? 30.0 : 5.0; });
        int down = -1, up = -1;
        for (size_t i = 0; i < r.d.size(); i++) {
            if (r.d[i].why == Why::Down && down < 0) down = int(i);
            if (r.d[i].why == Why::Up && up < 0) up = int(i);
        }
        CHECK(down >= 0 && up > down);
        CHECK(up - down >= 20);
    }
    // ---- room is judged on the average predicted at the next scale, not the current one
    {
        Controller c(cfg());
        // 13.5 ms at 0.8: under the up line (13.67) now, 14.2 predicted at 0.825: no step up
        Run r = drive(c, 0.8f, 200, [](int, float) { return 13.5; });
        CHECK(r.ups == 0);
        Controller c2(cfg());
        Run r2 = drive(c2, 0.8f, 200, [](int, float) { return 12.5; });  // 13.1 predicted: steps up
        CHECK(r2.ups >= 1);
    }
    // ---- a top that is not on the grid: never above it
    {
        Controller c(cfg());
        c.set_range(0.6f, 0.86f);
        float s = 0.6f;
        float maxSeen = 0;
        for (int i = 0; i < 300; i++) {
            s = c.sample(3.0, 1, s).scale;
            maxSeen = std::max(maxSeen, s);
        }
        CHECK(maxSeen <= 0.86f + 1e-6f);
        CHECK(std::fabs(s - 0.86f) < 1e-6f);
    }

    // ---- a sample is read one period late: measured at the scale before the change, it is carried to the current one
    {
        // latency plant: the busy the controller gets was rendered at the previous sample's scale
        Controller c(cfg());
        float s = 0.875f, prev = 0.875f;
        int downs = 0, flips = 0, lastUp = -100;
        for (int i = 0; i < 600; i++) {
            const double r = double(prev) / 0.875, b = 4.0 + 20.0 * r * r;
            const Decision d = c.sample(b, 1, s, prev);
            if (d.scale < s) { downs++; if (i - lastUp <= 12) flips++; }
            if (d.scale > s) lastUp = i;
            prev = s;
            s = d.scale;
        }
        const double atLast = 4.0 + 20.0 * (s / 0.875) * (s / 0.875);
        CHECK(atLast <= 1000.0 / 60.0 * 0.95);
        CHECK(downs <= 3);
        CHECK(flips == 0);
        // the same sample measured at another scale counts as the predicted one
        Controller a(cfg()), b(cfg());
        a.sample(10.0, 1, 0.8f);
        b.sample(10.0, 1, 0.8f);
        const Decision da = a.sample(10.0, 1, 0.8f, 0.7f), db = b.sample(predict(10.0, 0.7f, 0.8f, 0.8), 1, 0.8f);
        CHECK(std::fabs(da.avgMs - db.avgMs) < 1e-9);
        // measuredAt 0 = the current scale
        Controller e(cfg());
        e.sample(10.0, 1, 0.8f);
        CHECK(std::fabs(e.sample(12.0, 1, 0.8f, 0.0f).avgMs - (10.0 + 0.35 * 2.0)) < 1e-9);
    }
    // ---- a real load jump right after a step up: the model's lower target wins (not just one step back)
    {
        Controller c(cfg());
        float s = 0.8f;
        int upAt = -1;
        Decision last;
        for (int i = 0; i < 80; i++) {
            const double b = (upAt >= 0 && i > upAt + 2) ? 40.0 : 8.0;
            last = c.sample(b, 1, s);
            if (last.why == Why::Up && upAt < 0) upAt = i;
            if (last.why == Why::Down) break;
            s = last.scale;
        }
        CHECK(upAt >= 0);
        CHECK(last.why == Why::Down);
        CHECK(last.scale < 0.8f - 1e-4f);  // below the scale the step up came from
    }
    // ---- reset: the next sample restarts (a profile with the same top scale, a lockstep run)
    {
        Controller c(cfg());
        for (int i = 0; i < 10; i++) c.sample(10.0, 1, 0.875f);
        c.reset();
        CHECK(c.sample(10.0, 1, 0.875f).why == Why::Restart);
    }
    // ---- alternating heavy / light frames (average under the line): no step down
    {
        Controller c(cfg());
        Run r = drive(c, 0.875f, 600, [](int i, float) { return i % 2 ? 18.0 : 10.0; });
        CHECK(r.downs == 0);
    }

    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
