// featlog (2026-12-26): clock words -> feature registry (runtime/feat_registry.h). Called from the nxclk beat with the
// clocks read back: a word whose clock reached its target counts one `beats_at_target`; the detail shows target vs
// read-back; refused words get their reason (overridden by the test word, needs GPU_WHEN / charger / GPU_BOOST).
// Pure logic over a Reading (test: nx_feat_clock_test).
#pragma once
#include <cstdint>
#include <cstdio>

#include "nx/clock_arms.h"
#include "nx/clock_plan.h"
#include "nx/cpu_test_clock.h"
#include "nx/gpu_test_clock.h"
#include "runtime/feat_registry.h"

namespace nwii::nx::featclk {

namespace carm = nwii::nx::clockarms;

struct Targets {
    uint32_t cpu_mhz = 0, cpu_test_mhz = 0, gpu_mhz = 0, gpu_test_mhz = 0;
    bool mem = false, gpu_boost = false;
    carm::When gpu_when = carm::When::kOff;
    uint64_t gpu_sets = 0;  // GpuHold::sets (times the GPU word really set the clock)
};
inline constexpr uint32_t kMemBoostEmcMhz = 1600;

template <class Get>
Targets targets_from(Get&& get) {
    Targets t;
    t.cpu_mhz = nwii::nx::clockplan::parse_cpu_mhz(get("NWIIU_NX_CPU_MHZ")) / 1000000u;
    t.cpu_test_mhz = nwii::nx::cputest::parse_mhz(get("NWIIU_NX_CPU_TEST_MHZ"));
    t.gpu_mhz = nwii::nx::gputest::parse_mhz(get("NWIIU_NX_GPU_MHZ"));
    t.gpu_test_mhz = nwii::nx::gputest::parse_mhz(get("NWIIU_NX_GPU_TEST_MHZ"));
    t.mem = carm::word_on(get("NWIIU_NX_MEM_BOOST"));
    const char* gb = get("NWIIU_NX_GPU_BOOST");
    t.gpu_boost = gb != nullptr && gb[0] == '1';
    t.gpu_when = carm::parse_when(get("NWIIU_NX_GPU_WHEN"));
    return t;
}

// Within 1 % (the table steps: 460.8 for "460", 1600 emc).
inline bool at_target(uint32_t want_mhz, uint32_t read_hz) {
    if (want_mhz == 0 || read_hz == 0) return false;
    const uint64_t mhz_x100 = (static_cast<uint64_t>(read_hz) + 5000u) / 10000u;  // read in 0.01 MHz
    const uint64_t want_x100 = static_cast<uint64_t>(want_mhz) * 100u;
    const uint64_t tol = want_x100 / 100u;
    return mhz_x100 + tol >= want_x100 && mhz_x100 <= want_x100 + tol;
}

inline void clock_detail(nwii::runtime::feat::Registry& reg, const char* word, uint32_t want, uint32_t read_hz,
                         const char* extra) {
    char d[64];
    if (read_hz != 0)
        std::snprintf(d, sizeof d, "target=%u read=%u%s", want, read_hz / 1000000u, extra);
    else
        std::snprintf(d, sizeof d, "target=%u read=na%s", want, extra);
    reg.detail(word, d);
}

inline void note(nwii::runtime::feat::Registry& reg, const carm::Reading& r, const Targets& t) {
    namespace feat = nwii::runtime::feat;
    if (t.cpu_mhz != 0) {
        if (t.cpu_test_mhz != 0) {
            reg.ignore("NWIIU_NX_CPU_MHZ", "overridden by NWIIU_NX_CPU_TEST_MHZ");
        } else {
            clock_detail(reg, "NWIIU_NX_CPU_MHZ", t.cpu_mhz, r.cpu_hz, "");
            if (at_target(t.cpu_mhz, r.cpu_hz)) reg.use(feat::cpu_reached);
        }
    }
    if (t.cpu_test_mhz != 0) {
        clock_detail(reg, "NWIIU_NX_CPU_TEST_MHZ", t.cpu_test_mhz, r.cpu_hz, "");
        if (at_target(t.cpu_test_mhz, r.cpu_hz)) reg.use(feat::cpu_test_reached);
    }
    if (t.gpu_mhz != 0) {
        if (t.gpu_test_mhz != 0) {
            reg.ignore("NWIIU_NX_GPU_MHZ", "overridden by NWIIU_NX_GPU_TEST_MHZ");
        } else if (t.gpu_when == carm::When::kOff) {
            reg.ignore("NWIIU_NX_GPU_MHZ", "needs NWIIU_NX_GPU_WHEN=charger|docked");
        } else {
            char extra[40];
            std::snprintf(extra, sizeof extra, " chg=%d sets=%llu", r.charger, static_cast<unsigned long long>(t.gpu_sets));
            clock_detail(reg, "NWIIU_NX_GPU_MHZ", t.gpu_mhz, r.gpu_hz, extra);
            if (at_target(t.gpu_mhz, r.gpu_hz)) reg.use(feat::gpu_reached);
            // psm 1 = EnoughPower: the only state the charger condition accepts
            if (t.gpu_sets == 0 && t.gpu_when == carm::When::kCharger && r.charger >= 0 && r.charger != 1)
                reg.ignore("NWIIU_NX_GPU_MHZ", "needs charger (EnoughPower): not set so far");
            else if (t.gpu_sets != 0)
                reg.ignore("NWIIU_NX_GPU_MHZ", nullptr);
        }
    }
    if (t.gpu_test_mhz != 0) {
        clock_detail(reg, "NWIIU_NX_GPU_TEST_MHZ", t.gpu_test_mhz, r.gpu_hz, "");
        if (at_target(t.gpu_test_mhz, r.gpu_hz)) reg.use(feat::gpu_test_reached);
    }
    if (t.mem) {
        if (!t.gpu_boost) {
            reg.ignore("NWIIU_NX_MEM_BOOST", "needs NWIIU_NX_GPU_BOOST=1");
        } else {
            char extra[24];
            std::snprintf(extra, sizeof extra, " cfg=0x%08x", r.cfg);
            clock_detail(reg, "NWIIU_NX_MEM_BOOST", kMemBoostEmcMhz, r.emc_hz, extra);
            if (at_target(kMemBoostEmcMhz, r.emc_hz)) reg.use(feat::mem_reached);
        }
    }
}

}  // namespace nwii::nx::featclk
