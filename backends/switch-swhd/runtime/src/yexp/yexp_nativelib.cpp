// SPDX-License-Identifier: MPL-2.0
// (native1) The run-time words and counters of the native-function library (yexp_nativelib.h, tools/recomp/nativelib.py).
// The generated code calls yexp_nl_on() once per row (state 0) and yexp_nl_hit() only with YEXP_NATIVE_COUNT=1.
#include "yexp_nativelib.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "../runtime.h"

extern "C" {
volatile unsigned char yexp_nl_state[nativelib::kMaxRows];  // 0 undecided, 1 on, 2 off
volatile unsigned char yexp_nl_count;
}

namespace {
std::once_flag g_once;
std::atomic<uint64_t> g_hits[nativelib::kMaxRows];
std::atomic<uint64_t> g_off_calls[nativelib::kMaxRows];

void decide_once() {
    std::call_once(g_once, [] {
        const char* all = getenv("YEXP_NATIVE");
        const char* off = getenv("YEXP_NATIVE_OFF");
        const nativelib::Decision d = nativelib::decide(all, off, getenv("YEXP_NATIVE_COUNT"));
        yexp_nl_count = d.count ? 1 : 0;
        char on_list[512] = "", off_list[512] = "";
        for (int i = 0; i < nativelib::kNumRows; i++) {
            char* l = d.state[i] == 1 ? on_list : off_list;
            const size_t n = strlen(l);
            snprintf(l + n, sizeof on_list - n, "%s%s", n ? "," : "", nativelib::kRows[i]);
        }
        LOG("[native] rows on: %s; off: %s (YEXP_NATIVE=%s, YEXP_NATIVE_OFF=%s, %d unknown names; count %d)",
            on_list[0] ? on_list : "-", off_list[0] ? off_list : "-", all ? all : "-", off ? off : "-", d.unknown,
            int(d.count));
        for (int i = 0; i < nativelib::kMaxRows; i++)
            __atomic_store_n(&yexp_nl_state[i], d.state[i], __ATOMIC_RELEASE);
    });
}
}  // namespace

extern "C" int yexp_nl_on(int row) {
    if (row < 0 || row >= nativelib::kMaxRows) return 0;
    if (!__atomic_load_n(&yexp_nl_state[row], __ATOMIC_ACQUIRE)) decide_once();
    const bool on = __atomic_load_n(&yexp_nl_state[row], __ATOMIC_ACQUIRE) == 1;
    if (!on && yexp_nl_count) g_off_calls[row].fetch_add(1, std::memory_order_relaxed);
    return on;
}

extern "C" void yexp_nl_hit(int row) {
    if (row >= 0 && row < nativelib::kMaxRows) g_hits[row].fetch_add(1, std::memory_order_relaxed);
}

extern "C" int yexp_hx_report(char* buf, int size);  // (heapidx) yexp_heapidx.cpp

// the exit report (yexp_exit_switch.cpp, weak): one line, rows with their native calls (and calls of rows set off)
void yexp_nativelib_report() {
    {   // (heapidx) the engine heap index: on / off, per-heap walk statistics
        static char hx[4096];
        yexp_hx_report(hx, int(sizeof hx));
        for (char* l = hx; l && *l;) {
            char* e = strchr(l, '\n');
            if (e) *e = 0;
            LOG("%s", l);
            l = e ? e + 1 : nullptr;
        }
    }
    if (!__atomic_load_n(&yexp_nl_state[1], __ATOMIC_ACQUIRE) && !yexp_nl_count) {
        LOG("[native] rows: no replaced function was called (or the build has no rows)");
        return;
    }
    char line[2048];
    size_t n = 0;
    for (int i = 0; i < nativelib::kNumRows && n < sizeof line - 1; i++) {
        const unsigned st = __atomic_load_n(&yexp_nl_state[i], __ATOMIC_ACQUIRE);
        n += snprintf(line + n, sizeof line - n, "%s%s=%s:%llu", i ? " " : "", nativelib::kRows[i],
                      st == 1 ? "on" : st == 2 ? "off" : "unused",
                      (unsigned long long)(st == 2 ? g_off_calls[i].load() : g_hits[i].load()));
    }
    LOG("[native] rows: %s (calls counted: %s)", line, yexp_nl_count ? "yes, YEXP_NATIVE_COUNT=1" : "no");
}
