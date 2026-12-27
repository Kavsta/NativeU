// nxclocks: MEM_BOOST configuration table / fallback, GPU_MHZ WHEN gating / restore / refusal, exit order.
#include "nx/clock_arms.h"

#include <cstdio>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_failures; } } while (0)

using namespace nwii::nx::clockarms;

namespace {
constexpr uint32_t kHh = 460800000, k768 = 768000000;

struct FakeApm {
    uint32_t cur = 0x00020003, rc7 = 0, rc8 = 0;
    bool honour7 = true;
    std::vector<uint32_t> calls;
    uint32_t set_config(uint32_t c) {
        calls.push_back(c);
        const uint32_t rc = c == kCfgMemBoost ? rc7 : rc8;
        if (rc == 0 && (c != kCfgMemBoost || honour7)) cur = c;
        return rc;
    }
    uint32_t get_config() { return cur; }
};

struct FakeGpu {
    uint32_t hz = kHh, set_rc = 0;
    bool honour = true;
    std::vector<uint32_t> sets;
    uint32_t get_gpu_hz() { return hz; }
    uint32_t set_gpu_hz(uint32_t v) {
        sets.push_back(v);
        if (set_rc == 0 && honour) hz = v;
        return set_rc;
    }
};

GpuInputs in(bool charger, bool docked = false) {
    GpuInputs i;
    i.charger = charger;
    i.docked = docked;
    return i;
}
GpuHold hold(When w) {
    GpuHold g;
    g.want_hz = k768;
    g.when = w;
    return g;
}
}  // namespace

int main() {
    // selection table
    CHECK(select_config(false, false) == 0);
    CHECK(select_config(false, true) == 0);  // MEM_BOOST alone does nothing
    CHECK(select_config(true, false) == 0x92220008);
    CHECK(select_config(true, true) == 0x92220007);
    CHECK(word_on("1") && !word_on("0") && !word_on("") && !word_on(nullptr) && !word_on("10"));
    {
        FakeApm a;
        const ConfigResult r = apply_config(a, 0);
        CHECK(a.calls.empty() && !r.changed && r.cfg == 0);
    }
    {   // word off: exactly the old single call
        FakeApm a;
        const ConfigResult r = apply_config(a, kCfgGpuBoost);
        CHECK(a.calls.size() == 1 && r.cfg == 0x92220008 && r.changed && !r.fell_back);
    }
    {
        FakeApm a;
        const ConfigResult r = apply_config(a, kCfgMemBoost);
        CHECK(a.calls.size() == 1 && r.cfg == 0x92220007 && r.changed && !r.fell_back);
    }
    {   // refused by result code
        FakeApm a;
        a.rc7 = 0x1234;
        const ConfigResult r = apply_config(a, kCfgMemBoost);
        CHECK(r.fell_back && r.refused_rc == 0x1234 && r.cfg == kCfgGpuBoost && r.changed);
        CHECK(a.calls.size() == 2 && a.cur == kCfgGpuBoost);
    }
    {   // accepted but not applied (read-back differs)
        FakeApm a;
        a.honour7 = false;
        const ConfigResult r = apply_config(a, kCfgMemBoost);
        CHECK(r.fell_back && r.refused_read == 0x00020003 && r.cfg == kCfgGpuBoost);
    }
    {   // both refused: nothing to restore
        FakeApm a;
        a.rc7 = a.rc8 = 1;
        const ConfigResult r = apply_config(a, kCfgMemBoost);
        CHECK(!r.changed && r.cfg == 0 && a.calls.size() == 2);
    }

    CHECK(parse_when(nullptr) == When::kOff);
    CHECK(parse_when("") == When::kOff);
    CHECK(parse_when("always") == When::kOff);
    CHECK(parse_when("charger") == When::kCharger);
    CHECK(parse_when("docked") == When::kDocked);
    CHECK(nwii::nx::gputest::parse_mhz("921") == 768);  // never above 768

    {   // off (no WHEN / no MHZ): never touches the GPU
        FakeGpu b;
        GpuHold g = hold(When::kOff);
        g.step(b, in(true, true));
        GpuHold g2;
        g2.when = When::kCharger;
        g2.step(b, in(true, true));
        CHECK(b.sets.empty());
    }
    {   // charger: nothing on battery; plug -> set; unplug -> configuration rate; replug -> set
        FakeGpu b;
        GpuHold g = hold(When::kCharger);
        g.step(b, in(false));
        g.step(b, in(false, true));  // docked alone is not "charger"
        CHECK(b.sets.empty());
        g.step(b, in(true));
        CHECK(b.hz == k768 && g.held && g.sets == 1);
        g.step(b, in(true));
        CHECK(b.sets.size() == 1 && g.resets == 0);
        g.step(b, in(false));
        CHECK(b.hz == kHh && !g.held && g.restores == 1);
        g.step(b, in(false));
        CHECK(b.sets.size() == 2);
        g.step(b, in(true));
        CHECK(b.hz == k768 && g.resets == 0);
        b.hz = 384000000;  // the system reset the rate under us
        g.step(b, in(true));
        CHECK(b.hz == k768 && g.resets == 1 && g.base_hz == 384000000);
        g.release(b);  // exit
        CHECK(b.hz == 384000000 && !g.held);
        g.release(b);
        CHECK(g.restores == 2);
    }
    {   // docked only
        FakeGpu b;
        GpuHold g = hold(When::kDocked);
        g.step(b, in(true, false));
        CHECK(b.sets.empty());
        g.step(b, in(true, true));
        CHECK(b.hz == k768);
    }
    {   // already 768 (the system's docked rate): not ours, never "restored"
        FakeGpu b;
        b.hz = k768;
        GpuHold g = hold(When::kDocked);
        g.step(b, in(true, true));
        g.release(b);
        CHECK(b.sets.empty());
    }
    {   // the system already dropped the rate when the condition ended: leave it
        FakeGpu b;
        GpuHold g = hold(When::kCharger);
        g.step(b, in(true));
        b.hz = 307200000;
        g.step(b, in(false));
        CHECK(b.hz == 307200000 && b.sets.size() == 1 && !g.held);
    }
    {   // focus loss releases
        FakeGpu b;
        GpuHold g = hold(When::kCharger);
        g.step(b, in(true));
        GpuInputs i = in(true);
        i.focused = false;
        g.step(b, i);
        CHECK(b.hz == kHh && !g.held);
    }
    {   // boost mode: untouched while it holds, set again after, not counted as a reset
        FakeGpu b;
        GpuHold g = hold(When::kCharger);
        g.step(b, in(true));
        b.hz = 76800000;
        GpuInputs i = in(true);
        i.boost_hold = true;
        g.step(b, i);
        CHECK(b.hz == 76800000 && b.sets.size() == 1);
        b.hz = kHh;
        g.step(b, in(true));
        CHECK(b.hz == k768 && g.resets == 0 && g.base_hz == kHh);
    }
    {   // refused by result code: one attempt, no retry storm, not even after a replug
        FakeGpu b;
        b.set_rc = 0x99;
        GpuHold g = hold(When::kCharger);
        for (int i = 0; i < 10; ++i) g.step(b, in(true));
        g.step(b, in(false));
        g.step(b, in(true));
        CHECK(g.refused && g.refused_rc == 0x99 && b.sets.size() == 1 && !g.held && b.hz == kHh);
    }
    {   // accepted but clamped: refused, the configuration rate is put back
        struct Clamp : FakeGpu {
            uint32_t set_gpu_hz(uint32_t v) {
                sets.push_back(v);
                hz = v > 614000000 ? 614000000 : v;
                return 0;
            }
        } b;
        GpuHold g = hold(When::kCharger);
        g.step(b, in(true));
        CHECK(g.refused && b.hz == kHh && !g.held);
    }
    {   // nxreview1225: whole-MHz words land on the stock 76.8 MHz steps (460 -> 460.8, 400 -> 384, 76 -> 76.8)
        CHECK(stock_gpu_hz(460) == 460800000);
        CHECK(stock_gpu_hz(691) == 691200000);
        CHECK(stock_gpu_hz(400) == 384000000);
        CHECK(stock_gpu_hz(768) == k768);
        CHECK(stock_gpu_hz(76) == 76800000);
        CHECK(stock_gpu_hz(0) == 0);
    }
    {   // nxreview1225: the system rounds to its own table (460 MHz asked, 460.8 read back): held, not refused,
        // not set again every 2 s, and released to the configuration rate
        struct Stock : FakeGpu {
            uint32_t set_gpu_hz(uint32_t v) {
                sets.push_back(v);
                hz = (v + 38400000u) / 76800000u * 76800000u;
                return 0;
            }
        } b;
        b.hz = 384000000;
        GpuHold g = hold(When::kCharger);
        g.want_hz = 460000000;  // a word value that is not a table entry
        g.step(b, in(true));
        CHECK(!g.refused && g.held && b.hz == kHh);
        g.step(b, in(true));
        g.step(b, in(true));
        CHECK(b.sets.size() == 1 && g.sets == 1 && g.resets == 0);
        g.step(b, in(false));
        CHECK(!g.held && g.restores == 1 && b.hz == 384000000);
    }
    {   // exit order, with and without anything held
        struct Steps {
            std::string order;
            void boost_off() { order += "boost,"; }
            void gpu_release() { order += "gpu,"; }
            void cpu_restore() { order += "cpu,"; }
            void config_restore() { order += "cfg"; }
        } s;
        restore_in_order(s);
        CHECK(s.order == "boost,gpu,cpu,cfg");
    }
    {   // the log line
        Reading r;
        r.cfg = kCfgMemBoost;
        r.docked = 0;
        r.cpu_hz = 1581000000;
        r.gpu_hz = kHh;
        r.emc_hz = 1600000000;
        r.charger = 1;
        r.resets = 2;
        char out[200];
        format_line(out, sizeof out, r, GpuHold{});
        CHECK(std::string(out) == "nxclk: cfg=0x92220007 mode=handheld cpu=1581 gpu=460 emc=1600 resets=2 chg=1");
        format_line(out, sizeof out, Reading{}, hold(When::kCharger));
        CHECK(std::string(out) ==
              "nxclk: cfg=na mode=na cpu=na gpu=na emc=na resets=0 chg=na gpuword=768/charger/idle sets=0 restores=0");
    }
    if (g_failures == 0) std::printf("nx_clock_arms_test: ok\n");
    return g_failures == 0 ? 0 : 1;
}
