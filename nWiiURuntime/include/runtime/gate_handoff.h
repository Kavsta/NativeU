#pragma once
// nxgate (2026-12-23) NWIIU_GATE_HANDOFF=1 (default off): the HLE gate without sleeping.
//
// The gate (machine_host_threads.cpp SpinThenBlockMutex) spins 2000 turns and then, on the Switch, loops on
// sleep_for(10 us). On the console the guest main thread spent 20.6 ms per game frame in those sleeps (hw30
// profile): a sleeper only notices a release at its next 10 us tick, a barging thread takes the gate in
// between, and Horizon rounds the sleeps up.
//
// HandoffLock: a time-bounded spin (default 30 us, NWIIU_GATE_SPIN_US), then the thread blocks on a
// condition variable (libnx CondVar under std::condition_variable on the Switch) with a waiter count.
// unlock() touches the mutex + condvar only when a waiter is blocked.
//   - No lost wakeup: a waiter registers (waiters_ += 1, seq_cst) under m_ and re-tries the lock before it
//     waits; unlock stores "free" (seq_cst) and then reads waiters_. One of the two sees the other's store
//     (store/load litmus), and m_ orders the notify after the waiter is inside wait().
//   - Fairness bound: blocked waiters are served in ticket (FIFO) order; spinning threads may barge. When
//     the oldest blocked waiter has waited longer than the starvation bound (default 1 ms,
//     NWIIU_GATE_STARVE_US), unlock hands the lock directly to it (the lock never becomes free, so nobody
//     can barge). A waiter therefore waits at most ~starve bound + one hold per thread ahead of it.
//   - Wake spin (fable-L4, NWIIU_GATE_WAKE_SPIN_US, default 0 = off): a woken head waiter that finds the lock
//     taken again spins up to that long for the next release before it waits again. hw40: the Cafe 0+2 worker
//     blocked ~150 times per frame for ~246 us each (44 ms/f), far above the main worker's 12 us mean hold:
//     the main worker re-takes the gate (4400 acquisitions/f) during the waiter's wake-up latency, so the
//     waiter went back to sleep again and again until the 1 ms starvation hand-off. Only the head spins (FIFO
//     among blocked waiters is unchanged); it holds no mutex while spinning and re-checks a direct hand-off
//     under m_ before it waits, so the no-lost-wakeup argument above still holds.
// Satisfies Lockable (lock / try_lock / unlock), so std::condition_variable_any works on it.
// Header only and free of platform code: unit tested on the host (tests/gate_handoff_test.cpp).

#include "runtime/nx_count.h"
#include "runtime/thr_census.h"
#include "runtime/fast_clock.h"  // nxcapdiet
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <mutex>

namespace nwii::runtime::gatehandoff {

struct Config {
    uint32_t spin_ns = 30'000;     // spin budget before blocking
    uint32_t starve_ns = 1'000'000;  // oldest blocked waiter older than this -> direct hand-off at unlock
    uint32_t safety_ms = 0;        // 0 = wait without a timeout (tests); >0 = bounded waits, counted as timeouts
    uint32_t wake_spin_ns = 0;     // fable-L4: woken head waiter spins this long before it waits again (0 = off)
};

inline uint32_t env_u32(const char* name, uint32_t fallback, uint32_t lo, uint32_t hi) {
    const char* v = std::getenv(name);
    if (v == nullptr || *v == '\0') return fallback;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || *end != '\0' || n < lo || n > hi) return fallback;
    return static_cast<uint32_t>(n);
}

// NWIIU_GATE_SPIN_US (1..2000, default 30), NWIIU_GATE_STARVE_US (50..100000, default 1000).
// NWIIU_GATE_SAFETY_MS (0..1000, default 20): a blocked waiter re-checks after this long even without a notify
// (belt and braces on the console; every expiry that finds the lock free is counted as `lost` in the census).
// NWIIU_GATE_WAKE_SPIN_US (0..2000, default 0 = off): spin of a woken head waiter before it waits again.
inline Config config_from_env() {
    Config c;
    c.spin_ns = env_u32("NWIIU_GATE_SPIN_US", 30, 1, 2000) * 1000u;
    c.starve_ns = env_u32("NWIIU_GATE_STARVE_US", 1000, 50, 100000) * 1000u;
    c.safety_ms = env_u32("NWIIU_GATE_SAFETY_MS", 20, 0, 1000);
    c.wake_spin_ns = env_u32("NWIIU_GATE_WAKE_SPIN_US", 0, 0, 2000) * 1000u;
    return c;
}

// nxsync28 NWIIU_GATE_SPIN_MAIN_US=<us> (1..2000, default 0 = off): spin of the calling thread before a gate
// sleep, instead of Config::spin_ns. Set by the Cafe core 1 worker only; the GX2 lock ignores it.
inline thread_local uint32_t t_gate_spin_ns = 0;
inline uint32_t gate_spin_main_us() { return env_u32("NWIIU_GATE_SPIN_MAIN_US", 0, 0, 2000); }

struct Stats {
    std::atomic<uint64_t> fast{};      // acquired on the first try
    std::atomic<uint64_t> spun{};      // acquired while spinning
    std::atomic<uint64_t> blocked{};   // acquisitions that blocked at least once
    std::atomic<uint64_t> block_ns{};  // time spent blocked (from the first block to the acquisition)
    std::atomic<uint64_t> handoffs{};  // direct hand-offs (starvation bound hit)
    std::atomic<uint64_t> wakeups{};   // notifies sent by unlock
    std::atomic<uint64_t> lost{};      // safety-timeout expiries that found the lock free (should stay 0)
    std::atomic<uint64_t> rewaits{};   // the woken head waiter found the lock taken again (barged)
    std::atomic<uint64_t> wake_spun{}; // acquisitions by the wake spin (NWIIU_GATE_WAKE_SPIN_US)
};

inline uint64_t mono_ns() {
    return fastclock::mono_ns();  // nxcapdiet NWIIU_NX_FAST_CLOCK (steady_clock when off)
}

class HandoffLock {
public:
    explicit HandoffLock(Config c = {}) : cfg_(c) {}
    HandoffLock(const HandoffLock&) = delete;
    HandoffLock& operator=(const HandoffLock&) = delete;

    void set_config(Config c) { cfg_ = c; }
    const Config& config() const { return cfg_; }
    Stats& stats() { return stats_; }
    void set_cause(thrcensus::Cause c) { cause_ = c; }  // nxsync28: blk: cause of a sleep on this lock

    bool try_lock() {
        if (handoff_wanted_.load(std::memory_order_relaxed)) return false;  // the starving waiter goes first
        return !locked_.load(std::memory_order_relaxed) && !locked_.exchange(true, std::memory_order_acquire);
    }

    // Returns true when the caller had to block (for wait accounting by the caller).
    bool lock() {
        if (try_lock()) {
            stats_.fast.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        const waitsite::TagScope tag(static_cast<uint8_t>(cause_ + 1));  // yoshiwaits: gate / gx2 site
        bool got;
        {
            waitsite::SpinTimer spin_t(thrcensus::t_role, static_cast<uint8_t>(cause_ + 1));
            got = spin();
        }
        if (got) {
            stats_.spun.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        {
            const thrcensus::Scope census(cause_);
            block();
        }
        return true;
    }

    void unlock() {
        if (handoff_wanted_.load(std::memory_order_seq_cst)) {
            std::lock_guard<std::mutex> g(m_);
            if (handoff_wanted_.load(std::memory_order_relaxed) && waiters_.load(std::memory_order_relaxed) > 0) {
                // Direct hand-off: the lock stays taken and passes to the oldest blocked waiter.
                granted_ = head_;
                handoff_wanted_.store(false, std::memory_order_relaxed);
                stats_.handoffs.fetch_add(1, std::memory_order_relaxed);
                stats_.wakeups.fetch_add(1, std::memory_order_relaxed);
                cv_.notify_all();
                return;
            }
            handoff_wanted_.store(false, std::memory_order_relaxed);
        }
        locked_.store(false, std::memory_order_seq_cst);
        if (waiters_.load(std::memory_order_seq_cst) != 0) {
            std::lock_guard<std::mutex> g(m_);
            stats_.wakeups.fetch_add(1, std::memory_order_relaxed);
            cv_.notify_all();  // only the head ticket proceeds; at most three guest workers wait here
        }
    }

    uint32_t blocked_waiters() const { return waiters_.load(std::memory_order_relaxed); }

    // fableF2 SEG: the holder hands the lock to the oldest blocked waiter (direct hand-off, so the holder cannot
    // barge back in first), then queues for it again. Returns false (lock kept, nothing done) with no blocked waiter.
    bool yield_to_waiter() {
        if (waiters_.load(std::memory_order_seq_cst) == 0) return false;
        handoff_wanted_.store(true, std::memory_order_seq_cst);
        unlock();
        lock();
        return true;
    }

private:
    static bool counted(uint32_t turns, bool got) {  // nxcnt
        cnt::add(cnt::k_spin_handoff, turns);
        return got;
    }
    bool spin() {
        const uint64_t t0 = mono_ns();
        const uint32_t budget = t_gate_spin_ns != 0 && cause_ == thrcensus::kGate ? t_gate_spin_ns : cfg_.spin_ns;
        for (uint32_t turn = 1;; ++turn) {
#if defined(__aarch64__)
            asm volatile("yield");
#elif defined(__x86_64__)
            __builtin_ia32_pause();
#endif
            if (try_lock()) return counted(turn, true);
            if ((turn & 31) == 0 && mono_ns() - t0 >= budget) return counted(turn, false);
        }
    }

    // The head blocked waiter takes a free lock even with its own starvation flag up (as in block()).
    bool spin_as_head(uint32_t budget_ns) {
        const uint64_t t0 = mono_ns();
        for (uint32_t turn = 1;; ++turn) {
#if defined(__aarch64__)
            asm volatile("yield");
#elif defined(__x86_64__)
            __builtin_ia32_pause();
#endif
            if (!locked_.load(std::memory_order_relaxed) && !locked_.exchange(true, std::memory_order_acquire))
                return counted(turn, true);
            if ((turn & 31) == 0 && mono_ns() - t0 >= budget_ns) return counted(turn, false);
        }
    }

    void block() {
        const uint64_t t0 = mono_ns();
        std::unique_lock<std::mutex> g(m_);
        const uint64_t ticket = tail_++;
        waiters_.fetch_add(1, std::memory_order_seq_cst);
        bool woken = false;  // the previous turn of this loop came back from a wait
        for (;;) {
            if (granted_ == ticket) {  // direct hand-off: locked_ is still true and now ours
                granted_ = kNone;
                break;
            }
            // Only the head ticket takes a free lock here (FIFO among blocked waiters). The head may take it even
            // while its own starvation flag is up: the flag only stops spinning threads from barging.
            if (ticket == head_ && !locked_.load(std::memory_order_seq_cst) &&
                !locked_.exchange(true, std::memory_order_acquire)) {
                handoff_wanted_.store(false, std::memory_order_relaxed);
                break;
            }
            if (woken) {
                woken = false;
                // Wake spin: the lock was re-taken while this (head) waiter woke up. The holder's hold is
                // usually far shorter than another sleep + wake-up, so wait for the next release right here.
                // No mutex is held while spinning; a direct hand-off made meanwhile is seen at the loop top.
                if (ticket == head_) stats_.rewaits.fetch_add(1, std::memory_order_relaxed);
                if (cfg_.wake_spin_ns != 0 && ticket == head_) {
                    g.unlock();
                    const bool got = spin_as_head(cfg_.wake_spin_ns);
                    g.lock();
                    if (got) {
                        handoff_wanted_.store(false, std::memory_order_relaxed);
                        stats_.wake_spun.fetch_add(1, std::memory_order_relaxed);
                        break;
                    }
                    // Not acquired: m_ was released meanwhile, so re-check the hand-off and the lock under m_
                    // (loop top) before waiting; `woken` is false now, so this cannot spin twice in a row.
                    continue;
                }
            }
            const bool head = ticket == head_;
            if (head && cfg_.starve_ns != 0 && !handoff_wanted_.load(std::memory_order_relaxed) &&
                mono_ns() - t0 >= cfg_.starve_ns)
                handoff_wanted_.store(true, std::memory_order_seq_cst);
            // The head wakes on its own once to raise the starvation flag; everyone else waits for a notify
            // (or the safety timeout on the console).
            const bool head_timer = head && cfg_.starve_ns != 0 && !handoff_wanted_.load(std::memory_order_relaxed);
            if (head_timer) {
                cv_.wait_for(g, std::chrono::nanoseconds(cfg_.starve_ns));
            } else if (cfg_.safety_ms == 0) {
                cv_.wait(g);
            } else if (cv_.wait_for(g, std::chrono::milliseconds(cfg_.safety_ms)) == std::cv_status::timeout &&
                       head && !locked_.load(std::memory_order_relaxed)) {
                stats_.lost.fetch_add(1, std::memory_order_relaxed);
            }
            woken = true;
        }
        ++head_;
        waiters_.fetch_sub(1, std::memory_order_seq_cst);
        g.unlock();
        stats_.blocked.fetch_add(1, std::memory_order_relaxed);
        stats_.block_ns.fetch_add(mono_ns() - t0, std::memory_order_relaxed);
    }

    static constexpr uint64_t kNone = ~uint64_t{0};
    Config cfg_;
    thrcensus::Cause cause_ = thrcensus::kGate;
    Stats stats_;
    std::atomic<bool> locked_{false};
    std::atomic<uint32_t> waiters_{0};
    std::atomic<bool> handoff_wanted_{false};
    std::mutex m_;
    std::condition_variable cv_;
    uint64_t head_ = 0, tail_ = 0;  // ticket queue of blocked waiters (guarded by m_)
    uint64_t granted_ = kNone;      // ticket that received a direct hand-off (guarded by m_)
};

}  // namespace nwii::runtime::gatehandoff
