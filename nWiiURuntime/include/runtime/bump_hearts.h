#pragma once

// "Bump hearts" off (yoshi3p-laneA 2027-01-01): no heart ring / player tag when Yoshis stand around and bump into
// each other; the ring still shows for real life changes (enemy hits, heals) and the game's own level-start ring.
//
// What the game does: each player's life display object keeps a counter of frames in which the player gives no
// input (and is in no busy act). Past a threshold the display shows that player's ring + tag as a locator. A Yoshi
// that is pushed around by another player is such an idle player, so in 2P/3P the ring pops up "on bumps". Damage
// and heals show the ring through another path (the life setter arms the show timer directly), and so does the
// game's forced show; neither reads this counter.
//
// What this does: once per frame, every player's counter is put back to 0, so it never reaches the threshold.
// Nothing of the game's code is changed; with the word off the game is stock.
//
// Title-neutral: offsets come from the spec.
//   NWIIU_BUMP_HEARTS=off|on      off = no idle/bump ring (3P launcher default); on or unset = the game's own behaviour
//   NWIIU_BUMP_HEARTS_SPEC=...    "k=v,..." hex:
//     ctrl=4D8      body + ctrl -> the player's life display object
//     counter=5D0   display + counter = the idle-frames counter
//     max=4B0       the game caps the counter here; a larger value means a wrong layout: nothing is written

#include "runtime/memory.h"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace nwii::runtime::bhearts {

struct Spec {
    uint32_t ctrl = 0x4D8;
    uint32_t counter = 0x5D0;
    uint32_t max = 0x4B0;
};

inline Spec parse_spec(std::string_view text) {
    Spec s;
    while (!text.empty()) {
        const size_t comma = text.find(',');
        const std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos) throw std::runtime_error("bump hearts: no '=' in " + std::string(item));
        const std::string key(item.substr(0, eq)), value(item.substr(eq + 1));
        char* end = nullptr;
        const unsigned long v = std::strtoul(value.c_str(), &end, 16);
        if (value.empty() || end == nullptr || *end != '\0' || v > 0xFFFFFFFFul)
            throw std::runtime_error("bump hearts: bad hex " + key + "=" + value);
        if (key == "ctrl") s.ctrl = static_cast<uint32_t>(v);
        else if (key == "counter") s.counter = static_cast<uint32_t>(v);
        else if (key == "max") s.max = static_cast<uint32_t>(v);
        else throw std::runtime_error("bump hearts: unknown key " + key);
    }
    return s;
}

// true = suppress the idle/bump ring ("off", "0", "no", "false"); anything else (or unset) = stock.
inline bool suppress_in(const char* env) {
    if (env == nullptr) return false;
    const std::string_view v(env);
    return v == "off" || v == "0" || v == "no" || v == "false";
}

struct Result {
    uint32_t cleared = 0;  // counters put back to 0 this frame
    uint32_t odd = 0;      // counters above spec.max: left alone (wrong layout / not a player)
};

// Puts every player's idle counter back to 0. bodies: up to 3 player bodies (0 = none). Unreadable memory is skipped.
inline Result clear_idle(GuestMemory& memory, const uint32_t (&bodies)[3], const Spec& spec) {
    Result r;
    for (const uint32_t body : bodies) {
        if (body == 0) continue;
        try {
            const uint32_t ctrl = memory.read32(body + spec.ctrl, 0);
            if (ctrl == 0) continue;
            const uint32_t at = ctrl + spec.counter;
            const uint32_t v = memory.read32(at, 0);
            if (v == 0) continue;
            if (v > spec.max) {
                ++r.odd;
                continue;
            }
            memory.write32(at, 0, 0);
            ++r.cleared;
        } catch (...) {  // never throw into the game thread
        }
    }
    return r;
}

}  // namespace nwii::runtime::bhearts
