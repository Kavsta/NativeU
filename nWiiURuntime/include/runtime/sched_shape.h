#pragma once
// nxsched (2026-12-26): NWIIU_NX_SCHED=hostthreads (default off). First stage of the "host thread per guest thread,
// core tokens, no round gate" scheduler shape (docs: nxslow-2026-12-22.md, section nxsched). Stage 1 keeps the worker
// model and takes the locks out of the round that the target shape does not have:
//   * run control without the ctl mutex: RunGate mirrors "shutdown || paused || budget reached || terminal" and the
//     run's budget window in atomics. A round (top + bottom), an inline continuation (round_prelude) and a skipped
//     round read the mirror; they take the mutex only when the mirror says stop or the budget is reached, and then run
//     today's code unchanged. Every writer publishes under the mutex right after it changes one of the fields.
//   * the cheaper round of NWIIU_NX_ROUND_FAST (ready hint, sleeper floor) is implied unless that word is set.
// Scheduling order, wake order, guest time and the budget stop are unchanged (round_fast_test shape).
// Later stages (not built): one host thread per guest thread, per-core token, in-place blocking waits.
// Pure C++, unit tested (tests/sched_shape_test.cpp).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::schedshape {

enum : int { kOff = 0, kHostThreads = 1 };

inline int mode_from(const char* w) {
    if (w == nullptr || w[0] == '\0') return kOff;
    if (std::strcmp(w, "hostthreads") == 0 || std::strcmp(w, "1") == 0) return kHostThreads;
    return kOff;  // unknown value: never half-apply
}
inline int& mode() {
    static int m = mode_from(std::getenv("NWIIU_NX_SCHED"));
    return m;
}
inline bool on() { return mode() != kOff; }

// NWIIU_NX_ROUND_FAST as the umbrella sees it: the explicit word wins (also an explicit 0); unset + shape on = 1.
// Returns -1 when the umbrella has nothing to say (caller parses the explicit word itself).
inline int implied_round_fast(const char* round_fast_word, int shape_mode) {
    if (round_fast_word != nullptr && round_fast_word[0] != '\0') return -1;
    return shape_mode != kOff ? 1 : 0;
}

// Lock-free mirror of the run control block. Writers hold the control mutex; readers hold nothing.
struct RunGate {
    std::atomic<bool> stop{true};  // workers start parked (paused)
    std::atomic<uint64_t> run_start{0};
    std::atomic<uint64_t> budget{0};

    // Called under the control mutex after any change of the four fields.
    void publish(bool shutdown, bool paused, bool budget_reached, bool terminal) {
        stop.store(shutdown || paused || budget_reached || terminal, std::memory_order_seq_cst);
    }
    // Called under the control mutex when a run starts, before the stop flag is cleared.
    void arm(uint64_t start, uint64_t run_budget) {
        run_start.store(start, std::memory_order_relaxed);
        budget.store(run_budget, std::memory_order_relaxed);
    }
    bool running() const { return !stop.load(std::memory_order_seq_cst); }
    // True while `total` executed instructions are inside the run's budget (the mutex path sets budget_reached at >=).
    bool within(uint64_t total) const {
        return total - run_start.load(std::memory_order_relaxed) < budget.load(std::memory_order_relaxed);
    }
};

struct Counters {
    std::atomic<uint64_t> top_fast{}, top_lock{}, bot_fast{}, bot_lock{}, inline_fast{}, inline_lock{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline void bump(std::atomic<uint64_t>& c) { c.fetch_add(1, std::memory_order_relaxed); }

inline std::string take_line(uint64_t frames) {
    auto& c = counters();
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    char buf[200];
    std::snprintf(buf, sizeof buf, " nxsched=top:%.1f/%.1f,bot:%.1f/%.1f,inline:%.1f/%.1f",
                  c.top_fast.exchange(0) / f, c.top_lock.exchange(0) / f, c.bot_fast.exchange(0) / f,
                  c.bot_lock.exchange(0) / f, c.inline_fast.exchange(0) / f, c.inline_lock.exchange(0) / f);
    return buf;
}

}  // namespace nwii::runtime::schedshape
