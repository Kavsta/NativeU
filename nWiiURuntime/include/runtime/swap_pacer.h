// Wall-clock vblank pacing for GX2 swaps (NWIIU_SWAP_PACE).
//
// The Wii U TV scans out at 59.94 Hz. GX2SetSwapInterval(n) flips a swapped
// buffer on every n-th vblank at the earliest. The recompiled runtime has no
// display, so without pacing the swap rate is bounded only by host speed
// (PM ran ~41 fps on a 30 fps title). The pacer models an absolute vblank
// grid t0 + k * period in host wall time:
//   * a swap flips at max(next vblank after "now", last flip + interval);
//   * a late frame flips at the next vblank and does NOT accumulate debt
//     (the grid is absolute, the minimum spacing is relative to the last
//     flip, so there is never a catch-up burst);
//   * GX2WaitForVsync waits for the next vblank on the same grid.
// Clock and sleep are injected so the policy is unit-testable with a fake
// clock. All times are nanoseconds on an arbitrary monotonic epoch.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string_view>

namespace nwii::runtime {

class SwapPacer {
public:
    using NowFn = std::function<int64_t()>;
    using SleepUntilFn = std::function<void(int64_t)>;

    static constexpr int64_t kNtscVblankNs = 16683350; // 1e9 / 59.94005994
    static constexpr double kNtscHz = 60000.0 / 1001.0;

    SwapPacer(NowFn now, SleepUntilFn sleep_until,
              int64_t period_ns = kNtscVblankNs, double fps_cap = 0.0)
        : now_(std::move(now)), sleep_until_(std::move(sleep_until)),
          period_ns_(period_ns > 0 ? period_ns : kNtscVblankNs),
          cap_period_ns_(fps_cap > 0.0
                             ? static_cast<int64_t>(1e9 / fps_cap)
                             : 0) {}

    // Vblank index of the latest vblank at or before `now` (0 before start).
    uint64_t vblank_at(int64_t now) {
        start(now);
        return now <= t0_ ? 0
                          : static_cast<uint64_t>((now - t0_) / period_ns_);
    }
    uint64_t vblank_now() { return vblank_at(now_()); }
    int64_t vblank_time(uint64_t index) const {
        return t0_ + static_cast<int64_t>(index) *
                         static_cast<int64_t>(period_ns_);
    }

    // GX2SwapScanBuffers. Like the hardware the swap is queued, not waited
    // for: the flip is scheduled at vblank F = max(next vblank, previous flip
    // + interval) and the guest keeps running. Queue depth is one: a swap
    // first blocks (sleeps) until the PREVIOUS flip's vblank has been
    // reached, which bounds the rate to one flip per `interval` vblanks and
    // spaces the presents on the grid. (Waiting for the new flip itself would
    // stack with the WaitForVsync the titles call every frame and quantize a
    // 27 ms frame to 50 ms.) Returns the flip vblank index.
    uint64_t swap(uint32_t interval, uint32_t owner = 0) {
        int64_t now = now_();
        start(now);
        // A guest sleep may retry this HLE. Only the same guest may
        // consume the blocked flip, and only at its original deadline.
        bool slack = pending_block_ && owner == phase_owner_;
        // A single wait -> swap -> wait sequence may claim the queued
        // refresh. Another swap or a different guest breaks the sequence.
        const bool queued = queued_window_ns_ && !grace_ns_ && !cap_period_ns_ &&
                            interval == 1 && last_interval_ == 1 &&
                            owner && owner == wait_owner_;
        reset_phase();
        const bool eligible = phase_enabled_ && interval == 1 && last_interval_ == 1;
        last_interval_ = interval;
        if (interval == 0) {
            // GX2SetSwapInterval(0): flip immediately, no vblank wait.
            last_flip_ns_ = now;
            last_flip_vblank_ = vblank_at(now);
            ++flips_;
            return last_flip_vblank_;
        }
        const uint64_t gap = interval;
        if (flips_ != 0) {
            recover_grid(now, interval);
            const int64_t when = flip_due(interval);
            if (when > now) {
                slack |= when - now > kSlackNs;
                sleep_until_(when);
                now = now_();
            }
        }
        if (eligible && slack && vblank_at(now) == last_flip_vblank_) {
            phase_vblank_ = last_flip_vblank_;
            phase_owner_ = owner;
        }
        last_present_ns_ = now;
        uint64_t target = vblank_at(now) + 1;
        if (flips_ != 0 && target < last_flip_vblank_ + gap) {
            target = last_flip_vblank_ + gap;
        }
        if (queued && taken_ >= 0 && target == static_cast<uint64_t>(taken_) + 1)
            queued_owner_ = owner;
        last_flip_vblank_ = target;
        last_flip_ns_ = vblank_time(target);
        ++flips_;
        return target;
    }

    // Keep both times from the same clock sample. The guest scheduler may
    // be preempted between choosing the deadline and parking the thread.
    struct Wait {
        int64_t sampled_ns;
        int64_t deadline_ns;
        // nxcore2free: the wait took NWIIU_PACE_LATE_SKIP (vsync_wait only). The guest path then arms no sleeper
        // at all (paced_sleep.h), so the idle path never parks to a virtual vblank for a frame that is late.
        bool late = false;
        int64_t remaining_ns() const { return deadline_ns - sampled_ns; }
    };

    // Deadline at which swap(interval) can proceed.
    // NWIIU_PACE_VSYNC_SLEEP blocks the swapping guest thread for this long
    // and retries the swap, instead of sleeping the host thread, which with
    // one host thread also froze every other guest core (loader threads).
    Wait swap_wait(uint32_t interval) {
        const int64_t now = now_();
        start(now);
        if (interval == 0 || flips_ == 0) return {now, now};
        recover_grid(now, interval);
        const int64_t when = flip_due(interval);
        return {now, when > now ? when : now};
    }
    int64_t swap_wait_ns(uint32_t interval) {
        return swap_wait(interval).remaining_ns();
    }

    // NWIIU_VSYNC_GRACE_US (csperf, default 0 = off): a vsync wait that
    // arrives at most `ns` after the latest vblank counts that vblank as
    // reached and moves the grid so it falls on `now` (variable-refresh
    // style). A frame that misses its vblank by 1 ms then waits 0 ms instead
    // of a whole extra vblank (34 ms frame -> 34 ms, not 50 ms).
    void set_vsync_grace_ns(int64_t ns) {
        reset_phase();
        grace_ns_ = ns > 0 ? ns : 0;
    }
    // Opt-in: accept one late wait on a paced flip without pushing all
    // future deadlines back. Retain sliding grace under sustained load.
    static constexpr int64_t kSlackNs = 1000000;
    void set_phase_grace(bool enabled) {
        reset_phase();
        phase_enabled_ = enabled;
    }
    bool phase_enabled() const { return phase_enabled_; }
    // NWIIU_VSYNC_GRACE_INTERVAL=<n> (wp12, default 0 = every interval):
    // grace applies only while the game's swap interval is <= n. At interval 1
    // a missed vblank costs a whole extra 16.7 ms; at interval 2+ the grid
    // shift of every grace hit slows the 30 fps phases instead (Yoshi world
    // map 29.97 -> 29.2 fps with grace on at interval 2).
    void set_grace_max_interval(uint32_t n) { grace_max_interval_ = n; }
    // NWIIU_VSYNC_GRACE_RECOVER_US=<step> (smooth2, default 0 = off): every accepted late wait
    // moves the grid forward by its lateness (a wake overshoot of ~0.5 ms per frame adds up to
    // 57.7 fps = game speed 0.96 in the USER 1-4 log with zero >20 ms frames). With recovery a
    // frame that has slack (it must sleep > 1 ms to its flip) pulls the grid back by up to `step`
    // (never more than half the sleep, never more than the outstanding shift), once per flip, so
    // the long-run rate is the vblank rate again while a single late frame still costs nothing.
    void set_grace_recover_ns(int64_t ns) { recover_ns_ = ns > 0 ? ns : 0; }
    // NWIIU_VSYNC_GRID=fixed (pace60, default off = sliding grid): the vblank grid is free
    // running, like Cemu's emulated vsync timer (LatteTiming: next vsync += period, never moved
    // by a late frame). A vsync wait inside the grace window still counts the latest vblank as
    // reached (no whole extra vblank for a frame that is a little late), but t0 never moves, so
    // the next flip is due on the original grid and comes early: a late frame is followed by a
    // short one and the long-run rate stays the vblank rate. The window on the fixed grid is
    // max(grace, debt_ns) (NWIIU_VSYNC_GRID_DEBT_US, default 12 ms): each vblank is still taken
    // once, so the debt is at most one vblank (Cemu re-bases only after 2 missed vsyncs); a wait
    // later than the window sleeps to the next vblank as before. Without this every swap-block
    // wake overshoot (~0.2 ms) was absorbed by grace and slid the grid each frame: Yoshi
    // 58.0-58.5 fps with no frame over 20 ms.
    static constexpr int64_t kFixedDebtNs = 12000000;
    void set_fixed_grid(bool on, int64_t debt_ns = kFixedDebtNs) {
        fixed_grid_ = on;
        fixed_debt_ns_ = debt_ns > 0 ? std::min<int64_t>(debt_ns, period_ns_ - 1) : 0;
    }
    bool fixed_grid() const { return fixed_grid_; }
    int64_t fixed_debt_ns() const { return fixed_debt_ns_; }
    uint64_t fixed_grace_hits() const { return fixed_hits_; }
    int64_t grace_offset_ns() const { return grace_offset_ns_; }
    uint64_t grace_recovered_ns() const { return grace_recovered_ns_; }
    // NWIIU_PACE_LATE_SKIP=1 (nxcadence, default off): a vsync wait of a frame that is already
    // interval vblanks old returns at once and the grid moves so a vblank falls on "now". Once per
    // flip, so wait loops still block.
    // nxcore2free: "already interval vblanks old" is strict (>= interval * period since the last present,
    // no 1 ms slack): a skipped frame is never shorter than its interval, so the game (one step per frame)
    // never runs faster than real time (pace <= 1.0); only frames that are already slow stop being rounded up.
    void set_late_skip(bool enabled) { late_skip_ = enabled; }
    uint64_t late_skips() const { return late_skips_; }
    // Allow a short scheduling delay between a queued flip and its wait.
    // Never move the grid, use a future flip, or forgive a full missed frame.
    void set_queued_wait_ns(int64_t ns) {
        reset_phase();
        queued_window_ns_ = ns > 0 && ns <= period_ns_ / 4 ? ns : 0;
    }
    bool tracks_owner() const { return phase_enabled_ || queued_window_ns_ > 0; }
    void reset_phase() {
        wait_owner_ = queued_owner_ = 0;
        pending_block_ = false;
        phase_vblank_ = 0;
    }
    void note_guest_block(uint32_t interval, uint32_t owner) {
        reset_phase();
        pending_block_ = phase_enabled_ && interval == 1 && last_interval_ == 1;
        phase_owner_ = owner;
    }
    uint64_t phase_hits() const { return phase_hits_; }
    uint64_t grace_shift_ns() const { return grace_shift_ns_; }
    int64_t vsync_grace_ns() const { return grace_ns_; }
    uint64_t grace_hits() const { return grace_hits_; }

    // GX2WaitForVsync: sleep to the next vblank, return its index.
    uint64_t wait_vsync(uint32_t owner = 0) {
        const int64_t now = now_();
        start(now);
        if (take_late(now) || take_grace(now, owner)) return vblank_at(now);
        const uint64_t target = vblank_at(now) + 1;
        taken_ = static_cast<int64_t>(target);
        sleep_until_(vblank_time(target));
        return target;
    }

    // Select the next vblank once when blocking the guest rather than the host.
    Wait vsync_wait(uint32_t owner = 0) {
        const int64_t now = now_();
        start(now);
        if (take_late(now)) return {now, now + 1, true};
        if (take_grace(now, owner)) return {now, now + 1};
        const uint64_t target = vblank_at(now) + 1;
        taken_ = static_cast<int64_t>(target);
        return {now, vblank_time(target)};
    }
    int64_t ns_to_next_vblank(uint32_t owner = 0) {
        return vsync_wait(owner).remaining_ns();
    }
    uint64_t flips() const { return flips_; }
    uint64_t last_flip_vblank() const { return last_flip_vblank_; }
    int64_t period_ns() const { return period_ns_; }

private:
    void recover_grid(int64_t now, uint32_t interval) {
        if (recover_ns_ <= 0 || grace_offset_ns_ <= 0 || recover_flip_ == flips_ + 1) return;
        const int64_t slack = flip_due(interval) - now;
        if (slack <= kSlackNs) return;
        int64_t step = std::min<int64_t>({recover_ns_, grace_offset_ns_, slack / 2});
        if (step <= 0) return;
        t0_ -= step;
        grace_offset_ns_ -= step;
        grace_recovered_ns_ += static_cast<uint64_t>(step);
        recover_flip_ = flips_ + 1;
    }
    // Earliest time the next flip may be presented (queue depth one): the
    // previous flip's vblank, spaced >= interval vblanks minus half a vblank
    // from the last present (wake jitter must not accumulate into the grid),
    // and the optional fps cap.
    int64_t flip_due(uint32_t interval) const {
        int64_t when = vblank_time(last_flip_vblank_);
        const int64_t spaced = last_present_ns_ +
                               static_cast<int64_t>(interval) * period_ns_ -
                               period_ns_ / 2;
        if (when < spaced) when = spaced;
        // On the fixed grid a cap at or above the vblank rate cannot bind in the long run, and
        // spacing it from the last (late-woken) present would slide the presents off the grid
        // again (wake overshoot accumulates until a wait misses the grace window).
        const bool cap_on = cap_period_ns_ > 0 && !(fixed_grid_ && cap_period_ns_ <= period_ns_);
        if (cap_on && when < last_present_ns_ + cap_period_ns_)
            when = last_present_ns_ + cap_period_ns_;
        return when;
    }
    // A vblank counts once: a wait that already returned (or slept to) it
    // leaves the next wait a whole vblank to wait, even inside the window,
    // so back-to-back waits and wait loops still block (and the grid does
    // not slide forward on every call).
    bool take_grace(int64_t now, uint32_t owner) {
        const uint64_t eligible = owner == phase_owner_ ? phase_vblank_ : 0;
        const bool queued = owner && owner == queued_owner_;
        reset_phase();
        wait_owner_ = owner;
        if (queued && now >= last_flip_ns_ && now - last_flip_ns_ <= queued_window_ns_) {
            taken_ = static_cast<int64_t>(last_flip_vblank_);
            ++grace_hits_;
            ++phase_hits_;
            return true;
        }
        const int64_t window = fixed_grid_ ? std::max(grace_ns_, fixed_debt_ns_) : grace_ns_;
        if (window <= 0 || now <= t0_) return false;
        if (grace_max_interval_ != 0 && last_interval_ > grace_max_interval_) return false;
        const int64_t since = (now - t0_) % period_ns_;
        if (since == 0 || since > window) return false;
        const int64_t index = (now - t0_) / period_ns_;
        if (index <= taken_) return false;
        if (eligible != 0 && static_cast<uint64_t>(index) == eligible) {
            ++phase_hits_;
        } else if (fixed_grid_) {
            ++fixed_hits_;
        } else {
            t0_ += since;
            grace_shift_ns_ += since;
            grace_offset_ns_ += since;
        }
        taken_ = index;
        ++grace_hits_;
        return true;
    }
    bool take_late(int64_t now) {
        if (!late_skip_ || flips_ == 0 || last_interval_ == 0 || skip_flip_ == flips_) return false;
        if (now - last_present_ns_ < static_cast<int64_t>(last_interval_) * period_ns_) return false;
        reset_phase();
        const int64_t since = (now - t0_) % period_ns_;
        t0_ += since;
        grace_shift_ns_ += since;
        grace_offset_ns_ += since;
        taken_ = (now - t0_) / period_ns_;
        skip_flip_ = flips_;
        ++late_skips_;
        return true;
    }
    void start(int64_t now) {
        if (!started_) {
            started_ = true;
            t0_ = now;
        }
    }

    NowFn now_;
    SleepUntilFn sleep_until_;
    int64_t period_ns_;
    int64_t cap_period_ns_;
    bool started_{};
    int64_t t0_{};
    uint64_t flips_{};
    uint64_t last_flip_vblank_{};
    int64_t last_flip_ns_{};
    int64_t last_present_ns_{};
    int64_t grace_ns_{}, queued_window_ns_{};
    uint32_t wait_owner_{}, queued_owner_{};
    uint64_t grace_hits_{};
    uint64_t grace_shift_ns_{}, phase_hits_{}, phase_vblank_{};
    uint32_t phase_owner_{}, last_interval_{}, grace_max_interval_{};
    bool phase_enabled_{}, pending_block_{}, fixed_grid_{};
    uint64_t fixed_hits_{};
    int64_t fixed_debt_ns_{};
    int64_t recover_ns_{}, grace_offset_ns_{};
    uint64_t grace_recovered_ns_{}, recover_flip_{};
    bool late_skip_{};
    uint64_t late_skips_{}, skip_flip_{};
    int64_t taken_{-1};  // last vblank index a vsync wait returned / slept to
};

// NWIIU_VSYNC_GRACE_US: 1..8000 us, anything else = off (0).
inline int64_t parse_vsync_grace_ns(const char* text) {
    if (text == nullptr || text[0] < '1' || text[0] > '9') return 0;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || v > 8000) return 0;
    return static_cast<int64_t>(v) * 1000;
}

// NWIIU_VSYNC_GRID: "fixed" = free-running grid (SwapPacer::set_fixed_grid); anything else
// (unset, "slide") = the sliding grace grid.
inline bool parse_vsync_grid_fixed(const char* text) {
    return text != nullptr && std::string_view(text) == "fixed";
}
// NWIIU_VSYNC_GRID_DEBT_US: fixed-grid window, 1..16000 us; anything else = default (12000).
inline int64_t parse_vsync_grid_debt_ns(const char* text) {
    if (text == nullptr || text[0] < '1' || text[0] > '9') return SwapPacer::kFixedDebtNs;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || v > 16000) return SwapPacer::kFixedDebtNs;
    return static_cast<int64_t>(v) * 1000;
}

// NWIIU_SKIP_UNPACED=1 with NWIIU_GPU_SKIP_TO_SWAP=<n> (test tooling): the
// skipped region (no draws) runs unpaced so a run reaches swap n in seconds
// instead of n / 30 s; pacing and the guest-clock tie start at swap n.
// Returns true while pacing should stay off.
inline bool pace_deferred_for_skip(uint64_t swap_count, const char* skip_to_swap,
                                   const char* skip_unpaced) {
    if (skip_unpaced == nullptr || skip_unpaced[0] != '1' || skip_to_swap == nullptr) {
        return false;
    }
    char* end = nullptr;
    const unsigned long long n = std::strtoull(skip_to_swap, &end, 10);
    return end != skip_to_swap && swap_count < n;
}

// Whether swaps are paced. NWIIU_SWAP_PACE=1 turns pacing on (the play
// profiles set it). NWIIU_HARVEST_UNPACED=1 is the explicit harvest-only
// switch: shader-list harvest runs may run the game unpaced (faster than
// real time) to see more content per wall minute; it wins over SWAP_PACE.
// No shipped profile/config sets it or SWAP_PACE=0 (env_profile_test).
inline bool swap_pace_requested(const char* swap_pace, const char* harvest_unpaced) {
    if (harvest_unpaced != nullptr && harvest_unpaced[0] == '1') return false;
    return swap_pace != nullptr && swap_pace[0] == '1';
}

// Diagnostic: number of guest reads of OSGetTime / OSGetSystemTime /
// OSGetTick (NWIIU_SWAP_PACE_STATS prints reads/s to show whether a title
// derives its time step from the guest clock).
inline std::atomic<uint64_t> g_os_time_reads{0};

// Ties the virtual guest clock (1 tick per executed instruction plus idle
// jumps) to host wall time while pacing is on, so OSGetTime advances at the
// real Espresso timebase (bus clock / 4 = 62.15 MHz):
//   * flips / vsync waits raise guest time to at least the wall target
//     (a slow guest catches up; the clock only ever moves forward);
//   * idle jumps (all threads asleep, IDLE_SKIP) never run ahead of wall:
//     the host sleeps until wall time reaches the jump target;
//   * a guest that is AHEAD of wall at a flip gets no extra virtual time, the
//     pacer's wall sleep absorbs it.
class GuestClockTie {
public:
    using NowFn = SwapPacer::NowFn;
    using SleepUntilFn = SwapPacer::SleepUntilFn;
    static constexpr double kTimebaseHz = 248625000.0 / 4.0;

    GuestClockTie(NowFn now, SleepUntilFn sleep_until,
                  double timebase_hz = kTimebaseHz)
        : now_(std::move(now)), sleep_until_(std::move(sleep_until)),
          ticks_per_ns_(timebase_hz / 1e9) {}

    bool started() const { return started_; }
    int64_t idle_sleep_ns() const { return idle_sleep_ns_; }
    // nxtimedpark (timed_park.h): the tied timebase, for wall-time deadlines of guest ticks.
    double ticks_per_ns() const { return ticks_per_ns_; }
    // nustate: guest time was replaced (a save state loaded): tie it again.
    void rebase(uint64_t guest_ticks) {
        started_ = true;
        wall0_ = now_();
        ticks0_ = guest_ticks;
    }
    void start(uint64_t guest_ticks) {
        if (!started_) {
            started_ = true;
            wall0_ = now_();
            ticks0_ = guest_ticks;
        }
    }
    // Guest ticks the wall clock says should have elapsed.
    uint64_t target_ticks() const {
        const int64_t dt = now_() - wall0_;
        return ticks0_ + (dt > 0 ? static_cast<uint64_t>(
                                       static_cast<double>(dt) * ticks_per_ns_)
                                 : 0);
    }
    // Guest ticks for a wall-clock duration at the tied timebase.
    uint64_t ticks_for_ns(int64_t ns) const {
        return ns > 0 ? static_cast<uint64_t>(static_cast<double>(ns) * ticks_per_ns_) : 0;
    }
    // The first guest tick at or after an absolute deadline on the host
    // clock shared with SwapPacer. Never restart a wait from a later sample.
    uint64_t deadline_ticks(int64_t wall_ns) const {
        if (wall_ns <= wall0_) return ticks0_;
        return ticks0_ + static_cast<uint64_t>(
            std::ceil(static_cast<double>(wall_ns - wall0_) * ticks_per_ns_));
    }
    // Flip / vsync: new guest time >= wall target, never backwards.
    uint64_t clamp_forward(uint64_t current) const {
        if (!started_) return current;
        const uint64_t t = target_ticks();
        return t > current ? t : current;
    }
    // Idle jump to `target`: wait (host sleep) until wall reaches it, so the
    // guest clock never leads wall by an idle skip. Returns the new time.
    uint64_t idle_to(uint64_t current, uint64_t target) {
        if (target <= current) return current;
        if (started_ && target > target_ticks()) {
            const double ns =
                static_cast<double>(target - ticks0_) / ticks_per_ns_;
            const int64_t before = now_();
            sleep_until_(wall0_ + static_cast<int64_t>(std::ceil(ns)));
            idle_sleep_ns_ += now_() - before;
        }
        return target;
    }

private:
    NowFn now_;
    SleepUntilFn sleep_until_;
    double ticks_per_ns_;
    bool started_{};
    int64_t idle_sleep_ns_{};
    int64_t wall0_{};
    uint64_t ticks0_{};
};

} // namespace nwii::runtime
