#pragma once
#if defined(NWIIU_NX_TITLE_BUILD)
#include "title_paths.h"
#else
// Standalone platform checks do not use any game settings or data.
#define NX_GAME_ROOT "/switch/nxport-selftest"
#define NX_GAME_LOG "sdmc:/nxport"
#endif
