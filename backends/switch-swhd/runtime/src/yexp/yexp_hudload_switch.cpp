// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base, licence TBD by USER) The console side of yexp_hudload.h. The kernel gives a core's idle ticks only to a
// thread on that core (libnx InfoType_IdleTickCount), so each core the program may use has its own sampler thread that
// sleeps and reads twice a second. The first one also reads the GPU clock and the GPU's own load counter (both service
// calls, so not on the render thread).
#ifdef __SWITCH__
#include <switch.h>
#include <atomic>
#include <cstdlib>
#include "../runtime.h"
#include "yexp_hudload.h"
#include "yexp_stats.h"

namespace yexp {
uint32_t gpu_clock_read_hz();  // yexp_clock_switch.cpp

namespace hud {
namespace {
constexpr int kCores = 4;
std::atomic<int> g_core[kCores] = {-1, -1, -1, -1};  // permille
std::atomic<bool> g_fallback{false}, g_stop{false};
std::atomic<int> g_mhz10{-1}, g_util{-1};  // 0.1 MHz, permille
Thread g_thread[kCores];
bool g_running[kCores] = {};
bool g_started = false;
Mutex g_startMu;  // start() on the render thread, stop() on the way out (main thread)

// NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD (the Tegra driver's load in permille, what the console's status overlays show)
struct PmuLoad {
    u32 fd = 0;
    bool open = false;
    void start() {
        if (R_FAILED(nvInitialize())) return;
        const Result rc = nvOpen(&fd, "/dev/nvhost-ctrl-gpu");
        if (R_FAILED(rc)) {
            LOG("[hud] GPU load counter: not opened (rc 0x%x)", rc);
            nvExit();
            return;
        }
        open = true;
    }
    int read() {
        if (!open) return -1;
        u32 v = 0;
        const Result rc = nvIoctl(fd, _NV_IOR(0x47, 0x15, u32), &v);
        if (R_FAILED(rc) || v > 1000) {
            LOG("[hud] GPU load counter: not readable (rc 0x%x, value %u): no GPU UTIL line", rc, v);
            stop();
            return -1;
        }
        return int(v);
    }
    void stop() {
        if (!open) return;
        nvClose(fd);
        nvExit();
        open = false;
    }
};

void sample(void* arg) {
    const int core = int(reinterpret_cast<uintptr_t>(arg));
    const bool services = core == 0 && !getenv("YEXP_NO_PCV");  // the emulator has neither
    PmuLoad pmu;
    const char* e = getenv("YEXP_HUD_LOAD_PMU");  // =0: the load counter is left alone
    if (services && !(e && *e == '0')) pmu.start();
    u64 prevIdle = 0, prevTick = 0, prevRun = 0;
    bool idleOk = R_SUCCEEDED(svcGetInfo(&prevIdle, InfoType_IdleTickCount, INVALID_HANDLE, u64(core)));
    if (!idleOk) {
        LOG("[hud] core %d: no idle tick counter: our own threads' run time instead", core);
        g_fallback = true;
        prevRun = own_ticks_on_core(core);
    }
    prevTick = armGetSystemTick();
    double shown = -1, util = -1;
    int utilSum = 0, utilN = 0;
    while (!g_stop.load()) {
        for (int i = 0; i < 5 && !g_stop.load(); i++) {
            svcSleepThread(100'000'000ll);
            const int u = pmu.read();
            if (u >= 0) utilSum += u, utilN++;
        }
        if (g_stop.load()) break;
        u64 v = 0;
        int busy = -1;
        if (idleOk) {
            const bool got = R_SUCCEEDED(svcGetInfo(&v, InfoType_IdleTickCount, INVALID_HANDLE, u64(core)));
            const u64 tick = armGetSystemTick();
            if (got) {
                busy = busy_from_idle(prevIdle, v, prevTick, tick);
                prevIdle = v;
                prevTick = tick;
            }
        } else {
            v = own_ticks_on_core(core);
            const u64 tick = armGetSystemTick();
            busy = busy_from_run(prevRun, v, prevTick, tick);
            prevRun = v;
            prevTick = tick;
        }
        shown = smooth(shown, double(busy));
        g_core[core] = shown < 0 ? -1 : int(shown + 0.5);
        if (core == 0) {
            const uint32_t hz = services ? gpu_clock_read_hz() : 0;
            g_mhz10 = hz ? int(hz / 100'000) : -1;
            util = utilN ? smooth(util, double(utilSum) / utilN) : -1;
            g_util = util < 0 ? -1 : int(util + 0.5);
            utilSum = utilN = 0;
        }
    }
    pmu.stop();
}
}  // namespace

bool enabled() {
    static const bool on = parse_on(getenv("YEXP_HUD_LOAD"));
    return on;
}

void start() {
    if (!enabled()) return;
    mutexLock(&g_startMu);
    if (g_started || g_stop.load()) {
        mutexUnlock(&g_startMu);
        return;
    }
    g_started = true;
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) mask = 7;
    for (int c = 0; c < kCores; c++) {
        if (!(mask >> c & 1)) continue;
        // above the game's threads (0x2C), so a read comes on time; it runs for microseconds
        Result rc = threadCreate(&g_thread[c], sample, reinterpret_cast<void*>(uintptr_t(c)), nullptr, 16 * 1024, 0x2B, c);
        if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&g_thread[c]))) threadClose(&g_thread[c]);
        g_running[c] = R_SUCCEEDED(rc);
        if (R_FAILED(rc)) LOG("[hud] core %d: no sampler thread (rc 0x%x)", c, rc);
    }
    mutexUnlock(&g_startMu);
    LOG("[hud] YEXP_HUD_LOAD: on, core mask 0x%llx", (unsigned long long)mask);
}

void stop() {
    g_stop = true;
    mutexLock(&g_startMu);
    for (int c = 0; c < kCores; c++) {
        if (!g_running[c]) continue;
        threadWaitForExit(&g_thread[c]);
        threadClose(&g_thread[c]);
        g_running[c] = false;
    }
    mutexUnlock(&g_startMu);
}

void fill(Values& v) {
    for (int c = 0; c < kCores; c++) {
        const int p = g_core[c].load();
        v.core[c] = p < 0 ? -1 : p / 10.0;
    }
    v.coreFallback = g_fallback.load();
    const int mhz = g_mhz10.load(), util = g_util.load();
    v.gpuMhz = mhz < 0 ? -1 : mhz / 10.0;
    v.gpuUtilPct = util < 0 ? -1 : util / 10.0;
}
}  // namespace hud
}  // namespace yexp
#endif
