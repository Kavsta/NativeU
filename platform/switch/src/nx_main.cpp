#include "title_paths.h"
// nxm1: Switch (libnx) entry point of a NativeU title. Mirrors the generated runner (project_generator.cpp
// runner_source) with the SDL window replaced by the deko3d presenter. Paths on the SD card:
//   sdmc:/switch/nxport-<slug>/content/  the USER's own dump (code/ content/ meta/, update merged), never bundled
//                                        (or content.wua; see nx/title_paths.h; slug = CMake NWIIU_NX_TITLE)
//   sdmc:/switch/nxport-<slug>/env.txt   optional NWIIU_* settings, K=V per line
//   sdmc:/switch/nxport-<slug>/save/     saves
//   sdmc:/nxport/                        log (<slug>_log.txt), stdout, self-captured frames
#include "runtime/thread_cpu.h"
#include "runtime/wait_sites.h"  // yoshiwaits
#include "runtime/fast_clock.h"  // nxcapdiet
#include "nwiiu/analyzer/rpx.h"
#include "nwiiu/analyzer/target.h"
#include "nwiiu/recomp/runner_cli.h"
#include "runtime/slice_inline.h"
#include "runtime/yield_park.h"
#include "runtime/pad_read_stats.h"
#include "runtime/latte_shader.h"
#include "runtime/gmem_census.h"
#include "runtime/fault_census.h"
#include "runtime/nx_count.h"
#include "runtime/fault_table.h"
#include "runtime/machine.h"
#include "runtime/pad_script.h"
#include "runtime/wiiu_renderer.h"
#include "runtime/mem_budget.h"
#include "runtime/memory_commit.h"
#include "nx/guest_window.h"
#include <mutex>
#include <thread>

#include <array>
#include "nx/features_line.h"
#include "nx/feat_clock.h"  // featlog
// nxpsq0: registry.cpp of an export generated with codegen options defines it (features line).
extern "C" [[gnu::weak]] const char nwiiu_codegen_words[];
// nxpc2: defined by the export's registry.cpp when a codegen option is on (weak: older exports).
extern "C" const char* nwiiu_export_codegen() __attribute__((weak));
#include "nx/bench.h"
#include "nx/selfbench_nx.h"
#include "nx/gpu_busy.h"
#include "runtime/exec_counters.h"
#include "nx/nx_platform.h"
#include "nx/clock_arms.h"
#include "nx/cpu_test_clock.h"
#include "nx/gpu_test_clock.h"
#include "nx/entry_logs.h"
#include "nx/boot_log.h"
#include "runtime/fallback_log.h"
#include "runtime/frame_cost.h"
#include "runtime/audio_cost.h"
#include "runtime/audio_pace.h"
#include "runtime/thread_role.h"
#include "runtime/write_gen.h"  // nxswhd49 NWIIU_NX_FAST_TLS2
#include "runtime/exec_counters.h"
#include "runtime/memory.h"
#include <malloc.h>
#include "nx/nx_present.h"
#include "nx/soft_canvas.h"
#include "nx/sdl_nx.h"
#include "nx/gpu_pass.h"
#include "runtime/dynres.h"
#include "nx/clock_plan.h"
#include "nx/title_paths.h"
#include "runtime/wua_vfs.h"
#include "nx/overlay_text.h"

#include <switch.h>
#include <arpa/inet.h>
#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

void register_recompiled_blocks(nwii::runtime::Executor& executor);

// profile_target() / profile_hooks(), cut from the generated main.cpp at configure time.
#include "nx_profile.inc"
#include "runtime/ax_trial.h"
namespace {
struct DecodeTotal {
    std::atomic<unsigned long long> calls{}, done{}, bad{}, instructions{}, ticks{};
} decode_totals[2];
}
extern "C" void nx_decode_probe(unsigned exit_id, unsigned link, unsigned sp, unsigned long long ins) {
    // Only instrumented exports call this hook. The entry LR values identify
    // the two EU v0 decoder paths. Pairs measure inclusive elapsed time.
    static const bool on = std::getenv("NWIIU_NX_AUDIO_TRIAL") != nullptr;
    if (!on) return;
    const unsigned which = exit_id ? exit_id : link==0x02705CE0 ? 1 : link==0x02434F94 ? 2 : 0;
    if (!which || which > 2) return;
    struct Mark { unsigned sp; unsigned long long ins, tick; bool open; };
    static thread_local Mark stamps[2]{};
    auto& m=stamps[which-1];
    auto& t=decode_totals[which-1];
    if (!exit_id) {
        if(m.open) ++t.bad;
        m={sp,ins,armGetSystemTick(),true};
        ++t.calls;
    } else {
        if (m.open && m.sp==sp && ins>=m.ins) {
            t.ticks+=armGetSystemTick()-m.tick;
            t.instructions+=ins-m.ins;
            ++t.done;
        } else ++t.bad;
        m.open=false;
    }
}

extern "C" char* fake_heap_start;  // libnx: the heap hbloader / the loader gave us (fixed for the process)
extern "C" char* fake_heap_end;

namespace nwii::nx {
void count_wraps_enable();  // nx_count_wrap.cpp
bool fast_tls_word();         // nx_malloc_wrap.cpp: nxmainrt NWIIU_NX_FAST_TLS=1
void fast_tls_role_enable();  // nx_malloc_wrap.cpp
}

namespace {
// yoshiwaits: nxwait pcs relative to the module's text mapping (= .elf address for nxsym / addr2line).
uintptr_t wait_site_base() {
    static const uintptr_t base = [] {
        MemoryInfo mi{};
        u32 pi = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, reinterpret_cast<u64>(&wait_site_base)))) return uintptr_t(mi.addr);
        return uintptr_t{0};
    }();
    return base;
}
}  // namespace

namespace {
// nxmembudget (NWIIU_MEMBUDGET=census|1, runtime/mem_budget.h): headroom = libnx heap capacity - malloc arena
// + free bytes inside the arena. The svcGetInfo "free" on the boot lines is NOT memory we can use: hbloader /
// the NRO loader already moved every free byte into our heap, so it stays constant (3 MiB HW, 534 MiB Ryujinx).
// A small thread samples every 250 ms and steps the governor (it never logs: log() from a side thread faulted
// in _write_r, nxfix2); the guest loop's beat logs its numbers.
struct MemGov {
    std::atomic<bool> stop{false};
    std::thread th;
    std::atomic<uint64_t> cap{0}, arena{0}, inuse{0}, fordblks{0}, headroom{0}, min_headroom{~uint64_t{0}};
    std::atomic<uint64_t> min_at_swap{0}, steps{0}, trim_steps{0}, last_freed{0};
    static uint64_t heap_cap() {
        return fake_heap_end > fake_heap_start ? static_cast<uint64_t>(fake_heap_end - fake_heap_start) : 0;
    }
    uint64_t sample() {
        const struct mallinfo mi = mallinfo();
        const uint64_t c = heap_cap(), a = static_cast<unsigned>(mi.arena), f = static_cast<unsigned>(mi.fordblks);
        cap.store(c, std::memory_order_relaxed);
        arena.store(a, std::memory_order_relaxed);
        inuse.store(static_cast<unsigned>(mi.uordblks), std::memory_order_relaxed);
        fordblks.store(f, std::memory_order_relaxed);
        const uint64_t h = (c > a ? c - a : 0) + f;
        headroom.store(h, std::memory_order_relaxed);
        return h;
    }
    template <class SwapFn>
    void start(SwapFn swaps_now) {
        th = std::thread([this, swaps_now] {
            auto& g = nwii::runtime::membudget::global();
            const uint64_t t0 = armGetSystemTick();
            while (!stop.load(std::memory_order_relaxed)) {
                const uint64_t h = sample();
                if (h < min_headroom.load(std::memory_order_relaxed)) {
                    min_headroom.store(h, std::memory_order_relaxed);
                    min_at_swap.store(swaps_now(), std::memory_order_relaxed);
                }
                const uint64_t ms = armTicksToNs(armGetSystemTick() - t0) / 1'000'000ull + 1;
                const auto st = g.step(h, ms);
                steps.fetch_add(1, std::memory_order_relaxed);
                if (st.trimmed) {
                    trim_steps.fetch_add(1, std::memory_order_relaxed);
                    last_freed.store(st.freed, std::memory_order_relaxed);
                }
                svcSleepThread(250'000'000ll);
            }
        });
    }
    ~MemGov() {
        stop.store(true);
        if (th.joinable()) th.join();
    }
};

// nxslow: CPU clock words (nx/clock_plan.h). Session-wide rate via clkrst (pcv before 8.0.0), restored at exit;
// boot-time boost mode via appletSetCpuBoostMode. Main thread + guest-loop thread only, no locking needed beyond
// the one-writer pattern (the loop thread owns it once the title runs).
struct CpuClock {
    uint32_t want = 0, orig = 0;
    bool open = false, pcv = false;
    ClkrstSession session{};
    bool get(uint32_t& hz) {
        return R_SUCCEEDED(pcv ? pcvGetClockRate(PcvModule_CpuBus, &hz) : clkrstGetClockRate(&session, &hz));
    }
    Result set(uint32_t hz) { return pcv ? pcvSetClockRate(PcvModule_CpuBus, hz) : clkrstSetClockRate(&session, hz); }
    void start(uint32_t hz) {
        want = hz;
        pcv = !hosversionAtLeast(8, 0, 0);
        Result rc = pcv ? pcvInitialize() : clkrstInitialize();
        if (R_SUCCEEDED(rc) && !pcv) rc = clkrstOpenSession(&session, PcvModuleId_CpuBus, 3);
        if (R_FAILED(rc)) {
            nwii::nx::boot_markf("cpu: clock service unavailable rc=0x%x (NWIIU_NX_CPU_MHZ ignored)", rc);
            if (!pcv) clkrstExit(); else pcvExit();
            want = 0;
            return;
        }
        open = true;
        get(orig);
        const Result srate = set(want);
        uint32_t now = 0;
        get(now);
        nwii::nx::boot_markf("cpu: clock %u -> %u MHz (asked %u, rc=0x%x, %s)", orig / 1000000u, now / 1000000u,
                       want / 1000000u, srate, pcv ? "pcv" : "clkrst");
    }
    void reapply() {  // the system resets the rate on dock/undock and when boost mode ends
        if (!open) return;
        uint32_t now = 0;
        if (get(now) && now != want) {
            set(want);
            static int logs = 0;
            if (logs++ < 4) nwii::nx::boot_markf("cpu: clock was %u MHz, set %u again", now / 1000000u, want / 1000000u);
        }
    }
    void stop() {
        if (!open) return;
        if (orig != 0) set(orig);
        if (pcv) pcvExit(); else { clkrstCloseSession(&session); clkrstExit(); }
        open = false;
    }
};
CpuClock g_cpu_clock;
std::atomic<bool> g_boost_hold{false};  // boost mode is on: clkrst waits

// nxcpuclk NWIIU_NX_CPU_TEST_MHZ (test only, nx/cpu_test_clock.h): CPU held at n MHz, re-asserted every 2 s by its
// own thread. The thread never logs (nxfix2); the main thread logs the numbers at start, each census beat and exit.
struct CpuTest {
    uint32_t mhz = 0, orig = 0;
    bool pcv = false, on = false, thread_on = false;
    ClkrstSession session{};
    Thread thread{};
    std::atomic<bool> stop_flag{false};
    // read = the clock found before a re-assert (what the last 2 s ran at); low = the lowest of those reads
    std::atomic<uint32_t> read{0}, low{0}, resets{0}, set_rc{0};
    bool get(uint32_t& hz) {
        return R_SUCCEEDED(pcv ? pcvGetClockRate(PcvModule_CpuBus, &hz) : clkrstGetClockRate(&session, &hz));
    }
    Result set(uint32_t hz) { return pcv ? pcvSetClockRate(PcvModule_CpuBus, hz) : clkrstSetClockRate(&session, hz); }
    static void main(void* self) {
        auto& c = *static_cast<CpuTest*>(self);
        while (!c.stop_flag.load()) {
            for (int i = 0; i < 20 && !c.stop_flag.load(); ++i) svcSleepThread(100'000'000ll);
            if (c.stop_flag.load()) break;
            uint32_t now = 0;
            if (!c.get(now)) continue;
            c.read = now;
            if (c.low.load() == 0 || now < c.low.load()) c.low = now;
            const uint32_t want = nwii::nx::cputest::to_hz(c.mhz);
            if (nwii::nx::cputest::needs_set(now, want, g_boost_hold.load())) {
                c.set_rc = c.set(want);
                ++c.resets;
            }
        }
    }
    void start(uint32_t want_mhz) {
        mhz = want_mhz;
        pcv = !hosversionAtLeast(8, 0, 0);
        Result rc = pcv ? pcvInitialize() : clkrstInitialize();
        if (R_SUCCEEDED(rc) && !pcv) {
            rc = clkrstOpenSession(&session, PcvModuleId_CpuBus, 3);
            if (R_FAILED(rc)) clkrstExit();
        }
        if (R_FAILED(rc)) {
            nwii::nx::boot_markf("nxcputest: CPU TEST %u MHz NOT applied: clock service rc=0x%x", mhz, rc);
            return;
        }
        on = true;
        get(orig);
        set_rc = set(nwii::nx::cputest::to_hz(mhz));
        uint32_t now = 0;
        get(now);
        read = now;
        stop_flag = false;
        if (R_SUCCEEDED(threadCreate(&thread, CpuTest::main, this, nullptr, 16 * 1024, 0x2C, -2)))
            thread_on = R_SUCCEEDED(threadStart(&thread));
        nwii::nx::boot_markf("nxcputest: CPU TEST %u MHz (test only) stock=%u read=%u MHz set rc=0x%x %s reassert=%s", mhz,
                             orig / 1000000u, now / 1000000u, set_rc.load(), pcv ? "pcv" : "clkrst",
                             thread_on ? "2s" : "FAILED");
    }
    void report() {
        if (!on) return;
        uint32_t now = 0;
        get(now);
        nwii::nx::log("nxcputest: cpu=%u MHz want=%u before_reassert=%u low=%u resets=%u rc=0x%x", now / 1000000u, mhz,
                      read.load() / 1000000u, low.load() / 1000000u, resets.load(), set_rc.load());
    }
    void stop() {  // idempotent (ordered shutdown + atexit)
        if (!on) return;
        stop_flag = true;
        if (thread_on) { threadWaitForExit(&thread); threadClose(&thread); thread_on = false; }
        report();
        const Result rc = orig != 0 ? set(orig) : 0;
        nwii::nx::boot_markf("nxcputest: stock %u MHz restored rc=0x%x", orig / 1000000u, rc);
        if (pcv) pcvExit(); else { clkrstCloseSession(&session); clkrstExit(); }
        on = false;
    }
};
CpuTest g_cpu_test;
nwii::nx::clockplan::BoostLoad g_boost;
nwii::nx::clockplan::LoadBoost g_lboost;  // nxboost: NWIIU_NX_LOAD_BOOST
AppletHookCookie g_boost_cookie;
bool g_boost_hooked = false;
std::atomic<bool> g_boost_suspend{false};

namespace carm = nwii::nx::clockarms;
// nxclocks: NWIIU_NX_GPU_MHZ (nx/clock_arms.h). The 2 s thread never logs; the nxclk line reads g_gpu_hold.
carm::GpuHold g_gpu_hold;
std::mutex g_gpu_hold_mx;
std::atomic<bool> g_gpu_hold_stop{false};
Thread g_gpu_hold_thread{};
bool g_gpu_hold_on = false;
// The `nxclk:` line: what the system reports, not what was asked. clkrst / psm are read only where the services are
// real (hbmenu, or NWIIU_NX_BENCH_SENSORS=1), as in nx_selfbench.cpp: an emulator may abort on them.
// featlog (runtime/feat_registry.h): registry lines go to the log. The beat prints counters that moved; the first
// table after runtime init comes at 60 s (the boot table has PENDING words), then a summary every 60 s (HW runs often
// end without NXDONE), and the exit table before NXDONE.
void feat_emit(const char* l) { nwii::nx::log("%s", l); }
void feat_beat() {
    static unsigned beats = 0;
    nwii::runtime::feat::report_uses(feat_emit);
    if (++beats % 12 == 0) nwii::runtime::feat::report(feat_emit, "beat", beats == 12);
}

void nxclk_log() {
    carm::Reading r;
    if (R_SUCCEEDED(apmInitialize())) {
        ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
        u32 cfg = 0;
        if (R_SUCCEEDED(apmGetPerformanceMode(&mode)) && mode != ApmPerformanceMode_Invalid) {
            r.docked = mode == ApmPerformanceMode_Boost ? 1 : 0;
            if (R_SUCCEEDED(apmGetPerformanceConfiguration(mode, &cfg))) r.cfg = cfg;
        }
        apmExit();
    }
    const char* sensors = std::getenv("NWIIU_NX_BENCH_SENSORS");
    if (sensors != nullptr ? std::strcmp(sensors, "1") == 0 : envHasNextLoad()) {
        if (!hosversionAtLeast(8, 0, 0)) {
            if (R_SUCCEEDED(pcvInitialize())) {
                pcvGetClockRate(PcvModule_CpuBus, &r.cpu_hz);
                pcvGetClockRate(PcvModule_GPU, &r.gpu_hz);
                pcvGetClockRate(PcvModule_EMC, &r.emc_hz);
                pcvExit();
            }
        } else if (R_SUCCEEDED(clkrstInitialize())) {
            const auto rate = [](PcvModuleId id) {
                ClkrstSession sess{};
                u32 hz = 0;
                if (R_FAILED(clkrstOpenSession(&sess, id, 3))) return u32{0};
                if (R_FAILED(clkrstGetClockRate(&sess, &hz))) hz = 0;
                clkrstCloseSession(&sess);
                return hz;
            };
            r.cpu_hz = rate(PcvModuleId_CpuBus);
            r.gpu_hz = rate(PcvModuleId_GPU);
            r.emc_hz = rate(PcvModuleId_EMC);
            clkrstExit();
        }
        if (R_SUCCEEDED(psmInitialize())) {
            PsmChargerType type{};
            if (R_SUCCEEDED(psmGetChargerType(&type))) r.charger = static_cast<int>(type);
            psmExit();
        }
    }
    carm::GpuHold hold;
    {
        std::lock_guard<std::mutex> lk(g_gpu_hold_mx);
        hold = g_gpu_hold;
    }
    r.resets = g_cpu_test.resets.load() + hold.resets;
    {   // featlog: clock words reached? (target vs read-back, refusals) -> nxfeat lines
        nwii::runtime::feat::QuietScope quiet;
        auto t = nwii::nx::featclk::targets_from([](const char* k) { return static_cast<const char*>(std::getenv(k)); });
        t.gpu_sets = hold.sets;
        nwii::nx::featclk::note(nwii::runtime::feat::global(), r, t);
    }
    char line[220];
    carm::format_line(line, sizeof line, r, hold);
    nwii::nx::log("%s", line);
}

uint64_t boost_now_ms() { return armTicksToNs(armGetSystemTick()) / 1'000'000ull; }
// best5: the load boost runs on its own 50 ms timer thread. The main loop sits inside machine.run() through a
// no-present guest stall (hw21: A->title 25 s, select->hub 18 s unboosted), so it cannot switch the boost there.
std::mutex g_boost_mx;                     // g_lboost + appletSetCpuBoostMode between the timer and the applet hook
std::atomic<uint64_t> g_boost_draws{0};    // GPU draws seen by the main loop (boot rule); the timer never locks the GPU
std::atomic<bool> g_boost_timer_stop{false};
Thread g_boost_timer;
bool g_boost_timer_on = false;
void load_boost_step(uint64_t draws_total);
void boost_timer_main(void*) {
    while (!g_boost_timer_stop.load()) {
        {
            std::lock_guard<std::mutex> lk(g_boost_mx);
            load_boost_step(g_boost_draws.load(std::memory_order_relaxed));
        }
        svcSleepThread(50'000'000ll);
    }
}

void load_boost_step(uint64_t draws_total) {
    if (!g_lboost.enabled && g_lboost.on == false) return;
    using namespace nwii::nx::clockplan;
    if (g_boost_suspend.load() != g_lboost.suspended) {
        if (g_boost_suspend.load()) g_lboost.suspend(); else g_lboost.resume();
    }
    const uint64_t now = boost_now_ms();
    // best5d: guest swaps only (an SDL present may be the runtime's own load card / boot card)
    g_lboost.note_presents(now, nwii::runtime::loadblock::guest_swap_count().load(std::memory_order_relaxed));
    const bool load_open = nwii::runtime::loadblock::episode_open_flag().load(std::memory_order_relaxed);
    const int d = g_lboost.step(now, load_open, draws_total);
    if (d == 0) return;
    const Result rc = appletSetCpuBoostMode(d > 0 ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
    g_lboost.applied(d, R_SUCCEEDED(rc), now);
    g_boost_hold = g_lboost.on;
    nwii::runtime::loadblock::cpu_boost_flag().store(g_lboost.on, std::memory_order_relaxed);
    nwii::nx::boot_markf("LOAD-BOOST %s%s swap=%llu guest=%llu t=%llums rc=0x%x draws=%llu transitions=%llu caps=%llu thr=%llums%s",
                         d > 0 ? "on" : "off", d > 0 ? (load_open ? " (load)" : g_lboost.gap_stall(now) ? " (gap)" : " (boot)") : "",
                         static_cast<unsigned long long>(nx_sdl_presents()),
                         static_cast<unsigned long long>(nwii::runtime::loadblock::guest_swap_count().load()),
                         static_cast<unsigned long long>(now), rc, static_cast<unsigned long long>(draws_total),
                         static_cast<unsigned long long>(g_lboost.transitions), static_cast<unsigned long long>(g_lboost.caps),
                         static_cast<unsigned long long>(g_lboost.stall_threshold()),
                         g_lboost.enabled ? "" : " (giving up: call keeps failing)");
    nxclk_log();  // nxclocks: a boost episode must leave the memory rate alone: read it back
}
void load_boost_applet_hook(AppletHookType type, void*) {
    std::lock_guard<std::mutex> lk(g_boost_mx);
    // Focus lost (HOME), exit asked, or operation-mode change: Normal at once; the loop resumes on focus.
    if (type == AppletHookType_OnFocusState) {
        const bool focused = appletGetFocusState() == AppletFocusState_InFocus;
        g_boost_suspend.store(!focused);
        if (!focused && g_lboost.on) { appletSetCpuBoostMode(ApmCpuBoostMode_Normal); g_lboost.on = false; g_boost_hold = false;
                                       nwii::runtime::loadblock::cpu_boost_flag().store(false, std::memory_order_relaxed); }
    } else if (type == AppletHookType_OnExitRequest) {
        g_boost_suspend.store(true);
        if (g_lboost.on) { appletSetCpuBoostMode(ApmCpuBoostMode_Normal); g_lboost.on = false; g_boost_hold = false; }
    }
}
// Ordered shutdown + atexit: always Normal, no more boosts.
void load_boost_stop() {
    g_boost_timer_stop.store(true);
    if (g_boost_timer_on) { threadWaitForExit(&g_boost_timer); threadClose(&g_boost_timer); g_boost_timer_on = false; }
    std::lock_guard<std::mutex> lk(g_boost_mx);
    g_boost_suspend.store(true);
    g_lboost.suspend();
    if (g_lboost.on) {
        const Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
        g_lboost.on = false;
        g_boost_hold = false;
        nwii::nx::boot_markf("LOAD-BOOST off (shutdown) rc=0x%x transitions=%llu caps=%llu", rc,
                             static_cast<unsigned long long>(g_lboost.transitions), static_cast<unsigned long long>(g_lboost.caps));
    }
    if (g_boost_hooked) { appletUnhook(&g_boost_cookie); g_boost_hooked = false; }
}

void clocks_step(uint64_t draws_total) {
    g_boost_draws.store(draws_total, std::memory_order_relaxed);
    if (g_boost_timer_on) { if (!g_boost_hold) g_cpu_clock.reapply(); return; }  // the timer owns the boost
    if (g_lboost.enabled || g_lboost.on) { load_boost_step(draws_total); if (!g_boost_hold) g_cpu_clock.reapply(); return; }
    const int b = g_boost.step(draws_total);
    if (b > 0) {
        const Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad);
        g_boost_hold = R_SUCCEEDED(rc);
        nwii::nx::boot_markf("cpu: boost mode on for the start (CPU 1785 MHz, GPU minimum) rc=0x%x", rc);
    } else if (b < 0) {
        const Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
        g_boost_hold = false;
        nwii::nx::boot_markf("cpu: boost mode off at draws=%llu rc=0x%x", static_cast<unsigned long long>(draws_total), rc);
    }
    if (!g_boost_hold) g_cpu_clock.reapply();
}
void clocks_stop();  // nxclocks: defined after the GPU words
}  // namespace

namespace {
using namespace nwii;
using Clock = std::chrono::steady_clock;

// POSIX-style absolute paths: libnx resolves "/..." on the default device (sdmc), and std::filesystem
// treats them as absolute (a "sdmc:/" prefix would read as a relative first component).
const std::string kRoot = nx::title::root();  // pmnx: /switch/nxport-<slug>

// Receives GX2 events on the guest thread; presents every swap of the TV scan buffer.
class NxRenderer {
public:
    explicit NxRenderer(runtime::CafeRuntime& cafe) : gx2_(cafe.gx2()) {
        gx2_.attach_event_callback(this, &NxRenderer::on_event_thunk);
        t0_ = Clock::now();
    }
    uint64_t swaps() const { return swaps_.load(std::memory_order_relaxed); }

private:
    static void on_event_thunk(void* self, runtime::Gx2Event event, const runtime::Gx2State& state) {
        static_cast<NxRenderer*>(self)->on_event(event, state);
    }

    void on_event(runtime::Gx2Event event, const runtime::Gx2State& state) {
        if (event != runtime::Gx2Event::swap_scan_buffers) return;
        const uint64_t swap = swaps_.fetch_add(1, std::memory_order_relaxed) + 1;
        const auto& scan = state.tv_scan_buffer;
        bool have = false;
        if (scan.valid && scan.width != 0 && scan.height != 0) {
            pixels_.resize(size_t{scan.width} * scan.height * 4);
            have = gx2_.copy_scan_buffer(1, pixels_);
        }
        presenter_.present_rgba(have ? pixels_.data() : nullptr, have ? scan.width : 0, have ? scan.height : 0);
        if (swap == 1) {
            nx::log("nxm1: FIRST GX2 SWAP: tv scan valid=%d %ux%u fmt=0x%x addr=0x%08x copied=%d; deko3d presented slot",
                    scan.valid, scan.width, scan.height, scan.format, scan.address, have);
        }
        if (have && (swap == 1 || swap == 60 || swap == 300 || swap % 1200 == 0)) {
            char path[96];
            std::snprintf(path, sizeof path, NX_GAME_LOG "/scan_%05llu.ppm", static_cast<unsigned long long>(swap));
            const bool ok = nx::write_ppm(path, pixels_.data(), scan.width, scan.height, 2);
            std::vector<uint8_t> back;
            const bool rb = presenter_.read_back(back);
            uint64_t sum = 0;
            for (size_t i = 0; i < pixels_.size(); i += 4) sum += pixels_[i] + pixels_[i + 1] + pixels_[i + 2];
            nx::log("nxm1: capture swap=%llu scan_ppm=%s mean=%.1f presented_readback=%s centre=%u,%u,%u",
                    static_cast<unsigned long long>(swap), ok ? "ok" : "fail",
                    pixels_.empty() ? 0.0 : double(sum) / double(pixels_.size() / 4 * 3), rb ? "ok" : "fail",
                    rb ? back[(360 * 1280 + 640) * 4] : 0, rb ? back[(360 * 1280 + 640) * 4 + 1] : 0,
                    rb ? back[(360 * 1280 + 640) * 4 + 2] : 0);
        }
        if (swap % 60 == 0) {
            const double s = std::chrono::duration<double>(Clock::now() - t0_).count();
            const auto w = nx::window_stats();
            const auto m = nx::memory_totals();
            nx::log("nxm1: swap=%llu t=%.1fs fps=%.1f mem used=%llu/%llu MiB window=%llu MiB",
                    static_cast<unsigned long long>(swap), s, s > 0 ? double(swap) / s : 0.0,
                    static_cast<unsigned long long>(m.used >> 20), static_cast<unsigned long long>(m.total >> 20),
                    static_cast<unsigned long long>(w.committed_bytes >> 20));
        }
    }

    runtime::Gx2Runtime& gx2_;
    nx::Presenter presenter_;
    std::vector<uint8_t> pixels_;
    std::atomic<uint64_t> swaps_{0};
    Clock::time_point t0_;
};

// nxm2: self-capture of the presented picture (deko3d read-back of the swapchain image, never a desktop
// screenshot) at fixed present counts, plus per-60-present GPU stats.
class GpuCapture {
public:
    void step() {
        const uint64_t n = nx_sdl_presents();
        if (n == last_) return;
        last_ = n;
        // nxbest3: guest priority step + thread table at the first present, table again at 300, profiler windows
        if (!first_done_ && n >= 1) {
            first_done_ = true;
            nx::promote_guest_after_first_swap();
            nx::log_thread_table("first swap");
            nx::prof_start();
        }
        if (!table300_ && n >= 300) {
            table300_ = true;
            nx::log_thread_table("swap 300");
        }
        nx::prof_swap(n);
        if (nx::netdbg_shot_wanted()) [[unlikely]] {  // nxlive49 SHOT (Wi-Fi debug server asked; <= 1/s)
            std::vector<uint8_t> back;
            if (nx_sdl_read_back(back) && back.size() >= size_t{1280} * 720 * 4) nx::netdbg_shot_put(std::move(back), 1280, 720);
            else nx::netdbg_shot_put({}, 0, 0);
        }
        if (n % 60 == 0 || n == 1) {
            const auto g = nx_sdl_gpu_stats();
            const double s = std::chrono::duration<double>(Clock::now() - t0_).count();
            const uint64_t draws = g.draws - last_draws_;
            const uint64_t frames = n - last_n_;
            last_draws_ = g.draws;
            last_n_ = n;
            nx::log("nxm2: present=%llu t=%.1fs fps=%.1f draws/frame=%.1f passes=%llu pipelines=%llu failed=%llu "
                    "shaders=%llu misses=%llu textures=%lld submits=%llu qerr=%llu dispatches=%llu",
                    static_cast<unsigned long long>(n), s, s > 0 ? double(n) / s : 0.0,
                    frames ? double(draws) / double(frames) : 0.0, static_cast<unsigned long long>(g.passes),
                    static_cast<unsigned long long>(g.pipelines), static_cast<unsigned long long>(g.pipelines_failed),
                    static_cast<unsigned long long>(g.shaders_loaded), static_cast<unsigned long long>(g.shader_misses),
                    static_cast<long long>(g.textures), static_cast<unsigned long long>(g.submits),
                    static_cast<unsigned long long>(g.queue_errors), static_cast<unsigned long long>(g.dispatches));
        }
        if (n % 60 == 0) {
            uint64_t deferred = 0, flushed = 0, direct = 0, readbacks = 0;
            nx_sdl_present_counts(&deferred, &flushed, &direct, &readbacks);
            const auto g = nx_sdl_gpu_stats();
            nx::log("nxpresent: present=%llu scan_deferred=%llu flushed=%llu direct_presents=%llu scan_readbacks=%llu "
                    "gpu_downloads=%llu idle_waits=%llu",
                    static_cast<unsigned long long>(n), static_cast<unsigned long long>(deferred),
                    static_cast<unsigned long long>(flushed), static_cast<unsigned long long>(direct),
                    static_cast<unsigned long long>(readbacks), static_cast<unsigned long long>(g.downloads),
                    static_cast<unsigned long long>(g.idle_waits));
        }
        // nxspeed2: + the pad script's progress-relative CAPTURE points (logged PAD-CAPTURE id=.. swap=n)
        // nxpadref: the periodic dumps (1, 60, 300, every 600) are off unless NWIIU_NX_FRAME_DUMP=1: on hardware the
        // readback + card write ran on the guest loop thread and froze the title at present 300 (hw11). Explicit
        // NWIIU_NX_CAPTURE points and pad-script CAPTURE points still dump.
        static const bool periodic = [] { const char* v = std::getenv("NWIIU_NX_FRAME_DUMP"); return v && v[0] == '1'; }();
        if ((periodic && (n == 1 || n == 60 || n == 300 || n % 600 == 0)) || is_listed(n) ||
            runtime::pad_script_capture_at(static_cast<uint32_t>(n)) >= 0) {
            std::vector<uint8_t> back;
            if (nx_sdl_read_back(back) && back.size() >= size_t{1280} * 720 * 4) {
                char path[96];
                std::snprintf(path, sizeof path, NX_GAME_LOG "/frame_%05llu.ppm", static_cast<unsigned long long>(n));
                const bool ok = nx::write_ppm(path, back.data(), 1280, 720, 1);
                uint64_t sum = 0;
                for (size_t i = 0; i < back.size(); i += 4) sum += back[i] + back[i + 1] + back[i + 2];
                nx::log("nxm2: capture present=%llu ppm=%s mean=%.1f centre=%u,%u,%u",
                        static_cast<unsigned long long>(n), ok ? "ok" : "fail",
                        double(sum) / double(back.size() / 4 * 3), back[(360 * 1280 + 640) * 4],
                        back[(360 * 1280 + 640) * 4 + 1], back[(360 * 1280 + 640) * 4 + 2]);
            }
        }
    }

private:
    // NWIIU_NX_CAPTURE=a,b,c: extra present counts to capture.
    static bool is_listed(uint64_t n) {
        const char* v = std::getenv("NWIIU_NX_CAPTURE");
        if (!v) return false;
        for (const char* p = v; *p;) {
            char* end = nullptr;
            const unsigned long long x = std::strtoull(p, &end, 10);
            if (end == p) break;
            if (x == n) return true;
            p = *end ? end + 1 : end;
        }
        return false;
    }
    uint64_t last_{0}, last_draws_{0}, last_n_{0};
    bool first_done_{false}, table300_{false};
    Clock::time_point t0_{Clock::now()};
};

// nxbest3 NWIIU_NX_GPU_BOOST=1: in handheld mode the performance configuration 0x92220008 (CPU 1020 MHz stock,
// GPU 460.8 MHz instead of 384), as the Xenon "-nx" ports do; docked is left alone (GPU 768 already). Stock clocks
// only: the CPU rate is not touched. Restored at exit. Result codes logged (Ryujinx implements apm).
struct GpuBoost {
    bool active = false;
    u32 saved = 0;
} g_gpu_boost;
void gpu_boost_start() {
    const char* v = std::getenv("NWIIU_NX_GPU_BOOST");
    if (v == nullptr || v[0] != '1') {
        if (carm::word_on(std::getenv("NWIIU_NX_MEM_BOOST")))
            nx::log("nxclk: NWIIU_NX_MEM_BOOST needs NWIIU_NX_GPU_BOOST=1: ignored");
        return;
    }
    Result rc = apmInitialize();
    const bool inited = R_SUCCEEDED(rc);
    ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
    if (inited) rc = apmGetPerformanceMode(&mode);
    if (R_FAILED(rc) || mode != ApmPerformanceMode_Normal) {
        nx::log("nxbest3: GPU boost not applied (rc=0x%x mode=%d; docked = boost mode already)", rc, static_cast<int>(mode));
        nwii::runtime::feat::ignore("NWIIU_NX_GPU_BOOST", "not applied: docked (boost mode) or apm failed");  // featlog
        if (inited) apmExit();
        return;
    }
    apmGetPerformanceConfiguration(mode, &g_gpu_boost.saved);
    struct Apm {
        ApmPerformanceMode mode;
        uint32_t set_config(uint32_t cfg) { return apmSetPerformanceConfiguration(mode, cfg); }
        uint32_t get_config() {
            u32 cfg = 0;
            return R_SUCCEEDED(apmGetPerformanceConfiguration(mode, &cfg)) ? cfg : 0;
        }
    } apm{mode};
    const uint32_t want = carm::select_config(true, carm::word_on(std::getenv("NWIIU_NX_MEM_BOOST")));
    const carm::ConfigResult res = carm::apply_config(apm, want);
    if (res.fell_back)
        nx::log("nxclk: MEM_BOOST config 0x%x refused (rc=0x%x read=0x%x): using 0x%x", want, res.refused_rc,
                res.refused_read, carm::kCfgGpuBoost);
    g_gpu_boost.active = res.changed;
    nx::log("nxbest3: GPU boost handheld config 0x%x -> 0x%x rc=0x%x", g_gpu_boost.saved,
            res.cfg != 0 ? res.cfg : want, res.rc);
    if (!g_gpu_boost.active) apmExit();
}
void gpu_boost_stop() {
    if (!g_gpu_boost.active) return;
    g_gpu_boost.active = false;
    if (g_gpu_boost.saved != 0) apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, g_gpu_boost.saved);
    apmExit();
}

// best7x NWIIU_NX_GPU_TEST_MHZ (test only, nx/gpu_test_clock.h): GPU held at n MHz via clkrst (HOS >= 8) or pcv,
// re-asserted every 2 s by its own thread; first result + any rc change logged.
std::atomic<uint32_t> g_gpu_test_mhz{0};
Thread g_gpu_test_thread{};
std::atomic<bool> g_gpu_test_stop{false};
Result gpu_test_set(uint32_t hz) {
    if (hosversionAtLeast(8, 0, 0)) {
        Result rc = clkrstInitialize();
        if (R_FAILED(rc)) return rc;
        ClkrstSession sess{};
        rc = clkrstOpenSession(&sess, PcvModuleId_GPU, 3);
        if (R_SUCCEEDED(rc)) { rc = clkrstSetClockRate(&sess, hz); clkrstCloseSession(&sess); }
        clkrstExit();
        return rc;
    }
    Result rc = pcvInitialize();
    if (R_FAILED(rc)) return rc;
    rc = pcvSetClockRate(PcvModule_GPU, hz);
    pcvExit();
    return rc;
}
void gpu_test_loop(void*) {
    Result last = ~0u;
    while (!g_gpu_test_stop.load(std::memory_order_relaxed)) {
        const Result rc = gpu_test_set(nx::gputest::to_hz(g_gpu_test_mhz.load()));
        if (rc != last) {
            nx::log("nxgputest: GPU TEST %u MHz set rc=0x%x%s", g_gpu_test_mhz.load(), rc,
                    R_SUCCEEDED(rc) ? "" : " (not applied: no clkrst/pcv access?)");
            last = rc;
        }
        svcSleepThread(2'000'000'000ll);
    }
}
void gpu_test_start() {
    const uint32_t mhz = nx::gputest::parse_mhz(std::getenv("NWIIU_NX_GPU_TEST_MHZ"));
    if (mhz == 0) return;
    g_gpu_test_mhz = mhz;
    nx::log("nxgputest: GPU TEST %u MHz (test only; LOAD_BOOST FastLoad would lower it, use LOAD_BOOST=0)", mhz);
    if (R_SUCCEEDED(threadCreate(&g_gpu_test_thread, gpu_test_loop, nullptr, nullptr, 16 * 1024, 0x2C, -2)))
        threadStart(&g_gpu_test_thread);
}
void gpu_test_stop() {
    if (g_gpu_test_mhz.load() == 0) return;
    g_gpu_test_stop = true;
    threadWaitForExit(&g_gpu_test_thread);
    threadClose(&g_gpu_test_thread);
}

struct GpuClkBackend {  // nxclocks: the nxgputest set path, plus the read
    uint32_t set_gpu_hz(uint32_t hz) { return gpu_test_set(hz); }
    uint32_t get_gpu_hz() {
        u32 hz = 0;
        if (hosversionAtLeast(8, 0, 0)) {
            if (R_FAILED(clkrstInitialize())) return 0;
            ClkrstSession sess{};
            if (R_SUCCEEDED(clkrstOpenSession(&sess, PcvModuleId_GPU, 3))) {
                if (R_FAILED(clkrstGetClockRate(&sess, &hz))) hz = 0;
                clkrstCloseSession(&sess);
            }
            clkrstExit();
        } else if (R_SUCCEEDED(pcvInitialize())) {
            if (R_FAILED(pcvGetClockRate(PcvModule_GPU, &hz))) hz = 0;
            pcvExit();
        }
        return hz;
    }
};
void gpu_hold_loop(void*) {
    const bool psm = R_SUCCEEDED(psmInitialize());  // without it the charger condition is never true
    const bool apm = R_SUCCEEDED(apmInitialize());
    GpuClkBackend backend;
    while (!g_gpu_hold_stop.load()) {
        carm::GpuInputs in;
        PsmChargerType type{};
        in.charger = psm && R_SUCCEEDED(psmGetChargerType(&type)) && type == PsmChargerType_EnoughPower;
        ApmPerformanceMode mode = ApmPerformanceMode_Invalid;
        in.docked = apm && R_SUCCEEDED(apmGetPerformanceMode(&mode)) && mode == ApmPerformanceMode_Boost;
        in.focused = appletGetFocusState() == AppletFocusState_InFocus;
        in.boost_hold = g_boost_hold.load();
        {
            std::lock_guard<std::mutex> lk(g_gpu_hold_mx);
            g_gpu_hold.step(backend, in);
        }
        for (int i = 0; i < 20 && !g_gpu_hold_stop.load(); ++i) svcSleepThread(100'000'000ll);
    }
    if (apm) apmExit();
    if (psm) psmExit();
}
void gpu_hold_start() {
    const uint32_t mhz = nx::gputest::parse_mhz(std::getenv("NWIIU_NX_GPU_MHZ"));
    if (mhz == 0) return;
    const carm::When when = carm::parse_when(std::getenv("NWIIU_NX_GPU_WHEN"));
    if (when == carm::When::kOff) {
        nx::log("nxclk: NWIIU_NX_GPU_MHZ needs NWIIU_NX_GPU_WHEN=charger|docked: GPU clock unchanged");
        return;
    }
    if (g_gpu_test_mhz.load() != 0) {
        nx::log("nxclk: NWIIU_NX_GPU_TEST_MHZ is set: NWIIU_NX_GPU_MHZ ignored");
        return;
    }
    g_gpu_hold.want_hz = carm::stock_gpu_hz(mhz);  // nxreview1225: the table step clkrst really runs
    g_gpu_hold.when = when;
    g_gpu_hold_on = R_SUCCEEDED(threadCreate(&g_gpu_hold_thread, gpu_hold_loop, nullptr, nullptr, 16 * 1024, 0x2A, -2)) &&
                    R_SUCCEEDED(threadStart(&g_gpu_hold_thread));
    nx::log("nxclk: GPU word %u MHz when %s, checked every 2 s%s", mhz,
            when == carm::When::kCharger ? "charger" : "docked", g_gpu_hold_on ? "" : " (thread FAILED: not applied)");
}
void gpu_hold_stop() {  // idempotent
    if (!g_gpu_hold_on) return;
    g_gpu_hold_stop = true;
    threadWaitForExit(&g_gpu_hold_thread);
    threadClose(&g_gpu_hold_thread);
    g_gpu_hold_on = false;
    GpuClkBackend backend;
    std::lock_guard<std::mutex> lk(g_gpu_hold_mx);
    g_gpu_hold.release(backend);
    nx::log("nxclk: GPU word released sets=%llu restores=%llu resets=%llu",
            static_cast<unsigned long long>(g_gpu_hold.sets), static_cast<unsigned long long>(g_gpu_hold.restores),
            static_cast<unsigned long long>(g_gpu_hold.resets));
}

void clocks_stop() {
    struct Steps {
        void boost_off() {
            load_boost_stop();
            if (g_boost.active) appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
            g_boost.active = false;
        }
        void gpu_release() { gpu_hold_stop(); }
        void cpu_restore() {
            g_cpu_clock.stop();
            g_cpu_test.stop();  // nxcpuclk: after the load boost, so nothing raises the clock after the restore
        }
        void config_restore() { gpu_boost_stop(); }
    } steps;
    carm::restore_in_order(steps);
}

std::atomic<int> g_exit_code{0};

void run_title(void*) {
    try {
        {
            // nxspeed: with the live render thread (NWIIU_RENDER_THREAD=1, NWIIU_HOST_THREADS=0) this thread consumes
            // the render ring and Machine::run starts the guest on its own (guest-role) thread; otherwise this
            // thread runs the guest itself.
            const char* rt = std::getenv("NWIIU_RENDER_THREAD");
            // multicore: NWIIU_GUEST_CORES=2|3 keeps the render thread (guest_cores.h); the guest then runs on
            // one host worker per Cafe core (pinned core n -> core n by the guest-core hook).
            const bool live = rt != nullptr && (std::strcmp(rt, "1") == 0 || std::strcmp(rt, "on") == 0) &&
                              runtime::guestcores::render_thread_allowed();
            runtime::threadrole::apply(live ? runtime::threadrole::Role::render : runtime::threadrole::Role::guest);
            nx::log("nxspeed: render thread %s", live ? "on (this thread renders, guest on its own thread)" : "off");
        }
        nwiiu::recomp::RunnerOptions options;
        {   // pmnx: per-title input (nx/title_paths.h): NWIIU_NX_RPX, content.wua, content/code/<rpx>
            const auto in = nx::title::resolve_input(
                kRoot, std::getenv("NWIIU_NX_RPX"), NWIIU_NX_RPX_NAME,
                [](const std::string& p) { std::error_code ec; return std::filesystem::exists(p, ec); },
                [](const std::string& dir) {
                    std::vector<std::string> out;
                    std::error_code ec;
                    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
                        if (e.path().extension() == ".rpx") out.push_back(e.path().filename().string());
                    return out;
                });
            if (!in.error.empty()) nx::log("pmnx: input: %s", in.error.c_str());
            options.input = in.rpx;
            options.title_root = in.title_root;
            nx_boot_image_early(options.title_root);  // bootimg: the boot picture is the first thing on screen
            if (in.wua) {
                // the executable is extracted once to a cache file beside the archive (NWIIU_WUA_CACHE)
                if (!std::getenv("NWIIU_WUA_CACHE")) setenv("NWIIU_WUA_CACHE", (kRoot + "/wuacache").c_str(), 1);
                std::string error;
                const auto rpx = runtime::wua::extract_main_rpx(in.rpx, &error);
                if (!rpx) throw std::runtime_error(".wua: " + error);
                options.input = *rpx;
            }
            nx::log("pmnx: title %s root %s input %s%s", nx::title::slug(), options.title_root.string().c_str(),
                    options.input.string().c_str(), in.wua ? " (wua)" : "");
            // the Wii U shared font (CafeStd.ttf; Color Splash draws its text with it) when the card has one
            const char* font = std::getenv("NWIIU_SHARED_FONT");
            const std::string font_path = font && font[0] ? font : kRoot + "/CafeStd.ttf";
            std::error_code ec;
            if (std::filesystem::exists(font_path, ec)) options.shared_font = font_path;
        }
        options.save_root = kRoot + "/save";
        // nxbench: the game reads and writes a fresh copy of the save (throws rather than touch the real one)
        if (nx::selfbench::enabled()) options.save_root = nx::selfbench::prepare_save(kRoot);
        options.max_instructions = ~uint64_t{0};
        const uint64_t exit_swap = std::getenv("NWIIU_EXIT_SWAP") ? std::strtoull(std::getenv("NWIIU_EXIT_SWAP"), nullptr, 10) : 0;

        nx::log("nxm1: loading %s", options.input.c_str());
        nx::boot_mark("title: thread up; loading rpx (SD read)");
        const auto target = profile_target();
        nx::log("nx: target=%s v%u expected_rpx=%s", target.title_id.c_str(),
                unsigned(target.title_version), target.sha256.c_str());
        auto rpx = nwiiu::analyzer::load_rpx(options.input, target);
        nx::log("nxm1: rpx loaded; making execution image");
        nx::boot_mark("title: rpx loaded; making execution image");
        auto image = runtime::make_execution_image(rpx);
        if (runtime::membudget::env_mode() != runtime::membudget::Mode::off) {
            // nxmembudget: the parsed RPX (decompressed sections, relocations, symbols) is not used after the
            // execution image is made; govern mode drops it (census only reports what it holds).
            uint64_t held = 0;
            for (const auto& sec : rpx.sections) held += sec.data.capacity();
            held += rpx.relocations.capacity() * sizeof(rpx.relocations[0]) + rpx.symbols.capacity() * sizeof(rpx.symbols[0]);
            const unsigned before = static_cast<unsigned>(mallinfo().uordblks);
            if (runtime::membudget::env_mode() == runtime::membudget::Mode::govern) rpx = {};
            const unsigned after = static_cast<unsigned>(mallinfo().uordblks);
            nx::log("nxmb: parsed rpx holds ~%.1f MiB (sections+relocs+symbols); %s (heap in use %.1f -> %.1f MiB)",
                    double(held) / 1048576.0,
                    runtime::membudget::env_mode() == runtime::membudget::Mode::govern ? "released" : "kept (census)",
                    double(before) / 1048576.0, double(after) / 1048576.0);
        }
        nx::boot_mark("title: execution image made; creating Machine (guest memory mmap/window)");
        runtime::Machine machine(image, options.title_root, options.save_root, options.shared_font, profile_hooks());
        nx::boot_mark("title: Machine ready; registering recompiled blocks", true);
        register_recompiled_blocks(machine.executor());
        nx::boot_mark("title: blocks registered");
        auto m = nx::memory_totals();
        nx::log("nxm1: machine ready, registration complete; mem used=%llu/%llu MiB",
                static_cast<unsigned long long>(m.used >> 20), static_cast<unsigned long long>(m.total >> 20));
        // nxm2: NWIIU_NX_RENDER=gpu (default) runs NativeU's own renderer (wiiu_renderer.h) on the SDL3 shim
        // (SDL_GPU -> deko3d); =scan keeps the M1 path (guest scan buffer copied to the presenter).
        const char* render_mode = std::getenv("NWIIU_NX_RENDER");
        const bool gpu = render_mode == nullptr || std::strcmp(render_mode, "scan") != 0;
        std::unique_ptr<NxRenderer> scan_display;
        std::unique_ptr<runtime::WiiURenderer> gpu_display;
        {   // boot_markf holds 200 chars: print the line in <=180-char pieces
#ifndef NWIIU_NX_CODEGEN_TAG
#define NWIIU_NX_CODEGEN_TAG ""
#endif
            std::string f;
            {
                nwii::runtime::feat::QuietScope quiet;  // featlog: a log look-up, not a use
                f = nwii::nx::features::line([](const char* k) { return static_cast<const char*>(std::getenv(k)); },
                                             NWIIU_NX_CODEGEN_TAG);
            }
            // nxpc2: codegen options of the export (registry.cpp), e.g. "codegen=lean_pc2".
            if (nwiiu_export_codegen != nullptr) f += std::string(" codegen=") + nwiiu_export_codegen();
            f += nwii::nx::features::codegen_suffix(nwiiu_codegen_words);
            for (size_t at = 0; at < f.size(); at += 180) nx::boot_markf("%s%s", at ? "features+ " : "", f.substr(at, 180).c_str());
        }
        nx::boot_markf("title: creating renderer (%s: deko3d device/queue/swapchain/memblocks)", gpu ? "gpu" : "scan");
        if (gpu) {
            gpu_display = std::make_unique<runtime::WiiURenderer>(image, machine.cafe_runtime());
        } else {
            scan_display = std::make_unique<NxRenderer>(machine.cafe_runtime());
        }
        nx::log("nxm2: renderer=%s", gpu ? "gpu (wiiu_renderer + deko3d SDL_GPU shim)" : "scan (M1)");
        nx::boot_mark("title: renderer created", true);
        nx_sdl_gpu_prewarm_stats("renderer-created");
        // nxm2b: the renderer's built-in GLSL (view/copy helpers, not game shaders) goes through the same offline
        // SPIR-V lookup as Latte stages. Ask for all of them once so a miss is dumped to sdmc:/switch/<title>/logs/glsl on the
        // first run (NWIIU_NX_BUILTINS=1 is a bring-up default; a miss is logged, never fatal).
        if (const char* b = std::getenv("NWIIU_NX_BUILTINS"); b != nullptr && b[0] == '1') {
            int ok = 0, missing = 0;
            const auto want = [&](const char* name, auto&& make) {
                try {
                    const auto t = make();
                    ++ok;
                    (void)t;
                } catch (const std::exception&) {
                    ++missing;
                    nx::log("nxm2b: built-in shader %s has no offline SPIR-V yet (GLSL dumped)", name);
                }
            };
            want("depth view", [] { return runtime::latte_depth_view_translation(); });
            want("rgba8 view", [] { return runtime::latte_rgba8_view_translation(false); });
            want("rgba8 view srgb", [] { return runtime::latte_rgba8_view_translation(true); });
            want("depth bits view", [] { return runtime::latte_depth_bits_view_translation(); });
            nx::log("nxm2b: built-in shaders ok=%d missing=%d", ok, missing);
        }
#ifdef NWIIU_NX_TRANSLATOR_STAMP
        nx::log("nxm2b: translator stamp %s (must equal the Mac cache's)", NWIIU_NX_TRANSLATOR_STAMP);
#endif
        if (const char* t = std::getenv("NWIIU_NX_ALLOCTRACK"); t != nullptr && t[0] == '1') nx::alloc_track_enable();
        auto swaps = [&]() -> uint64_t { return gpu ? nx_sdl_presents() : scan_display->swaps(); };
        GpuCapture capture;

        runtime::ExecutionStop stop;
        uint64_t executed = 0;
        auto last_beat = Clock::now();
        // nxperf: NWIIU_BENCH=<tag> -> sdmc:/switch/<title>/logs/bench.csv rows (see nx/bench.h); ticks are 19.2 MHz CNTPCT.
        const char* bench_tag = std::getenv("NWIIU_BENCH");
        const uint64_t bench_every = std::getenv("NWIIU_BENCH_EVERY") ? std::strtoull(std::getenv("NWIIU_BENCH_EVERY"), nullptr, 10) : 300;
        std::FILE* bench_file = nullptr;
        nx::bench::Window bw;
        uint64_t bench_fp = nx::bench::kFnvOffset, bench_last_swap = 0, bench_t_run = 0, bench_t_present = 0;
        uint64_t bench_start_tick = armGetSystemTick(), bench_last_exec = 0, bench_last_disp = 0, bench_last_fb = 0;
        uint64_t bench_last_draw_ns = runtime::framecost::draw_ns_monotonic().load();
        int64_t bench_last_wait_ns = 0;
        std::array<uint64_t, runtime::execcount::kExitCount> bench_last_exits{};
        uint64_t bench_last_stale = 0;
        uint64_t bench_last_dk_cmds = 0, bench_last_ubytes = 0, bench_last_upush = 0, bench_last_ubind = 0,
                 bench_last_draws_gpu = 0, bench_last_pskip = 0;
        const auto ticks_ms = [](uint64_t t) { return static_cast<double>(t) * 1000.0 / static_cast<double>(armGetSystemTickFreq()); };
        if (bench_tag != nullptr && bench_tag[0] != '\0' && bench_every > 0) {
            bench_file = std::fopen(NX_GAME_LOG "/bench.csv", "a");
            nwii::runtime::thrcensus::init_from_env();  // nxsync28: the thr columns are fixed at open
            if (bench_file) {
                std::fprintf(bench_file, "%s%s\n", nx::bench::csv_header(),
                             nwii::runtime::thrcensus::cpu_on() ? nx::bench::csv_thr_header() : "");
                std::fflush(bench_file);
            }
            nx::register_sync_file(bench_file);
            nx::log("nxperf: bench tag=%s every=%llu swaps", bench_tag, static_cast<unsigned long long>(bench_every));
        }
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        PadState exit_pad{};
        padInitializeDefault(&exit_pad);
        uint64_t last_buttons = 0;
        unsigned input_lines = 0;
        auto next_poll = Clock::now();
        nx::watchdog_start(&machine);
        nx::netdbg_set_memory(&image.memory);  // nxnetdbg: read-only PEEK / WATCH (server thread)
        // nxfix2: runs before `machine` is destroyed (declared after it): no host thread may touch it past this point.
        struct ShutdownGuard {
            runtime::Machine& machine;
            ~ShutdownGuard() {
                load_boost_stop();
                nx::netdbg_set_memory(nullptr);  // nxnetdbg: no PEEK / WATCH past this point
                nx::absrv_stop();  // nxabwifi: before the renderer/machine go (it reads their counters)
                nx::watchdog_stop();
                nx::prof_stop();
                machine.coreinit().park_release_all();  // nxpark: no guest thread stays parked past shutdown
            }
        } shutdown_guard{machine};
        // nxmembudget: sources (census) + trimmers (govern), sampler thread; stopped before `machine` dies
        namespace mb = runtime::membudget;
        const mb::Mode mb_mode = mb::env_mode();
        MemGov memgov;
        if (mb_mode != mb::Mode::off) {
            auto& g = mb::global();
            g.set_mode(mb_mode);
            g.set_thresholds(mb::thresholds_from(std::getenv("NWIIU_MEMBUDGET_LEVELS")));
            const runtime::GuestMemory* gm = &image.memory;
            // paged store: resident 4 KiB pages + the page table (8 MiB) and permission bytes (1 MiB)
            g.add_source("guest", [gm] { return gm->resident_bytes() + (uint64_t{9} << 20); });
            g.add_source("tex", [] { return mb::textures().bytes(); });
            g.add_source("dk_img", [] { return nx_sdl_gpu_mem_stats().image_reserved; });
            g.add_source("dk_buf", [] { return nx_sdl_gpu_mem_stats().buffer_reserved; });
            g.add_source("dk_code", [] { return nx_sdl_gpu_mem_stats().code_reserved; });
            g.add_source("host_rings", [] { const auto m = nx_sdl_gpu_mem_stats(); return m.cmd_bytes + m.uniform_bytes; });
            g.add_source("host_xfer", [] { const auto m = nx_sdl_gpu_mem_stats(); return m.transfer_bytes + m.spare_bytes; });
            g.add_source("host_other", [] {
                const auto m = nx_sdl_gpu_mem_stats();
                const uint64_t known = m.cmd_bytes + m.uniform_bytes + m.transfer_bytes + m.spare_bytes;
                return m.host_reserved > known ? m.host_reserved - known : 0;
            });
            // trim order: cold staging -> re-loadable textures -> idle upload/command rings
            g.add_trimmer("spares", mb::Level::low, [](uint64_t want, mb::Level) { return nx_sdl_trim_spares(want); });
            g.add_trimmer("tex", mb::Level::low, [](uint64_t want, mb::Level level) {
                const uint64_t have = mb::textures().bytes();
                if (have == 0) return uint64_t{0};
                mb::textures().post(want, level);  // the render thread evicts at its next swap
                return std::min(want, have);
            });
            g.add_trimmer("rings", mb::Level::mid, [](uint64_t want, mb::Level level) {
                return nx_sdl_trim_rings(want, level == mb::Level::high ? 0u : 1u);
            });
            memgov.sample();
            nx::log("nxmb: mode=%s heap cap=%llu MiB arena=%llu MiB headroom=%llu MiB levels=%llu/%llu/%llu MiB hyst=%llu",
                    mb_mode == mb::Mode::govern ? "govern" : "census",
                    static_cast<unsigned long long>(memgov.cap.load() >> 20), static_cast<unsigned long long>(memgov.arena.load() >> 20),
                    static_cast<unsigned long long>(memgov.headroom.load() >> 20),
                    static_cast<unsigned long long>(g.thresholds().low >> 20), static_cast<unsigned long long>(g.thresholds().mid >> 20),
                    static_cast<unsigned long long>(g.thresholds().high >> 20),
                    static_cast<unsigned long long>(g.thresholds().hysteresis >> 20));
            memgov.start([&swaps] { return swaps(); });
        }
        auto memgov_line = [&](const char* why) {
            auto& g = mb::global();
            const uint64_t inuse = memgov.inuse.load();
            const uint64_t mh = memgov.min_headroom.load();
            const std::string census = g.census_line();
            const auto sum_at = census.rfind("sum=");
            const double sum_mib = sum_at == std::string::npos ? 0.0 : std::atof(census.c_str() + sum_at + 4);
            nx::log("nxmb: %s swap=%llu level=%s headroom=%llu min=%llu@%llu cap=%llu arena=%llu inuse=%llu free_in_arena=%llu | %s "
                    "other=%.1f | %s tex_released=%.1f",
                    why, static_cast<unsigned long long>(swaps()), mb::level_name(g.level()),
                    static_cast<unsigned long long>(memgov.headroom.load() >> 20),
                    static_cast<unsigned long long>(mh == ~uint64_t{0} ? 0 : mh >> 20),
                    static_cast<unsigned long long>(memgov.min_at_swap.load()),
                    static_cast<unsigned long long>(memgov.cap.load() >> 20), static_cast<unsigned long long>(memgov.arena.load() >> 20),
                    static_cast<unsigned long long>(inuse >> 20), static_cast<unsigned long long>(memgov.fordblks.load() >> 20),
                    census.c_str(), double(inuse) / 1048576.0 - sum_mib, g.trim_line().c_str(),
                    double(mb::textures().released()) / 1048576.0);
        };
        // (memgov is declared after `machine`: its destructor joins the sampler before the guest memory goes)
        nx::boot_mark("title: entering main loop (first guest run)");
        uint64_t boot_loops = 0, boot_last_swap = 0;
        while (appletMainLoop()) {
            if (Clock::now() >= next_poll) {
                next_poll = Clock::now() + std::chrono::milliseconds(50);
                padUpdate(&exit_pad);
                constexpr uint64_t quit = HidNpadButton_Plus | HidNpadButton_Minus;
                const uint64_t held = padGetButtons(&exit_pad);
                if (held != last_buttons && input_lines++ < 32)
                    nx::log("nx: HID tick=%llu present=%llu buttons=%llx",
                            (unsigned long long)armGetSystemTick(), (unsigned long long)swaps(),
                            (unsigned long long)held);
                last_buttons = held;
                if ((held & quit) == quit) {
                    nx::log("nx: exit chord");
                    stop.category = runtime::StopCategory::guest_exit;
                    break;
                }
            }
            const uint64_t tk0 = armGetSystemTick();
            nx::watchdog_beat("guest-run", executed);
            // nxslice NWIIU_NX_QUANTUM (runtime/slice_inline.h): slice length, default kSchedulerQuantum.
            static const uint64_t quantum = [] {
                const uint64_t q = runtime::sliceinline::quantum_from(std::getenv("NWIIU_NX_QUANTUM"),
                                                                      runtime::kSchedulerQuantum);
                if (q != runtime::kSchedulerQuantum)
                    nx::log("nxslice: quantum=%llu", static_cast<unsigned long long>(q));
                return q;
            }();
            stop = machine.run(1'000'000, quantum);
            const uint64_t tk1 = armGetSystemTick();
            nx::watchdog_beat("after-run", executed + stop.instruction_count);
            if (++boot_loops <= 3) nx::boot_markf("loop: guest run %llu returned", static_cast<unsigned long long>(boot_loops));
            executed += stop.instruction_count;
            if (gpu) {
                nx_sdl_note_guest_swaps(gpu_display->guest_swaps());  // best5: splash waits for a guest frame
                nx::watchdog_beat("pump-events", 0);
                if (!gpu_display->pump_events()) break;
                nx::watchdog_beat("capture", 0);
                capture.step();
                nx::watchdog_beat("loop-tail", 0);
            }
            if (mb_mode != mb::Mode::off) {  // nxmembudget: a level change is logged at once (not only on the beat)
                static mb::Level logged = mb::Level::ok;
                if (const mb::Level now = mb::global().level(); now != logged) {
                    logged = now;
                    memgov_line("level");
                    nx::boot_markf("nxmb: level %s headroom=%llu MiB", mb::level_name(now),
                                   static_cast<unsigned long long>(memgov.headroom.load() >> 20));
                }
            }
            if (const uint64_t sw = swaps(); sw != boot_last_swap) {
                // every crossed breadcrumb point, even when several swaps pass in one loop iteration
                for (uint64_t s = boot_last_swap + 1; s <= sw && s <= boot_last_swap + 1200; ++s)
                    if (nx::bootlog::swap_due(s)) nx::boot_markf("swap %llu presented (now %llu)", static_cast<unsigned long long>(s),
                                                                 static_cast<unsigned long long>(sw));
                boot_last_swap = sw;
            }
            {   // nxslow: boost mode ends after the first real pictures; the session clock is re-applied if reset
                static uint64_t clk_last_tick = 0;
                const uint64_t t = armGetSystemTick();
                if (t - clk_last_tick >= armNsToTicks(g_lboost.enabled ? 100'000'000ull : 500'000'000ull)) {
                    clk_last_tick = t;
                    clocks_step(nx_sdl_gpu_stats().draws);
                }
            }
            {   // nxslow: real pad on hardware: boot-log line on the first real input, button changes per 300 swaps
                static bool pad_first_logged = false;
                static uint64_t pad_last_swap = 0, pad_last_changes = 0, pad_last_samples = 0;
                const uint64_t sw = swaps();
                if (!pad_first_logged || sw >= pad_last_swap + 300) {
                    const NxPadActivity pa = nx_sdl_pad_activity();
                    if (!pad_first_logged && pa.seen) {
                        pad_first_logged = true;
                        nx::boot_markf("pad: first real input swap=%llu buttons=%04llx lstick=%d,%d style=%x handheld=%d",
                                       static_cast<unsigned long long>(sw), static_cast<unsigned long long>(pa.first_buttons),
                                       static_cast<int>(pa.first_lx), static_cast<int>(pa.first_ly), pa.first_style,
                                       pa.first_handheld ? 1 : 0);
                    }
                    if (sw >= pad_last_swap + 300) {
                        nx::boot_markf("pad: swaps %llu-%llu button_changes=%llu samples=%llu held=%04llx",
                                       static_cast<unsigned long long>(pad_last_swap), static_cast<unsigned long long>(sw),
                                       static_cast<unsigned long long>(pa.changes - pad_last_changes),
                                       static_cast<unsigned long long>(pa.samples - pad_last_samples),
                                       static_cast<unsigned long long>(pa.buttons));
                        {   // nxinput: what the game itself received in the same window (VPADRead / KPADRead)
                            auto& gc = nwii::runtime::pad_stats::counters();
                            static uint64_t lr = 0, lh = 0, lt = 0, lk = 0, lf = 0;
                            const uint64_t r = gc.vpad_reads.load(std::memory_order_relaxed);
                            const uint64_t h = gc.vpad_held_reads.load(std::memory_order_relaxed);
                            const uint64_t t = gc.vpad_trigger.load(std::memory_order_relaxed);
                            const uint64_t k = gc.kpad_reads.load(std::memory_order_relaxed);
                            const uint32_t o = gc.vpad_held_or.exchange(0, std::memory_order_relaxed);
                            nx::boot_markf("pad: game vpad_reads=%llu held_reads=%llu presses=%llu held_or=%08x kpad_reads=%llu fake_samples=%llu",
                                           static_cast<unsigned long long>(r - lr), static_cast<unsigned long long>(h - lh),
                                           static_cast<unsigned long long>(t - lt), o,
                                           static_cast<unsigned long long>(k - lk),
                                           static_cast<unsigned long long>(pa.fake_samples - lf));
                            lr = r; lh = h; lt = t; lk = k; lf = pa.fake_samples;
                        }
                        if (nx::sd_model_on()) {  // nxproxy: SD-card census (cumulative)
                            char when[32];
                            std::snprintf(when, sizeof when, "swap=%llu", static_cast<unsigned long long>(sw));
                            nx::sd_model_report(when);
                        }
                        pad_last_swap = sw;
                        pad_last_changes = pa.changes;
                        pad_last_samples = pa.samples;
                    }
                }
            }
            if (bench_file) {
                bench_t_run += tk1 - tk0;
                bench_t_present += armGetSystemTick() - tk1;
                const uint64_t sw = swaps();
                if (sw >= bench_last_swap + bench_every) {
                    const uint64_t now_tick = armGetSystemTick();
                    const uint64_t draw_ns = runtime::framecost::draw_ns_monotonic().load();
                    bw.swap_end = sw;
                    bw.frames = sw - bench_last_swap;
                    bw.wall_ms = ticks_ms(now_tick - bench_start_tick);
                    bw.guest_ms = ticks_ms(bench_t_run);
                    // nxspeed: live render thread: guest_ms = the guest thread's own time in run(); the caller's
                    // wall time in run() (guest and render overlapped) goes to the nxspeed line as run_wall_ms
                    static uint64_t last_coop_ns = 0;
                    const uint64_t coop_ns = machine.coop_guest_ns();
                    const double run_wall_ms = bw.guest_ms;
                    if (coop_ns != 0) bw.guest_ms = static_cast<double>(coop_ns - last_coop_ns) / 1e6;
                    last_coop_ns = coop_ns;
                    bw.present_ms = ticks_ms(bench_t_present);
                    bw.draw_ms = static_cast<double>(draw_ns - bench_last_draw_ns) / 1e6;
                    bw.instructions = executed - bench_last_exec;
                    bw.dispatches = machine.executor().native_dispatch_count() - bench_last_disp;
                    bw.fallbacks = machine.executor().native_fallback_count() - bench_last_fb;
                    {  // nxcount
                        const int64_t wns = machine.cafe_runtime().gx2().pace_wait_ns_total();
                        bw.wait_ms = static_cast<double>(wns - bench_last_wait_ns) / 1e6;
                        bench_last_wait_ns = wns;
                        auto& g = runtime::execcount::global();
                        for (unsigned i = 0; i < 6; ++i) {
                            const uint64_t v = g.exits[i].load(std::memory_order_relaxed);
                            bw.exits[i] = v - bench_last_exits[i];
                            bench_last_exits[i] = v;
                        }
                        {   // interp steps = the kOther bucket
                            const uint64_t v = g.exits[runtime::execcount::kOther].load(std::memory_order_relaxed);
                            bw.exits[6] = v - bench_last_exits[runtime::execcount::kOther];
                            bench_last_exits[runtime::execcount::kOther] = v;
                        }
                        {   // nxctxkeep
                            const uint64_t v = g.stale.load(std::memory_order_relaxed);
                            bw.nochain = v - bench_last_stale;
                            bench_last_stale = v;
                        }
                        bw.threads = nx::bench::format_threads(g.threads.take(), bw.frames);
                        const auto gs = nx_sdl_gpu_stats();
                        bw.dk_cmds = gs.dk_cmds - bench_last_dk_cmds; bench_last_dk_cmds = gs.dk_cmds;
                        bw.uniform_bytes = gs.uniform_bytes - bench_last_ubytes; bench_last_ubytes = gs.uniform_bytes;
                        bw.uniform_pushes = gs.uniform_pushes - bench_last_upush; bench_last_upush = gs.uniform_pushes;
                        bw.ubo_binds = gs.ubo_binds - bench_last_ubind; bench_last_ubind = gs.ubo_binds;
                        bw.draws = gs.draws - bench_last_draws_gpu; bench_last_draws_gpu = gs.draws;
                        bw.pipeline_skips = gs.pipeline_skips - bench_last_pskip; bench_last_pskip = gs.pipeline_skips;
                        {   // nxpktcache: draw-packet hit rates (render thread publishes cumulative counts per swap)
                            static uint64_t last_look[4]{}, last_hit[4]{};
                            auto& pc = nwii::runtime::drawpkt::bench_counters();
                            for (int i = 0; i < 4; ++i) {
                                const uint64_t lk = pc.look[i].load(std::memory_order_relaxed);
                                const uint64_t ht = pc.hit[i].load(std::memory_order_relaxed);
                                bw.pkt_look[i] = lk - last_look[i];
                                bw.pkt_hit[i] = ht - last_hit[i];
                                last_look[i] = lk;
                                last_hit[i] = ht;
                            }
                        }
                    }
                    if (nwii::runtime::thrcensus::cpu_on()) {  // nxsync28
                        namespace tc = nwii::runtime::thrcensus;
                        static tc::Snapshot last{};
                        tc::beat(true);
                        const auto now = tc::snapshot();
                        const auto ms = [&](tc::Role r) { return double(now.cpu_ns[r] - last.cpu_ns[r]) / 1e6; };
                        bw.thr = nx::bench::thr_columns(ms(tc::kMain), ms(tc::kRender), ms(tc::kCafe0),
                                                        ms(tc::kAudio), ms(tc::kPool), bw.frames);
                        last = now;
                    }
                    const std::string line = nx::bench::row(bench_tag, bw, bench_fp);
                    std::fprintf(bench_file, "%s\n", line.c_str());
                    std::fflush(bench_file);
                    nx::log("nxperf: %s", line.c_str());
                    if (std::getenv("NWIIU_NX_AUDIO_TRIAL")) {
                        auto& a=runtime::axtrial::stats();
                        nx::log("nxax: sw=%llu policy=%u changes=%llu req=%llu done=%llu overflow=%llu pending=%u ready=%u transit=%u device=%u last=%u",
                          (unsigned long long)swaps(), a.active.load(), (unsigned long long)a.policy_changes.load(),
                          (unsigned long long)a.requested.load(), (unsigned long long)a.completed.load(), (unsigned long long)a.overflow.load(),
                          a.pending.load(),a.ready.load(),a.in_transit.load(),a.device.load(),a.last.load());
                        for(unsigned k=0;k<2;k++){
                            auto& t=decode_totals[k];
                            nx::log("nxdecode: sw=%llu path=%u calls=%llu done=%llu bad=%llu ins=%llu ticks=%llu",
                              (unsigned long long)swaps(),k,t.calls.load(),t.done.load(),t.bad.load(),t.instructions.load(),t.ticks.load());
                        }
                    }
                    g_cpu_test.report();  // nxcpuclk: next to every bench row
                    nxclk_log();          // nxclocks
                    {
                        // nxpark: park policy counters per frame of this window (yield park / suspend wait), when on
                        static runtime::YieldPark::Stats last_y{};
                        static runtime::SuspendWait::Stats last_w{};
                        const runtime::YieldPark::Stats y = runtime::yield_park_global_stats();
                        const runtime::SuspendWait* sw_policy = runtime::CafeCoreinit::suspend_wait();
                        const runtime::SuspendWait::Stats w = sw_policy != nullptr ? sw_policy->stats() : runtime::SuspendWait::Stats{};
                        const double fr = bw.frames != 0 ? double(bw.frames) : 1.0;
                        if (y.yields != 0 || w.polls != 0)
                            nx::log("nxpark: %s swap=%llu yields_f=%.1f parks_f=%.1f mutex_wakes_f=%.1f event_wakes_f=%.1f "
                                    "susp_polls_f=%.1f susp_parks_f=%.1f change_wakes_f=%.1f timeouts_f=%.1f",
                                    bench_tag, static_cast<unsigned long long>(sw), double(y.yields - last_y.yields) / fr,
                                    double(y.parks - last_y.parks) / fr, double(y.early_wakes - last_y.early_wakes) / fr,
                                    double(y.event_wakes - last_y.event_wakes) / fr, double(w.polls - last_w.polls) / fr,
                                    double(w.parks - last_w.parks) / fr, double(w.change_wakes - last_w.change_wakes) / fr,
                                    double(w.timeouts - last_w.timeouts) / fr);
                        last_y = y;
                        last_w = w;
                    }
                    {
                        // nxspeed: host-independent present/composite counters per frame of this window
                        static nx::soft::Stats last_soft{};
                        static uint64_t last_downloads = 0, last_draws = 0;
                        const nx::soft::Stats now = nx::soft::g_stats;
                        const auto gst = nx_sdl_gpu_stats();
                        const double fr = bw.frames ? double(bw.frames) : 1.0;
                        nx::log("nxspeed: %s swap=%llu soft_kpx_f sampled=%.1f copy=%.1f cleared=%.1f clear_skipped=%.1f "
                                "downloads_f=%.2f gpu_draws_f=%.1f run_wall_ms_f=%.2f coop=%d",
                                bench_tag, static_cast<unsigned long long>(sw),
                                double(now.sampled_px - last_soft.sampled_px) / fr / 1000.0,
                                double(now.copy_px - last_soft.copy_px) / fr / 1000.0,
                                double(now.cleared_px - last_soft.cleared_px) / fr / 1000.0,
                                double(now.clear_skipped_px - last_soft.clear_skipped_px) / fr / 1000.0,
                                double(gst.downloads - last_downloads) / fr, double(gst.draws - last_draws) / fr,
                                run_wall_ms / fr, coop_ns != 0 ? 1 : 0);
                        // nxspeed2: GPU round trips per frame (NWIIU_NX_ASYNC_SUBMIT)
                        static NxGpuStats last_w{};
                        nx::log("nxspeed2: %s swap=%llu submits_f=%.1f idle_waits_f=%.2f fence_waits_f=%.2f "
                                "sdl_fence_waits_f=%.2f map_waits_f=%.2f inflight_max=%llu cycle_allocs=%llu",
                                bench_tag, static_cast<unsigned long long>(sw),
                                double(gst.submits - last_w.submits) / fr, double(gst.idle_waits - last_w.idle_waits) / fr,
                                double(gst.fence_waits - last_w.fence_waits) / fr,
                                double(gst.sdl_fence_waits - last_w.sdl_fence_waits) / fr,
                                double(gst.map_waits - last_w.map_waits) / fr,
                                static_cast<unsigned long long>(gst.inflight_max),
                                static_cast<unsigned long long>(gst.cycle_allocs));
                        if (gst.gpu_busy_spans != last_w.gpu_busy_spans) {  // nxsync NWIIU_NX_GPU_BUSY
                            const uint64_t busy = gst.gpu_busy_ns - last_w.gpu_busy_ns;
                            nx::log("nxsync: %s swap=%llu gpu_busy_ms_f=%.2f gpu_busy_pct=%.1f spans_f=%.1f wall_ms_f=%.2f",
                                    bench_tag, static_cast<unsigned long long>(sw), double(busy) / 1e6 / fr,
                                    nx::gpubusy::busy_pct(busy, bw.wall_ms),
                                    double(gst.gpu_busy_spans - last_w.gpu_busy_spans) / fr, bw.wall_ms / fr);
                        }
                        {   // nxgpu NWIIU_NX_GPU_PASS=1: per-pass GPU cost map, top rows of this bench window
                            static char pass_line[1536];
                            static char merged_line[1536];
                            static uint64_t last_counts[4]{};
                            auto& c = nwii::runtime::dynres::renderer_counts();
                            const uint64_t counts[4]{c.rt_snapshot.load(), c.depth_snapshot.load(), c.clears.load(), gst.barriers};
                            if (nx_sdl_gpu_pass_report(fr, 8, pass_line, sizeof pass_line, merged_line, sizeof merged_line)) {
                                nx::log("nxgpu: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw), pass_line);
                                nx::log("nxgpu2: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw), merged_line);
                                nx::log("nxgpu3: %s swap=%llu rt_snapshot_f=%.2f depth_snapshot_f=%.2f clears_f=%.2f "
                                        "barriers_f=%.1f samplers %s",
                                        bench_tag, static_cast<unsigned long long>(sw),
                                        double(counts[0] - last_counts[0]) / fr, double(counts[1] - last_counts[1]) / fr,
                                        double(counts[2] - last_counts[2]) / fr, double(counts[3] - last_counts[3]) / fr,
                                        nwii::nx::gpupass::samplers_line(gst.live_aniso).c_str());
                            }
                            std::copy(std::begin(counts), std::end(counts), last_counts);
                        }
                        {   // nxpredgate NWIIU_NX_PRED_CENSUS=1: uniform-predicate vectors per fragment shader
                            static char pred_lines[6144];
                            if (nx_sdl_gpu_pred_report(12, pred_lines, sizeof pred_lines)) {
                                for (char* line = pred_lines; *line != '\0';) {
                                    char* nl = std::strchr(line, '\n');
                                    if (nl != nullptr) *nl = '\0';
                                    nx::log("nxpred: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw), line);
                                    if (nl == nullptr) break;
                                    line = nl + 1;
                                }
                            }
                        }
                        last_w = gst;
                        if (const char* xc = std::getenv("NWIIU_NX_XFER_CACHED"); xc != nullptr && xc[0] != '0') {
                            static uint64_t last_xb = 0, last_xf = 0;  // nxxfer: cached upload flushes per frame
                            nx::log("nxxfer: %s swap=%llu flush_kb_f=%.1f flushes_f=%.2f", bench_tag,
                                    static_cast<unsigned long long>(sw),
                                    double(gst.xfer_flush_bytes - last_xb) / fr / 1024.0,
                                    double(gst.xfer_flushes - last_xf) / fr);
                            last_xb = gst.xfer_flush_bytes;
                            last_xf = gst.xfer_flushes;
                        }
                        // nxguest: lean-loop re-entries / exits by cause per frame (NWIIU_EXIT_CAUSES=1)
                        if (const char* ec = std::getenv("NWIIU_EXIT_CAUSES"); ec != nullptr && ec[0] == '1') {
                            static runtime::Executor::ExitCauses last_c{};
                            const auto c = runtime::Executor::exit_causes();
                            nx::log("nxguest: %s swap=%llu ret_f=%.0f ctr_f=%.0f after_import_f=%.0f other_f=%.0f "
                                    "imports_f=%.0f end_budget_f=%.0f end_other_f=%.0f bails_f=%.0f "
                                    "bail_ok_f=%.0f bail_untouched_f=%.0f bail_nofast_f=%.0f bail_nospan_f=%.0f bail_cross_f=%.0f bail_page=%05X "
                                    "dimport_f=%.0f dimport_miss_f=%.0f stale_entries_f=%.0f",
                                    bench_tag, static_cast<unsigned long long>(sw),
                                    double(c.ret - last_c.ret) / fr, double(c.ctr - last_c.ctr) / fr,
                                    double(c.after_import - last_c.after_import) / fr, double(c.other - last_c.other) / fr,
                                    double(c.imports - last_c.imports) / fr, double(c.end_budget - last_c.end_budget) / fr,
                                    double(c.end_other - last_c.end_other) / fr,
                                    double(c.bails - last_c.bails) / fr,
                                    double(c.bail_class[0] - last_c.bail_class[0]) / fr,
                                    double(c.bail_class[1] - last_c.bail_class[1]) / fr,
                                    double(c.bail_class[2] - last_c.bail_class[2]) / fr,
                                    double(c.bail_class[3] - last_c.bail_class[3]) / fr,
                                    double(c.bail_class[4] - last_c.bail_class[4]) / fr, c.bail_page,
                                    double(c.direct_imports - last_c.direct_imports) / fr,
                                    double(c.direct_misses - last_c.direct_misses) / fr,
                                    double(c.stale_entries - last_c.stale_entries) / fr);
                            last_c = c;
                        }
                        // nxover: guest accesses on the paged store's slow path per frame (NWIIU_GMEM_SLOW_CENSUS=1)
                        if (runtime::gmemcensus::enabled()) {
                            static runtime::gmemcensus::Snapshot last_g{};
                            nx::log("nxover: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw),
                                    runtime::gmemcensus::take_line(last_g, bw.frames).c_str());
                        }
                        if (runtime::waitsite::on()) {  // yoshiwaits: per-site waits (runtime/wait_sites.h)
                            static runtime::waitsite::Snapshot last_ws{};
                            runtime::feat::use(runtime::feat::wait_sites_lines);  // featlog evidence
                            nx::log("nxwait: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw),
                                    runtime::waitsite::take_line(last_ws, bw.frames, wait_site_base(), 10)
                                        .c_str());
                        }
                        {   // nxcnt: counted operations per frame (runtime/nx_count.h), every window
                            static runtime::cnt::Snapshot last_cnt{};
                            nx::log("nxcnt: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw),
                                    runtime::cnt::take_line(last_cnt, bw.frames).c_str());
                        }
                        // nxtouchfix: fault-mode slow-path cost per frame (fault-codegen images only)
                        if (runtime::fault::stats().sites != 0) {
                            static runtime::faultcensus::Snapshot last_fc{};
                            nx::log("nxfaultc: %s swap=%llu %s", bench_tag, static_cast<unsigned long long>(sw),
                                    runtime::faultcensus::take_line(last_fc, bw.frames).c_str());
                        }
                        last_soft = now;
                        last_downloads = gst.downloads;
                        last_draws = gst.draws;
                    }
                    bench_last_swap = sw; bench_start_tick = now_tick; bench_t_run = bench_t_present = 0;
                    bench_last_exec = executed; bench_last_draw_ns = draw_ns;
                    bench_last_disp = machine.executor().native_dispatch_count();
                    bench_last_fb = machine.executor().native_fallback_count();
                }
            }
            if (Clock::now() - last_beat > std::chrono::seconds(5)) {
                last_beat = Clock::now();
                feat_beat();  // featlog: nxfeat-use deltas; table at 60 s, summary every 60 s
                runtime::fallback_log::dump_now();  // nxperf: NWIIU_FALLBACK_LOG, rewritten every beat (a crash keeps it)
                m = nx::memory_totals();
                const nx::HeapInfo mi = nx::heap_info();  // nxrcpu: cached with NWIIU_RCPU_MALLINFO_S
                static unsigned long long last_dump_heap = 0;
                const auto gs = nx_sdl_gpu_stats();
                const auto ws = nx::window_stats();
                // nxmem: backend (phys/codemem/none), code-memory pieces, heap slab bytes held for the window
                // (backing = inside heap_arena: window bytes are heap bytes on the codemem backend).
                nx::log("nxm4: heap arena=%u MiB free_in_arena=%u MiB window_committed=%llu MiB window=%s/%s pieces=%llu "
                        "backing=%llu MiB granule=%lluK host_only=%llu/%llu MiB",
                        static_cast<unsigned>(mi.arena) >> 20, static_cast<unsigned>(mi.fordblks) >> 20,
                        static_cast<unsigned long long>(ws.committed_bytes >> 20),
                        ws.base == 0 ? "none" : (ws.codemem ? "codemem" : "phys"),
                        ws.on_touch ? "touch" : ws.hybrid ? "hybrid" : "map",
                        static_cast<unsigned long long>(ws.pieces),
                        static_cast<unsigned long long>(ws.backing_reserved >> 20),
                        static_cast<unsigned long long>(ws.granule >> 10),
                        static_cast<unsigned long long>(ws.host_only_committed >> 20),
                        static_cast<unsigned long long>(ws.host_only_bytes >> 20));
                g_cpu_test.report();  // nxcpuclk
                nxclk_log();          // nxclocks: applied configuration and clocks, every beat
                {
                    // pmwin: arena minus window backing, and the validate-time commit accounting (memory_commit.h).
                    const nx::WindowBudget wb{mi.arena, ws.backing_reserved};
                    const auto cs = runtime::arena_commit_stats();
                    nx::log("nxm4: pmwin nonwin=%llu MiB validate_commits=%llu validate=%llu MiB largest=%llu MiB "
                            "touch_commits=%llu check_only_skips=%llu skipped=%llu MiB",
                            (unsigned long long)(wb.non_window() >> 20), (unsigned long long)cs.validate_commits,
                            (unsigned long long)(cs.validate_bytes >> 20), (unsigned long long)(cs.largest_validate >> 20),
                            (unsigned long long)cs.touch_commits, (unsigned long long)cs.check_only_skips,
                            (unsigned long long)(cs.check_only_skipped_bytes >> 20));
                }
                nx::log("nxm4: pools MiB reserved/live img=%llu/%llu buf=%llu/%llu host=%llu/%llu code=%llu",
                        (unsigned long long)gs.image_reserved_mib, (unsigned long long)gs.image_live_mib,
                        (unsigned long long)gs.buffer_reserved_mib, (unsigned long long)gs.buffer_live_mib,
                        (unsigned long long)gs.host_reserved_mib, (unsigned long long)gs.host_live_mib,
                        (unsigned long long)gs.code_reserved_mib);
                if (static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20 >= last_dump_heap + 24) {
                    last_dump_heap = static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20;
                    nx::alloc_track_dump(8);
                }
                if (char al[360]; nx_sdl_audio_line(al, sizeof al)) {  // nxfix2: logged here, not from the pump thread
                    static uint64_t last_al = 0;
                    if (++last_al % 2 == 0) nx::log("%s", al);
                }
                if (mb_mode != mb::Mode::off) memgov_line("beat");
                if (const auto fs = runtime::fault::stats(); fs.sites != 0) {  // nxfault: unchecked-access aborts
                    nx::log("nxfault: sites=%llu aborts=%llu misses=%llu slow_reads=%llu slow_writes=%llu backed=%llu",
                            (unsigned long long)fs.sites, (unsigned long long)fs.hits, (unsigned long long)fs.misses,
                            (unsigned long long)fs.slow_reads, (unsigned long long)fs.slow_writes,
                            (unsigned long long)fs.touched);
                }
                {   // nxaudio: host AX mix-path time on the guest thread since the last beat (runtime/audio_cost.h)
                    static runtime::audiocost::Totals last_cost{};
                    static uint64_t last_cost_swap = 0;
                    const runtime::audiocost::Totals now_cost = runtime::audiocost::read();
                    const uint64_t sw = swaps();
                    if (now_cost.calls != last_cost.calls && sw > last_cost_swap) {
                        const auto r = runtime::audiocost::rate(last_cost, now_cost, sw - last_cost_swap);
                        nx::log("nxaudio: mix ms/swap=%.3f calls/swap=%.1f us/call=%.1f swaps=%llu", r.ms_per_swap,
                                r.calls_per_swap, r.us_per_call, static_cast<unsigned long long>(sw));
                    }
                    last_cost = now_cost;
                    last_cost_swap = sw;
                }
                {   // nxaudio3: adaptive device pacing (NWIIU_AUDIO_DEVICE_ADAPT=1) since the last beat
                    auto& st = runtime::audiopace::adapt_stats();
                    static uint64_t last_sw = 0, last_fr = 0;
                    const uint64_t sw = st.swaps.load(std::memory_order_relaxed);
                    const uint64_t fr = st.frames.load(std::memory_order_relaxed);
                    if (sw > last_sw)
                        nx::log("nxaudio3: adapt frames/swap=%.1f interval_est_ms=%u target_ms=%u queued_ms=%u transit_ms=%u swaps=%llu",
                                static_cast<double>(fr - last_fr) / static_cast<double>(sw - last_sw),
                                st.estimate_ms.load(std::memory_order_relaxed), st.target_ms.load(std::memory_order_relaxed),
                                st.queued_ms.load(std::memory_order_relaxed), st.transit_ms.load(std::memory_order_relaxed),
                                static_cast<unsigned long long>(sw));
                    last_sw = sw;
                    last_fr = fr;
                    // nxaudio4: direct service points (NWIIU_AUDIO_DIRECT=1) since the last beat
                    static uint64_t last_pt = 0, last_pf = 0;
                    const uint64_t pt = st.points.load(std::memory_order_relaxed);
                    const uint64_t pf = st.point_frames.load(std::memory_order_relaxed);
                    static uint64_t last_svc = 0;  // nxaudio5: host cost per service point
                    const uint64_t svc = st.service_ns.load(std::memory_order_relaxed);
                    // nxaudiofix: prod_x = AX audio made per wall second since the last line (1.00 = real time)
                    static std::chrono::steady_clock::time_point last_wall{};  // epoch = no previous line yet
                    const auto wall_now = std::chrono::steady_clock::now();
                    const double wall_s = last_wall.time_since_epoch().count() == 0
                        ? 0.0 : std::chrono::duration<double>(wall_now - last_wall).count();
                    last_wall = wall_now;
                    const double prod_x = wall_s > 0 ? static_cast<double>(pf - last_pf) * 0.003 / wall_s : 0.0;
                    if (pt > last_pt)
                        nx::log("nxaudio4: direct points=%llu frames/point=%.2f max_gap_ms=%u gap_est_ms=%u target_ms=%u queued_ms=%u ax_frames=%llu svc_us/pt=%.1f svc_ms=%.1f backlog_skips=%llu slow=%llu cb_defer=%llu prod_x=%.2f meter_drop_ms=%llu tick_skipped_ms=%llu",
                                static_cast<unsigned long long>(pt - last_pt),
                                static_cast<double>(pf - last_pf) / static_cast<double>(pt - last_pt),
                                st.max_gap_ms.exchange(0, std::memory_order_relaxed),
                                st.estimate_ms.load(std::memory_order_relaxed), st.target_ms.load(std::memory_order_relaxed),
                                st.queued_ms.load(std::memory_order_relaxed), static_cast<unsigned long long>(pf - last_pf),
                                static_cast<double>(svc - last_svc) / 1000.0 / static_cast<double>(pt - last_pt),
                                static_cast<double>(svc - last_svc) / 1e6,
                                static_cast<unsigned long long>(st.backlog_skips.load(std::memory_order_relaxed)),
                                static_cast<unsigned long long>(st.slow_entries.load(std::memory_order_relaxed)),
                                static_cast<unsigned long long>(st.skipped_cb.load(std::memory_order_relaxed)), prod_x,
                                static_cast<unsigned long long>(st.meter_drop_ms.load(std::memory_order_relaxed)),
                                static_cast<unsigned long long>(st.tick_skipped_ms.load(std::memory_order_relaxed)));
                    last_pt = pt;
                    last_pf = pf;
                    last_svc = svc;
                }
                nx::boot_markf("beat instr=%llu swaps=%llu", static_cast<unsigned long long>(executed),
                               static_cast<unsigned long long>(swaps()));
                nx::log("nxm1: beat instr=%llu swaps=%llu native=%llu fallback=%llu used=%llu MiB heap_in_use=%llu MiB",
                        static_cast<unsigned long long>(executed), static_cast<unsigned long long>(swaps()),
                        static_cast<unsigned long long>(machine.executor().native_dispatch_count()),
                        static_cast<unsigned long long>(machine.executor().native_fallback_count()),
                        static_cast<unsigned long long>(m.used >> 20),
                        static_cast<unsigned long long>(static_cast<unsigned>(mi.uordblks)) >> 20);
            }
            if (stop.category != runtime::StopCategory::instruction_budget) break;
            if (nx::selfbench::tick()) break;  // nxbench: report written
            if (exit_swap != 0 && swaps() >= exit_swap) {
                nx::log("nxm1: NWIIU_EXIT_SWAP %llu reached", static_cast<unsigned long long>(exit_swap));
                break;
            }
        }
        stop.instruction_count = executed;
        nx::log("nxm1: stop: %s", nwiiu::recomp::format_stop(stop).c_str());
        if (bench_file) std::fclose(bench_file);
        const auto samples = nx_sdl_take_samples();
        if (!samples.empty()) {
            if (FILE* f = std::fopen(NX_GAME_LOG "/presents.csv", "w")) {
                std::fprintf(f, "present,begin_tick,end_tick,direct,hz,trial,cmds,binds_saved,pushes_saved,bytes_saved,bytes_written\n");
                for (const auto& row : samples)
                    std::fprintf(f, "%llu,%llu,%llu,%u,%llu,%c,%llu,%llu,%llu,%llu,%llu\n", (unsigned long long)row.ordinal,
                            (unsigned long long)row.begin_tick, (unsigned long long)row.end_tick,
                            unsigned(row.direct), (unsigned long long)armGetSystemTickFreq(), row.trial,
                            (unsigned long long)row.commands, (unsigned long long)row.binds_saved,
                            (unsigned long long)row.pushes_saved, (unsigned long long)row.bytes_saved,
                            (unsigned long long)row.bytes_written);
                std::fclose(f);
            }
        }
        const auto stats = nx_sdl_gpu_stats();
        nx::log("nx: present=%llu sampled=%zu failed_pipelines=%llu shader_misses=%llu queue_errors=%llu",
                (unsigned long long)swaps(), samples.size(), (unsigned long long)stats.pipelines_failed,
                (unsigned long long)stats.shader_misses, (unsigned long long)stats.queue_errors);
        g_exit_code = (stop.category == runtime::StopCategory::guest_exit ||
                       stop.category == runtime::StopCategory::instruction_budget) ? 0 : 3;
    } catch (const std::exception& error) {
        nx::log("nxm1: ERROR %s", error.what());
        nx::boot_markf("title: ERROR %s", error.what());
        g_exit_code = 2;
    }
}

// nxaudio: an early process end used to leave no text (libstdc++'s terminate message goes to the buffered
// stderr.txt and abort() never flushes it). These marks reach the boot log + svcOutputDebugString (Ryujinx log).
std::atomic<bool> g_nxdone{false};
void on_terminate() {
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& x) {
            nx::boot_markf("FATAL std::terminate: exception escaped a thread/noexcept: %s", x.what());
        } catch (...) {
            nx::boot_mark("FATAL std::terminate: non-std exception escaped", true);
        }
    } else {
        nx::boot_mark("FATAL std::terminate without an exception (joinable std::thread destroyed?)", true);
    }
    std::fflush(stderr);
    std::abort();
}
// nxpgo (cmake/NwiiuNxRuntimeOpt.cmake, O2pgo gen): libgcov's writer. Weak: only an instrumented link pulls in libgcov,
// so in every other build the address is null and this is a no-op. The same source in gen and use builds keeps the
// profile of this file valid. Files land flat in sdmc:/nxport/gcda/ (names: cmake O2pgo); written before the log
// closes so a crash in the writer still leaves NXDONE unwritten (the run is then not a valid training run).
extern "C" void __gcov_dump(void) __attribute__((weak));
void pgo_dump() {
    if (&__gcov_dump == nullptr) return;
    // the gen build names its files /nxport/gcda/<mangled object path>.gcda (one flat directory, see the cmake)
    const int mk = mkdir("sdmc:/nxport/gcda", 0777);
    nx::log("nxpgo: gcov dump to sdmc:/nxport/gcda (mkdir %d)", mk);
    __gcov_dump();
    nx::log("nxpgo: gcov dump done");
}
void on_early_exit() {
    if (!g_nxdone.load()) nx::boot_mark("FATAL exit() called before NXDONE", true);
}
extern "C" void on_sigabrt(int) {
    if (!g_nxdone.load()) nx::boot_mark("FATAL abort() before NXDONE", true);
}
}  // namespace

int main(int argc, char** argv) {
    nx::boot_mark("main: entered (static constructors done)");
    std::set_terminate(on_terminate);
    std::signal(SIGABRT, on_sigabrt);
    std::atexit(on_early_exit);
    mkdir("sdmc:/nxport", 0777);
    mkdir("sdmc:" NX_GAME_ROOT, 0777);
    mkdir(NX_GAME_LOG, 0777);
    {   // best7x nxentrylog (nx/entry_logs.h): the previous run's logs move to sdmc:/nxport/runs/<its entry>/
        // pmcsb31: the previous run's title log moves with it; another title's entries archive as <slug>-<entry>.
        char prev[160] = {};
        if (FILE* f = std::fopen("sdmc:/nxport/entry.txt", "r")) {
            const size_t got = std::fread(prev, 1, sizeof prev - 1, f);
            prev[got] = '\0';
            std::fclose(f);
            const auto run = nx::entrylog::previous_run(prev);
            const std::string dir = "sdmc:/nxport/runs/" + run.dir;
            mkdir("sdmc:/nxport/runs", 0777);
            mkdir(dir.c_str(), 0777);
            for (const auto& name : run.files) {
                const std::string from = "sdmc:/nxport/" + name, to = dir + "/" + name;
                std::remove(to.c_str());
                std::rename(from.c_str(), to.c_str());
            }
        }
        if (FILE* f = std::fopen("sdmc:/nxport/entry.txt", "w")) {
            std::fputs(nx::entrylog::state_text(std::getenv("NWIIU_NX_ENTRY"), nx::title::slug()).c_str(), f);
            std::fclose(f);
        }
    }
    std::freopen("sdmc:/nxport/stdout.txt", "w", stdout);
    std::freopen("sdmc:/nxport/stderr.txt", "w", stderr);
    // nxpadref: 64 KiB buffers (few card writes); the sync thread commits them every second (hw11 lost the tail).
    std::setvbuf(stdout, nullptr, _IOFBF, 64 * 1024);
    std::setvbuf(stderr, nullptr, _IOFBF, 64 * 1024);
    std::remove("sdmc:/nxport/watchdog.txt");
    if (const char* o = std::getenv("NWIIU_NX_OVERLAY"); o != nullptr && o[0] == '1') {
        nx::overlay::enabled() = true;
        nx::overlay::store().set(0, "NativeU overlay on - waiting for the first guest frame");
    }
    nx::log_open(nx::title::log_file("log.txt").c_str());  // pmnx: <slug>_log.txt
    nx::boot_mark("main: stdout/stderr/log open");
    nx::log("nx: run=%016llx tick_hz=%llu", (unsigned long long)armGetSystemTick(),
            (unsigned long long)armGetSystemTickFreq());
    // nxperf: USB-C log stream for a Switch that is never on a network (laptop reader: tools/nxusb_log.py).
    if (const char* u = std::getenv("NWIIU_NX_USBLOG"); u != nullptr && u[0] == '1') {
        nx::log("nxperf: usb log channel %s", nx::log_usb_start() ? "started" : "FAILED (usbComms)");
        nx::boot_mark("main: usb log channel step done");
    }
    // nxperf: launched by `nxlink -s <nro>` (hbmenu netloader): stdout/stderr go to the laptop over Wi-Fi and every
    // log line is echoed there; the log file on the SD card is written either way.
    if (__nxlink_host.s_addr != 0 && __nxlink_host.s_addr != INADDR_NONE && R_SUCCEEDED(socketInitializeDefault())) {
        if (nxlinkStdio() >= 0) nx::log_echo(true);
    }
    // env.txt was read by the priority-101 constructor (nx_platform.cpp), before the profile constructor.
    const int env = nx::early_env_lines();
    if (nx::profile_line()[0] != '\0') nx::log("nxpicker: %s", nx::profile_line());
    {   // Which speed words this run has, so a card log proves what was tested.
        nwii::runtime::feat::QuietScope quiet;  // featlog: a log look-up, not a use
        std::string on;
        for (const char* n : {"NWIIU_NX_DRAW_DELTA_TEX", "NWIIU_NX_DRAW_DELTA_STATE", "NWIIU_NX_RESOLVE_AHEAD", "NWIIU_NX_RESOLVE_S2",
                              "NWIIU_NX_GX2_OFFGATE", "NWIIU_NX_IDLE_SPIN", "NWIIU_NX_IDLE_SPIN_W0", "NWIIU_NX_WAKE_LEAN",
                              "NWIIU_NX_WAKE_PRECISE", "NWIIU_WAKE_PRECISE",
                              "NWIIU_NX_UBLOCK_BIND", "NWIIU_NX_RSW_VIEW", "NWIIU_AUDIO_DIRECT", "NWIIU_AUDIO_DIRECT_TICK", "NWIIU_PACE_LATE_SKIP", "NWIIU_NX_CADENCE",
                              "NWIIU_VSYNC_GRACE_US", "NWIIU_NX_PAK", "NWIIU_NX_CPU_TEST_MHZ", "NWIIU_NX_MEM_BOOST",
                               "NWIIU_NX_GPU_MHZ", "NWIIU_NX_GPU_TEST_MHZ", "NWIIU_NX_SCAN_NEON",
                               "NWIIU_NX_DL_FASTLANE", "NWIIU_NX_GEN_STATS", "NWIIU_SNAP_SKIP_TIMER", "NWIIU_NX_FAST_CLOCK",
                               "NWIIU_NX_SCAN_MEMO", "NWIIU_NX_CAP_CENSUS", "NWIIU_NX_SNAPSPAN", "NWIIU_NX_READ32_CENSUS",
                               "NWIIU_NX_RENDER_DIET", "NWIIU_NX_DRAW_VIS", "NWIIU_NX_DRAW_CULL", "NWIIU_NX_CTX_HOST_KEEP",
                               "NWIIU_NX_PRED_CENSUS", "NWIIU_NX_BLOCK_CENSUS", "NWIIU_RT_SCALE", "NWIIU_NX_RENDER_SCALE",
                               "NWIIU_NX_UI_NATIVE", "NWIIU_NX_HW_ALPHA",
                               "NWIIU_NX_TIMED_PARK", "NWIIU_NX_PARK_WORD",
                               "NWIIU_NX_UNIFORM_REGSPAN", "NWIIU_NX_RSW_VIEW",
                               "NWIIU_NX_ALPHA_FOLD", "NWIIU_NX_EZ_CENSUS",
                               "NWIIU_NX_PRED_VARIANTS", "NWIIU_NX_IMPORT_SLOTS", "NWIIU_NX_AX_UNGATED", "NWIIU_NX_RENDER_BOUND",
                               "NWIIU_NX_MP_UNGATED", "NWIIU_NX_ROUND_SKIP"}) {
            const char* v = std::getenv(n);
            if (v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0')) on += std::string(" ") + n + "=" + v;
        }
        nx::log("nxspeed-words:%s", on.empty() ? " none" : on.c_str());
    }
    nwii::runtime::feat::report(feat_emit, "boot", true);  // featlog: every word, source, decision (after the profile)
    if (nwii::runtime::fastclock::on())  // nxcapdiet NWIIU_NX_FAST_CLOCK: the raw tick agrees with steady_clock
        nx::log("nxclk: fast-steady delta_ns=%lld offset_ns=%lld freq=%llu",
                static_cast<long long>(nwii::runtime::fastclock::delta_ns()),
                static_cast<long long>(nwii::runtime::fastclock::state().offset.load()),
                static_cast<unsigned long long>(nwii::runtime::fastclock::frequency()));
    if (const char* p = std::getenv("NWIIU_PROFILE")) {
        nx::log("nxm2: NWIIU_PROFILE=%s NWIIU_DL_PATCH_SHADERS=%s (profile applied at start-up)", p,
                std::getenv("NWIIU_DL_PATCH_SHADERS") ? std::getenv("NWIIU_DL_PATCH_SHADERS") : "(unset)");
    }
    const auto m = nx::memory_totals();
    nx::log("nxm1: NativeU on Horizon, build " __DATE__ " " __TIME__ "; env lines=%d; mem total=%llu MiB used=%llu MiB "
            "alias=%llu MiB sysres=%llu KiB",
            env, static_cast<unsigned long long>(m.total >> 20), static_cast<unsigned long long>(m.used >> 20),
            static_cast<unsigned long long>(m.alias_region >> 20),
            static_cast<unsigned long long>(m.system_resource >> 10));
    nx::boot_mark("main: first log line written", true);
    // nxscalectl: the render-scale controller reads the shim's GPU busy time
    nwii::runtime::dynres::busy_source().store(+[] { return nx_sdl_gpu_stats().gpu_busy_ns; });
    nx::install_thread_roles();  // nxspeed: NWIIU_NX_CORES
    // nxabwifi NWIIU_NX_ABSRV=1: LAN A/B server (after the core probe; thread CPU census on for the stats lines)
    // nxnetdbg: NWIIU_NX_NETDBG=1 implies the server (log mirror + read-only peek/watch on the same connection)
    if (const char* a = std::getenv("NWIIU_NX_ABSRV"); (a != nullptr && a[0] == '1') || nx::netdbg_word()) {
        setenv("NWIIU_NX_THREAD_CPU", "1", 0);
        nx::absrv_start();
    }
    nx::count_wraps_enable();    // nxcnt: from here thread-local storage is set up
    if (nx::fast_tls_word()) {  // nxmainrt: nxcnt block + render-role test without a TLS call (runtime/fast_tls.h)
        const bool cnt_fast = runtime::cnt::enable_fast_slot();
        nx::fast_tls_role_enable();
        nx::log("nxfasttls: NWIIU_NX_FAST_TLS=1 nxcnt slot %d%s, render role by thread key",
                runtime::cnt::g_fast_slot.load(std::memory_order_relaxed),
                cnt_fast ? "" : " (REFUSED: thread_local path)");
    }
    // nxswhd49 NWIIU_NX_FAST_TLS2=1: more per-call TLS reads through inline libnx slots (runtime/fast_tls.h):
    // wgen::Map bump statistics (every DCFlush / memwrite / dczero bump).
    if (runtime::tpcensus::flag_from(std::getenv("NWIIU_NX_FAST_TLS2"))) {
        const bool wg = runtime::wgen::enable_fast_stats();
        const bool ec = runtime::execcount::enable_fast_slot();
        const bool mc = runtime::enable_fast_map_cache();
        nx::log("nxfasttls2: NWIIU_NX_FAST_TLS2=1 slots wgen=%d exec=%d mapcache=%d%s",
                runtime::wgen::fast_stat_slot().load(), runtime::execcount::fast_slot().load(),
                runtime::g_map_cache_slot.load(), (wg && ec && mc) ? "" : " (REFUSED some: thread_local path)");
    }
    // nxswhd49 NWIIU_NX_SLICE_BATCH=1: run_slice end publishes its shared counters every 64 slices (exec_counters.h)
    if (runtime::tpcensus::flag_from(std::getenv("NWIIU_NX_SLICE_BATCH"))) {
        runtime::execcount::batch_on().store(true, std::memory_order_relaxed);
        nx::log("nxslicebatch: NWIIU_NX_SLICE_BATCH=1 publish every %u slices", runtime::execcount::kBatchSlices);
    }
    // nxswhd49 NWIIU_NX_TP_CENSUS=1: thread_local reads per census role (runtime/tp_census.h, nx_tp_wrap.cpp)
    if (runtime::tpcensus::flag_from(std::getenv("NWIIU_NX_TP_CENSUS"))) {
        const bool ok = runtime::tpcensus::enable(true);
        nx::log("nxtp: NWIIU_NX_TP_CENSUS=1 slot %d%s anchor=%p", runtime::tpcensus::g_slot,
                ok ? "" : " (REFUSED: no TLS slot)", reinterpret_cast<void*>(&runtime::tpcensus::nwii_tpc_sample));
    }
    nwii::runtime::waitsite::init_from_env();  // yoshiwaits NWIIU_NX_WAIT_SITES (wrappers read it from here on)
    if (nwii::runtime::waitsite::on())
        nx::log("nxwait: NWIIU_NX_WAIT_SITES=1 per-site wait counters on (nxwait: line per bench window)");
    if (!nx::selfbench::arm(argc, argv, kRoot.c_str())) {  // nxbench: NWIIU_NX_BENCH (before the guest thread)
        g_nxdone = true;  // this launch only starts the chain's first entry
        nx::log("nxm1: NXDONE exit=0 (bench chain)");
        nx::log_close();
        return 0;
    }
    {   // nxslow: CPU clock words
        g_boost.requested = nwii::nx::clockplan::flag_on(std::getenv("NWIIU_NX_BOOST_LOAD"));
        const uint32_t test_mhz = nwii::nx::cputest::parse_mhz(std::getenv("NWIIU_NX_CPU_TEST_MHZ"));  // nxcpuclk
        const uint32_t plain_hz = nwii::nx::clockplan::parse_cpu_mhz(std::getenv("NWIIU_NX_CPU_MHZ"));
        if (const uint32_t hz = nwii::nx::cputest::plain_word_mhz_hz(test_mhz, plain_hz); hz != 0)
            g_cpu_clock.start(hz);
        else if (const char* v = std::getenv("NWIIU_NX_CPU_MHZ"); test_mhz == 0 && v != nullptr && v[0] != '\0') {
            nx::boot_markf("cpu: NWIIU_NX_CPU_MHZ=%s is not a stock rate (1020..1785): clock unchanged", v);
            nwii::runtime::feat::ignore("NWIIU_NX_CPU_MHZ", "not a stock rate (1020..1785)");  // featlog
        }
        if (test_mhz != 0) g_cpu_test.start(test_mhz);
        if (const int lb = nwii::nx::clockplan::parse_load_boost(std::getenv("NWIIU_NX_LOAD_BOOST")); lb != 0) {
            g_lboost.enabled = true;
            g_lboost.gap_mode = lb == 2;
            if (const char* g = std::getenv("NWIIU_NX_LOAD_BOOST_GAP_MS"); g != nullptr && std::atoi(g) >= 50)
                g_lboost.gap_ms = static_cast<uint64_t>(std::atoi(g));
            g_boost.requested = false;  // the load boost covers the boot too
            appletHook(&g_boost_cookie, load_boost_applet_hook, nullptr);
            g_boost_hooked = true;
            nx::boot_markf("LOAD-BOOST armed (mode %d, gap >= %llu ms and 4x median frame, cap %llu s, cooldown %llu s; hos>=7.0: %d)", lb,
                           static_cast<unsigned long long>(g_lboost.gap_ms),
                           static_cast<unsigned long long>(nwii::nx::clockplan::kBoostMaxMs / 1000),
                           static_cast<unsigned long long>(nwii::nx::clockplan::kBoostCooldownMs / 1000),
                           hosversionAtLeast(7, 0, 0) ? 1 : 0);
        }
        clocks_step(0);
        if (g_lboost.enabled) {
            // prio 0x2A (above the guest's 0x2C, like the watchdog), any core
            const Result trc = threadCreate(&g_boost_timer, boost_timer_main, nullptr, nullptr, 0x10000, 0x2A, -2);
            g_boost_timer_on = R_SUCCEEDED(trc) && R_SUCCEEDED(threadStart(&g_boost_timer));
            nx::boot_markf("LOAD-BOOST timer thread %s rc=0x%x (50 ms; runs through no-present stalls)",
                           g_boost_timer_on ? "on" : "FAILED (swap-loop fallback)", trc);
        }
        std::atexit(clocks_stop);
    }
    gpu_boost_start();  // nxbest3: NWIIU_NX_GPU_BOOST
    gpu_test_start();   // best7x: NWIIU_NX_GPU_TEST_MHZ (test only)
    gpu_hold_start();   // nxclocks: NWIIU_NX_GPU_MHZ / _WHEN
    nxclk_log();        // nxclocks: what runs from the start, words on or off
    if (nx::membench_run_from_env()) {  // nxdrawfast NWIIU_NX_MEMBENCH=exit: deko3d small-copy bench, then end
        g_nxdone = true;
        clocks_stop();
        gpu_test_stop();
        nx::log("nxm1: NXDONE exit=0 (membench)");
        nx::boot_mark("main: NXDONE exit=0 (membench)");
        nx::log_close();
        return 0;
    }
    nx::boot_mark("main: thread roles installed; creating guest thread (16 MiB stack)");
    // The guest runs on its own thread with a large stack: recompiled code nests host calls deeply.
    Thread thread;
    const size_t stack = size_t{16} << 20;
    Result rc = threadCreate(&thread, run_title, nullptr, nullptr, stack, 0x2C, -2);
    if (R_SUCCEEDED(rc)) rc = threadStart(&thread);
    if (R_FAILED(rc)) {
        nx::log("nxm1: threadCreate failed 0x%x", rc);
        return 1;
    }
    nx::boot_mark("main: guest thread started");
    threadWaitForExit(&thread);
    g_nxdone = true;  // nxaudio: a normal end from here on (no early-exit mark)
    threadClose(&thread);
    clocks_stop();  // nxslow: the stock clock back before the process ends (nxclocks: and the configuration)
    gpu_test_stop();
    nx::sd_model_report("exit");
    nwii::runtime::feat::report(feat_emit, "exit", true);  // featlog
    pgo_dump();  // nxpgo: O2pgo gen builds only (weak symbol, no-op elsewhere)
    nx::log("nxm1: NXDONE exit=%d", g_exit_code.load());
    nx::boot_markf("main: NXDONE exit=%d", g_exit_code.load());
    nx::log_close();
    return g_exit_code.load();
}
