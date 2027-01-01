// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A shadow player in the running game (shadow_player.c): WII_RECOMP_SHADOW_PLAYERS=1, default off.
#pragma once

// 1 when it is on. Once, from the game's thread before it runs game code and after the entry pointers' other users
// (smooth_start) have taken theirs.
int shadow_player_start(void);
