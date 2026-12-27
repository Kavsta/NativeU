#pragma once

// nxpark (2026-12-23) NWIIU_SUSPEND_WAIT=1 (default off): OSIsThreadSuspended spin-joins.
//
// Some games wait for worker threads to suspend themselves with a bare poll and no yield:
// `while (!OSIsThreadSuspended(t)) {}` (Yoshi's Woolly World 02BEF118 via the gfl wrapper 02BD9428,
// 520-720 calls per map frame). On the console the worker runs on another core meanwhile; here the poller
// burns its whole quantum (cooperative) or its host core + the HLE gate (parallel cores).
//
// Policy: a thread that asks about the same target from the same lr, gets the same answer, with at most
// `max_instructions` of its own instructions since its previous call, `streak` times in a row, is parked: a
// timed sleep of `timeout_ticks` that ends early when the target's suspend state may have changed
// (OSSuspendThread / OSResumeThread / OSContinueThread on it, or it exits: on_change). The call itself still
// returns the value read when it was made (exact at that instant); the guest loop then asks again after the
// wake and sees the new state. A target that never changes costs one timeout per poll, never a deadlock.
//
// Pure bookkeeping (unit-tested without a Machine); the coreinit HLE does the sleep / wake.

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {

class SuspendWait {
public:
    struct Config {
        uint32_t streak = 2;              // identical polls in a row before parking
        uint64_t max_instructions = 64;   // own instructions between two polls that still count as a spin
        uint64_t timeout_ticks = 0;       // fallback timeout (guest timer ticks)
    };
    struct Stats {
        uint64_t polls = 0, parks = 0, change_wakes = 0, timeouts = 0;
    };
    static constexpr uint32_t kWaitObject = 0xFFFF5357u;  // sentinel, never a guest address

    explicit SuspendWait(Config config) : config_(config) {}
    const Config& config() const { return config_; }
    const Stats& stats() const { return stats_; }

    // `caller` asked about `target` from `lr`; its retired instruction count is `instructions`; the answer
    // was `suspended`. True: park the caller now (until on_change(target) or the timeout).
    bool on_poll(uint32_t caller, uint32_t target, uint32_t lr, uint64_t instructions, bool suspended) {
        ++stats_.polls;
        auto& r = callers_[caller];
        if (r.parked) {  // back from a park without a change wake: the timeout fired
            r.parked = false;
            ++stats_.timeouts;
        }
        const bool same = r.seen && r.target == target && r.lr == lr && r.suspended == suspended &&
                          instructions >= r.instructions &&
                          instructions - r.instructions <= config_.max_instructions;
        r.streak = same ? r.streak + 1 : 1;
        r.seen = true;
        r.target = target;
        r.lr = lr;
        r.suspended = suspended;
        r.instructions = instructions;
        if (released_ || caller == target || r.streak < config_.streak) return false;
        r.parked = true;
        ++stats_.parks;
        return true;
    }

    // `target`'s suspend state may have changed: the callers parked on it (to wake).
    std::vector<uint32_t> on_change(uint32_t target) {
        std::vector<uint32_t> wake;
        if (!any_parked()) return wake;
        for (auto& [caller, r] : callers_) {
            if (!r.parked || r.target != target) continue;
            r.parked = false;
            r.streak = 0;
            wake.push_back(caller);
            ++stats_.change_wakes;
        }
        return wake;
    }

    // Shutdown: every parked caller (to wake); no parks afterwards.
    std::vector<uint32_t> release_all() {
        released_ = true;
        std::vector<uint32_t> wake;
        for (auto& [caller, r] : callers_) {
            if (!r.parked) continue;
            r.parked = false;
            wake.push_back(caller);
        }
        return wake;
    }

    void forget(uint32_t thread) { callers_.erase(thread); }
    bool parked(uint32_t caller) const {
        const auto it = callers_.find(caller);
        return it != callers_.end() && it->second.parked;
    }
    bool any_parked() const {
        for (const auto& [caller, r] : callers_)
            if (r.parked) return true;
        return false;
    }
    bool released() const { return released_; }

private:
    struct Record {
        bool seen = false, parked = false, suspended = false;
        uint32_t target = 0, lr = 0, streak = 0;
        uint64_t instructions = 0;
    };
    Config config_;
    Stats stats_;
    bool released_ = false;
    std::unordered_map<uint32_t, Record> callers_;
};

}  // namespace nwii::runtime
