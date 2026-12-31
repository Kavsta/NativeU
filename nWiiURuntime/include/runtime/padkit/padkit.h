// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib, 2026-12-31): ONE shared input library for the GamePad panel on one screen and for several
// players. The same files in NativeU (nWiiURuntime/include/runtime/padkit) and the SWHD fork
// (runtime/src/platform/padkit); tests/check_sync.sh compares the two copies. Pure logic: no SDL, no libnx, no guest
// memory. The platform glue is thin: it fills In every controller poll and applies Out.
//
//   popup.h    the hold-to-toggle button of the GamePad panel pop-up (was pad_popup.h; namespace padpopup)
//   screen.h   which way the panel is driven on this screen (handheld touch / docked or large: pointer)
//   pointer.h  the pointer: stick / D-pad / gyro cursor, click + drag, close, hotspots, window -> panel mapping
//   marker.h   the dot where a touch landed + the per-touch log line
//   players.h  player slots -> the guest's GamePad + Pro Controllers; the pointer's owner
//   padkit.h   Session: the above in the order every platform runs them (this file)
//   replay.h   recorded input streams -> expected guest pad / touch state (the e2e test set both platforms share)
//
// Words (title profile rows; the platform prefixes them: NWIIU_ on the Mac, YEXP_ on the Switch):
//   <P>PAD_POPUP   = <button>[:<ms>]              unchanged (popup.h)
//   <P>PAD_POINTER  = <auto|on|nogyro|off>[,key=value]... the pointer on the popped-up panel (pointer.h); unset = off
//   <P>PAD_HOTSPOTS = x,y,w,h;...               the panel's clickable controls, thousandths (pointer.h); title data
//   <P>PAD_TOUCH_MARK = 0|1                     the dot where a touch landed (marker.h); default on
//   <P>PLAYERS     = 1..4                         unchanged (players.h: count_from)
#pragma once

#include "marker.h"
#include "players.h"
#include "pointer.h"
#include "popup.h"
#include "screen.h"

namespace padkit {

struct Words {
    padpopup::Config popup;     // mask 0 = off
    pointer::Config pointer;    // enabled false = off
    pointer::Hotspot hotspots[pointer::kMaxHotspots];
    int hotspot_count = 0;
    bool touch_mark = true;
};

// The words; each is off when not understood. Returns a bit per word that was there but not understood
// (1 = popup, 2 = pointer, 4 = hotspots, 8 = the pointer uses the pop-up's own button), for the glue's log line.
inline unsigned parse_words(const char* popup, const char* pointer_word, Words& w, const char* hotspots = nullptr,
                            const char* touch_mark = nullptr) {
    unsigned bad = 0;
    w.hotspot_count = 0;
    w.touch_mark = marker::word_on(touch_mark);
    if (!padpopup::parse(popup, w.popup) && popup && *popup && !(popup[0] == '0' && !popup[1])) bad |= 1;
    if (!pointer::parse(pointer_word, w.pointer) && pointer_word && *pointer_word) {
        screen::Policy p;
        const char* comma = std::strchr(pointer_word, ',');
        const size_t len = comma ? size_t(comma - pointer_word) : std::strlen(pointer_word);
        if (!(screen::parse_policy(pointer_word, len, p) && p == screen::Policy::off)) bad |= 2;
    }
    // the pointer needs a pop-up to point at, and the pop-up's button stays the pop-up's
    if (!w.popup.mask) w.pointer = pointer::Config{};
    if (w.pointer.enabled && ((pointer::Cursor::owned(w.pointer) | w.pointer.precise) & w.popup.mask))
        w.pointer = pointer::Config{}, bad |= 8;
    if (w.pointer.enabled) {
        const int n = pointer::parse_hotspots(hotspots, w.hotspots, pointer::kMaxHotspots);
        if (n < 0) bad |= 4;
        else w.hotspot_count = n;
    }
    return bad;
}

struct In {
    uint64_t now = 0;           // monotonic ns
    uint32_t buttons = 0;       // the pop-up owner's controller: VPAD bits held
    float yaw = 0, pitch = 0;   // its gyro, turns/s (pointer.h)
    float sx = 0, sy = 0;       // its right stick
    bool gyro = false;          // it has a live gyro
    bool owner_live = true;     // the owner's slot has a controller (players::pointer_player >= 0)
    screen::Host host;          // this screen
    bool popped = false;        // the panel is popped up now (the renderer's state)
    bool panel = true;          // a GamePad picture exists that can pop up (false: Pro Controller mode, GamePad view)
    bool blocked = false;       // a menu / loading card has the controller
    pointer::Touch direct;      // finger / mouse on the panel, already mapped by the glue (down, u, v)
    float aspect = 854.0f / 480.0f;
};

struct Out {
    uint32_t buttons = 0;       // what the game gets
    bool toggled = false;       // pop the panel up / put it back (once per hold, or the pointer's close button)
    float progress = 0;         // how far the hold is, 0..1 (the hint)
    pointer::Touch touch;       // the GamePad touch
    bool from_cursor = false;   // ... and it is the cursor's click (not the finger / mouse)
    bool touch_edge = false;    // the touch went down this poll (the log line)
    bool cursor = false;        // draw the cursor at cu, cv (0..1 of the panel)
    float cu = 0.5f, cv = 0.5f;
    bool stick_taken = false;   // the right stick is the cursor's this poll
    bool gyro_used = false;     // the gyro moves the cursor (this screen's policy)
    float mark_alpha = 0;       // the touch dot: opacity (0 = none) at mark_u, mark_v
    float mark_u = 0, mark_v = 0;
    screen::Decision mode;      // the screen's decision in force
};

// One per pop-up (its owner's controller). poll() once per controller poll.
struct Session {
    Words words;
    padpopup::Hold hold;
    pointer::Cursor cursor;
    pointer::Arbiter arbiter;
    screen::Tracker screen;
    marker::Marker mark;
    bool was_popped = false;
    bool started = false;       // (the first poll has no "before": nothing moved)

    Out poll(const In& in) {
        Out o;
        o.buttons = in.buttons;
        // 1. the pop-up's held button (off / no panel: the button is the game's as it is)
        if (words.popup.mask) {
            if (!in.panel) {
                hold = padpopup::Hold{};
            } else {
                const uint32_t held = in.blocked ? in.buttons & ~words.popup.mask : in.buttons;
                o.buttons = hold.apply(words.popup, held, in.now, o.toggled);
                o.progress = hold.progress(words.popup, in.now);
            }
        }
        // 2. this screen
        bool mode_changed = false;
        o.mode = screen.update(screen::decide(words.pointer.policy, in.host), in.now, mode_changed);
        if (!words.pointer.enabled) o.mode.controller_pointer = false;
        // 3. one touch at a time: the finger / mouse where this screen takes it, or the cursor's click
        if (started && (in.popped != was_popped || mode_changed)) arbiter.drop();
        was_popped = in.popped, started = true;
        pointer::Touch direct = in.direct;
        if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked) direct.down = false;
        if (direct.down && !(pointer::finite01(direct.u) && pointer::finite01(direct.v))) direct.down = false;
        // 4. the pointer: over a popped-up panel, with the owner's controller; the gyro where the screen wants it
        const bool on = words.pointer.enabled && in.popped && in.panel && !in.blocked && in.owner_live;
        pointer::Sample s;
        s.now = in.now, s.buttons = o.buttons, s.yaw = in.yaw, s.pitch = in.pitch, s.sx = in.sx, s.sy = in.sy;
        s.gyro = in.gyro && o.mode.controller_pointer;
        // (the finger / mouse is the last thing used: the cursor is under it)
        if (direct.down && arbiter.owner != pointer::Arbiter::kCursor && !arbiter.direct_stale)
            cursor.place(direct.u, direct.v);
        const pointer::Out p = cursor.step(words.pointer, s, on, in.aspect, words.hotspots, words.hotspot_count);
        o.buttons = p.buttons, o.cursor = p.cursor, o.cu = p.u, o.cv = p.v, o.stick_taken = p.stick_taken;
        o.gyro_used = p.cursor && s.gyro;
        if (p.close) o.toggled = true;
        o.touch = arbiter.route(direct, pointer::Touch{p.down, p.u, p.v});
        o.from_cursor = o.touch.down && arbiter.owner == pointer::Arbiter::kCursor;
        o.touch_edge = mark.update(o.touch, in.now);
        if (words.touch_mark) o.mark_alpha = mark.alpha(in.now), o.mark_u = mark.u, o.mark_v = mark.v;
        return o;
    }
};

}  // namespace padkit
