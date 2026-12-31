// SPDX-License-Identifier: MPL-2.0
// padkit (input-lib): who is who. Host controllers are put into player slots by the platform's device layer
// (Mac: mac_players.h over SDL; Switch: nxplayers.h over npad ids: stable slots, hot-plug, Joy-Con pairs / singles,
// the keyboard on player 1). This file is the layer above it, the same for every platform: what each player slot is
// to the GUEST (the Wii U GamePad, a Wii U Pro Controller on a KPAD / WPAD channel), how many players a title takes,
// and which player's controller is the pop-up's pointer. Pure logic, no platform headers.
#pragma once

#include <cstdint>

namespace padkit::players {

inline constexpr int kMaxPlayers = 4;
inline constexpr int kChannels = 4;   // KPAD / WPAD channels 0..3

enum class Guest : uint8_t { none, gamepad, pro };

struct Plan {
    int count = 1;                       // player slots the title takes (1..4)
    bool p1_pro = false;                 // player 1 is ALSO a Pro Controller on channel 0 (the *_KPAD_PRO words)
    Guest guest[kMaxPlayers] = {Guest::gamepad, Guest::none, Guest::none, Guest::none};
    int8_t channel[kMaxPlayers] = {-1, -1, -1, -1};  // the player's KPAD / WPAD channel, -1 = none (GamePad only)
    int pointer_owner = 0;               // the player whose controller is the pop-up's pointer
};

// The players word ("1".."4"; NWIIU_PLAYERS / NX_PLAYERS): anything else is 1, the single-controller path.
inline int count_from(const char* word) {
    if (!word || word[0] < '1' || word[0] > '9' || word[1] != '\0') return 1;
    const int n = word[0] - '0';
    return n > kMaxPlayers ? kMaxPlayers : n;
}

// Player 1 is the GamePad (VPAD). Players 2..count are Pro Controllers: on channels 0.. (a console with a GamePad
// and one Pro Controller has it on channel 0), or on channels 1.. when player 1 itself is shown as a Pro Controller
// on channel 0. `owner` (0-based) outside the plan's players falls back to player 1.
inline Plan make_plan(int count, bool p1_pro = false, int owner = 0) {
    Plan p;
    p.count = count < 1 ? 1 : (count > kMaxPlayers ? kMaxPlayers : count);
    p.p1_pro = p1_pro;
    if (p1_pro) p.channel[0] = 0;
    for (int i = 1; i < p.count; ++i) {
        p.guest[i] = Guest::pro;
        p.channel[i] = int8_t(p1_pro ? i : i - 1);
    }
    p.pointer_owner = owner >= 0 && owner < p.count ? owner : 0;
    return p;
}

// The player (0-based) behind a KPAD / WPAD channel, -1 = nobody.
inline int player_of_channel(const Plan& p, uint32_t chan) {
    if (chan >= uint32_t(kChannels)) return -1;
    for (int i = 0; i < p.count; ++i)
        if (p.channel[i] == int8_t(chan)) return i;
    return -1;
}

// The player whose controller moves the pointer now: the plan's owner while that slot has a controller, else nobody
// (-1: the mouse / touch screen still work; no other player's controller ever takes the panel over).
inline int pointer_player(const Plan& p, const bool* live, int slots) {
    const int o = p.pointer_owner;
    return o >= 0 && o < p.count && o < slots && live && live[o] ? o : -1;
}

}  // namespace padkit::players
