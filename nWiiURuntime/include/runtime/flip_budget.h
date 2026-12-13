#pragma once
#include <cstdint>
namespace nwii::runtime {
// Cooperative execution, using the active guest clock. Account for a single flip
// interval, leaving the existing presenter responsible for the wall-clock cap.
// A late swap earns no credit. Do not infer a prior flip on the first one.
constexpr uint64_t remaining_flip_ticks(uint64_t last, uint64_t now,
                                        uint32_t interval, uint32_t timer_hz) {
    if (interval != 1 || !last || now < last) return 0;
    const uint64_t period = timer_hz / 60;
    const auto elapsed = now - last;
    return elapsed < period ? period - elapsed : 0;
}
}
