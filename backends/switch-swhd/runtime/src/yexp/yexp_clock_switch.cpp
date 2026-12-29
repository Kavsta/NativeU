// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) YEXP_GPU_MHZ=<n>: the GPU held at n MHz, an official Erista step only (yexp_keys.h: 76.8 ... 768.0;
// 384.0 = the handheld clock compared at, 460.8 = the handheld top; decimals as written, "460.8"). Anything else
// is refused with a log line (yexp30fix: whole MHz only before, so 460.8 became 460 000 000 Hz, not a step). Set through clkrst (HOS 8+) or pcv, as NativeU's NWIIU_NX_GPU_TEST_MHZ does, and set again every 2 s
// (a performance profile change resets it). The clock read before is put back when the program leaves. Off without the
// word; skipped on the emulator (YEXP_NO_PCV), which has no clock service.
#ifdef __SWITCH__
#include <switch.h>
#include <atomic>
#include <cstdlib>
#include "../runtime.h"
#include "yexp_home.h"
#include "yexp_keys.h"
#include "yexp_load_boost.h"

namespace yexp {
namespace {
std::atomic<uint32_t> g_want{0}, g_saved{0};  // kHz, Hz
std::atomic<bool> g_stop{false};
Thread g_thread;

Result gpu_rate(uint32_t* get, uint32_t set) {
    Result rc;
    if (hosversionAtLeast(8, 0, 0)) {
        if (R_FAILED(rc = clkrstInitialize())) return rc;
        ClkrstSession s{};
        if (R_SUCCEEDED(rc = clkrstOpenSession(&s, PcvModuleId_GPU, 3))) {
            rc = get ? clkrstGetClockRate(&s, get) : clkrstSetClockRate(&s, set);
            clkrstCloseSession(&s);
        }
        clkrstExit();
        return rc;
    }
    if (R_FAILED(rc = pcvInitialize())) return rc;
    rc = get ? pcvGetClockRate(PcvModule_GPU, get) : pcvSetClockRate(PcvModule_GPU, set);
    pcvExit();
    return rc;
}

void set_held(void* p) {
    Result& last = *static_cast<Result*>(p);
    const Result rc = gpu_rate(nullptr, g_want.load() * 1000u);
    if (rc != last) {
        uint32_t now = 0;
        gpu_rate(&now, 0);
        LOG("[clk] GPU set %u kHz: rc 0x%x, read %u kHz", g_want.load(), rc, now / 1000);
        last = rc;
    }
}

void hold(void*) {
    Result last = ~0u;
    while (!g_stop.load()) {
        const uint64_t epoch = load_boost_unless_on(set_held, &last);  // (swhd-base port) not during YEXP_LOAD_BOOST
        for (int i = 0; !g_stop.load() && !loadboost::hold_wait_over(i, load_boost_epoch(), epoch); i++)
            svcSleepThread(100'000'000ll);
    }
}
}  // namespace

// the GPU's clock now, 0 when it cannot be read (the load overlay, yexp_hudload_switch.cpp)
uint32_t gpu_clock_read_hz() {
    uint32_t hz = 0;
    return R_SUCCEEDED(gpu_rate(&hz, 0)) ? hz : 0;
}

void gpu_clock_start() {
    const char* e = getenv("YEXP_GPU_MHZ");
    if (!e || !*e) return;
    const uint32_t khz = keys::gpu_step_khz(e);
    if (!khz) {
        LOG("[clk] YEXP_GPU_MHZ=%s refused: not an official Erista GPU step (76.8 153.6 230.4 307.2 384.0 460.8 537.6 614.4 "
            "691.2 768.0 MHz); the clock is left alone", e);
        return;
    }
    if (getenv("YEXP_NO_PCV")) {
        LOG("[clk] YEXP_GPU_MHZ=%s (%u kHz): skipped (emulator, no clock service)", e, khz);
        return;
    }
    g_want = khz;
    uint32_t before = 0;
    const Result rc = gpu_rate(&before, 0);
    if (R_FAILED(rc) || !before) {
        LOG("[clk] YEXP_GPU_MHZ=%u kHz: the GPU clock cannot be read (rc 0x%x): not set", khz, rc);
        g_want = 0;
        return;
    }
    g_saved = before;
    LOG("[clk] GPU read %u kHz; holding %u kHz (put back when the program leaves)", before / 1000, khz);
    if (R_SUCCEEDED(threadCreate(&g_thread, hold, nullptr, nullptr, 16 * 1024, 0x2C, -2))) threadStart(&g_thread);
}

// on the way out, before any thread is paused (its own thread stops setting it first)
void gpu_clock_restore() {
    if (!g_want.load()) return;
    g_stop = true;
    svcSleepThread(150'000'000ll);  // (it looks at the flag every 100 ms)
    const Result rc = gpu_rate(nullptr, g_saved.load());
    uint32_t now = 0;
    gpu_rate(&now, 0);
    log_msg("[clk] GPU put back to %u kHz: rc 0x%x, read %u kHz", g_saved.load() / 1000, rc, now / 1000);
    g_want = 0;
}
}  // namespace yexp
#endif
