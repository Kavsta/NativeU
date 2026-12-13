#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace nwii::runtime {
// A guest yield is a scheduling request. Only consider a short host wait
// after a full streak of short voluntary yields while a flip is pending.
// Ownership is scoped to a single cooperative Machine::run, including reentry.
class FlipPoll {
public:
    explicit FlipPoll(bool enabled) : previous_(active_) {
        active_ = enabled ? this : nullptr;
    }
    ~FlipPoll() { active_ = previous_; }
    FlipPoll(const FlipPoll&) = delete;
    FlipPoll& operator=(const FlipPoll&) = delete;

    static void waiting(uint32_t thread) {
        if (active_) active_->presenter_ = thread;
    }
    static void yielded() {
        if (active_) active_->yield_ = true;
    }
    uint32_t presenter() const { return presenter_; }
    bool record(uint32_t thread, uint64_t instructions) {
        const bool did_yield = yield_;
        yield_ = false;
        if (!presenter_ || !did_yield || instructions >= 512) {
            count_ = 0;
            return false;
        }
        samples_[count_++] = thread;
        if (count_ < samples_.size()) return false;
        count_ = 0;
        return true;
    }
    bool sampled(uint32_t address) const {
        return std::find(samples_.begin(), samples_.end(), address) != samples_.end();
    }
    void begin_slice(uint32_t thread) {
        if (thread == presenter_) {
            presenter_ = 0;
            count_ = 0;
        }
        yield_ = false;
    }
    static constexpr uint64_t deadline(uint64_t now, uint64_t wake, uint64_t hz) {
        // Leave a margin for the scheduler around imminent wakeups.
        if (wake <= now || wake - now <= hz / 10000) return now;
        return now + std::min(wake - now - hz / 10000, hz / 2500);
    }

private:
    inline static thread_local FlipPoll* active_{};
    FlipPoll* previous_;
    uint32_t presenter_{}, count_{};
    bool yield_{};
    std::array<uint32_t, 32> samples_{};
};
}
