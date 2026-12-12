#pragma once

#include <cstdint>

namespace nwii::runtime {

// Pace one emulated swap for the TV and GamePad together. Use the last
// actual swap as the origin so a late frame never triggers a catch-up burst.
class Mp10Pacing {
public:
    static constexpr uint64_t period_ns = (1'000'000'000ull + 59) / 60;
    struct Sample {
        uint64_t swap_ns;
        uint64_t work_ns;
        uint64_t waited_ns;
    };

    template<class Clock, class Wait>
    Sample pace(Clock now, Wait wait) {
        const auto start = now();
        const auto work = started_ ? start - previous_ : 0;
        auto end = start;
        while (started_ && end - previous_ < period_ns) {
            wait(period_ns - (end - previous_));
            end = now();
        }
        started_ = true;
        previous_ = end;
        return {end, work, end - start};
    }

private:
    uint64_t previous_{};
    bool started_{};
};

} // namespace nwii::runtime
