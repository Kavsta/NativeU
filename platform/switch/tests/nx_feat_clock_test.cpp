// featlog: clock words -> feature registry (nx/feat_clock.h) on synthetic readings.
#include "nx/feat_clock.h"

#include <cstdio>
#include <map>
#include <memory>
#include <string>

namespace feat = nwii::runtime::feat;
namespace fc = nwii::nx::featclk;
namespace carm = nwii::nx::clockarms;

static int fails = 0;
static void req(bool c, const char* m) {
    if (!c) {
        std::fprintf(stderr, "FAIL: %s\n", m);
        ++fails;
    }
}

int main() {
    req(fc::at_target(460, 460800000u), "460 word vs 460.8 MHz table step");
    req(fc::at_target(768, 768000000u), "768 exact");
    req(!fc::at_target(768, 460800000u), "768 wanted, 460 read");
    req(!fc::at_target(1600, 0), "not read = not reached");

    std::map<std::string, std::string> env{{"NWIIU_NX_GPU_MHZ", "768"}, {"NWIIU_NX_GPU_WHEN", "charger"},
                                           {"NWIIU_NX_CPU_MHZ", "1581"}, {"NWIIU_NX_MEM_BOOST", "1"}};
    auto get = [&](const char* k) -> const char* {
        auto it = env.find(k);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    auto reg = std::make_unique<feat::Registry>();
    for (const auto& [k, v] : env) reg->note_read(k.c_str());
    fc::Targets t = fc::targets_from(get);
    req(t.gpu_mhz == 768 && t.cpu_mhz == 1581 && t.mem && !t.gpu_boost, "targets parsed");
    carm::Reading r;
    r.cpu_hz = 1581000000u;
    r.gpu_hz = 460800000u;
    r.emc_hz = 1600000000u;
    r.charger = 0;  // unplugged
    fc::note(*reg, r, t);
    auto names = std::vector<std::string>{};
    for (const auto& [k, v] : env) names.push_back(k);
    auto rows = reg->rows(get, names, true);
    auto row = [&](const char* n) -> const feat::Registry::Row* {
        for (const auto& x : rows)
            if (x.name == n) return &x;
        return nullptr;
    };
    req(reg->used(feat::cpu_reached) == 1 && row("NWIIU_NX_CPU_MHZ")->dec == feat::Decision::on, "CPU reached");
    req(row("NWIIU_NX_CPU_MHZ")->detail == "target=1581 read=1581", "CPU detail");
    req(row("NWIIU_NX_GPU_MHZ")->dec == feat::Decision::ignored, "GPU word on battery = IGNORED");
    req(row("NWIIU_NX_GPU_MHZ")->why.find("needs charger") != std::string::npos, "GPU reason");
    req(row("NWIIU_NX_GPU_MHZ")->detail == "target=768 read=460 chg=0 sets=0", "GPU detail target vs read");
    req(row("NWIIU_NX_MEM_BOOST")->dec == feat::Decision::ignored &&
            row("NWIIU_NX_MEM_BOOST")->why == "needs NWIIU_NX_GPU_BOOST=1",
        "MEM_BOOST without GPU_BOOST = IGNORED");

    // plugged in, the hold sets the clock: refusal cleared, beats counted
    r.charger = 1;
    r.gpu_hz = 768000000u;
    t.gpu_sets = 2;
    fc::note(*reg, r, t);
    rows = reg->rows(get, names, true);
    req(row("NWIIU_NX_GPU_MHZ")->dec == feat::Decision::on && reg->used(feat::gpu_reached) == 1, "GPU reached");

    // test word wins
    env["NWIIU_NX_GPU_TEST_MHZ"] = "768";
    env["NWIIU_NX_CPU_TEST_MHZ"] = "1785";
    reg->note_read("NWIIU_NX_GPU_TEST_MHZ");
    reg->note_read("NWIIU_NX_CPU_TEST_MHZ");
    names.push_back("NWIIU_NX_GPU_TEST_MHZ");
    names.push_back("NWIIU_NX_CPU_TEST_MHZ");
    t = fc::targets_from(get);
    fc::note(*reg, r, t);
    rows = reg->rows(get, names, true);
    req(row("NWIIU_NX_GPU_MHZ")->why == "overridden by NWIIU_NX_GPU_TEST_MHZ", "GPU_TEST overrides GPU_MHZ");
    req(row("NWIIU_NX_CPU_MHZ")->why == "overridden by NWIIU_NX_CPU_TEST_MHZ", "CPU_TEST overrides CPU_MHZ");
    req(row("NWIIU_NX_GPU_TEST_MHZ")->dec == feat::Decision::on, "GPU test reached");
    req(row("NWIIU_NX_CPU_TEST_MHZ")->dec == feat::Decision::on_unused, "CPU test never reached = ON-UNUSED");

    // GPU word without WHEN
    env.erase("NWIIU_NX_GPU_TEST_MHZ");
    env.erase("NWIIU_NX_GPU_WHEN");
    t = fc::targets_from(get);
    fc::note(*reg, r, t);
    rows = reg->rows(get, names, true);
    req(row("NWIIU_NX_GPU_MHZ")->why == "needs NWIIU_NX_GPU_WHEN=charger|docked", "GPU_MHZ without WHEN");
    if (fails == 0) std::printf("nx_feat_clock_test: ok\n");
    return fails == 0 ? 0 : 1;
}
