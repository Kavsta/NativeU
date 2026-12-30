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
//     device=574       player + device = the controller id the body reads
//     spawn=02119998   guest SpawnPlayer(stage, number) -> new player (r3)
//     expect=915E00F4  optional: the guest word at spawn + expect_at (the
//     expect_at=80     count store; another version installs nothing)
//     source=1         the number the shadow shares (stats, colour, counters)
//     shadow_device=2  the shadow's controller id
//     channel=1        the KPAD channel of that controller: the shadow joins
//                      while it is connected
//     delay=30         frames a missing shadow waits before it is (re)spawned
//
// Each frame (the title's GamePad read on its game thread) the runtime calls
// Shadow::on_frame. It walks the player list; when the source player is in
// play, the shadow's controller is connected and no shadow body exists for
// `delay` frames, it asks for a spawn. The runtime then calls the guest's
// SpawnPlayer(stage, source) and hands the new body to after_spawn, which
// sets its controller id and takes the spawn back out of the live count (so
// every per-number array and count stays as the game knows it).
//
// A shadow is the remembered body, or after a savestate load any body with
// the source number and the shadow controller id.

#include "runtime/memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace nwii::runtime::shadow {

struct Spec {
    uint32_t stage = 0, count = 0, objmgr = 0, list = 0, number = 0, device = 0, spawn = 0;
    uint32_t source = 1, shadow_device = 2, channel = 1, delay = 30, expect_at = 0;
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
            {"shadow_device", &Spec::shadow_device, 0, 16}, {"channel", &Spec::channel, 0, 16},
            {"delay", &Spec::delay, 0, 10},   {"expect", &Spec::expect, 0, 16},
            {"expect_at", &Spec::expect_at, 0, 16},
        };
        bool known = false;
        for (const Key& key : keys) {
            if (key.name != k) continue;
            s.*key.field = hex(k, v, key.base);
            seen |= key.bit;
            if (k == "expect") s.has_expect = true;
            known = true;
        }
        if (!known) throw std::runtime_error("shadow spec: unknown key " + std::string(k));
    }
    if (seen != 127)
        throw std::runtime_error("shadow spec: needs stage, count, objmgr, list, number, device and spawn");
    if (s.channel > 3) throw std::runtime_error("shadow spec: channel must be 0..3");
    return s;
}

// NWIIU_SHADOW_PLAYERS: "1" (or any value > 0) = on.
inline bool enabled_in(const char* env) {
    return env != nullptr && std::strtol(env, nullptr, 10) > 0;
}

struct Bodies {
    uint32_t source = 0;  // the source player (not the shadow), 0 = none
    uint32_t shadow = 0;  // the shadow body, 0 = none
    uint32_t players = 0; // live list members seen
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
                if (memory.read32(obj + spec_.number, 0) != spec_.source) continue;
                const bool shadow = obj == remembered_ ||
                                    memory.read32(obj + spec_.device, 0) == spec_.shadow_device;
                if (shadow) {
                    if (b.shadow == 0) b.shadow = obj;
                } else if (b.source == 0) {
                    b.source = obj;
                }
            }
        } catch (const GuestFault&) {
            return {};
        }
        return b;
    }

    struct Frame {
        bool spawn = false;      // call SpawnPlayer(stage, source) now
        uint32_t stage = 0;      // its first argument
        Bodies bodies;
    };

    // Once per game frame. `connected` = the shadow's controller channel.
    Frame on_frame(GuestMemory& memory, bool connected) {
        Frame f;
        f.bodies = scan(memory);
        if (f.bodies.shadow != 0) {
            remembered_ = f.bodies.shadow;
            wait_ = 0;
            // the game may reset the controller id (revive, transformations):
            // the shadow keeps its own controller
            try {
                if (memory.read32(f.bodies.shadow + spec_.device, 0) != spec_.shadow_device) {
                    memory.write32(f.bodies.shadow + spec_.device, spec_.shadow_device, 0);
                    ++device_fixes_;
                }
            } catch (const GuestFault&) {
            }
            return f;
        }
        remembered_ = 0;
        if (pending_ || !connected || f.bodies.source == 0) {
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
        if (++wait_ < spec_.delay) return f;
        wait_ = 0;
        pending_ = true;
        f.spawn = true;
        f.stage = stage;
        return f;
    }

    // The guest SpawnPlayer returned `player` (0 = failed). Returns true when
    // the body became the shadow.
    bool after_spawn(GuestMemory& memory, uint32_t stage, uint32_t player) {
        pending_ = false;
        if (player == 0) return false;
        try {
            memory.write32(player + spec_.device, spec_.shadow_device, 0);
            const uint32_t n = memory.read32(stage + spec_.count, 0);
            if (n > 0) memory.write32(stage + spec_.count, n - 1, 0);  // the game counts its own players only
        } catch (const GuestFault&) {
            return false;
        }
        remembered_ = player;
        ++spawns_;
        return true;
    }

    uint64_t spawns() const { return spawns_; }
    uint64_t device_fixes() const { return device_fixes_; }
    bool pending() const { return pending_; }

    static constexpr int kMaxNodes = 64;

private:
    Spec spec_;
    uint32_t remembered_ = 0;
    uint32_t wait_ = 0;
    bool pending_ = false;
    uint64_t spawns_ = 0;
    uint64_t device_fixes_ = 0;
};

} // namespace nwii::runtime::shadow
