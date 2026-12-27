#pragma once
// nxclocks: the two console clock words of fablesweep2 briefs 1 and 2 (pure logic, backends injected; unit tested in
// tests/nx_clock_arms_test.cpp). Both default off.
//
//   NWIIU_NX_MEM_BOOST=1      with NWIIU_NX_GPU_BOOST=1 (handheld): performance configuration 0x92220007 (CPU 1020,
//                             GPU 460.8, memory 1600) instead of 0x92220008 (memory 1331.2). Refused: 0x92220008.
//                             Alone it does nothing. Docked mode is never touched.
//   NWIIU_NX_GPU_MHZ=<n>      hold the GPU at n MHz (never above 768) through clkrst, only while
//   NWIIU_NX_GPU_WHEN=charger|docked  is true (no default: without it the word does nothing). charger = psm reports the
//                             full-power charger; docked = docked performance mode. Checked every 2 s; released to the
//                             configuration's rate when the condition ends, the app loses focus, or at exit. A refused
//                             rate is not retried. NWIIU_NX_GPU_TEST_MHZ (test word) wins over it.
//
// `nxclk:` line (boot, every 5 s beat, every bench row, every boost transition): the configuration and the rates read
// back from the system, so a log shows what really ran.
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "nx/gpu_test_clock.h"

namespace nwii::nx::clockarms {

inline constexpr uint32_t kCfgGpuBoost = 0x92220008;  // memory 1331.2 MHz
inline constexpr uint32_t kCfgMemBoost = 0x92220007;  // memory 1600 MHz, same CPU / GPU

inline bool word_on(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// The handheld performance configuration to ask for; 0 = leave the system's alone.
inline uint32_t select_config(bool gpu_boost, bool mem_boost) {
    if (!gpu_boost) return 0;
    return mem_boost ? kCfgMemBoost : kCfgGpuBoost;
}

struct ConfigResult {
    uint32_t cfg{0};       // the configuration accepted last (0 = none)
    uint32_t rc{0};        // result of the last set
    uint32_t refused_rc{0}, refused_read{0};  // MEM_BOOST refusal (fell_back)
    bool changed{false};   // some set succeeded: the saved configuration must be restored at exit
    bool fell_back{false};
};

// Backend: uint32_t set_config(uint32_t cfg) -> result code; uint32_t get_config() -> current cfg, 0 = unreadable.
// Only the memory configuration is verified by read-back; 0x92220008 alone behaves as before (result code only).
template <class Backend>
ConfigResult apply_config(Backend& b, uint32_t want) {
    ConfigResult r;
    if (want == 0) return r;
    r.rc = b.set_config(want);
    r.changed = r.rc == 0;
    if (want == kCfgMemBoost) {
        const uint32_t read = r.rc == 0 ? b.get_config() : 0;
        if (r.rc != 0 || (read != 0 && read != want)) {
            r.fell_back = true;
            r.refused_rc = r.rc;
            r.refused_read = read;
            want = kCfgGpuBoost;
            r.rc = b.set_config(want);
            r.changed = r.changed || r.rc == 0;
        }
    }
    if (r.rc == 0) r.cfg = want;
    return r;
}

enum class When { kOff, kCharger, kDocked };
inline When parse_when(const char* v) {
    if (v == nullptr) return When::kOff;
    if (std::strcmp(v, "charger") == 0) return When::kCharger;
    if (std::strcmp(v, "docked") == 0) return When::kDocked;
    return When::kOff;
}

// nxreview1225: the GPU runs only on its table's 76.8 MHz steps, and clkrst reads back the step it chose (460 MHz asked
// -> 460.8 read). The word's whole MHz go to the nearest step (0 = off), and a read within 1 MHz of the wanted rate
// counts as that rate, so a word like 460 / 614 / 691 is held instead of "refused" and re-set every 2 s.
inline constexpr uint32_t kGpuStepHz = 76800000;
inline uint32_t stock_gpu_hz(uint32_t mhz) {
    if (mhz == 0) return 0;
    uint32_t steps = (mhz * 10u + 384u) / 768u;
    if (steps == 0) steps = 1;
    if (steps > 10) steps = 10;  // 768 MHz, the docked clock (no overclock)
    return steps * kGpuStepHz;
}
inline bool same_gpu_hz(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) < 1000000u; }

struct GpuInputs {
    bool charger{false};  // full-power charger attached
    bool docked{false};
    bool focused{true};
    bool boost_hold{false};  // the system's boost mode owns the clocks right now
};

// NWIIU_NX_GPU_MHZ state machine. Backend: uint32_t get_gpu_hz() (0 = unreadable); uint32_t set_gpu_hz(uint32_t) -> rc.
struct GpuHold {
    uint32_t want_hz{0};
    When when{When::kOff};
    bool held{false}, refused{false}, boosted{false};
    uint32_t base_hz{0};  // the configuration's rate, read just before the last set
    uint32_t refused_rc{0};
    uint64_t sets{0}, restores{0}, resets{0};

    bool active() const { return want_hz != 0 && when != When::kOff; }

    template <class Backend>
    void release(Backend& b) {
        if (!held) return;
        held = false;
        const uint32_t now = b.get_gpu_hz();
        // Only undo our own rate: after a dock / undock the system has already set the configuration's.
        if (base_hz != 0 && (same_gpu_hz(now, want_hz) || now == 0)) {
            b.set_gpu_hz(base_hz);
            ++restores;
        }
    }

    template <class Backend>
    void step(Backend& b, const GpuInputs& in) {
        if (!active()) return;
        if (in.boost_hold) {  // FastLoad lowers the GPU on purpose: neither set nor restore until it ends
            boosted = true;
            return;
        }
        const bool allowed = in.focused && (when == When::kCharger ? in.charger : in.docked);
        if (!allowed) {
            release(b);
            return;
        }
        if (refused) return;
        const uint32_t now = b.get_gpu_hz();
        if (now == 0 || same_gpu_hz(now, want_hz)) return;  // unreadable: do not set blind; already there: nothing to do
        if (held && !boosted) ++resets;
        boosted = false;
        base_hz = now;
        const uint32_t rc = b.set_gpu_hz(want_hz);
        const uint32_t read = b.get_gpu_hz();
        if (rc != 0 || (read != 0 && !same_gpu_hz(read, want_hz))) {
            refused = true;
            refused_rc = rc;
            held = false;
            if (read != 0 && read != base_hz) b.set_gpu_hz(base_hz);
            return;
        }
        held = true;
        ++sets;
    }
};

// Exit order: the boost mode first (it overrides rates), then our clkrst holds, the configuration last.
template <class Steps>
void restore_in_order(Steps& s) {
    s.boost_off();
    s.gpu_release();
    s.cpu_restore();
    s.config_restore();
}

struct Reading {
    uint32_t cfg{0};                       // 0 = unreadable
    int docked{-1};                        // -1 = unknown
    uint32_t cpu_hz{0}, gpu_hz{0}, emc_hz{0};  // 0 = not read
    int charger{-1};                       // psm charger type, -1 = not read
    uint64_t resets{0};
};

inline void format_line(char* out, size_t n, const Reading& r, const GpuHold& g) {
    char cfg[16] = "na", cpu[12] = "na", gpu[12] = "na", emc[12] = "na", chg[12] = "na";
    if (r.cfg != 0) std::snprintf(cfg, sizeof cfg, "0x%08x", r.cfg);
    if (r.cpu_hz != 0) std::snprintf(cpu, sizeof cpu, "%u", r.cpu_hz / 1000000u);
    if (r.gpu_hz != 0) std::snprintf(gpu, sizeof gpu, "%u", r.gpu_hz / 1000000u);
    if (r.emc_hz != 0) std::snprintf(emc, sizeof emc, "%u", r.emc_hz / 1000000u);
    if (r.charger >= 0) std::snprintf(chg, sizeof chg, "%d", r.charger);
    int k = std::snprintf(out, n, "nxclk: cfg=%s mode=%s cpu=%s gpu=%s emc=%s resets=%llu chg=%s", cfg,
                          r.docked < 0 ? "na" : r.docked ? "docked" : "handheld", cpu, gpu, emc,
                          static_cast<unsigned long long>(r.resets), chg);
    if (k < 0 || static_cast<size_t>(k) >= n || !g.active()) return;
    char state[24];
    if (g.refused) std::snprintf(state, sizeof state, "refused:0x%x", g.refused_rc);
    else std::snprintf(state, sizeof state, "%s", g.held ? "held" : "idle");
    std::snprintf(out + k, n - static_cast<size_t>(k), " gpuword=%u/%s/%s sets=%llu restores=%llu", g.want_hz / 1000000u,
                  g.when == When::kCharger ? "charger" : "docked", state, static_cast<unsigned long long>(g.sets),
                  static_cast<unsigned long long>(g.restores));
}

}  // namespace nwii::nx::clockarms
