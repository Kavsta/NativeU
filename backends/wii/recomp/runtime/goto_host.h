// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Direct level entry on desktop hosts (goto_host.c): WII_RECOMP_GOTO_STAGE, default off, and only in a
// console built with WII_RECOMP_DEV=1 (translate/build_file.py); a release build has none of it. The Switch has its own
// (platform/switch/src/nx_goto_nx.c, dev builds only).
#pragma once

// 1 when a goto is on (the title's entry hook is set). Call once on the game's thread, before the program runs.
int goto_host_start(void);
