#pragma once

// lock60 (2026-12-22) NWIIU_YIELD_PARK=<us> (default off): yield back-off for
// guest poll loops (cooperative scheduler; multicore2: also with parallel guest cores, NWIIU_GUEST_CORES=2|3).
//
// Some games run job-queue workers that never block: `for (;;) { lock(m);
// pop-if-any; unlock(m); OSYieldThread(); }` (Yoshi's Woolly World: thread
// 14753FA8, entry 02C30E84, mutex 102FE81C). On the console each core polls
// for free; here every core shares one host thread, so each empty poll costs
// a scheduler round (~7.8k slices per frame in the busy levels) taken from
// the main thread.
//
// Policy: a thread that yields from the same lr `streak` times in a row with
// at most `max_instructions` of its own instructions between the yields is
// parked (a timed sleep of `park_ticks`). It wakes early when another thread
// unlocks a mutex the parked thread locked during its last poll (a producer
// pushing work), or when the timeout elapses (so a flag-only wait cannot
// starve). Any longer slice or a different lr resets the streak.
//
// Pure bookkeeping here (unit-tested without a Machine); the coreinit HLE
// calls on_yield / on_lock / on_unlock and does the sleep / wake.
//
// nxpark (2026-12-23) event mode (Config::event, NWIIU_YIELD_PARK_EVENT=1): the
// park is event-driven. Besides the mutex wake above, every parked yielder
// wakes on any guest event it could be polling for (a semaphore / event /
// condition / message release, a thread wake-up / suspend / resume / exit,
// an FS async completion: on_event()); the timeout is only a bounded
// fallback for plain-memory flags (a few ms, not 200 us). A thread that was
// parked re-parks on its first empty poll after waking (no new streak), so a
// timeout costs one poll, not `streak` polls.

#include <algorithm>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {

class YieldPark {
public:
    struct Config {
        uint32_t streak = 8;               // consecutive empty polls before parking
        uint64_t max_instructions = 4000;  // own instructions between yields that still count as empty
        uint64_t park_ticks = 0;           // timeout (guest timer ticks)
        bool event = false;                // nxpark: wake on any guest event; re-park without a new streak
    };
    struct Stats {
        uint64_t parks = 0, early_wakes = 0, yields = 0;
        uint64_t event_wakes = 0;  // nxpark: threads woken by on_event / release_all
    };
    static constexpr uint32_t kWaitObject = 0xFFFF5950u;  // sentinel, never a guest address

    explicit YieldPark(Config config) : config_(config) {}
    const Config& config() const { return config_; }
    const Stats& stats() const { return stats_; }

    // OSYieldThread on `thread`, called from `lr`, the thread's own retired
    // instruction count `instructions`. True: park the thread now.
    bool on_yield(uint32_t thread, uint32_t lr, uint64_t instructions) {
        ++stats_.yields;
        auto& r = threads_[thread];
        set_parked(r, false);
        const bool empty = r.seen && r.lr == lr &&
                           instructions >= r.instructions &&
                           instructions - r.instructions <= config_.max_instructions;
        r.streak = empty ? r.streak + 1 : 0;
        // nxpark event mode: still the same empty poll after a wake -> straight back to sleep.
        if (config_.event && r.rearm && empty && !released_) r.streak = config_.streak;
        r.rearm = false;
        r.seen = true;
        r.lr = lr;
        r.instructions = instructions;
        r.wait = r.cur;
        r.cur_n = 0;
        r.cur = {};
        if (r.streak < config_.streak || released_) return false;
        r.streak = 0;
        set_parked(r, true);
        r.rearm = config_.event;
        ++stats_.parks;
        return true;
    }

    void on_lock(uint32_t thread, uint32_t mutex) {
        auto& r = threads_[thread];
        for (uint32_t i = 0; i < r.cur_n; ++i) {
            if (r.cur[i] == mutex) return;
        }
        if (r.cur_n < r.cur.size()) r.cur[r.cur_n++] = mutex;
        else r.streak = 0;  // touches many mutexes: not a simple poll loop
    }

    // `thread` unlocked `mutex`: parked threads that polled it wake early.
    std::vector<uint32_t> on_unlock(uint32_t thread, uint32_t mutex) {
        std::vector<uint32_t> wake;
        if (parked_count() == 0) return wake;
        for (auto& [address, r] : threads_) {
            if (!r.parked || address == thread) continue;
            if (std::find(r.wait.begin(), r.wait.end(), mutex) == r.wait.end()) continue;
            set_parked(r, false);
            wake.push_back(address);
            ++stats_.early_wakes;
        }
        return wake;
    }

    // nxpark event mode: a guest event happened (see the header comment). Every
    // parked thread is unparked and returned (the caller wakes those still
    // asleep on kWaitObject). Off (empty) unless Config::event.
    std::vector<uint32_t> on_event() {
        std::vector<uint32_t> wake;
        if (!config_.event || parked_count() == 0) return wake;
        for (auto& [address, r] : threads_) {
            if (!r.parked) continue;
            set_parked(r, false);
            wake.push_back(address);
        }
        return wake;
    }
    // Shutdown: unpark everything and never park again (every mode).
    std::vector<uint32_t> release_all() {
        released_ = true;
        std::vector<uint32_t> wake;
        for (auto& [address, r] : threads_) {
            if (!r.parked) continue;
            set_parked(r, false);
            r.rearm = false;
            wake.push_back(address);
        }
        return wake;
    }
    bool released() const { return released_; }
    void count_event_wake() { ++stats_.event_wakes; }

    // A thread the policy parked was woken or retired elsewhere.
    void forget(uint32_t thread) {
        if (const auto it = threads_.find(thread); it != threads_.end()) {
            set_parked(it->second, false);
            threads_.erase(it);
        }
    }
    bool parked(uint32_t thread) const {
        const auto it = threads_.find(thread);
        return it != threads_.end() && it->second.parked;
    }
    // nxmutex (mutex_thin.h): the wake set of a parked thread (nullptr if not parked), and whether any parked
    // thread wakes on an unlock of `mutex`.
    const std::array<uint32_t, 4>* wait_of(uint32_t thread) const {
        const auto it = threads_.find(thread);
        return it != threads_.end() && it->second.parked ? &it->second.wait : nullptr;
    }
    bool waits_on(uint32_t mutex) const {
        if (parked_n_ == 0) return false;
        for (const auto& [address, r] : threads_)
            if (r.parked && std::find(r.wait.begin(), r.wait.end(), mutex) != r.wait.end()) return true;
        return false;
    }
    // pmstall: O(1) (every OSFastMutex / OSMutex unlock asks); kept exact by set_parked.
    size_t parked_count() const { return parked_n_; }
    // pmstall: a parked thread other than `thread` would wake on an unlock of `mutex` (on_unlock's test).
    bool parked_on(uint32_t mutex, uint32_t thread) const {
        if (parked_n_ == 0) return false;
        for (const auto& [address, r] : threads_) {
            if (r.parked && address != thread && std::find(r.wait.begin(), r.wait.end(), mutex) != r.wait.end())
                return true;
        }
        return false;
    }

private:
    struct Record {
        bool seen = false, parked = false, rearm = false;
        uint32_t lr = 0, streak = 0, cur_n = 0;
        uint64_t instructions = 0;
        std::array<uint32_t, 4> cur{};   // mutexes locked since the last yield (0 = none)
        std::array<uint32_t, 4> wait{};  // the set of the last poll (wake keys while parked)
    };
    void set_parked(Record& r, bool parked) {
        if (r.parked == parked) return;
        r.parked = parked;
        if (parked) ++parked_n_;
        else --parked_n_;
    }
    Config config_;
    Stats stats_;
    bool released_ = false;
    size_t parked_n_ = 0;
    std::unordered_map<uint32_t, Record> threads_;
};

// The process-wide policy's counters (zeros when NWIIU_YIELD_PARK is off). Defined in cafe_coreinit.cpp; read it
// outside a run (the policy is updated under the scheduler / HLE gate). Tests and diagnostics.
YieldPark::Stats yield_park_global_stats();

}  // namespace nwii::runtime
