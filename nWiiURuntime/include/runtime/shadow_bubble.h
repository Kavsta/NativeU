#pragma once

// Shadow bubble (yoshi3p lane B, 2026-12-31): the extra player body of
// runtime/shadow_player.h goes into the game's own "bubble" (the revive
// float a co-op player gets when it leaves the screen) like the game's
// second player does. Title-neutral: every address and offset comes from the
// spec.
//
// Why it is needed: the game's off-screen check walks its two player numbers
// only (the camera loop asks the stage list for positions 0 and 1), so a third
// body that leaves the screen or falls into a pit is never bubbled. Death is
// handled by the game itself (its "dead" act looks up a living player by
// number and starts the bubble next to it), and the bubble's float, steering
// and pop-out run in the body's own act code. So this module only (1) starts
// the bubble when the shadow has been off screen for `out` frames, through the
// same virtual the game's camera calls for its own players, and (2) tells the
// shadow's leash to hold off while the body is in the bubble / death / revive
// acts or waiting to be bubbled (the leash teleported the floating bubble back
// to player 1 every second: USER playtest 12-31 "the egg does not float").
// The leash stays as the fallback: a body that is off screen for `out + grace`
// frames without reaching a bubble act (transformations, a refused call) is
// still put back next to player 1.
//
//   NWIIU_SHADOW_BUBBLE=0          off (default on when the spec is given)
//   NWIIU_SHADOW_BUBBLE_SPEC=...   the title's layout ("k=v,k=v", hex unless noted):
//
//     actobj=4FC     body + actobj = pointer to the body's action owner;
//     actctrl=28     owner + actctrl = the action controller ("act ctrl")
//     act=1D4        act ctrl + act = the current act id (word)
//     vt=20          act ctrl + vt = its vtable; vtable + bubble = the
//     bubble=4B4     game's "start the bubble" virtual(act ctrl, bubble_arg)
//     bubble_arg=1   (the camera's own call passes 1)
//     calm=26+27+6B  acts ('+'-separated) in which the body is the game's own:
//                    bubble float, revive flight, death, ... (no count, the
//                    leash holds)
//     skip=1F+20     acts in which off screen does not count (pipes, section
//                    changes, being carried) and the leash holds
//     ride=564       optional: body + ride = a word that is non-zero while the
//                    body is transformed / riding; then no bubble (the leash
//                    is the fallback)
//     view=102A7714  the game's view: a pointer (the stage manager), + view1
//     view1=E4       -> + view2 -> the gameplay camera, whose clip planes the
//     view2=1D0      game's own visibility test uses (n.p + d >= -r = inside)
//     planes=3D8     camera + planes = nplanes planes of 4 floats (nx ny nz d)
//     nplanes=6      decimal
//     margin=0       decimal world units: off screen = further than this
//                    outside a plane (the game's test uses a 0.25 radius)
//     pos=AC         body + pos = the x, y, z the game's visibility test uses
//     out=..         decimal frames off screen before the bubble starts
//     grace=120      decimal frames after `out` before the leash may act
//     retry=60       decimal frames between two bubble calls that did not take
//     calm_cap=1800  decimal frames a body may stay in calm / skip acts with the
//                    leash held (a body stuck there gets the leash back)
//
// Each frame the runtime calls Bubble::step with the shadow body (0 = none).

#include "runtime/memory.h"

#include <bitset>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace nwii::runtime::sbubble {

struct Spec {
    uint32_t actobj = 0, actctrl = 0, act = 0, vt = 0x20, bubble = 0, bubble_arg = 1;
    uint32_t ride = 0, view = 0, view1 = 0, view2 = 0, planes = 0, nplanes = 6;
    uint32_t margin = 0, pos = 0xAC;
    uint32_t out = 0, grace = 120, retry = 60, calm_cap = 1800;
    std::bitset<256> calm, skip;
};

// Throws std::runtime_error naming the problem.
inline Spec parse_spec(std::string_view text) {
    Spec s;
    unsigned seen = 0;
    auto num = [](std::string_view key, std::string_view v, int base) -> uint32_t {
        if (v.empty()) throw std::runtime_error("bubble spec: empty value for " + std::string(key));
        std::string tmp(v);
        char* end = nullptr;
        const unsigned long n = std::strtoul(tmp.c_str(), &end, base);
        if (end == nullptr || *end != '\0' || n > 0xFFFFFFFFul || tmp[0] == '-')
            throw std::runtime_error("bubble spec: bad value for " + std::string(key) + ": " + tmp);
        return static_cast<uint32_t>(n);
    };
    auto acts = [&](std::string_view key, std::string_view v, std::bitset<256>& set) {
        for (;;) {  // every '+'-separated piece must be a number (no empty piece)
            const size_t plus = v.find('+');
            const uint32_t a = num(key, v.substr(0, plus), 16);
            if (a > 255) throw std::runtime_error("bubble spec: act id above FF in " + std::string(key));
            set.set(a);
            if (plus == std::string_view::npos) break;
            v = v.substr(plus + 1);
        }
    };
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) throw std::runtime_error("bubble spec: no '=' in " + std::string(item));
        const std::string_view k = item.substr(0, eq), v = item.substr(eq + 1);
        if (k == "calm") { acts(k, v, s.calm); continue; }
        if (k == "skip") { acts(k, v, s.skip); continue; }
        struct Key { std::string_view name; uint32_t Spec::*field; unsigned bit; int base; };
        static constexpr Key keys[] = {
            {"actobj", &Spec::actobj, 1, 16}, {"actctrl", &Spec::actctrl, 2, 16}, {"act", &Spec::act, 4, 16},
            {"bubble", &Spec::bubble, 8, 16}, {"view", &Spec::view, 16, 16},   {"view1", &Spec::view1, 32, 16},
            {"view2", &Spec::view2, 64, 16},  {"planes", &Spec::planes, 128, 16}, {"out", &Spec::out, 256, 10},
            {"vt", &Spec::vt, 0, 16},         {"bubble_arg", &Spec::bubble_arg, 0, 16},
            {"ride", &Spec::ride, 0, 16},     {"nplanes", &Spec::nplanes, 0, 10}, {"margin", &Spec::margin, 0, 10},
            {"pos", &Spec::pos, 0, 16},       {"grace", &Spec::grace, 0, 10},     {"retry", &Spec::retry, 0, 10},
            {"calm_cap", &Spec::calm_cap, 0, 10},
        };
        bool known = false;
        for (const Key& key : keys) {
            if (key.name != k) continue;
            s.*key.field = num(k, v, key.base);
            seen |= key.bit;
            known = true;
        }
        if (!known) throw std::runtime_error("bubble spec: unknown key " + std::string(k));
    }
    if (seen != 511)
        throw std::runtime_error("bubble spec: needs actobj, actctrl, act, bubble, view, view1, view2, planes and out");
    if (s.bubble == 0 || s.act == 0) throw std::runtime_error("bubble spec: act and bubble must be offsets");
    if (s.view == 0) throw std::runtime_error("bubble spec: view must be an address");
    if (s.nplanes == 0 || s.nplanes > 8) throw std::runtime_error("bubble spec: nplanes must be 1..8");
    if (s.retry == 0) throw std::runtime_error("bubble spec: retry must be > 0");
    return s;
}

// NWIIU_SHADOW_BUBBLE: unset = on (the spec decides), "0" = off.
inline bool enabled_in(const char* env) {
    return env == nullptr || std::strtol(env, nullptr, 10) != 0;
}

enum class Screen { unknown, on, off };

class Bubble {
public:
    explicit Bubble(Spec spec) : spec_(spec) {}
    const Spec& spec() const { return spec_; }

    struct Frame {
        uint32_t call_fn = 0, call_a0 = 0, call_a1 = 0;  // one guest call now (fn 0 = none)
        bool hold_leash = false;  // the shadow's leash must not act this frame
        uint32_t act = 0xFFFFFFFFu;  // the body's act (all ones = unreadable)
        Screen screen = Screen::unknown;
        uint32_t count = 0;  // consecutive frames off screen
    };

    // yoshi3p int: the act is one of the game's own egg / revive / dead acts (calm=).
    bool calm_act(uint32_t act) const { return act < 256 && spec_.calm.test(act); }

    // reviewfix 01-01: the body (any player, e.g. the shadow's source) is in one of those acts now; no body,
    // no act ctrl or unreadable memory = no. Throws nothing.
    bool calm_body(const GuestMemory& memory, uint32_t body) const {
        if (body == 0) return false;
        const uint32_t ctrl = act_ctrl(memory, body);
        if (ctrl == 0) return false;
        try {
            return calm_act(memory.read32(ctrl + spec_.act, 0));
        } catch (const GuestFault&) {
            return false;
        }
    }

    // The body's act ctrl (0 = none / unreadable). Throws nothing.
    uint32_t act_ctrl(const GuestMemory& memory, uint32_t body) const {
        try {
            const uint32_t owner = memory.read32(body + spec_.actobj, 0);
            return owner != 0 ? memory.read32(owner + spec_.actctrl, 0) : 0;
        } catch (const GuestFault&) {
            return 0;
        }
    }

    // On / off screen for a body, by the game camera's clip planes (unknown:
    // no camera, unreadable memory).
    Screen screen(const GuestMemory& memory, uint32_t body) const {
        try {
            const uint32_t stage = memory.read32(spec_.view, 0);
            if (stage == 0) return Screen::unknown;
            const uint32_t holder = memory.read32(stage + spec_.view1, 0);
            if (holder == 0) return Screen::unknown;
            const uint32_t camera = memory.read32(holder + spec_.view2, 0);
            if (camera == 0) return Screen::unknown;
            float p[3];
            for (uint32_t i = 0; i < 3; ++i) p[i] = f32(memory.read32(body + spec_.pos + 4 * i, 0));
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return Screen::off;
            bool any = false;
            for (uint32_t k = 0; k < spec_.nplanes; ++k) {
                const uint32_t pl = camera + spec_.planes + 16 * k;
                const float nx = f32(memory.read32(pl, 0)), ny = f32(memory.read32(pl + 4, 0));
                const float nz = f32(memory.read32(pl + 8, 0)), d = f32(memory.read32(pl + 12, 0));
                if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz) || !std::isfinite(d)) return Screen::unknown;
                if (nx == 0.0f && ny == 0.0f && nz == 0.0f) continue;  // an unset plane
                any = true;
                if (nx * p[0] + ny * p[1] + nz * p[2] + d < -static_cast<float>(spec_.margin)) return Screen::off;
            }
            return any ? Screen::on : Screen::unknown;
        } catch (const GuestFault&) {
            return Screen::unknown;
        }
    }

    // Once per game frame with the shadow body (0 = none). settle (yoshi3p int): the body
    // has just been placed at a level start (runtime/shadow_player.h settle=): counted as on screen.
    Frame step(const GuestMemory& memory, uint32_t body, bool settle = false) {
        Frame f;
        uint32_t level = 0;  // the stage object: a new level starts from zero even at the same body address
        try {
            level = memory.read32(spec_.view, 0);
        } catch (const GuestFault&) {
            level = 0;
        }
        if (body != body_ || level != level_) {  // another body / level (respawn, state load): nothing carries over
            body_ = body;
            level_ = level;
            count_ = wait_ = calm_ = 0;
        }
        if (body == 0) return f;
        if (wait_ > 0) --wait_;
        const uint32_t ctrl = act_ctrl(memory, body);
        uint32_t act = 0xFFFFFFFFu;
        if (ctrl != 0) {
            try {
                act = memory.read32(ctrl + spec_.act, 0);
            } catch (const GuestFault&) {
                act = 0xFFFFFFFFu;
            }
        }
        f.act = act;
        if (act < 256 && (spec_.calm.test(act) || spec_.skip.test(act))) {
            count_ = 0;
            if (calm_ < 0xFFFFFFFFu) ++calm_;
            // the game moves the body (bubble, death, pipe ...); a body stuck
            // there longer than calm_cap frames gets the leash back
            f.hold_leash = calm_ <= spec_.calm_cap;
            return f;
        }
        calm_ = 0;
        if (settle) {  // the START camera frames P1 + P2 only: not off screen yet
            count_ = 0;
            f.screen = Screen::on;
            f.hold_leash = true;
            return f;
        }
        f.screen = screen(memory, body);
        if (f.screen == Screen::off) {
            if (count_ < 0xFFFFFFFFu) ++count_;
        } else if (f.screen == Screen::on) {
            count_ = 0;
        } else if (count_ > 0 && count_ < 0xFFFFFFFFu) {
            ++count_;  // unknown while waiting: the clock runs (the hold ends), but no call without a view
        }
        f.count = count_;
        if (spec_.ride != 0) {
            bool riding = true;  // unreadable: as if transformed (the leash keeps it near)
            try {
                riding = memory.read32(body + spec_.ride, 0) != 0;
            } catch (const GuestFault&) {
            }
            if (riding) return f;  // transformed: no bubble, the leash is the fallback
        }
        // on screen the leash waits (USER 12-31: a leash pull on screen kept
        // the third Yoshi from ever leaving, so it never floated as an egg);
        // an unknown view with nothing counted leaves the leash on
        if (count_ == 0) {
            f.hold_leash = f.screen == Screen::on;
            return f;
        }
        // waiting to be bubbled: the leash waits too, until the fallback time
        f.hold_leash = count_ < static_cast<uint64_t>(spec_.out) + spec_.grace;
        if (f.screen != Screen::off || count_ < spec_.out || wait_ > 0 || ctrl == 0 || act >= 256) return f;
        uint32_t fn = 0;
        try {
            const uint32_t vtable = memory.read32(ctrl + spec_.vt, 0);
            if (vtable != 0) fn = memory.read32(vtable + spec_.bubble, 0);
        } catch (const GuestFault&) {
            fn = 0;
        }
        if (fn == 0) return f;
        f.call_fn = fn;
        f.call_a0 = ctrl;
        f.call_a1 = spec_.bubble_arg;
        wait_ = spec_.retry;
        ++bubbles_;
        return f;
    }

    // The runtime did not issue the call step() asked for (another guest
    // call had this frame): ask again next frame.
    void not_taken() {
        if (wait_ != 0 && bubbles_ > 0) {
            wait_ = 0;
            --bubbles_;
        }
    }

    void reset() {
        const uint64_t b = bubbles_;
        *this = Bubble(spec_);
        bubbles_ = b;
    }
    uint64_t bubbles() const { return bubbles_; }

private:
    static float f32(uint32_t w) {
        float v;
        std::memcpy(&v, &w, sizeof v);
        return v;
    }
    Spec spec_;
    uint32_t body_ = 0;
    uint32_t level_ = 0;
    uint32_t calm_ = 0;
    uint32_t count_ = 0;
    uint32_t wait_ = 0;
    uint64_t bubbles_ = 0;
};

} // namespace nwii::runtime::sbubble
