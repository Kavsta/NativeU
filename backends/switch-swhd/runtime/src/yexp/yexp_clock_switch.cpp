// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (base/p8) + YEXP_CPU_MHZ=<1020|1224|1581> (test arms), the same way; see cpu_clock_word.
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
#include "clock_ownership.h"
#include "yexp_load_boost.h"

namespace yexp {
namespace {
std::atomic<uint32_t> g_want{0}, g_saved{0};  // kHz, Hz
std::atomic<uint32_t> g_cpuWant{0}, g_cpuSaved{0};  // (base/p8) YEXP_CPU_MHZ: kHz, Hz
std::atomic<bool> g_stop{false};
Thread g_thread;
bool g_threadStarted = false;

Result clock_rate(bool cpu, uint32_t* get, uint32_t set) {
    Result rc;
    if (hosversionAtLeast(8, 0, 0)) {
        if (R_FAILED(rc = clkrstInitialize())) return rc;
        ClkrstSession s{};
        if (R_SUCCEEDED(rc = clkrstOpenSession(&s, cpu ? PcvModuleId_CpuBus : PcvModuleId_GPU, 3))) {
            rc = get ? clkrstGetClockRate(&s, get) : clkrstSetClockRate(&s, set);
            clkrstCloseSession(&s);
        }
        clkrstExit();
        return rc;
    }
    if (R_FAILED(rc = pcvInitialize())) return rc;
    const PcvModule m = cpu ? PcvModule_CpuBus : PcvModule_GPU;
    rc = get ? pcvGetClockRate(m, get) : pcvSetClockRate(m, set);
    pcvExit();
    return rc;
}
Result gpu_rate(uint32_t* get, uint32_t set) { return clock_rate(false, get, set); }
Result cpu_rate(uint32_t* get, uint32_t set) { return clock_rate(true, get, set); }

struct Last {
    Result gpu = ~0u, cpu = ~0u;
    clockownership::Lease gpuLease, cpuLease;
};
bool exclusive_clocks() {
    static const bool exclusive = [] {
        const char* p = getenv("YEXP_CLOCK_EXCLUSIVE");
        return p && p[0] == '1' && p[1] == 0;
    }();
    return exclusive;
}
void hold_one(bool cpu, std::atomic<uint32_t>& requested, Result& previous,
              clockownership::Lease& lease, uint64_t epoch) {
    const uint32_t want = requested.load();
    if (!want) return;
    uint32_t current = 0;
    const Result read = clock_rate(cpu, &current, 0);
    if (lease.external_change(current, R_SUCCEEDED(read), want * 1000u,
                              epoch, exclusive_clocks())) {
        LOG("[clk] %s external rate %u kHz replaced our %u kHz request; releasing clock control",
            cpu ? "CPU" : "GPU", current / 1000, want);
        requested = 0;  // the external owner also controls the final rate
        return;
    }
    if (lease.confirmed && R_SUCCEEDED(read) && current == want * 1000u) return;
    const Result rc = clock_rate(cpu, nullptr, want * 1000u);
    uint32_t actual = 0;
    const Result after = clock_rate(cpu, &actual, 0);
    lease.wrote(actual, R_SUCCEEDED(after), want * 1000u, R_SUCCEEDED(rc), exclusive_clocks());
    if (lease.released) {
        LOG("[clk] %s request did not retain ownership; external rate %u kHz, releasing clock control",
            cpu ? "CPU" : "GPU", actual / 1000);
        requested = 0;
        return;
    }
    if (rc != previous || !lease.confirmed) {
        LOG("[clk] %s set %u kHz: rc 0x%x, read %u kHz", cpu ? "CPU" : "GPU", want, rc, actual / 1000);
        previous = rc;
    }
}
void set_held(void* p, uint64_t epoch) {
    Last& last = *static_cast<Last*>(p);
    hold_one(false, g_want, last.gpu, last.gpuLease, epoch);
    hold_one(true, g_cpuWant, last.cpu, last.cpuLease, epoch);
}

void hold(void*) {
    Last last;
    while (!g_stop.load()) {
        const uint64_t epoch = load_boost_unless_on_epoch(set_held, &last);  // (swhd-base port) not during YEXP_LOAD_BOOST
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

// (base/p8) YEXP_CPU_MHZ=<1020|1224|1581>: the CPU held there (test arms; same thread, same 2 s re-set, not during
// YEXP_LOAD_BOOST's FastLoad, put back at the exit). Anything else refused with a log line.
bool cpu_clock_word() {
    const char* e = getenv("YEXP_CPU_MHZ");
    if (!e || !*e) return false;
    const uint32_t khz = keys::cpu_step_khz(e);
    if (!khz) {
        LOG("[clk] YEXP_CPU_MHZ=%s refused: the held CPU clocks allowed are 1020 1224 1581 MHz; the clock is left alone", e);
        return false;
    }
    if (getenv("YEXP_NO_PCV")) {
        LOG("[clk] YEXP_CPU_MHZ=%s (%u kHz): skipped (emulator, no clock service)", e, khz);
        return false;
    }
    uint32_t before = 0;
    const Result rc = cpu_rate(&before, 0);
    if (R_FAILED(rc) || !before) {
        LOG("[clk] YEXP_CPU_MHZ=%u kHz: the CPU clock cannot be read (rc 0x%x): not set", khz, rc);
        return false;
    }
    g_cpuSaved = before;
    g_cpuWant = khz;
    LOG("[clk] CPU read %u kHz; holding %u kHz (put back when the program leaves)", before / 1000, khz);
    return true;
}
bool gpu_clock_word() {
    const char* e = getenv("YEXP_GPU_MHZ");
    if (!e || !*e) return false;
    const uint32_t khz = keys::gpu_step_khz(e);
    if (!khz) {
        LOG("[clk] YEXP_GPU_MHZ=%s refused: not an official Erista GPU step (76.8 153.6 230.4 307.2 384.0 460.8 537.6 614.4 "
            "691.2 768.0 MHz); the clock is left alone", e);
        return false;
    }
    if (getenv("YEXP_NO_PCV")) {
        LOG("[clk] YEXP_GPU_MHZ=%s (%u kHz): skipped (emulator, no clock service)", e, khz);
        return false;
    }
    uint32_t before = 0;
    const Result rc = gpu_rate(&before, 0);
    if (R_FAILED(rc) || !before) {
        LOG("[clk] YEXP_GPU_MHZ=%u kHz: the GPU clock cannot be read (rc 0x%x): not set", khz, rc);
        return false;
    }
    g_saved = before;
    g_want = khz;
    LOG("[clk] GPU read %u kHz; holding %u kHz (put back when the program leaves)", before / 1000, khz);
    return true;
}

void gpu_clock_start() {
    const bool gpu = gpu_clock_word(), cpu = cpu_clock_word();
    if ((gpu || cpu) && R_SUCCEEDED(threadCreate(&g_thread, hold, nullptr, nullptr, 16 * 1024, 0x2C, -2))) {
        const Result rc = threadStart(&g_thread);
        if (R_SUCCEEDED(rc)) g_threadStarted = true;
        else threadClose(&g_thread);
    }
    if ((gpu || cpu) && !g_threadStarted) {
        LOG("[clk] clock thread unavailable; no held clock request was applied");
        g_want = 0;
        g_cpuWant = 0;
    }
}

namespace {
void restore_one(bool cpu, std::atomic<uint32_t>& wanted, uint32_t saved) {
    const uint32_t want = wanted.exchange(0);
    if (!want) return;
    uint32_t now = 0;
    const Result read = clock_rate(cpu, &now, 0);
    if (!clockownership::can_restore(now, R_SUCCEEDED(read), want * 1000u, exclusive_clocks())) {
        log_msg("[clk] %s exit: preserving external or unreadable clock (read %u kHz, rc 0x%x)",
                cpu ? "CPU" : "GPU", now / 1000, read);
        return;
    }
    const Result rc = clock_rate(cpu, nullptr, saved);
    clock_rate(cpu, &now, 0);
    log_msg("[clk] %s put back to %u kHz: rc 0x%x, read %u kHz", cpu ? "CPU" : "GPU", saved / 1000, rc, now / 1000);
}
}
// Stop the writer before restoring only the rates still owned by this process.
void gpu_clock_restore() {
    g_stop = true;
    if (g_threadStarted) {
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_threadStarted = false;
    }
    restore_one(false, g_want, g_saved.load());
    restore_one(true, g_cpuWant, g_cpuSaved.load());
}
}  // namespace yexp
#endif
