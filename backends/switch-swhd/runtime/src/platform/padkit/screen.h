// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): which way the GamePad panel is driven on this screen.
//  - a touch screen that IS the screen being looked at (Switch handheld): fingers hit the panel directly;
//  - a large / far screen (Switch docked, a Mac window on a TV or monitor): a pointer drives the popped-up panel:
//    the controller's gyro (or its stick), the mouse on a Mac, the touch screen where one is still at hand.
// The platform glue fills Host from what it can see (libnx operation mode; SDL display size); decide() is the policy,
// Tracker keeps a decision steady while the dock / display flaps. Pure logic, no platform headers.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace padkit::screen {

// The title word's first field: auto (the policy below), on (a controller pointer on every screen), off (never).
enum class Policy : uint8_t { automatic, on, off };

struct Host {
    bool touch = false;       // a touch screen exists
    bool docked = false;      // Switch: the picture is on the TV (operation mode console); the touch screen is out of reach
    bool mouse = false;       // a mouse / trackpad exists (Mac)
    bool fullscreen = false;  // the window fills its display
    float diag_inches = 0;    // physical diagonal of the display the window is on; 0 = unknown
};

struct Decision {
    bool touch_direct = false;     // touches on the panel's picture are GamePad touches
    bool mouse_pointer = false;    // mouse clicks / drags on the panel's picture are GamePad touches
    bool controller_pointer = false;  // the owner's controller moves a cursor over the popped-up panel (gyro / stick)
    bool operator==(const Decision& o) const {
        return touch_direct == o.touch_direct && mouse_pointer == o.mouse_pointer &&
               controller_pointer == o.controller_pointer;
    }
    bool operator!=(const Decision& o) const { return !(*this == o); }
};

// A display this large (inches) is one the player sits back from: built-in laptop panels (13-16") and the Switch
// (6.2-7") are below it, desktop monitors and TVs above.
inline constexpr float kLargeInches = 20.0f;

inline bool large_screen(const Host& h, float large_inches = kLargeInches) {
    if (h.docked) return true;
    if (std::isfinite(h.diag_inches) && h.diag_inches > 0) return h.diag_inches >= large_inches;
    // size unknown: a fullscreen window with no touch screen under it is taken as a TV / monitor
    return h.fullscreen && !h.touch;
}

inline Decision decide(Policy policy, const Host& h, float large_inches = kLargeInches) {
    Decision d;
    d.touch_direct = h.touch && !h.docked;
    d.mouse_pointer = h.mouse;
    if (policy == Policy::on) d.controller_pointer = true;
    else if (policy == Policy::automatic) d.controller_pointer = large_screen(h, large_inches);
    return d;
}

// "auto" / "on" / "off" (also "1" = on, "0" = off); false = not one of them.
inline bool parse_policy(const char* word, size_t len, Policy& out) {
    static const struct { const char* n; Policy p; } kNames[] = {
        {"auto", Policy::automatic}, {"on", Policy::on}, {"1", Policy::on}, {"off", Policy::off}, {"0", Policy::off},
    };
    for (const auto& k : kNames)
        if (std::strlen(k.n) == len && std::memcmp(k.n, word, len) == 0) return out = k.p, true;
    return false;
}

// A decision held steady: a new one is taken only after it has been seen for `settle_ns` without a break (the dock
// connector and display changes report in bursts). The first sample is taken at once. `changed` is set on the poll
// a new decision is taken: the glue lets go of any touch it holds then.
struct Tracker {
    static constexpr uint64_t kSettleNs = 500'000'000ull;
    Decision current{};
    Decision pending{};
    uint64_t pending_since = 0;
    bool started = false;
    bool waiting = false;

    Decision update(const Decision& seen, uint64_t now, bool& changed, uint64_t settle_ns = kSettleNs) {
        changed = false;
        if (!started) {
            started = true, current = seen, waiting = false;
            return current;
        }
        if (seen == current) {
            waiting = false;
            return current;
        }
        if (!waiting || seen != pending || now < pending_since) waiting = true, pending = seen, pending_since = now;
        if (now - pending_since >= settle_ns) current = seen, waiting = false, changed = true;
        return current;
    }
};

}  // namespace padkit::screen
