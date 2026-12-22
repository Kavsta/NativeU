#pragma once

// yoshistall 2026-12-21: NWIIU_IDLE_SKIP policy while the guest clock is tied
// to wall time (NWIIU_SWAP_PACE clock tie).
//
// IDLE_SKIP was made for virtual time: guest threads that spin on
// OSYieldThread never advance a per-instruction clock, so after 4 x live short
// reschedule slices the scheduler jumps to the earliest sleeper / alarm. With
// the clock tie the guest clock already follows wall time, so the jump buys
// nothing; it only SLEEPS the host until that target while threads are still
// runnable. In Yoshi's heavy 1-4 section the earliest sleepers are 8-16 ms
// background pollers (gfl::NFP::tagDetectThread_, ErrorViewer), and the streak
// also counts their own short sleep slices, so the skip fired several times a
// frame: ~80 ms of host sleep per frame, 10 fps (Machine::run IDLE_SKIP call
// site = 84 % of a 5 s sample).
//
// NWIIU_IDLE_SKIP_TIED_US=<us> bounds the tied jump to <us> (0 = never sleep
// while threads are runnable). Unset / invalid = legacy behaviour (unbounded).
// The untied (virtual time) behaviour is unchanged in every case.

#include <cstdint>
#include <cstdlib>
#include <optional>

namespace nwii::runtime::idleskip {

// -1 = legacy (unset/invalid); else 0..100000 us.
inline int64_t parse_tied_us(const char* text) {
    if (text == nullptr || text[0] < '0' || text[0] > '9') return -1;
    char* end = nullptr;
    const unsigned long v = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || v > 100000) return -1;
    return static_cast<int64_t>(v);
}

// Target guest tick of an IDLE_SKIP jump, or 0 = no jump.
//   now           current guest tick (wall target when tied)
//   sleeper       earliest sleeper wake tick, 0 = none
//   alarm         next armed alarm tick, if any
//   tied          clock tie started (guest time = wall time)
//   tied_cap      max jump length in ticks while tied, < 0 = unbounded
inline uint64_t jump_target(uint64_t now, uint64_t sleeper,
                            std::optional<uint64_t> alarm, bool tied,
                            int64_t tied_cap) {
    uint64_t target = sleeper;
    if (alarm && (target == 0 || *alarm < target)) target = *alarm;
    if (target <= now) return 0;
    if (tied && tied_cap >= 0) {
        if (tied_cap == 0) return 0;
        const uint64_t cap = now + static_cast<uint64_t>(tied_cap);
        if (target > cap) target = cap;
    }
    return target;
}

}  // namespace nwii::runtime::idleskip
