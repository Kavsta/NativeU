#pragma once
// nxtimedpark (2026-12-25, fablewaits design B): word NWIIU_NX_TIMED_PARK (default off = today's code, bit for bit).
//
// Three parts, each its own sub-word so a card can arm one at a time:
//   mpq       MPWaitTaskQ / MPWaitTaskQWithTimeout block the thread on the queue (wait object = queue address)
//             instead of the Cemu 0.05 ms sleep-poll. Every handler that moves kQState into a state a waiter can want
//             (RUN / STOP / DONE: MPEnqueTask on a DONE queue, MPStartTaskQ, MPStopTaskQ, MPTermTaskQ, the task
//             completion) wakes the waiters whose wanted mask is now met. Safety re-poll every 2 ms (Cemu polls "to
//             avoid soft locks"); a re-poll that finds the wait already met is counted (mpq_late, must stay 0).
//             EXIT_FAST (exit_fast.h) completions run without the big gate and cannot wake anyone: they stay ungated
//             (no lost fast path) and a Dekker pair hands the wake to the gate. The completion writes kQState, fences
//             (seq_cst) and reads waiters(); the waiter counts itself in waiters(), fences and re-reads kQState (met =
//             no block, mpq_recheck). So either the waiter sees the new state or the completion sees the waiter: then
//             it raises drain_pending() + kicks the workers (mpq_defer), and the next worker that holds the gate
//             wakes every registered waiter whose state is met (mpq_drain). yoshirdv: also with NWIIU_NX_RDV_DIRECT (the
//             best22 freeze was the dispatcher continuation fixed there, slice_inline.h; rdv_direct_refuses is kept
//             for old cards' boot text only).
//   deadline  the idle park's time-out (worker_cv, 2 ms) becomes min(2 ms, time to the earliest sleeper on the
//             worker's own Cafe cores, the next guest alarm, the next DIRECT audio point on the audio worker). Only
//             with the guest clock tied to wall time (pacing on); otherwise ticks are instruction counts and the
//             time-out stays 2 ms.
//   sleep     the "nothing ready, nobody busy" branch no longer sleeps to the earliest sleeper holding the big gate
//             (wake_earliest_sleeper -> advance_idle_to -> GuestClockTie::idle_to). The worker parks like any idle
//             worker (gate released) with the time-out = earliest sleeper / alarm / audio point of ALL cores, then
//             runs the round again; an enqueue or kick ends it early. Clock tie only (guest time = wall time, so the
//             wake tick is the same); without a tie, the old path. The deadlock stop is unchanged.
//   1         all three; verify = all three + the late checks (mpq_late is counted in every mode).
// Tokens may be combined with ',' or '+' (mpq,deadline).
//
// Line (one per 300 swaps while the word is on, under the gate):
//   tpark: swap= mpq_wait/f= mpq_wake/f= mpq_repoll/f= mpq_late= mpq_recheck/f= mpq_defer/f= mpq_drain/f= dl_park/f=
//          dl_late_us= sleep_off/f=
//          sleep_off_ms/f= gate_held_sleep_ms/f= late_skip/f= vsync_sleep_ms/f= flip_sleep_ms/f=
// nxcore2free: late_skip/f = GX2WaitForVsync waits that took NWIIU_PACE_LATE_SKIP on the guest-sleeper path (no
// sleeper armed). vsync_sleep_ms/f / flip_sleep_ms/f = the part of sleep_off_ms/f whose earliest sleeper was the
// paced GX2WaitForVsync sleeper / the paced swap retry (marks set by gx2_runtime.cpp when it arms them); the rest of
// sleep_off_ms/f belongs to other guest sleepers (OSSleepTicks, timed waits). Like sleep_off, summed over the idle
// workers (two workers parked to the same deadline count twice).
// Kept out of machine.h (header closure of the generated shards).
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

namespace nwii::runtime::timedpark {

constexpr int kMpq = 1, kDeadline = 2, kSleep = 4, kVerify = 8, kAll = kMpq | kDeadline | kSleep;

inline int word_from(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    int bits = 0;
    const char* p = v;
    while (*p != '\0') {
        const char* end = p;
        while (*end != '\0' && *end != ',' && *end != '+') ++end;
        const size_t n = static_cast<size_t>(end - p);
        const auto is = [&](const char* s) { return std::strlen(s) == n && std::strncmp(p, s, n) == 0; };
        if (is("1") || is("all")) bits |= kAll;
        else if (is("verify")) bits |= kAll | kVerify;
        else if (is("mpq")) bits |= kMpq;
        else if (is("deadline")) bits |= kDeadline;
        else if (is("sleep")) bits |= kSleep;
        else if (is("0") || n == 0) {
        } else return 0;  // unknown token: the whole word is off (no half-parsed arms)
        p = *end == '\0' ? end : end + 1;
    }
    return bits;
}
// Read on first use; tests assign before a Machine is built.
inline int& word() {
    // NWIIU_TIMED_PARK = the same word under a platform-neutral name (macOS runs); the NX name wins when both are set.
    static int v = word_from(std::getenv("NWIIU_NX_TIMED_PARK") != nullptr ? std::getenv("NWIIU_NX_TIMED_PARK")
                                                                            : std::getenv("NWIIU_TIMED_PARK"));
    return v;
}
inline bool mpq() { return (word() & kMpq) != 0; }
inline bool deadline() { return (word() & kDeadline) != 0; }
inline bool sleep() { return (word() & kSleep) != 0; }
inline bool verify() { return (word() & kVerify) != 0; }
inline bool rdv_direct_refuses(const char* rdv) { return rdv != nullptr && rdv[0] != '\0' && std::atoi(rdv) != 0; }
inline std::string describe(int w) {
    if (w == 0) return "off";
    std::string s;
    const auto add = [&](const char* t) { s += s.empty() ? t : std::string(",") + t; };
    if (w & kMpq) add("mpq");
    if (w & kDeadline) add("deadline");
    if (w & kSleep) add("sleep");
    if (w & kVerify) add("verify");
    return s;
}

// ---- mpq: Dekker pair between ungated MP completions and registering waiters ----
// Count of MPWaitTaskQ waiters registered on any queue (written under the gate + MP lock).
inline std::atomic<uint32_t>& waiters() {
    static std::atomic<uint32_t> v{0};
    return v;
}
// Raised by an ungated completion that saw a registered waiter; cleared by the gated drain.
inline std::atomic<bool>& drain_pending() {
    static std::atomic<bool> v{false};
    return v;
}
// True on the host thread while an ungated completion runs (the MP wake must not enqueue there).
inline bool& t_offgate() {
    static thread_local bool v = false;
    return v;
}
inline void offgate_begin() { t_offgate() = true; }
// exit_fast side, after the ungated step wrote its kQState: true = this call raised drain_pending() (kick the workers).
inline bool offgate_done() {
    t_offgate() = false;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (waiters().load(std::memory_order_seq_cst) == 0) return false;
    return !drain_pending().exchange(true, std::memory_order_seq_cst);
}
// Waiter side, after waiters()++: the fence that pairs with offgate_done (re-read kQState after it).
inline void waiter_fence() { std::atomic_thread_fence(std::memory_order_seq_cst); }
// Gate side: true once per raise (the caller drains).
inline bool take_drain() {
    return drain_pending().load(std::memory_order_relaxed) &&
           drain_pending().exchange(false, std::memory_order_seq_cst);
}

// Test hook (negative control): the gated drain of the ungated hand-off does nothing.
inline std::atomic<bool>& no_drain_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
// Test hook (negative control): kQState writers skip the wake; only the 2 ms re-poll ends a blocked wait.
inline std::atomic<bool>& no_wake_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
// Cemu-equivalent safety re-poll of a blocked MPWaitTaskQ (2 ms).
constexpr uint64_t kRepollUs = 2000;

// Any requested state bit that is set ends the wait (Cemu MPWaitTaskQ; same as cafe_coreinit_mp.cpp).
inline bool wait_met(uint32_t state, uint32_t wait) {
    constexpr uint32_t kRun = 1u << 1, kStop = 1u << 3, kDone = 1u << 4;
    return (wait & kRun && state & kRun) || (wait & kStop && state & kStop) || (wait & kDone && state & kDone) ||
           (wait & (kRun | kStop | kDone)) == 0;
}

// ---- deadline / sleep: pure helpers ----
constexpr uint64_t kNone = std::numeric_limits<uint64_t>::max();

// Earliest wake tick among sleepers that may run on `cores` (bit c = Cafe core c). `each(fn)` calls
// fn(waiting_and_sleeping, wake_tick, thread_cores) once per thread.
template <class Each>
uint64_t next_due(Each&& each, uint8_t cores) {
    uint64_t due = kNone;
    each([&](bool sleeping, uint64_t wake_tick, uint8_t thread_cores) {
        if (sleeping && (thread_cores & cores) != 0 && wake_tick < due) due = wake_tick;
    });
    return due;
}
// Wall nanoseconds from `now_tick` to `due_tick` at `ticks_per_ns` (rounded up; 0 when due), capped at cap_ns.
inline uint64_t ns_until(uint64_t now_tick, uint64_t due_tick, double ticks_per_ns, uint64_t cap_ns) {
    if (due_tick == kNone || ticks_per_ns <= 0.0) return cap_ns;
    if (due_tick <= now_tick) return 0;
    const double ns = static_cast<double>(due_tick - now_tick) / ticks_per_ns;
    if (ns >= static_cast<double>(cap_ns)) return cap_ns;
    const auto whole = static_cast<uint64_t>(ns);
    return whole + (static_cast<double>(whole) < ns ? 1 : 0);
}
inline uint64_t min3(uint64_t a, uint64_t b, uint64_t c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }

// ---- nxcore2free: which sleeper a sleep_off park waits for ----
enum SleeperKind : uint32_t { kSleeperOther = 0, kSleeperVsync = 1, kSleeperFlip = 2 };
struct SleeperMark {
    std::atomic<uint32_t> thread{0};
    std::atomic<uint64_t> tick{0};  // the wake tick armed (0 = any tick of that thread)
};
inline std::array<SleeperMark, 3>& sleeper_marks() {
    static std::array<SleeperMark, 3> m;
    return m;
}
// gx2_runtime.cpp, under the gate, right after it armed the guest sleep.
inline void mark_sleeper(SleeperKind kind, uint32_t thread, uint64_t wake_tick) {
    auto& m = sleeper_marks()[kind];
    m.thread.store(thread, std::memory_order_relaxed);
    m.tick.store(wake_tick, std::memory_order_relaxed);
}
inline SleeperKind classify_sleeper(uint32_t thread, uint64_t wake_tick) {
    for (const SleeperKind k : {kSleeperVsync, kSleeperFlip}) {
        const auto& m = sleeper_marks()[k];
        const uint64_t t = m.tick.load(std::memory_order_relaxed);
        if (thread != 0 && m.thread.load(std::memory_order_relaxed) == thread && (t == 0 || t == wake_tick)) return k;
    }
    return kSleeperOther;
}
inline void clear_sleeper_marks() {
    for (auto& m : sleeper_marks()) {
        m.thread.store(0, std::memory_order_relaxed);
        m.tick.store(0, std::memory_order_relaxed);
    }
}

// ---- counters ----
struct Counters {
    std::atomic<uint64_t> late_skip{}, vsync_sleep_ns{}, flip_sleep_ns{};  // nxcore2free
    std::atomic<uint64_t> mpq_wait{}, mpq_wake{}, mpq_repoll{}, mpq_late{}, mpq_recheck{}, mpq_defer{}, mpq_drain{};
    std::atomic<uint64_t> dl_park{}, dl_late_ns{}, dl_timeouts{};
    std::atomic<uint64_t> sleep_off{}, sleep_off_ns{}, gate_held_sleep_ns{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline void reset_counters() {
    auto& c = counters();
    for (auto* a : {&c.mpq_wait, &c.mpq_wake, &c.mpq_repoll, &c.mpq_late, &c.mpq_recheck, &c.mpq_defer, &c.mpq_drain, &c.dl_park, &c.dl_late_ns,
                    &c.dl_timeouts, &c.sleep_off, &c.sleep_off_ns, &c.gate_held_sleep_ns, &c.late_skip, &c.vsync_sleep_ns,
                    &c.flip_sleep_ns})
        a->store(0, std::memory_order_relaxed);
}
// mpq_late is a total (must stay 0); the rest per frame, reset by the call.
inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    const uint64_t dl_to = c.dl_timeouts.exchange(0), dl_late = c.dl_late_ns.exchange(0);
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  " mpq_wait/f=%.1f mpq_wake/f=%.1f mpq_repoll/f=%.2f mpq_late=%llu mpq_recheck/f=%.2f mpq_defer/f=%.2f "
                  "mpq_drain/f=%.2f dl_park/f=%.1f "
                  "dl_late_us=%.1f sleep_off/f=%.2f sleep_off_ms/f=%.3f gate_held_sleep_ms/f=%.3f late_skip/f=%.2f "
                  "vsync_sleep_ms/f=%.3f flip_sleep_ms/f=%.3f",
                  c.mpq_wait.exchange(0) / f, c.mpq_wake.exchange(0) / f, c.mpq_repoll.exchange(0) / f,
                  static_cast<unsigned long long>(c.mpq_late.load()),
                  c.mpq_recheck.exchange(0) / f, c.mpq_defer.exchange(0) / f, c.mpq_drain.exchange(0) / f,
                  c.dl_park.exchange(0) / f,
                  dl_to == 0 ? 0.0 : dl_late / 1e3 / static_cast<double>(dl_to), c.sleep_off.exchange(0) / f,
                  c.sleep_off_ns.exchange(0) / 1e6 / f, c.gate_held_sleep_ns.exchange(0) / 1e6 / f,
                  c.late_skip.exchange(0) / f, c.vsync_sleep_ns.exchange(0) / 1e6 / f,
                  c.flip_sleep_ns.exchange(0) / 1e6 / f);
    return buf;
}
constexpr uint64_t kSwapWindow = 300;

}  // namespace nwii::runtime::timedpark
