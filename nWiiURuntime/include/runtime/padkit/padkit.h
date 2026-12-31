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
// The glue's side of the contract: give the controller's RAW buttons and the RAW finger / mouse state every poll,
// also behind a menu (`blocked` says so; zeroing them first looks like a release and a new press), and positions
// inside 0..1 (a position outside ends that touch until the finger lifts).
struct Session {
    Words words;
    padpopup::Hold hold;
    pointer::Cursor cursor;
    pointer::Arbiter arbiter;
    screen::Tracker screen;
    marker::Marker mark;
    bool was_popped = false;
    bool started = false;       // (the first poll has no "before": nothing moved)
    bool hold_cancel = false;   // this press of the pop-up button is nobody's until let go
    bool hold_pass = false;     // this press of the pop-up button is the game's until let go
    bool direct_gate = false;   // this finger / mouse press is nobody's until lifted

    // The glue may run the two halves apart (the Switch reads the touch screen between them): hold_button() where
    // the controller's buttons are read, pointer() once the direct touch is known. poll() = both, in that order.
    Out poll(const In& in) {
        Out o;
        o.buttons = hold_button(in.now, in.buttons, in.panel, in.blocked || !in.owner_live, o.toggled, o.progress);
        In rest = in;
        rest.buttons = o.buttons;
        const bool toggled = o.toggled;
        const float progress = o.progress;
        o = pointer(rest);
        o.toggled = o.toggled || toggled, o.progress = progress;
        return o;
    }

    // 1. the pop-up's held button (off: the button is the game's as it is). Returns the buttons after it.
    // `blocked`: a menu / card is up, or the owner's controller is gone. One press has one fate: a press the game
    // already had (made with no panel) stays the game's until let go; a press withheld for the hold, or made behind
    // a menu, is nobody's until let go once the panel goes or a menu comes (no pulse, no second toggle).
    uint32_t hold_button(uint64_t now, uint32_t buttons, bool panel, bool blocked, bool& toggled, float& progress) {
        toggled = false, progress = 0;
        const uint32_t m = words.popup.mask;
        if (!m) return buttons;
        if (!(buttons & m)) {
            hold_cancel = hold_pass = false;
            if (!panel || blocked) {
                hold = padpopup::Hold{};
                return buttons;
            }
        } else if (hold_cancel) {
            return buttons & ~m;
        } else if (hold_pass) {
            return buttons;
        } else if (!panel || blocked) {
            const bool withheld = hold.down || (panel && blocked);
            hold = padpopup::Hold{};
            if (withheld) return hold_cancel = true, buttons & ~m;
            return hold_pass = true, buttons;
        }
        const uint32_t out = hold.apply(words.popup, buttons, now, toggled);
        progress = hold.progress(words.popup, now);
        return out;
    }

    // 2-4. the screen, the pointer and the touch; in.buttons = what hold_button() returned. Out.toggled is the
    // pointer's close button only, Out.progress is not set.
    Out pointer(const In& in) {
        Out o;
        o.buttons = in.buttons;
        // 2. this screen
        bool mode_changed = false;
        o.mode = screen.update(screen::decide(words.pointer.policy, in.host), in.now, mode_changed);
        if (started && (in.popped != was_popped || mode_changed)) arbiter.drop();
        was_popped = in.popped, started = true;
        if (!words.pointer.enabled) {
            // no pointer word: the touch is the glue's own, exactly as it gave it (the builds before the pointer);
            // only the dot and the log line look at it
            o.mode.controller_pointer = false;
            o.touch = in.direct;
            mark_touch(o, in);
            return o;
        }
        // 3. one touch at a time: the finger / mouse where this screen takes it, or the cursor's click. A press
        // this screen does not take, held behind a menu or with a bad position is nobody's until lifted.
        pointer::Touch direct = in.direct;
        if (!in.direct.down) direct_gate = false;
        else if (!(o.mode.touch_direct || o.mode.mouse_pointer) || in.blocked ||
                 !(pointer::finite01(direct.u) && pointer::finite01(direct.v)))
            direct_gate = true;
        if (direct_gate) direct.down = false;
        // 4. the pointer: over a popped-up panel, with the owner's controller; the gyro where the screen wants it
        const bool on = words.pointer.enabled && in.popped && in.panel && !in.blocked && in.owner_live;
        pointer::Sample s;
        s.now = in.now, s.buttons = in.buttons, s.yaw = in.yaw, s.pitch = in.pitch, s.sx = in.sx, s.sy = in.sy;
        s.gyro = in.gyro && o.mode.controller_pointer;
        // (the finger / mouse is the last thing used: the cursor is under it)
        if (direct.down && arbiter.owner != pointer::Arbiter::kCursor && !arbiter.direct_stale)
            cursor.place(direct.u, direct.v);
        const pointer::Out p = cursor.step(words.pointer, s, on, in.aspect, words.hotspots, words.hotspot_count);
        o.buttons = p.buttons, o.cursor = p.cursor, o.cu = p.u, o.cv = p.v, o.stick_taken = p.stick_taken;
        o.gyro_used = p.cursor && s.gyro;
        if (p.close) o.toggled = true;
        o.touch = arbiter.route(direct, pointer::Touch{p.down, p.u, p.v});
        // (the up between two sources' touches: the click's minimum length starts when the guest gets it)
        if (p.down && arbiter.owner == pointer::Arbiter::kNone && !arbiter.cursor_stale) cursor.undelivered = true;
        o.from_cursor = o.touch.down && arbiter.owner == pointer::Arbiter::kCursor;
        mark_touch(o, in);
        return o;
    }

    // the dot where the guest got the touch (titles with the pop-up word only; the glue draws it on the panel)
    void mark_touch(Out& o, const In& in) {
        o.touch_edge = mark.update(o.touch, in.now);
        if (words.touch_mark && words.popup.mask) o.mark_alpha = mark.alpha(in.now), o.mark_u = mark.u, o.mark_v = mark.v;
    }
};

}  // namespace padkit
