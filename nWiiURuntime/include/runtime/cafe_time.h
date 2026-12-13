#pragma once
#include "runtime/swap_pacer.h"

#include <cstdint>

namespace nwii::runtime {

// Timed event waits are signed nanoseconds. Round a positive minimum wait
// up to the next timer tick. Split first so large durations cannot overflow.
constexpr uint64_t event_wait_ticks(int64_t ns, uint32_t hz) {
    if (ns <= 0) return 0;
    constexpr uint64_t billion = 1'000'000'000;
    const auto value = static_cast<uint64_t>(ns);
    return (value / billion) * hz +
           ((value % billion) * hz + billion - 1) / billion;
}

// First boundary strictly after elapsed. Work within the current second
// so a fractional number of ticks per period never accumulates drift.
constexpr uint64_t next_vblank_tick(uint64_t elapsed, uint32_t hz, uint32_t rate) {
    const auto within = elapsed % hz;
    const auto next = within * rate / hz + 1;
    return elapsed - within + (next * hz + rate - 1) / rate;
}

// A native block has a CPU context but no Machine pointer. Bind its timebase
// only for this dispatch scope, including any nested guest callbacks.
class GuestTimebaseScope {
public:
    explicit GuestTimebaseScope(const GuestClockTie* clock) : previous_(active_) {
        active_ = clock;
    }
    ~GuestTimebaseScope() { active_ = previous_; }
    GuestTimebaseScope(const GuestTimebaseScope&) = delete;
    GuestTimebaseScope& operator=(const GuestTimebaseScope&) = delete;

    static uint64_t read(uint64_t fallback) {
        return active_ && active_->started() ? active_->target_ticks() : fallback;
    }

private:
    inline static thread_local const GuestClockTie* active_{};
    const GuestClockTie* previous_;
};
} // namespace nwii::runtime
