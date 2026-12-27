#pragma once

// nxreview (2026-12-23): cross-thread guest thread dumps.
//
// Machine::dump_threads walks threads_ and pending_callbacks_ (std::deque). The guest thread (cooperative) or the
// HLE-gated host workers push / pop / erase those while they run, so another host thread must never walk them: a
// deque pop_front or push_back that frees or reallocates a block under the walker is a use-after-free. The Switch
// stall watchdog (platform/switch/src/nx_watchdog.cpp) used to call dump_threads from its own thread on every stall
// episode (default on, 3 s) - exactly while loads keep FS callbacks moving through pending_callbacks_.
//
// Mailbox: any thread request()s; the scheduler services the request at a point where it owns the scheduler state
// (Machine::run loop top, host_worker under the HLE gate) and publishes the text; the requester take()s it later.
// Idle cost on the scheduler path: one relaxed atomic load. Pure; unit tested (thread_dump_request_test).

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>

namespace nwii::runtime {

class ThreadDumpMailbox {
public:
    // Any thread. A request made while one is still pending is the same request.
    void request() { pending_.store(true, std::memory_order_release); }
    bool pending() const { return pending_.load(std::memory_order_relaxed); }

    // Scheduler (owner of the scheduler state). Runs produce() once per request; false when nothing was asked.
    template <class Produce>
    bool service(Produce&& produce) {
        if (!pending_.load(std::memory_order_relaxed)) return false;
        if (!pending_.exchange(false, std::memory_order_acq_rel)) return false;
        std::string text = std::forward<Produce>(produce)();
        std::lock_guard lock(mutex_);
        text_ = std::move(text);
        seq_.fetch_add(1, std::memory_order_release);
        return true;
    }

    // Any thread: the newest dump not taken yet by this reader (`seen` = the reader's last sequence number).
    bool take(uint64_t& seen, std::string& out) const {
        if (seq_.load(std::memory_order_acquire) == seen) return false;
        std::lock_guard lock(mutex_);
        seen = seq_.load(std::memory_order_relaxed);
        out = text_;
        return true;
    }
    uint64_t sequence() const { return seq_.load(std::memory_order_acquire); }

private:
    std::atomic<bool> pending_{false};
    std::atomic<uint64_t> seq_{0};
    mutable std::mutex mutex_;
    std::string text_;
};

class Machine;
// Scheduler side: services a pending request with machine.dump_threads (machine.cpp). Call only where the caller owns
// the scheduler state.
void service_thread_dump_request(const Machine& machine);

// The process-wide mailbox the Machine services (one Machine runs at a time).
inline ThreadDumpMailbox& thread_dump_mailbox() {
    static ThreadDumpMailbox mailbox;
    return mailbox;
}

}  // namespace nwii::runtime
