// Full game speed when over budget + the CPU boost: the console side of smooth_logic.h (kirbysmooth, 2026-12-30).
// Words (default off; NX_WII_<WORD> on the Switch, WII_RECOMP_<WORD> everywhere):
//   SMOOTH=1|2            leave late pictures' draw pass out (smooth_logic.h modes); needs a title translated with a
//                         `skip ADDR draw_pass` profile line (translate/entryhooks.py)
//   SMOOTH_MAX_SKIP=1..3  most draws left out in a row (default 1: never under half the picture rate)
//   SMOOTH_HOLD=1         with SMOOTH=1: far over budget (mode 1 would draw under 38 pictures a second) draw every
//                         other step exactly, an even half rate, until 2 s under budget (smooth_logic.h, default off)
//   SMOOTH_LOG=1          one line a second: steps, draws, game speed, the gaps between drawn pictures, costs
//   CPU_BOOST=stage|load|either   ask the platform for its boost clock in the profile's `boost_stages`, under
//                         sustained load, or both (the Switch: nx_clocks.c, CPU 1224 MHz; elsewhere logged only)
//                         (with SMOOTH=0: measures only, never leaves a draw out)
// Test word, not on the Switch: WII_RECOMP_SMOOTH_TEST_BURN=<phase s>:<logic ms>,<draw ms>[;<logic ms>,<draw ms>...]
// spins that long in every step / every drawn step, each pair for <phase s> in turn, to stand in for a slow console
// on a fast machine.
#pragma once
// Once, from the game's thread before it runs game code.
void smooth_start(void);
// The platform's boost: set before smooth_start (0: none here). Called from the game's thread on each change.
extern void (*smooth_boost_apply)(int on);
