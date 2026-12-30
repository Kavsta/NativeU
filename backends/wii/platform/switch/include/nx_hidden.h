// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Build option NX_WII_HIDDEN: forced in first (-include) into every runtime and title file. devkitPro's CMake
// compiles -fPIC, so every extern variable (declared here or in a library header) is read through the GOT, one more
// dependent load, and every global function may be interposed, so GCC neither inlines it nor clones it. The NRO is
// one static PIE: nothing is interposed, every symbol is in the program. Hidden visibility for every declaration
// gives adrp+add and direct calls (SwitchWakerHD's switch_visibility.h does the same for its runtime).
#pragma once
#define WII_HIDDEN_VISIBILITY 1
#pragma GCC visibility push(hidden)
