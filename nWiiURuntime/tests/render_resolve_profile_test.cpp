// nxresolve0: NWIIU_NX_RESOLVE_AHEAD=profile counters on synthetic sequences (render_resolve_profile.h).
#include "runtime/render_resolve_profile.h"

#include <string>
#include <thread>

#include "test_support.h"

using namespace nwii::runtime::resolveprof;

namespace {
double field(const std::string& line, const std::string& name) {
    const auto at = line.find(" " + name + "=");
    test::require(at != std::string::npos, "field present: " + name);
    return std::stod(line.substr(at + name.size() + 2));
}
constexpr uint64_t ms = 1000000;
}  // namespace

int main() {
    test::require(parse_profile("profile"), "profile is on");
    for (const char* v : {static_cast<const char*>(nullptr), "", "0", "1", "verify", "Profile", "profile "})
        test::require(!parse_profile(v), "every other value is off");

    Profile p;
    // window 1: 300 frames of one full draw (S1 2 ms, S2 3 ms) and one early-out (1 ms, all S1)
    for (int f = 0; f < 300; ++f) {
        p.add_draw(10 * ms, 12 * ms, 15 * ms);
        p.add_draw(20 * ms, 0, 21 * ms);
    }
    p.sample_main(1000 * ms, 7);
    std::string line = p.window(300, 1500, 2400 * ms, 500 * ms);
    test::require(line.rfind("resolve: swap=300 mode=profile ", 0) == 0, "line head");
    test::require(field(line, "cmds/f") == 5.0, "cmds/f");
    test::require(field(line, "draws/f") == 2.0 && field(line, "self/f") == 2.0, "draws/f");
    test::require(field(line, "s1_ms/f") == 3.0, "s1 = split draws + early-outs");
    test::require(field(line, "s2_ms/f") == 3.0, "s2");
    test::require(field(line, "busy_ms/f") == 8.0, "busy");
    test::require(field(line, "helper/f") == 0.0 && field(line, "redo/f") == 0.0 && field(line, "bad") == 0.0,
                  "helper fields are zero");
    test::require(field(line, "render_ms/f") == -1.0 && field(line, "main_ms/f") == -1.0, "first window: no baseline");

    // window 2: CPU deltas; the draw counters restart
    p.add_draw(0 + ms, 2 * ms, 3 * ms);
    p.sample_main(1000 * ms + 300 * 90 * ms, 7);
    line = p.window(600, 0, 0, 500 * ms + 300 * 80 * ms);
    test::require(field(line, "render_ms/f") == 80.0, "render CPU per frame");
    test::require(field(line, "main_ms/f") == 90.0, "main CPU per frame");
    test::require(field(line, "draws/f") == 0.0, "counters reset between windows");

    // window 3: the swap came from another host thread -> main unknown, render still known
    p.sample_main(5 * ms, 8);
    line = p.window(900, 0, 0, 500 * ms + 300 * 160 * ms);
    test::require(field(line, "main_ms/f") == -1.0 && field(line, "render_ms/f") == 80.0, "thread change");

    // DrawScope: null is inert; split / no split reach the counters
    Profile q;
    {
        DrawScope off(nullptr);
        off.split();
    }
    {
        DrawScope early(&q);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    line = q.window(300, 0, 0, 0);
    test::require(field(line, "draws/f") == 0.0 && field(line, "s1_ms/f") >= 0.99, "early-out: all S1");
    test::require(field(line, "s2_ms/f") == 0.0, "no split: no S2");
    {
        DrawScope full(&q);
        full.split();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    line = q.window(600, 0, 0, 0);
    test::require(field(line, "s2_ms/f") >= 0.99 && field(line, "s1_ms/f") < field(line, "s2_ms/f"), "after split: S2");

    const uint64_t a = thread_cpu_ns();
    volatile uint64_t sink = 0;
    for (int i = 0; i < 3000000; ++i) sink = sink + i;
    test::require(a != 0 && thread_cpu_ns() > a, "thread CPU clock advances");
    return 0;
}
