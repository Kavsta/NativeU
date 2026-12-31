// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): the pointer on the popped-up GamePad panel.
// While the panel is up a cursor is shown on it, and (USER 12-31) one button clicks where it is:
//  - it moves with the right stick (always: a speed curve, slower while the precision button is held), the D-pad
//    (a step per press, repeating; with a hotspot list it jumps control to control), the controller's gyro where the
//    screen's policy wants it (`fov` degrees of turn cross the panel's width), and it follows the mouse / finger.
//    All of them mix: whatever moved last is where the cursor is. It stops at the panel's edges.
//  - click (A): touch down on the press, up on the release, so a held click drags (sliders, traced lines). With a
//    hotspot list (the panel's clickable controls, title data) a press near a control lands on it.
//  - close (B): puts the panel back. recentre (none by default): the cursor to the middle.
//  - While the panel is up the click, close and recentre buttons, the D-pad and a moving right stick are the
//    pointer's, not the game's; every other button passes unchanged. A button of the pointer's still held when the
//    panel goes back stays withheld until it is let go (no half press for the game). Panel down: nothing is touched.
//  - map_to_panel: a window position (mouse, touch screen) -> the panel's 0..1 position.
//  - Arbiter: one touch at a time from two sources (the direct one: finger / mouse; the cursor): whoever pressed
//    first keeps the panel until it lets go.
// Coordinates: u, v = 0..1 of the panel from its top left. Rates: turns per second (the VPAD's and libnx's gyro
// unit; 1.0 = 360 deg/s), yaw > 0 = the controller's nose turning right, pitch > 0 = turning down (the glue maps its
// sensor's axes to that). Pure logic, no platform headers: the host tests include it.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "popup.h"
#include "screen.h"

namespace padkit::pointer {

inline constexpr uint32_t kDpadLeft = 0x0800, kDpadRight = 0x0400, kDpadUp = 0x0200, kDpadDown = 0x0100;
inline constexpr uint32_t kDpad = kDpadLeft | kDpadRight | kDpadUp | kDpadDown;

struct Config {
    bool enabled = false;                        // the title's word is there and not "off"
    screen::Policy policy = screen::Policy::automatic;  // the GYRO: auto = on large screens, on = always, off = never
    uint32_t click = 0x8000;                     // VPAD button bit (A): press = touch down, release = up
    uint32_t close = 0x4000;                     // VPAD button bit (B): puts the panel back; 0 = none
    uint32_t recentre = 0;                       // VPAD button bit, 0 = none
    uint32_t precise = 0x0020;                   // VPAD button bit (L): while held the stick is 4x slower; passes to the game
    bool dpad = true;                            // the D-pad steps the cursor (false: it stays the game's)
    float fov_deg = 40.0f;                       // gyro: degrees of turn that cross the panel's width (10..120)
    float smooth_ms = 30.0f;                     // gyro: one-pole filter on the turn rate (0..200; 0 = none)
    float dead_dps = 1.0f;                       // gyro: turn rates below this (deg/s) are sensor drift (0..20)
    float stick_speed = 0.8f;                    // panel widths per second at full stick (0 = the stick stays the game's)
    float snap = 0.04f;                          // hotspots: a press this near a control (panel widths) lands on it
    bool invert_x = false, invert_y = false;
    int owner = 0;                               // the player whose controller is the pointer (0 = the GamePad player)
    uint64_t min_down_ns = 50'000'000ull;        // a click's touch lasts at least this (a few guest frames)
    uint64_t freeze_ns = 80'000'000ull;          // the gyro holds still this long after a press (the press shakes the hand)
};

inline constexpr float kStickDead = 0.15f;
inline constexpr float kDpadStep = 1.0f / 16.0f;           // panel widths per D-pad press
inline constexpr uint64_t kDpadDelayNs = 300'000'000ull;   // held: repeats after this ...
inline constexpr uint64_t kDpadRepeatNs = 80'000'000ull;   // ... every this
inline constexpr float kPreciseFactor = 0.25f;

inline bool finite01(float x) { return std::isfinite(x) && x >= 0.0f && x <= 1.0f; }
inline float clamp01(float x) { return !(x > 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x); }  // (NaN -> 0)
inline float sane(float x, float limit) { return std::isfinite(x) ? (x > limit ? limit : (x < -limit ? -limit : x)) : 0.0f; }

inline bool parse_number(const char* p, size_t len, uint32_t max, uint32_t& out) {
    if (len == 0 || len > 6) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] < '0' || p[i] > '9') return false;
        v = v * 10 + uint32_t(p[i] - '0');
    }
    if (v > max) return false;
    out = v;
    return true;
}

// "<mode>[,key=value]..." : mode auto (gyro on large screens) | on (gyro always) | nogyro | off (no pointer; also
// "0"; "1" = on). Keys: click=<button>, close=<button>|none, recentre=<button>|none, precise=<button>|none,
// dpad=0|1, fov=<10..120>, smooth=<0..200>, dead=<0..20>, stick=<0..50 tenths of a panel width per second>,
// snap=<0..200 thousandths of the panel's width>, invert=x|y|xy, owner=<1..4>.
// Anything else (unset, "", an unknown key, a value out of range, two jobs on one button, a D-pad button with the
// D-pad stepping) is off: false, c = Config{}.
inline bool parse(const char* word, Config& c) {
    c = Config{};
    if (!word || !*word) return false;
    Config r;
    const char* p = word;
    bool first = true, off = false;
    while (true) {
        const char* end = std::strchr(p, ',');
        const size_t len = end ? size_t(end - p) : std::strlen(p);
        if (first) {
            if (len == 6 && std::memcmp(p, "nogyro", 6) == 0) r.policy = screen::Policy::off;
            else if (!screen::parse_policy(p, len, r.policy)) return false;
            else off = r.policy == screen::Policy::off;
            first = false;
        } else {
            const char* eq = static_cast<const char*>(std::memchr(p, '=', len));
            if (!eq) return false;
            const size_t klen = size_t(eq - p), vlen = len - klen - 1;
            const char* v = eq + 1;
            const auto key = [&](const char* k) { return std::strlen(k) == klen && std::memcmp(k, p, klen) == 0; };
            const auto button = [&](uint32_t& bit, bool none_ok) {
                if (none_ok && vlen == 4 && std::memcmp(v, "none", 4) == 0) return bit = 0, true;
                return (bit = padpopup::button_bit(v, vlen)) != 0;
            };
            uint32_t n = 0;
            if (key("click")) {
                if (!button(r.click, false)) return false;
            } else if (key("close")) {
                if (!button(r.close, true)) return false;
            } else if (key("recentre")) {
                if (!button(r.recentre, true)) return false;
            } else if (key("precise")) {
                if (!button(r.precise, true)) return false;
            } else if (key("dpad")) {
                if (!parse_number(v, vlen, 1, n)) return false;
                r.dpad = n != 0;
            } else if (key("fov")) {
                if (!parse_number(v, vlen, 120, n) || n < 10) return false;
                r.fov_deg = float(n);
            } else if (key("smooth")) {
                if (!parse_number(v, vlen, 200, n)) return false;
                r.smooth_ms = float(n);
            } else if (key("dead")) {
                if (!parse_number(v, vlen, 20, n)) return false;
                r.dead_dps = float(n);
            } else if (key("stick")) {
                if (!parse_number(v, vlen, 50, n)) return false;
                r.stick_speed = float(n) / 10.0f;
            } else if (key("snap")) {
                if (!parse_number(v, vlen, 200, n)) return false;
                r.snap = float(n) / 1000.0f;
            } else if (key("invert")) {
                if (vlen == 1 && *v == 'x') r.invert_x = true;
                else if (vlen == 1 && *v == 'y') r.invert_y = true;
                else if (vlen == 2 && v[0] == 'x' && v[1] == 'y') r.invert_x = r.invert_y = true;
                else return false;
            } else if (key("owner")) {
                if (!parse_number(v, vlen, 4, n) || n < 1) return false;
                r.owner = int(n) - 1;
            } else {
                return false;
            }
        }
        if (!end) break;
        p = end + 1;
    }
    // one job per button
    const uint32_t jobs[] = {r.click, r.close, r.recentre, r.precise, r.dpad ? kDpad : 0};
    uint32_t seen = 0;
    for (const uint32_t j : jobs) {
        if (j & seen) return false;
        seen |= j;
    }
    if (off) return false;  // (off: c stays Config{}, enabled false)
    r.enabled = true;
    c = r;
    return true;
}

// The panel's clickable controls (title data: the profile's hotspot word or a local file), in 0..1 of the panel.
struct Hotspot {
    float x = 0, y = 0, w = 0, h = 0;
};
inline constexpr int kMaxHotspots = 64;

// "x,y,w,h;x,y,w,h;..." in thousandths of the panel (0..1000), up to 64 rectangles, each inside the panel and not
// empty. Returns the count; -1 = not understood (use none of it).
inline int parse_hotspots(const char* word, Hotspot* out, int max) {
    if (!word || !*word) return 0;
    int n = 0;
    const char* p = word;
    while (*p) {
        if (n >= max || n >= kMaxHotspots) return -1;
        uint32_t f[4];
        for (int i = 0; i < 4; ++i) {
            size_t len = 0;
            while (p[len] >= '0' && p[len] <= '9') ++len;
            if (!parse_number(p, len, 1000, f[i])) return -1;
            p += len;
            if (i < 3) {
                if (*p != ',') return -1;
                ++p;
            }
        }
        if (f[2] == 0 || f[3] == 0 || f[0] + f[2] > 1000 || f[1] + f[3] > 1000) return -1;
        out[n++] = Hotspot{float(f[0]) / 1000.0f, float(f[1]) / 1000.0f, float(f[2]) / 1000.0f, float(f[3]) / 1000.0f};
        if (*p == ';') {
            ++p;
            if (!*p) return -1;
        } else if (*p) {
            return -1;
        }
    }
    return n;
}

// Snapping: a point inside a control stays where it is (a slider is pressed where the cursor is); a point outside
// every control but within `radius` (panel widths; vertical distances are scaled by 1 / aspect so the radius is
// round on the screen) of one moves to the nearest point just inside the nearest control. Returns the control's
// index, -1 = no control near (u, v unchanged).
inline int snap_point(const Hotspot* hs, int n, float radius, float aspect, float& u, float& v) {
    if (!hs || n <= 0 || !(aspect > 0.0f)) return -1;
    int best = -1;
    float best_d = 0, bu = u, bv = v;
    for (int i = 0; i < n; ++i) {
        const Hotspot& h = hs[i];
        if (u >= h.x && u <= h.x + h.w && v >= h.y && v <= h.y + h.h) return i;
        // the nearest point of the rectangle, pulled a hair inside so the touch is on the control
        const float inx = h.w * 0.02f, iny = h.h * 0.02f;
        const float lo_u = h.x + inx, hi_u = h.x + h.w - inx, lo_v = h.y + iny, hi_v = h.y + h.h - iny;
        const float cu = u < lo_u ? lo_u : (u > hi_u ? hi_u : u), cv = v < lo_v ? lo_v : (v > hi_v ? hi_v : v);
        const float du = cu - u, dv = (cv - v) / aspect;
        const float d = std::sqrt(du * du + dv * dv);
        if (best < 0 || d < best_d) best = i, best_d = d, bu = cu, bv = cv;
    }
    if (best < 0 || !(best_d <= radius)) return -1;
    u = bu, v = bv;
    return best;
}

// The D-pad's jump: the control whose centre is nearest in direction (dx, dy) (one of them +-1) from (u, v): it must
// lie ahead, no more than twice as far sideways as ahead; sideways distance counts double. -1 = none that way.
inline int next_hotspot(const Hotspot* hs, int n, float aspect, float u, float v, int dx, int dy) {
    if (!hs || n <= 0 || !(aspect > 0.0f)) return -1;
    int best = -1;
    float best_s = 0;
    for (int i = 0; i < n; ++i) {
        const float cu = hs[i].x + hs[i].w * 0.5f, cv = hs[i].y + hs[i].h * 0.5f;
        const float du = cu - u, dv = (cv - v) / aspect;
        const float ahead = dx ? du * float(dx) : dv * float(dy);
        const float side = std::fabs(dx ? dv : du);
        if (!(ahead > 0.005f) || side > 2.0f * ahead) continue;   // ahead, and within a cone that way
        const float score = ahead + 2.0f * side;
        if (best < 0 || score < best_s) best = i, best_s = score;
    }
    return best;
}

struct Sample {
    uint64_t now = 0;        // monotonic ns
    uint32_t buttons = 0;    // VPAD bits held
    float yaw = 0, pitch = 0;  // turns/s (see the header)
    float sx = 0, sy = 0;    // right stick, -1..1, y up
    bool gyro = false;       // use the gyro this poll (the controller has one, the screen's policy wants it)
};

struct Out {
    uint32_t buttons = 0;    // what the game gets
    bool down = false;       // the cursor presses the panel
    float u = 0.5f, v = 0.5f;
    bool cursor = false;     // draw the cursor at u, v
    bool stick_taken = false;  // the right stick moved the cursor: not the game's this poll
    bool close = false;      // the close button was pressed: put the panel back (once per press)
    int hotspot = -1;        // the control the press landed on / the D-pad jumped to, this poll
};

// One per pointer (the owner's controller). step() every poll; `on` = the panel is popped up and nothing blocks
// input. `aspect` = the panel's width / height (854 / 480).
struct Cursor {
    bool active = false;
    uint32_t wait_up = 0;       // pointer buttons held when it came up: not presses until let go
    uint32_t swallow = 0;       // pointer buttons held when it went away: not the game's until let go
    uint32_t prev = 0;          // buttons at the last poll (edges)
    bool down = false;          // the panel is pressed
    bool click_held = false;
    float u = 0.5f, v = 0.5f;
    float fy = 0, fp = 0;       // filtered yaw / pitch, turns/s
    uint64_t last = 0;
    // timers count the clock's forward steps only (a clock read out of order is no time, never a stuck timer)
    uint64_t down_for = 0;      // how long the panel has been pressed (up to min_down)
    bool undelivered = false;   // set by the Session after a poll in which the press could not be the guest's yet
    uint64_t freeze_left = 0;   // the gyro stays still this long after a press
    uint64_t dpad_wait = 0;     // until a held D-pad direction repeats
    uint32_t dpad_dir = 0;

    static uint32_t owned(const Config& c) { return c.click | c.close | c.recentre | (c.dpad ? kDpad : 0); }

    // the mouse / finger moved or pressed: the cursor is there now (last used wins)
    void place(float pu, float pv) {
        if (active && std::isfinite(pu) && std::isfinite(pv)) u = clamp01(pu), v = clamp01(pv);
    }

    Out step(const Config& c, const Sample& s, bool on, float aspect = 854.0f / 480.0f, const Hotspot* hs = nullptr,
             int nhs = 0) {
        Out o;
        if (!c.enabled || !on) {
            // the pointer went away: the panel is let go at once; its buttons still held stay withheld until let go
            const uint32_t keep = active ? (s.buttons & owned(c)) : (swallow & s.buttons);
            *this = Cursor{};
            swallow = keep;
            o.buttons = s.buttons & ~swallow;
            return o;
        }
        const uint32_t take = owned(c);
        if (!active) {
            *this = Cursor{};
            active = true, last = s.now;
            wait_up = s.buttons & take;  // a button already held when the panel popped up is not a press
            prev = s.buttons;
        }
        wait_up &= s.buttons;
        const uint32_t held = s.buttons & ~wait_up;
        const uint32_t pressed = held & ~prev;
        prev = s.buttons;
        o.buttons = s.buttons & ~take;
        // time step: never backwards, never a jump (a stalled poll must not throw the cursor across the panel)
        // (a clock read a little out of order is no time, and is not counted twice afterwards; a clock set far back
        // counts on from where it is)
        uint64_t el = 0;
        if (s.now > last) el = s.now - last, last = s.now;
        else if (last - s.now > 100'000'000ull) last = s.now;
        const float dt = el > 100'000'000ull ? 0.1f : float(double(el) * 1e-9);
        // (a press the guest has not been given yet - Session: the poll between two sources' touches - has not begun)
        if (down && !undelivered && down_for < c.min_down_ns) down_for += el > c.min_down_ns ? c.min_down_ns : el;
        undelivered = false;
        freeze_left = freeze_left > el ? freeze_left - el : 0;
        dpad_wait = dpad_wait > el ? dpad_wait - el : 0;
        if (!(aspect > 0.0f) || !std::isfinite(aspect)) aspect = 854.0f / 480.0f;
        if (c.close && (pressed & c.close)) o.close = true;
        if (c.recentre && (pressed & c.recentre)) u = v = 0.5f, fy = fp = 0.0f;
        // gyro
        if (s.gyro) {
            float yaw = sane(s.yaw, 10.0f), pitch = sane(s.pitch, 10.0f);
            if (c.invert_x) yaw = -yaw;
            if (c.invert_y) pitch = -pitch;
            // drift: rates under the dead zone are nothing, the rest starts from zero there (no step at its edge)
            const float mag = std::sqrt(yaw * yaw + pitch * pitch) * 360.0f;
            if (!(mag > c.dead_dps)) yaw = pitch = 0.0f;
            else if (c.dead_dps > 0.0f) {
                const float k = (mag - c.dead_dps) / mag;
                yaw *= k, pitch *= k;
            }
            const float tau = c.smooth_ms * 1e-3f;
            const float a = tau > 0.0f ? 1.0f - std::exp(-dt / tau) : 1.0f;
            fy += (yaw - fy) * a;
            fp += (pitch - fp) * a;
            if (!freeze_left) {
                u += fy * 360.0f * dt / c.fov_deg;
                v += fp * 360.0f * dt / c.fov_deg * aspect;
            }
        } else {
            fy = fp = 0.0f;
        }
        // right stick: past its dead zone it is the cursor's; speed grows with the square of the push
        if (c.stick_speed > 0.0f) {
            float sx = sane(s.sx, 1.0f), sy = sane(s.sy, 1.0f);
            if (c.invert_x) sx = -sx;
            if (c.invert_y) sy = -sy;
            const float mag = std::sqrt(sx * sx + sy * sy);
            if (mag > kStickDead) {
                o.stick_taken = true;
                const float m = mag > 1.0f ? 1.0f : mag;
                const float t = (m - kStickDead) / (1.0f - kStickDead);
                float speed = c.stick_speed * t * t;
                if (c.precise && (s.buttons & c.precise)) speed *= kPreciseFactor;
                u += sx / mag * speed * dt;
                v -= sy / mag * speed * dt * aspect;
            }
        }
        // D-pad: a step on the press, repeating while held; with hotspots, a jump to the next control that way
        if (c.dpad) {
            const uint32_t dir = held & kDpad;
            uint32_t go = 0;
            if (dir != dpad_dir) {
                go = dir & ~dpad_dir;  // only a direction newly pressed steps (letting one of two go is no step)
                dpad_dir = dir;
                dpad_wait = kDpadDelayNs;
            } else if (dir && !dpad_wait) {
                go = dir;
                dpad_wait = kDpadRepeatNs;
            }
            if (go) {
                const int dx = (go & kDpadRight ? 1 : 0) - (go & kDpadLeft ? 1 : 0);
                const int dy = (go & kDpadDown ? 1 : 0) - (go & kDpadUp ? 1 : 0);
                if (nhs > 0) {
                    const int jump = (dx != 0) != (dy != 0) ? next_hotspot(hs, nhs, aspect, u, v, dx, dy) : -1;
                    if (jump >= 0) u = hs[jump].x + hs[jump].w * 0.5f, v = hs[jump].y + hs[jump].h * 0.5f, o.hotspot = jump;
                } else {
                    u += float(dx) * kDpadStep, v += float(dy) * kDpadStep * aspect;
                }
            }
        }
        u = clamp01(u), v = clamp01(v);
        // click: press = touch down (on the control it is near); the touch lasts at least min_down, then follows
        // the button
        const bool ck = (held & c.click) != 0;
        if (ck && !click_held && !down) {
            if (nhs > 0) o.hotspot = snap_point(hs, nhs, c.snap, aspect, u, v);
            down = true, down_for = 0, freeze_left = c.freeze_ns;
        }
        click_held = ck;
        if (down && !click_held && down_for >= c.min_down_ns) down = false;
        o.down = down, o.u = u, o.v = v, o.cursor = true;
        return o;
    }
};

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
};
// A window position -> the panel's 0..1 position; false outside the panel (or no panel). `clamp` (a drag that
// started inside) pins an outside position to the nearest edge and returns true.
inline bool map_to_panel(const Rect& panel, float x, float y, float& u, float& v, bool clamp = false) {
    if (!(panel.w > 0.0f) || !(panel.h > 0.0f) || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(panel.x) || !std::isfinite(panel.y) || !std::isfinite(panel.w) || !std::isfinite(panel.h))
        return false;
    const float pu = (x - panel.x) / panel.w, pv = (y - panel.y) / panel.h;
    const bool inside = pu >= 0.0f && pu < 1.0f && pv >= 0.0f && pv < 1.0f;
    if (!inside && !clamp) return false;
    u = clamp01(pu), v = clamp01(pv);
    return true;
}

// The GamePad's raw touch values (VPADTouchData: x 0..4095 left to right, y 1..4095 with 4095 at the top), as the
// Mac's mouse path writes them.
inline void to_vpad_raw(float u, float v, uint16_t& x, uint16_t& y) {
    x = uint16_t(std::lround(clamp01(u) * 4095.0f));
    y = uint16_t(std::lround((1.0f - clamp01(v)) * 4094.0f + 1.0f));
}
// ... and back (the glue's raw touch -> the panel's 0..1 position); exact for every value to_vpad_raw makes.
inline void from_vpad_raw(uint16_t x, uint16_t y, float& u, float& v) {
    u = clamp01(float(x) / 4095.0f);
    v = clamp01(1.0f - (float(y) - 1.0f) / 4094.0f);
}

// (input-lib2) each platform's gyro sensor -> the pointer's turn rates (turns/s; yaw > 0 = nose right, pitch > 0 =
// nose down), for a controller held level with its face up and its far end pointing at the screen. One place for the
// signs so both glues and their tests agree; a sensor that reads the other way is a per-title "invert=" word, not a
// glue change. (Signs from the sensors' documented frames; a USER HW try confirms them.)
//  - libnx HidSixAxisSensorState.angular_velocity: rotations/s about x (right), y (far end), z (up); right-handed:
//    a positive z turn swings the nose left, a positive x turn lifts the far end.
inline void hos_turn(float x, float /*y*/, float z, float& yaw, float& pitch) {
    yaw = sane(-z, 64.0f), pitch = sane(-x, 64.0f);
}
//  - SDL_SENSOR_GYRO (SDL3 gamepad): rad/s about x (right), y (up), z (toward the player); right-handed: a positive y
//    turn swings the nose (-z) left, a positive x turn lifts it.
inline void sdl_turn(float x, float y, float /*z*/, float& yaw, float& pitch) {
    constexpr float kTurn = 6.28318530718f;  // rad per turn
    yaw = sane(-y / kTurn, 64.0f), pitch = sane(-x / kTurn, 64.0f);
}

struct Touch {
    bool down = false;
    float u = 0, v = 0;
};

// One touch from two sources. The source that pressed first owns the panel until it lets go; the other one's press
// meanwhile is dropped, and it must let go itself before it can press (no hand-over mid-drag).
struct Arbiter {
    enum Source : uint8_t { kNone, kDirect, kCursor };
    Source owner = kNone;
    bool direct_stale = false, cursor_stale = false;  // pressed while the other owned: ignored until lifted

    Touch route(const Touch& direct, const Touch& cursor) {
        if (!direct.down) direct_stale = false;
        if (!cursor.down) cursor_stale = false;
        // (the poll an owner lets go is a poll with no touch: the guest sees an up between two sources' touches)
        bool freed = false;
        if (owner == kDirect && !direct.down) owner = kNone, freed = true;
        if (owner == kCursor && !cursor.down) owner = kNone, freed = true;
        if (owner == kNone && !freed) {
            if (direct.down && !direct_stale) owner = kDirect;  // (both in one poll: the finger / mouse wins)
            else if (cursor.down && !cursor_stale) owner = kCursor;
        }
        if (owner == kDirect && cursor.down) cursor_stale = true;
        if (owner == kCursor && direct.down) direct_stale = true;
        if (owner == kDirect) return direct;
        if (owner == kCursor) return cursor;
        return Touch{};
    }
    // the panel moved (pop-up toggled, screen mode changed): whatever is held is nobody's until lifted
    void drop() {
        owner = kNone, direct_stale = true, cursor_stale = true;
    }
};

}  // namespace padkit::pointer
