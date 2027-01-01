#pragma once

// Shadow player (yoshi3p 2026-12-30): an extra player body that reuses an
// existing player's NUMBER, for games whose per-player records are fixed
// 2-slot arrays. Title-neutral: every address and offset comes from the spec.
//
//   NWIIU_SHADOW_PLAYERS=1        enable (default 0 = off, nothing runs)
//   NWIIU_SHADOW_PLAYER_SPEC=...  the title's layout (set by its env profile):
//
//     stage=102A7714   pointer to the stage manager (a 32-bit load gives it)
//     count=F4         stage + count = live player count (the spawn bumps it)
//     objmgr=102B473C  pointer to the object manager
//     list=90          objmgr + list = player list: +8 sentinel node, node +0
//                      next, node +8 object; objects with obj+0xC == 1 count
//     number=56C       player + number = the player number (0 = P1, 1 = P2)
//     device=574       player + device = the body's controller id word (the
//                      game's constructor sets it by number; kept in step)
//     input=4E0        optional: player + input = pointer to the body's input
//     input_dev=394    object; input object + input_dev = the BYTE with the
//                      controller id its pad reads use (0 = GamePad, 1-4 =
//                      KPAD 0-3). This byte is what moves the body: the
//                      game's SpawnPlayer copies it from the number's spawn
//                      record, so without it the shadow reads the source
//                      player's controller (USER playtest 12-31). With
//                      `input` every controller read / write below uses it.
//     spawn=02119998   guest SpawnPlayer(stage, number) -> new player (r3)
//     expect=915E00F4  optional: the guest word at spawn + expect_at (the
//     expect_at=80     count store; another version installs nothing)
//     source=1         the number the shadow shares (stats, colour, counters)
//     channel=1        the shadow's KPAD channel (controller id = channel + 1:
//                      1-4 = KPAD 0-3); it joins while a KPAD channel is
//                      connected. When the source player took that
//                      controller (it confirmed on it in the game's
//                      controller screen), the shadow takes the lowest other
//                      connected channel.
//     delay=30         frames a missing shadow waits before it is (re)spawned
//     start_delay=360  frames the source body must have existed first (decimal):
//                      a level's players are spawned before its START intro
//                      and the intro releases only the players it knows, so
//                      a shadow spawned during the intro never gets control
//                      (yoshi3p c7-c13)
//     partner=9A0      optional: player + partner = the 8-byte partner handle
//                      the game gives each of its two players (a copy of the
//                      other's first 8 bytes); the shadow gets player 1's,
//                      written in after_spawn already: with a 2-player count
//                      the game's player update calls through the partner
//                      without a null check (02881050), so a body without
//                      one faults on its first update
//     join=0211BB4C    optional: the game's own drop-in join(stage, controller
//                      id, 0, 0, 0) instead of the bare spawn. It spawns AND
//                      places the body (area, activation, a bubble next to
//                      player 1); the bare spawn leaves a body that never
//                      enters the level (yoshi3p run c6). The join looks the
//                      joiner up by number and only spawns when that number
//                      is free, so for the call the source's number is hidden
//                      (0xFFFF), the live count is one lower (the game pairs
//                      player 1 with the source again), and afterwards the
//                      number, the count, the partner handles of player 1 and
//                      the source and `slot_bytes` bytes at stage + `slot`
//                      (the join slot the call rewrites) are put back.
//     activate=0280E398  optional: guest activate(shadow, *(player 1 + area))
//     area=D8          called once, the frame after a bare spawn: puts the
//                      body into player 1's area (a bare SpawnPlayer body is
//                      not in any area: not drawn, not updated)
//     place=13C        optional: the body's virtual setPosition(body, const
//     vtable=8         float xyz[3]) = *(*(body + vtable) + place); pos=A0 =
//     pos=A0           the body's x, y, z floats. The frame after a bare
//                      spawn the shadow is put at player 1's position (a bare
//                      SpawnPlayer body sits at a fixed point inside the
//                      ground and falls forever, yoshi3p c15), then activate
//     leash=24         optional (decimal, world units, 0 = off): a shadow
//                      further than this from player 1 on x or y (off screen,
//                      fallen) is put back at player 1, at most every 60
//                      frames (the camera follows player 1 only)
//     slot=10C         with join: stage + slot = the source's join slot
//     slot_bytes=14    with join: its size (at most 64)
//     colour_fn=028F2DDC  optional: guest setColour(body, colour id); the
//     colour_at=570    body's current colour id is the word at body +
//     colour1=.. colour2=.. colour3=..   colour_at. While a shadow is in play
//                      a body whose colour is not the listed one (1 = player
//                      1, 2 = the source player, 3 = the shadow; any may be
//                      left out) gets one setColour call, at most every 30
//                      frames per body.
//     gamepad=1        optional (yoshi3p-panelfix): when players 1 and 2 are
//                      both on KPAD controllers (player 1 confirmed on one)
//                      and no other KPAD controller is free, the shadow takes
//                      the GamePad (controller id 0, the host's main pad),
//                      which then belongs to nobody else.
//
// Each frame (the title's GamePad read on its game thread) the runtime calls
// Shadow::on_frame. It walks the player list; when the source player is in
// play, the shadow's controller is connected and no shadow body exists for
// `delay` frames, it asks for a spawn. The runtime then calls the guest's
// SpawnPlayer(stage, source) and hands the new body to after_spawn, which
// sets its controller id and takes the spawn back out of the live count (so
// every per-number array and count stays as the game knows it).
//
// The source is the first body with the source number in list order (the
// game spawned it); the shadow is the remembered body, or after a savestate
// load the second body with that number (it was spawned after the source).

#include "runtime/memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace nwii::runtime::shadow {

struct Spec {
    uint32_t stage = 0, count = 0, objmgr = 0, list = 0, number = 0, device = 0, spawn = 0;
    uint32_t source = 1, channel = 1, delay = 30, expect_at = 0, partner = 0, start_delay = 360;
    uint32_t join = 0, slot = 0, slot_bytes = 0, activate = 0, area = 0;
    uint32_t place = 0, vtable = 8, pos = 0xA0, leash = 0;
    uint32_t input = 0, input_dev = 0;
    uint32_t colour_fn = 0, colour_at = 0, colour1 = 0, colour2 = 0, colour3 = 0;
    uint32_t colour_mask = 0;  // bit i = colour(i + 1) was given
    uint32_t gamepad = 0;      // 1 = the GamePad may be the shadow's controller
    bool has_expect = false;
    uint32_t expect = 0;
};

// "k=v,k=v" (hex values; delay is decimal). Throws std::runtime_error naming
// the problem when a required key is missing or a value is malformed.
inline Spec parse_spec(std::string_view text) {
    Spec s;
    unsigned seen = 0;
    auto hex = [](std::string_view key, std::string_view v, int base) -> uint32_t {
        if (v.empty()) throw std::runtime_error("shadow spec: empty value for " + std::string(key));
        std::string tmp(v);
        char* end = nullptr;
        const unsigned long n = std::strtoul(tmp.c_str(), &end, base);
        if (end == nullptr || *end != '\0' || n > 0xFFFFFFFFul)
            throw std::runtime_error("shadow spec: bad value for " + std::string(key) + ": " + tmp);
        return static_cast<uint32_t>(n);
    };
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) throw std::runtime_error("shadow spec: no '=' in " + std::string(item));
        const std::string_view k = item.substr(0, eq), v = item.substr(eq + 1);
        struct Key { std::string_view name; uint32_t Spec::*field; unsigned bit; int base; };
        static constexpr Key keys[] = {
            {"stage", &Spec::stage, 1, 16},   {"count", &Spec::count, 2, 16},
            {"objmgr", &Spec::objmgr, 4, 16}, {"list", &Spec::list, 8, 16},
            {"number", &Spec::number, 16, 16}, {"device", &Spec::device, 32, 16},
            {"spawn", &Spec::spawn, 64, 16},  {"source", &Spec::source, 0, 16},
            {"channel", &Spec::channel, 0, 16},
            {"delay", &Spec::delay, 0, 10},   {"start_delay", &Spec::start_delay, 0, 10},   {"expect", &Spec::expect, 0, 16},
            {"expect_at", &Spec::expect_at, 0, 16}, {"partner", &Spec::partner, 0, 16},
            {"join", &Spec::join, 0, 16},     {"slot", &Spec::slot, 0, 16},
            {"slot_bytes", &Spec::slot_bytes, 0, 16},
            {"activate", &Spec::activate, 0, 16}, {"area", &Spec::area, 0, 16},
            {"place", &Spec::place, 0, 16},   {"vtable", &Spec::vtable, 0, 16},
            {"pos", &Spec::pos, 0, 16},       {"leash", &Spec::leash, 0, 10},
            {"input", &Spec::input, 0, 16},   {"input_dev", &Spec::input_dev, 0, 16},
            {"colour_fn", &Spec::colour_fn, 0, 16}, {"colour_at", &Spec::colour_at, 0, 16},
            {"colour1", &Spec::colour1, 0, 16}, {"colour2", &Spec::colour2, 0, 16},
            {"colour3", &Spec::colour3, 0, 16}, {"gamepad", &Spec::gamepad, 0, 16},
        };
        bool known = false;
        for (const Key& key : keys) {
            if (key.name != k) continue;
            s.*key.field = hex(k, v, key.base);
            seen |= key.bit;
            if (k == "expect") s.has_expect = true;
            if (k == "colour1") s.colour_mask |= 1u;
            if (k == "colour2") s.colour_mask |= 2u;
            if (k == "colour3") s.colour_mask |= 4u;
            known = true;
        }
        if (!known) throw std::runtime_error("shadow spec: unknown key " + std::string(k));
    }
    if (seen != 127)
        throw std::runtime_error("shadow spec: needs stage, count, objmgr, list, number, device and spawn");
    if (s.channel > 3) throw std::runtime_error("shadow spec: channel must be 0..3");
    if (s.slot_bytes > 64 || (s.slot_bytes % 4) != 0)
        throw std::runtime_error("shadow spec: slot_bytes must be a multiple of 4, at most 64");
    if (s.join != 0 && (s.slot_bytes == 0 || s.slot == 0))
        throw std::runtime_error("shadow spec: join needs slot and slot_bytes");
    if (s.stage == 0 || s.objmgr == 0 || s.spawn == 0) throw std::runtime_error("shadow spec: stage, objmgr and spawn must be addresses");
    if (s.source == 0 || s.source >= 0xFFFF) throw std::runtime_error("shadow spec: source must be a non-zero player number");
    if (s.leash != 0 && s.place == 0) throw std::runtime_error("shadow spec: leash needs place");
    if ((s.input_dev != 0) != (s.input != 0)) throw std::runtime_error("shadow spec: input and input_dev go together");
    if (s.colour_mask != 0 && (s.colour_fn == 0 || s.colour_at == 0))
        throw std::runtime_error("shadow spec: colours need colour_fn and colour_at");
    return s;
}

// NWIIU_SHADOW_PLAYERS: "1" (or any value > 0) = on.
inline bool enabled_in(const char* env) {
    return env != nullptr && std::strtol(env, nullptr, 10) > 0;
}

struct Bodies {
    uint32_t first = 0;   // the first body with number 0 (player 1), 0 = none
    uint32_t source = 0;  // the source player (not the shadow), 0 = none
    uint32_t shadow = 0;  // the shadow body, 0 = none
    uint32_t players = 0; // live list members seen
    uint32_t source_device = 0;  // the source player's controller id
};

class Shadow {
public:
    explicit Shadow(Spec spec) : spec_(spec) {}
    const Spec& spec() const { return spec_; }

    // false = the guest code at spawn + expect_at is not the expected word (other
    // version): the shadow stays off.
    bool check_version(const GuestMemory& memory) const {
        if (!spec_.has_expect) return true;
        try {
            return memory.read32(spec_.spawn + spec_.expect_at, 0) == spec_.expect;
        } catch (const GuestFault&) {
            return false;
        }
    }

    // Walks the player list (bounded). Unreadable memory = no bodies.
    Bodies scan(const GuestMemory& memory) const {
        Bodies b;
        uint32_t second = 0;
        try {
            const uint32_t mgr = memory.read32(spec_.objmgr, 0);
            if (mgr == 0) return b;
            const uint32_t list = memory.read32(mgr + spec_.list, 0);
            if (list == 0) return b;
            const uint32_t sentinel = memory.read32(list + 8, 0);
            if (sentinel == 0) return b;
            uint32_t node = memory.read32(sentinel, 0);
            for (int guard = 0; node != sentinel && node != 0 && guard < kMaxNodes; ++guard) {
                const uint32_t obj = memory.read32(node + 8, 0);
                node = memory.read32(node, 0);
                if (obj == 0 || memory.read32(obj + 0xC, 0) != 1) continue;
                ++b.players;
                const uint32_t number = memory.read32(obj + spec_.number, 0);
                if (number == 0 && b.first == 0) b.first = obj;
                if (number != spec_.source) continue;
                if (obj == remembered_) {
                    b.shadow = obj;
                } else if (b.source == 0) {
                    b.source = obj;
                } else if (second == 0) {
                    second = obj;
                }
            }
            // no remembered body (state load, new session): the later one,
            // unless the earlier one reads the shadow's last controller and
            // the later one does not (player 2 respawned after the shadow)
            if (b.shadow == 0 && second != 0) {
                b.shadow = second;
                if (last_shadow_device_ != 0 && body_device(memory, b.source) == device_id(last_shadow_device_) &&
                    body_device(memory, second) != device_id(last_shadow_device_)) {
                    b.shadow = b.source;
                    b.source = second;
                }
            }
            if (b.source != 0) b.source_device = body_device(memory, b.source);
        } catch (const GuestFault&) {
            return {};
        }
        return b;
    }

    // The controller id a body's pad reads use: the input object's byte
    // (spec.input), else the controller id word. Throws GuestFault.
    uint32_t body_device(const GuestMemory& memory, uint32_t body) const {
        if (spec_.input == 0) return memory.read32(body + spec_.device, 0);
        const uint32_t in = memory.read32(body + spec_.input, 0);
        return in != 0 ? memory.read8(in + spec_.input_dev, 0) : 0;
    }

    // The shadow's controller id for this frame: the spec channel unless the
    // source player reads it, else the lowest other connected channel; 0 =
    // none connected. `connected`: bit c = KPAD channel c has a controller.
    // The controller the third player chose (set_preferred, e.g. the one that
    // claimed its panel) comes first. Never player 1's or the source's.
    uint32_t pick_device(uint32_t connected, uint32_t source_device, uint32_t first_device = 0) const {
        const auto free = [&](uint32_t dev) {
            return dev >= 1 && dev <= 4 && ((connected >> (dev - 1)) & 1u) && dev != source_device && dev != first_device;
        };
        if (free(preferred_)) return preferred_;
        if (free(spec_.channel + 1)) return spec_.channel + 1;
        for (uint32_t dev = 1; dev <= 4; ++dev) {
            if (free(dev)) return dev;
        }
        // both players on KPAD controllers: the GamePad is nobody's (spec gamepad=1)
        // (their controllers still connected: a declined panel or unplugged pads give none)
        if (spec_.gamepad != 0 && first_device >= 1 && first_device <= 4 && source_device >= 1 && source_device <= 4 &&
            ((connected >> (first_device - 1)) & 1u) && ((connected >> (source_device - 1)) & 1u))
            return kGamePad;
        return 0;
    }
    // A picked device (pick_device, Frame::device) as the game's controller id.
    static uint32_t device_id(uint32_t device) { return device == kGamePad ? 0 : device; }
    // pick_device's GamePad (controller id 0; 0 itself means "none").
    static constexpr uint32_t kGamePad = 0x100;
    // Controller id 1..4 the third player asked for; 0 = none. Kept across reset().
    void set_preferred(uint32_t device) { preferred_ = device; }
    uint32_t preferred() const { return preferred_; }

    struct Frame {
        // one guest call now: fn(a0, a1) (place or activate), fn 0 = none
        uint32_t call_fn = 0, call_a0 = 0, call_a1 = 0;
        const char* call_what = "";
        bool spawn = false;      // call SpawnPlayer(stage, source) now, or with
                                 // spec.join: prepare_join, join(stage, device, 0, 0, 0), finish_join
        uint32_t stage = 0;      // its first argument
        uint32_t device = 0;     // the shadow's controller id (0 = none connected)
        Bodies bodies;
    };

    // Once per game frame. `connected`: bit c = KPAD channel c has a controller.
    Frame on_frame(GuestMemory& memory, uint32_t connected) {
        Frame f;
        uint32_t stage_now = 0;
        try {
            stage_now = memory.read32(spec_.stage, 0);
        } catch (const GuestFault&) {
        }
        if (stage_now != stage_seen_) {  // a new level (or none): nothing carries over
            stage_seen_ = stage_now;
            remembered_ = place_due_ = activate_due_ = 0;
            source_seen_ = 0;
            source_age_ = 0;
            fails_ = 0;
        }
        f.bodies = scan(memory);
        if (f.bodies.source != 0 && f.bodies.source_device != 0) last_source_device_ = f.bodies.source_device;
        if (f.bodies.source != source_seen_) {
            source_seen_ = f.bodies.source;
            source_age_ = 0;
        } else if (source_age_ < 0xFFFFFFFFu) {
            ++source_age_;
        }
        // while player 2 is away (respawning) keep away from its last controller
        uint32_t first_device = 0;
        try {
            if (f.bodies.first != 0) first_device = body_device(memory, f.bodies.first);
        } catch (const GuestFault&) {
        }
        f.device = pick_device(connected, f.bodies.source != 0 ? f.bodies.source_device : last_source_device_, first_device);
        if (f.device != 0) last_shadow_device_ = f.device;
        if (f.bodies.shadow != 0) {
            remembered_ = f.bodies.shadow;
            wait_ = 0;
            // the game may reset the controller id (revive, transformations):
            // the shadow keeps its own controller
            try {
                if (f.device != 0 && set_body_device(memory, f.bodies.shadow, f.device)) ++device_fixes_;
                // the partner handle points at player 1 (revive / carry target)
                set_partner(memory, f.bodies.shadow, f.bodies.first);
                if (cooldown_ > 0) --cooldown_;
                if (colour_call(memory, f)) return f;
                if (place_due_ == f.bodies.shadow) {
                    if (place_call(memory, f)) {
                        place_due_ = 0;
                        activate_due_ = f.bodies.shadow;
                        return f;
                    }
                    if (++place_tries_ >= 30) {  // no player 1 / vtable: the leash may still catch it
                        place_due_ = 0;
                        activate_due_ = f.bodies.shadow;
                    }
                }
                if (activate_due_ == f.bodies.shadow && spec_.activate != 0 && f.bodies.first != 0) {
                    activate_due_ = 0;
                    f.call_fn = spec_.activate;
                    f.call_a0 = f.bodies.shadow;
                    f.call_a1 = memory.read32(f.bodies.first + spec_.area, 0);  // 0 = the main area
                    f.call_what = "activate";
                    ++activations_;
                    return f;
                }
                if (spec_.leash != 0 && cooldown_ == 0 && f.bodies.first != 0 && off_leash(memory, f.bodies)) {
                    if (place_call(memory, f)) {
                        ++teleports_;
                        cooldown_ = 60;
                    }
                }
            } catch (const GuestFault&) {
            }
            return f;
        }
        remembered_ = 0;
        if (pending_ || f.device == 0 || f.bodies.source == 0 || source_age_ < spec_.start_delay) {
            wait_ = 0;
            return f;
        }
        uint32_t stage = 0;
        try {
            stage = memory.read32(spec_.stage, 0);
            // a level with the source player in play: its count includes it
            if (stage == 0 || memory.read32(stage + spec_.count, 0) <= spec_.source) {
                wait_ = 0;
                return f;
            }
        } catch (const GuestFault&) {
            wait_ = 0;
            return f;
        }
        // failed spawns back off: delay, 2x, 4x ... up to 32x
        const uint32_t need = spec_.delay << (fails_ < 5 ? fails_ : 5);
        if (++wait_ < need) return f;
        wait_ = 0;
        pending_ = true;
        spawn_device_ = f.device;
        spawn_partner_ = f.bodies.first;
        f.spawn = true;
        f.stage = stage;
        return f;
    }

    // The guest SpawnPlayer returned `player` (0 = failed). Returns true when
    // the body became the shadow.
    bool after_spawn(GuestMemory& memory, uint32_t stage, uint32_t player) {
        pending_ = false;
        if (player == 0) {
            ++fails_;
            return false;
        }
        try {
            set_body_device(memory, player, spawn_device_);
            set_partner(memory, player, spawn_partner_);  // before the body's first update
            const uint32_t n = memory.read32(stage + spec_.count, 0);
            if (n > 0) memory.write32(stage + spec_.count, n - 1, 0);  // the game counts its own players only
        } catch (const GuestFault&) {
            return false;
        }
        remembered_ = player;
        fails_ = 0;
        place_tries_ = 0;
        if (spec_.place != 0) {
            place_due_ = player;
        } else {
            activate_due_ = player;
        }
        ++spawns_;
        return true;
    }

    // spec.join: before the call. false = the guest state is unreadable (no call).
    bool prepare_join(GuestMemory& memory, uint32_t stage, const Bodies& b) {
        try {
            saved_ = Saved{};
            saved_.stage = stage;
            saved_.source = b.source;
            saved_.first = b.first;
            saved_.count = memory.read32(stage + spec_.count, 0);
            saved_.number = memory.read32(b.source + spec_.number, 0);
            for (uint32_t i = 0; i < spec_.slot_bytes / 4; ++i)
                saved_.slot[i] = memory.read32(stage + spec_.slot + 4 * i, 0);
            if (spec_.partner != 0) {
                for (uint32_t w = 0; w < 2; ++w) {
                    if (b.first != 0) saved_.first_partner[w] = memory.read32(b.first + spec_.partner + 4 * w, 0);
                    saved_.source_partner[w] = memory.read32(b.source + spec_.partner + 4 * w, 0);
                }
            }
            if (saved_.count == 0) {
                pending_ = false;
                return false;
            }
            memory.write32(b.source + spec_.number, kHidden, 0);
            memory.write32(stage + spec_.count, saved_.count - 1, 0);
        } catch (const GuestFault&) {
            pending_ = false;
            return false;
        }
        saved_.armed = true;
        return true;
    }

    // spec.join: after the call. Puts everything back and adopts the new
    // body (the second body with the source number). Returns it (0 = none).
    uint32_t finish_join(GuestMemory& memory) {
        pending_ = false;
        if (!saved_.armed) return 0;
        saved_.armed = false;
        uint32_t body = 0;
        try {
            memory.write32(saved_.source + spec_.number, saved_.number, 0);
            memory.write32(saved_.stage + spec_.count, saved_.count, 0);
            for (uint32_t i = 0; i < spec_.slot_bytes / 4; ++i)
                memory.write32(saved_.stage + spec_.slot + 4 * i, saved_.slot[i], 0);
            if (spec_.partner != 0) {
                for (uint32_t w = 0; w < 2; ++w) {
                    if (saved_.first != 0)
                        memory.write32(saved_.first + spec_.partner + 4 * w, saved_.first_partner[w], 0);
                    memory.write32(saved_.source + spec_.partner + 4 * w, saved_.source_partner[w], 0);
                }
            }
            remembered_ = 0;
            const Bodies b = scan(memory);
            if (b.shadow == 0 || b.source != saved_.source) {
                ++fails_;
                return 0;
            }
            body = b.shadow;
            set_body_device(memory, body, spawn_device_);
            set_partner(memory, body, spawn_partner_);
        } catch (const GuestFault&) {
            return 0;
        }
        remembered_ = body;
        fails_ = 0;
        ++spawns_;
        return body;
    }

    static constexpr uint32_t kHidden = 0xFFFF;  // the source's number during a join call

    // A guest call the runtime could not start (or a savestate load dropped):
    // put a join's changes back and allow the next try.
    void call_failed(GuestMemory& memory) {
        if (saved_.armed) {
            finish_join(memory);
        }
        pending_ = false;
        ++fails_;
    }

    // After a savestate load: the guest world is another one.
    void reset() {
        const Spec spec = spec_;
        const uint64_t spawns = spawns_, fixes = device_fixes_, partners = partner_sets_, colours = colour_sets_;
        const uint32_t preferred = preferred_;
        *this = Shadow(spec);
        preferred_ = preferred;
        colour_sets_ = colours;
        spawns_ = spawns;
        device_fixes_ = fixes;
        partner_sets_ = partners;
    }

    uint64_t spawns() const { return spawns_; }
    uint64_t activations() const { return activations_; }
    uint64_t teleports() const { return teleports_; }
    uint64_t device_fixes() const { return device_fixes_; }
    uint64_t partner_sets() const { return partner_sets_; }
    uint64_t colour_sets() const { return colour_sets_; }
    bool pending() const { return pending_; }

    static constexpr int kMaxNodes = 64;

private:
    static float as_float(uint32_t w) {
        float v;
        std::memcpy(&v, &w, sizeof v);
        return v;
    }
    // The shadow's x or y further than spec.leash from player 1's (or not a number).
    bool off_leash(GuestMemory& memory, const Bodies& b) const {
        for (uint32_t i = 0; i < 2; ++i) {
            const float s = as_float(memory.read32(b.shadow + spec_.pos + 4 * i, 0));
            const float p = as_float(memory.read32(b.first + spec_.pos + 4 * i, 0));
            const float d = s - p;
            if (!(d <= static_cast<float>(spec_.leash) && d >= -static_cast<float>(spec_.leash))) return true;
        }
        return false;
    }
    // Gives the body its controller: the id word and, with spec.input, the
    // input object's byte. true = something was written.
    bool set_body_device(GuestMemory& memory, uint32_t body, uint32_t picked) {
        const uint32_t device = device_id(picked);
        bool changed = false;
        if (memory.read32(body + spec_.device, 0) != device) {
            memory.write32(body + spec_.device, device, 0);
            changed = true;
        }
        if (spec_.input != 0) {
            const uint32_t in = memory.read32(body + spec_.input, 0);
            if (in != 0 && memory.read8(in + spec_.input_dev, 0) != static_cast<uint8_t>(device)) {
                memory.write8(in + spec_.input_dev, static_cast<uint8_t>(device), 0);
                changed = true;
            }
        }
        return changed;
    }
    // One setColour(body, id) for the first body (player 1, the source, the
    // shadow) that does not have its listed colour; each body at most every
    // kColourWait frames (a setter that does not take must not loop).
    bool colour_call(GuestMemory& memory, Frame& f) {
        if (spec_.colour_mask == 0) return false;
        const uint32_t bodies[3] = {f.bodies.first, f.bodies.source, f.bodies.shadow};
        const uint32_t want[3] = {spec_.colour1, spec_.colour2, spec_.colour3};
        bool asked = false;
        for (uint32_t i = 0; i < 3; ++i) {
            if (colour_wait_[i] > 0) {
                --colour_wait_[i];
                continue;
            }
            if (asked || ((spec_.colour_mask >> i) & 1u) == 0 || bodies[i] == 0) continue;
            if (memory.read32(bodies[i] + spec_.colour_at, 0) == want[i]) continue;
            f.call_fn = spec_.colour_fn;
            f.call_a0 = bodies[i];
            f.call_a1 = want[i];
            f.call_what = "colour";
            colour_wait_[i] = kColourWait;
            ++colour_sets_;
            asked = true;
        }
        return asked;
    }
    static constexpr uint32_t kColourWait = 30;
    // setPosition(shadow, &player1.pos) through the body's vtable.
    bool place_call(GuestMemory& memory, Frame& f) const {
        if (spec_.place == 0 || f.bodies.first == 0) return false;
        const uint32_t vt = memory.read32(f.bodies.shadow + spec_.vtable, 0);
        if (vt == 0) return false;
        const uint32_t fn = memory.read32(vt + spec_.place, 0);
        if (fn == 0) return false;
        f.call_fn = fn;
        f.call_a0 = f.bodies.shadow;
        f.call_a1 = f.bodies.first + spec_.pos;
        f.call_what = "place";
        return true;
    }

    void set_partner(GuestMemory& memory, uint32_t body, uint32_t partner) {
        if (spec_.partner == 0 || partner == 0) return;
        for (uint32_t w = 0; w < 8; w += 4) {
            const uint32_t want = memory.read32(partner + w, 0);
            if (memory.read32(body + spec_.partner + w, 0) != want) {
                memory.write32(body + spec_.partner + w, want, 0);
                if (w == 0) ++partner_sets_;
            }
        }
    }

    struct Saved {
        bool armed = false;
        uint32_t stage = 0, source = 0, first = 0, count = 0, number = 0;
        uint32_t slot[16] = {};
        uint32_t first_partner[2] = {}, source_partner[2] = {};
    };

    Spec spec_;
    Saved saved_;
    uint32_t remembered_ = 0;
    uint32_t wait_ = 0;
    bool pending_ = false;
    uint32_t spawn_device_ = 0;
    uint32_t spawn_partner_ = 0;
    uint32_t activate_due_ = 0;
    uint32_t place_due_ = 0;
    uint32_t place_tries_ = 0;
    uint32_t fails_ = 0;
    uint32_t stage_seen_ = 0;
    uint32_t last_source_device_ = 0;
    uint32_t last_shadow_device_ = 0;
    uint32_t preferred_ = 0;
    uint32_t cooldown_ = 0;
    uint64_t teleports_ = 0;
    uint32_t source_seen_ = 0;
    uint32_t source_age_ = 0;
    uint64_t activations_ = 0;
    uint64_t spawns_ = 0;
    uint64_t device_fixes_ = 0;
    uint64_t partner_sets_ = 0;
    uint64_t colour_sets_ = 0;
    uint32_t colour_wait_[3] = {};
};

} // namespace nwii::runtime::shadow
