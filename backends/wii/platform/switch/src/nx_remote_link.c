// SPDX-License-Identifier: MPL-2.0
// Switch: no real Wii Remotes on Horizon (its Bluetooth belongs to the system); Joy-Con and
// Pro Controllers stand in through src/nx_pads.c. Simulated and loopback links work as elsewhere.
#include "../../../recomp/runtime/remote_link.h"

void link_backend_start(int mode) { (void)mode; }
void link_backend_search(void) {}
void link_backend_handover(void) {}
