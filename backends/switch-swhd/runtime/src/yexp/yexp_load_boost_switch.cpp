// SPDX-License-Identifier: MPL-2.0
// (swhd-base port, MPL-2.0) YEXP_LOAD_BOOST (yexp_load_boost.h has the words and the rule): a 50 ms timer
// thread steps the state machine from the game's swap count and calls appletSetCpuBoostMode. The main loop cannot do it:
// it is blocked exactly while a load stalls the frames. Normal at focus loss (applet hook) and on the way out
// (yexp_exit_switch.cpp calls load_boost_stop before the threads are paused). Ported from NativeU nx_main.cpp (ours).
// With YEXP_GPU_MHZ (its hold, every 2 s) the GPU clock may be set back during a boost; the CPU boost stays.
#ifdef __SWITCH__
#include <switch.h>

#include <atomic>
#include <cstdlib>
#include <mutex>

#include "../runtime.h"
#include "../gfx/renderer.h"
#include "yexp_home.h"
#include "yexp_load_boost.h"

namespace yexp {
namespace {
namespace lb = yexp::loadboost;
std::mutex g_mx;  // g_lb + the applet call, between the timer and the applet hook
lb::LoadBoost g_lb;
std::atomic<bool> g_stop{false};
Thread g_thread;
bool g_thread_on = false;
AppletHookCookie g_cookie;

uint64_t now_ms() { return armTicksToNs(armGetSystemTick()) / 1'000'000ull; }

void step_locked() {
    const uint64_t now = now_ms();
    const uint64_t swaps = render::frame_count();
    g_lb.note_presents(now, swaps);
    const int d = g_lb.step(now, false, swaps);
    if (d == 0) return;
    const Result rc = appletSetCpuBoostMode(d > 0 ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
    g_lb.applied(d, R_SUCCEEDED(rc), now);
    LOG("[boost] %s%s swap %llu rc 0x%x transitions %llu caps %llu threshold %llu ms%s", d > 0 ? "FastLoad on" : "off",
        d > 0 ? (g_lb.boot_done ? " (no frame: load stall)" : " (boot)") : "", (unsigned long long)swaps, rc,
        (unsigned long long)g_lb.transitions, (unsigned long long)g_lb.caps, (unsigned long long)g_lb.stall_threshold(),
        g_lb.enabled ? "" : " (giving up: the call keeps failing)");
}

void timer(void*) {
    while (!g_stop.load()) {
        {
            std::lock_guard<std::mutex> lk(g_mx);
            step_locked();
        }
        svcSleepThread(50'000'000ll);
    }
}

void hook(AppletHookType type, void*) {
    std::lock_guard<std::mutex> lk(g_mx);
    if (type == AppletHookType_OnFocusState) {
        if (appletGetFocusState() == AppletFocusState_InFocus) {
            g_lb.resume();
        } else {
            g_lb.suspend();
            if (g_lb.on) {
                appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
                g_lb.on = false;
            }
        }
    } else if (type == AppletHookType_OnExitRequest) {
        g_lb.suspend();
        if (g_lb.on) {
            appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
            g_lb.on = false;
        }
    }
}
}  // namespace

uint64_t load_boost_epoch() {
    std::lock_guard<std::mutex> lk(g_mx);
    return lb::boost_epoch(g_lb.transitions, g_lb.on);
}

uint64_t load_boost_unless_on_epoch(void (*fn)(void*, uint64_t), void* arg) {
    std::lock_guard<std::mutex> lk(g_mx);
    const uint64_t epoch = lb::boost_epoch(g_lb.transitions, g_lb.on);
    if (lb::hold_may_set(g_lb.on)) fn(arg, epoch);
    return epoch;
}

uint64_t load_boost_unless_on(void (*fn)(void*), void* arg) {
    std::lock_guard<std::mutex> lk(g_mx);  // the timer and the applet hook change the mode under this lock
    if (lb::hold_may_set(g_lb.on)) fn(arg);
    return lb::boost_epoch(g_lb.transitions, g_lb.on);
}

void load_boost_start() {
    const char* e = getenv("YEXP_LOAD_BOOST");
    const int mode = lb::parse_load_boost(e);
    if (!mode) return;
    g_lb.enabled = true;
    g_lb.gap_mode = mode == 2;
    if (const char* g = getenv("YEXP_LOAD_BOOST_GAP_MS"); g && *g) {
        const unsigned long v = strtoul(g, nullptr, 10);
        if (v >= 250 && v <= 10000) g_lb.gap_ms = v;
    }
    appletHook(&g_cookie, hook, nullptr);
    g_thread_on = R_SUCCEEDED(threadCreate(&g_thread, timer, nullptr, nullptr, 0x4000, 0x2C, -2)) &&
                  R_SUCCEEDED(threadStart(&g_thread));
    LOG("[boost] YEXP_LOAD_BOOST=%d: FastLoad while %s (gap floor %llu ms, cap %llu s on / %llu s off)%s", mode,
        mode == 2 ? "booting and while no frame comes" : "booting", (unsigned long long)g_lb.gap_ms,
        (unsigned long long)(lb::kBoostMaxMs / 1000), (unsigned long long)(lb::kBoostCooldownMs / 1000),
        g_thread_on ? "" : ": NO timer thread, off");
}

// leave_on_main, before the other threads are paused: Normal, no more boosts (the timer is paused with the others)
void load_boost_stop() {
    if (!g_thread_on) return;
    g_stop.store(true);
    // bounded: this is the crash path too, and a thread that faulted or hangs under the lock must not stop the way out
    std::unique_lock<std::mutex> lk(g_mx, std::defer_lock);
    for (int i = 0; i < 100 && !lk.try_lock(); i++) svcSleepThread(5'000'000ll);
    g_lb.suspend();
    const Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
    g_lb.on = false;
    LOG("[boost] off (the way out) rc 0x%x transitions %llu", rc, (unsigned long long)g_lb.transitions);
}
}  // namespace yexp
#endif  // __SWITCH__
