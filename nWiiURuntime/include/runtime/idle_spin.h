#pragma once
// nxround2 (2026-12-24): the idle path of the parallel scheduler (machine_host_threads.cpp host_worker), words
// NWIIU_NX_IDLE_SPIN=<us> and NWIIU_NX_WAKE_LEAN=1 (both default off = today's code), plus a census field.
//
// Why. A worker that finds nothing to run parks on its condition variable (worker_cv, 2 ms timeout). On the Switch
// that is libnx CondVar under std::condition_variable_any: one svcWaitProcessWideKeyAtomic for the park, and the
// waker (under the big gate) pays one svcSignalProcessWideKey per notify. After the wake the parked thread has to be
// scheduled by Horizon (another core: an IPI) and then re-takes the big gate, which the waker usually still holds.
// The Cafe core 1 worker (the guest main thread) parks 60-68 times per frame on the rig (nxcensus20, c1 idle).
// wake_all() (every enqueue while a callback is queued) signals four condition variables: sched_cv (never waited
// on), the cv of a worker that does not exist with 2 workers, and the caller's own: at most one has a waiter.
//
// NWIIU_NX_IDLE_SPIN=<us> (1..500): spin-then-park. The idle worker marks itself spinning (under the gate), notes
// its kick counter, drops the gate and spins (`yield`) for up to <us> on that counter. A waker that targets a
// spinning worker bumps the counter instead of signalling its condition variable: no svc on either side and no
// scheduler wake-up. When the budget runs out the worker re-takes the gate, clears the mark and parks exactly as
// today. No lost wake-up: the mark and the counter are read/written under the gate on both sides, a kick after the
// spin's last look is seen after the re-take (the counter is compared under the gate), and once the mark is cleared
// wakers signal the condition variable again (today's handshake). wake_all() (run boundary, shutdown) bumps every
// counter too. Only the worker that serves Cafe core 1 spins unless NWIIU_NX_IDLE_SPIN_ALL=1: on the console that
// worker is alone on application core 0 (thread plan), the Cafe 0+2 worker shares core 2 with the 0x3B pools, which
// a 0x30 spinner would starve.
//
// NWIIU_NX_WAKE_LEAN=1: the wake-all case of notify_host_threads (a queued callback may borrow any thread) signals
// only the condition variables of idle workers instead of all four. Same set of threads woken: a worker that is not
// idle is not waiting (worker_idle is set and cleared under the gate around the wait).
//
// Census (NWIIU_NX_LOCK_CENSUS=1, any word): ` idle=w0:park:<n/f>,spin_hit:..,spin_miss:..,kick:..,timeout:..,
// wake_us:<mean>,park_us:<lt25>/<lt50>/<lt100>/<lt250>/<lt1000>/<ge1000>;w1:..` and ` svc=sig:<n/f>,skip:<n/f>,
// wait:<n/f>` where sig = condition-variable signals the scheduler sent (one svcSignalProcessWideKey each on the
// Switch), skip = signals the words saved, wait = idle parks (one svcWaitProcessWideKeyAtomic each). wake_us = from
// the waker's notify / kick to the woken worker holding the gate again. Clock reads only with the census.
//
// nxb3probe (fable3 2.5, census only, no behaviour change): `steal_ok:<n/f>,steal_us:<us/f>` per worker. steal_ok =
// parks at whose start a ready thread existed on a Cafe core the worker does not serve and that no worker was running
// (nothing ready on its own cores, no queued callback, no own-core sleeper due within a steal quantum). steal_us =
// park time while that stayed true, re-evaluated under the gate at each enqueue, dispatch and slice end.
// Kept out of machine.h (header closure of the generated shards).
#include <array>
#include "runtime/host_notify.h"
#include "runtime/nx_count.h"
#include "runtime/thr_census.h"  // yoshiwaits: role of the spinning worker
#include "runtime/fast_clock.h"  // nxcapdiet
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::idlespin {

inline uint32_t us_from(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || *end != '\0') return 0;
    return n > 500 ? 500u : static_cast<uint32_t>(n);
}
inline bool flag_from(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// Read on first use (platform env defaults are set in main()); tests assign them.
inline uint32_t& spin_us() {
    static uint32_t v = us_from(std::getenv("NWIIU_NX_IDLE_SPIN"));
    return v;
}
inline bool& spin_all() {
    static bool v = flag_from(std::getenv("NWIIU_NX_IDLE_SPIN_ALL"));
    return v;
}
inline bool& wake_lean() {
    static bool v = flag_from(std::getenv("NWIIU_NX_WAKE_LEAN"));
    return v;
}
// nxmpcensus NWIIU_NX_IDLE_SPIN_W0=<us> (0..1000, default 0): the workers that do not serve Cafe core 1 spin too
// (same kick protocol and census fields). Refused (0, logged at start) with NWIIU_NX_RESOLVE_AHEAD=1: that helper and
// this spin both want core 2's idle time.
// nxreview1225: =verify starts the same helper (render_resolve.h parse_mode), so it is refused too.
inline bool w0_refused(const char* resolve) {
    return resolve != nullptr && (std::strcmp(resolve, "1") == 0 || std::strcmp(resolve, "verify") == 0);
}
// nxcore2free: optional host-core list `<us>@<core>[,<core>...]` (cores 0..7): only workers pinned to one of those
// host cores spin (`200` = every non-main worker, as before; `200@2` = only the worker on host core 2, so a worker that
// shares a core with render never spins). A worker whose host core is unknown (not pinned: Mac, tests without the
// hook) spins only without a list. Malformed list = the whole word off (0).
inline constexpr uint32_t kAllHostCores = 0xFFFFFFFFu;
struct W0 {
    uint32_t us = 0;
    uint32_t cores = kAllHostCores;  // bit c = host core c may spin
};
inline W0 w0_parse(const char* v, const char* resolve) {
    if (v == nullptr || v[0] == '\0' || w0_refused(resolve)) return {};
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || (*end != '\0' && *end != '@')) return {};
    W0 w{n > 1000 ? 1000u : static_cast<uint32_t>(n), kAllHostCores};
    if (*end == '@') {
        w.cores = 0;
        const char* p = end + 1;
        for (;;) {
            if (*p < '0' || *p > '7') return {};
            w.cores |= 1u << (*p - '0');
            ++p;
            if (*p == '\0') break;
            if (*p != ',') return {};
            ++p;
        }
    }
    return w;
}
inline uint32_t w0_from(const char* v, const char* resolve) { return w0_parse(v, resolve).us; }
inline W0& w0() {
    static W0 v = w0_parse(std::getenv("NWIIU_NX_IDLE_SPIN_W0"), std::getenv("NWIIU_NX_RESOLVE_AHEAD"));
    return v;
}
inline uint32_t& w0_us() { return w0().us; }
inline bool w0_core_ok(int host_core) {
    const uint32_t m = w0().cores;
    if (m == kAllHostCores) return true;
    return host_core >= 0 && host_core < 32 && (m & (1u << host_core)) != 0;
}
// Spin budget of a worker; serves_main = the worker serves Cafe core 1; host_core = its pinned host core (-1 unknown).
inline uint32_t budget_us(bool serves_main, int host_core = -1) {
    if (!serves_main && w0_us() != 0 && w0_core_ok(host_core)) return w0_us();
    return (serves_main || spin_all()) ? spin_us() : 0;
}

// nxb3probe: could a worker serving `own_mask` take a thread now? ready(c) = the pick for Cafe core c finds one.
// Rule 1: a core some worker is running (running_mask) is never taken. Rule 2: never while an own-core thread is
// ready, a callback is queued, or an own-core sleeper is due within the steal quantum.
inline constexpr uint64_t kStealQuantumTicks = 3000;
template <class Ready>
bool stealable(uint32_t own_mask, uint32_t running_mask, bool callback_pending, bool own_due_soon, Ready&& ready) {
    if (callback_pending || own_due_soon) return false;
    for (uint32_t c = 0; c < 3; ++c)
        if ((own_mask & (1u << c)) != 0 && ready(c)) return false;
    for (uint32_t c = 0; c < 3; ++c)
        if (((own_mask | running_mask) & (1u << c)) == 0 && ready(c)) return true;
    return false;
}
// Open / close one stealable interval (since = 0: none open; under the gate).
inline void steal_note(uint64_t& since, bool is_stealable, uint64_t now, std::atomic<uint64_t>& total_ns) {
    if (is_stealable) {
        if (since == 0) since = now;
    } else if (since != 0) {
        if (now > since) total_ns.fetch_add(now - since, std::memory_order_relaxed);
        since = 0;
    }
}

// Test hook: the idle park's timeout (today 2 ms). A long one makes a lost wake-up visible as a stall.
inline uint32_t& idle_wait_ms() {
    static uint32_t v = 2;
    return v;
}
// Test hook (negative control): 1 = a waker that finds the worker spinning neither kicks nor signals.
inline std::atomic<int>& fault_for_test() {
    static std::atomic<int> f{0};
    return f;
}

inline constexpr uint32_t kWorkers = 3;
inline constexpr uint32_t kBuckets = 6;
inline constexpr uint64_t kBucketUs[kBuckets - 1] = {25, 50, 100, 250, 1000};

// Shared between the workers and the wakers. `spinning` and `kick` are atomics because wake_all() also runs on the
// SDL main thread without the gate; every decision that needs the handshake is made under the gate.
struct Shared {
    std::array<std::atomic<bool>, kWorkers> spinning{};
    std::array<std::atomic<uint32_t>, kWorkers> kick{};
    std::array<std::atomic<uint64_t>, kWorkers> stamp{};  // census: when the first pending notify / kick was sent
};

struct Counters {
    struct W {
        std::atomic<uint64_t> park{}, spin_hit{}, spin_miss{}, kick{}, timeout{}, wake_ns{}, wake_n{};
        std::atomic<uint64_t> steal_ok{}, steal_ns{};  // nxb3probe
        std::array<std::atomic<uint64_t>, kBuckets> park_hist{};
    };
    std::array<W, kWorkers> w{};
    std::atomic<uint64_t> sig{}, skip{}, wait{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}

inline uint64_t now_ns() {
    return fastclock::mono_ns();  // nxcapdiet NWIIU_NX_FAST_CLOCK (steady_clock when off)
}

inline uint32_t bucket(uint64_t ns) {
    const uint64_t us = ns / 1000;
    for (uint32_t b = 0; b + 1 < kBuckets; ++b)
        if (us < kBucketUs[b]) return b;
    return kBuckets - 1;
}

// Waker side, under the gate: worker w is idle and should look again. Returns true when a condition-variable signal
// is still needed (the worker is parked, not spinning).
inline bool wake_one(Shared& s, uint32_t w, bool census) {
    if (census) {
        uint64_t zero = 0;
        s.stamp[w].compare_exchange_strong(zero, now_ns(), std::memory_order_relaxed);
    }
    if (s.spinning[w].load(std::memory_order_relaxed)) {
        if (fault_for_test().load(std::memory_order_relaxed) == 1) return false;
        s.kick[w].fetch_add(1, std::memory_order_release);
        if (census) {
            counters().w[w].kick.fetch_add(1, std::memory_order_relaxed);
            counters().skip.fetch_add(1, std::memory_order_relaxed);
        }
        return false;
    }
    return true;
}

// Spinner side, without the gate: true when the kick counter moved away from k0 within budget_ns.
inline bool spin_for_kick(const Shared& s, uint32_t w, uint32_t k0, uint64_t budget_ns) {
    const waitsite::SpinTimer spin_t(thrcensus::t_role, waitsite::kIdle);  // yoshiwaits: NWIIU_NX_IDLE_SPIN CPU
    const uint64_t t0 = now_ns();
    for (uint32_t turn = 1;; ++turn) {
#if defined(__aarch64__)
        asm volatile("yield");
#elif defined(__x86_64__)
        __builtin_ia32_pause();
#endif
        const bool kicked = s.kick[w].load(std::memory_order_acquire) != k0;
        if (kicked || ((turn & 31) == 0 && now_ns() - t0 >= budget_ns)) {
            cnt::add(cnt::k_spin_idle, turn);  // nxcnt
            return kicked;
        }
    }
}

// Woken worker, gate held again: book the wake latency and the park length.
inline void note_woken(Shared& s, uint32_t w, uint64_t park_t0, bool timed_out) {
    auto& c = counters().w[w];
    const uint64_t now = now_ns();
    const uint64_t st = s.stamp[w].exchange(0, std::memory_order_relaxed);
    if (st != 0 && now >= st) {
        c.wake_ns.fetch_add(now - st, std::memory_order_relaxed);
        c.wake_n.fetch_add(1, std::memory_order_relaxed);
    } else if (timed_out) {
        c.timeout.fetch_add(1, std::memory_order_relaxed);
    }
    if (park_t0 != 0 && now >= park_t0) c.park_hist[bucket(now - park_t0)].fetch_add(1, std::memory_order_relaxed);
}

// nxtsantri: the counters stay monotonic (take_line reports the window since its last call from its own
// snapshot, instead of exchange(0)), so a reader that takes before/after deltas (idle_spin_test order) is not
// broken by a census line that fires in between (one every 2 s wall: always inside the run under TSan).
inline uint64_t take_window(const std::atomic<uint64_t>& counter, uint64_t& last) {
    const uint64_t now = counter.load(std::memory_order_relaxed);
    const uint64_t window = now - last;
    last = now;
    return window;
}

inline std::string take_line(uint64_t frames, uint32_t workers) {
    auto& c = counters();
    struct Last {  // the counter values at the previous take_line (census line: one caller at a time)
        struct W {
            uint64_t park{}, spin_hit{}, spin_miss{}, kick{}, timeout{}, wake_ns{}, wake_n{};
            std::array<uint64_t, kBuckets> park_hist{};
        };
        std::array<W, kWorkers> w{};
        uint64_t sig{}, skip{}, wait{};
    };
    static Last last;
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    std::string out = " idle=";
    char buf[256];
    for (uint32_t w = 0; w < workers && w < kWorkers; ++w) {
        auto& x = c.w[w];
        auto& l = last.w[w];
        const uint64_t wn = take_window(x.wake_n, l.wake_n), wns = take_window(x.wake_ns, l.wake_ns);
        const uint64_t park = take_window(x.park, l.park), hit = take_window(x.spin_hit, l.spin_hit),
                       miss = take_window(x.spin_miss, l.spin_miss), kick = take_window(x.kick, l.kick),
                       timeout = take_window(x.timeout, l.timeout);
        std::snprintf(buf, sizeof buf, "%sw%u:park:%.1f,spin_hit:%.1f,spin_miss:%.1f,kick:%.1f,timeout:%.1f,wake_us:%.1f,"
                                       "park_us:",
                      w ? ";" : "", w, park / f, hit / f, miss / f, kick / f, timeout / f,
                      wn ? wns / 1e3 / static_cast<double>(wn) : 0.0);
        out += buf;
        for (uint32_t b = 0; b < kBuckets; ++b) {
            std::snprintf(buf, sizeof buf, "%s%.1f", b ? "/" : "", take_window(x.park_hist[b], l.park_hist[b]) / f);
            out += buf;
        }
        std::snprintf(buf, sizeof buf, ",steal_ok:%.1f,steal_us:%.1f", x.steal_ok.exchange(0) / f,
                      x.steal_ns.exchange(0) / 1e3 / f);  // nxb3probe
        out += buf;
    }
    const uint64_t sig = take_window(c.sig, last.sig), skip = take_window(c.skip, last.skip),
                   wait = take_window(c.wait, last.wait);
    std::snprintf(buf, sizeof buf, " svc=sig:%.1f,skip:%.1f,wait:%.1f", sig / f, skip / f, wait / f);
    out += buf;
    if (hostnotify::precise() != 0) {  // nxwakeprecise
        static uint64_t skip0 = 0, one0 = 0, late0 = 0;
        auto& p = hostnotify::precise_counters();
        const uint64_t ps = take_window(p.skip, skip0), po = take_window(p.one, one0), pl = take_window(p.late, late0);
        std::snprintf(buf, sizeof buf, ",psk:%.1f,one:%.1f,late_wake:%llu", ps / f, po / f,
                      static_cast<unsigned long long>(pl));
        out += buf;
    }
    return out;
}

}  // namespace nwii::runtime::idlespin
