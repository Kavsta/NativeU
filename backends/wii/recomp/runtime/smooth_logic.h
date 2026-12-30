// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Full game speed for a fixed-step game that is over its frame budget (kirbysmooth, 2026-12-30). Default off.
//
// A fixed-step game moves once per picture, so a 30 ms picture is slow motion. Where the game's loop runs its logic
// pass and its draw pass as two calls, the draw pass of a late picture can be left out: the game takes its next step
// at once and catches up, and the last picture stays up one step longer. The title's profile names the draw pass
// (`skip ADDR draw_pass [R3]`, translate/entryhooks.py); this file decides, at each entry of it, draw or skip.
// Nothing else changes: the game's own waits pace it (it never runs faster than its step), its logic is untouched.
//
// Modes (WII_RECOMP_SMOOTH):
//   1  catch up: a draw is left out when the game is `late` of a step behind real time, at most `max_skip` in a row.
//      Under budget nothing is ever left out; a little over, one picture in a few; far over, every other one.
//   2  the same, and while the drawn step costs more than a step for LOCK_AFTER drawn steps in a row it draws every
//      other step (an even half rate at full speed, where one draw and two steps fit in two steps); back to mode 1's
//      rule after UNLOCK_AFTER steps in a row whose drawn-step cost is under UNLOCK_BELOW of a step.
// The second half is the CPU boost (SmoothBoost): when to ask the platform for its higher official CPU clock.
// No console, no clock, no game in this file: host-tested (test/c/test_smooth_logic.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SMOOTH_LATE 0.75          // of a step behind: the next draw is left out
#define SMOOTH_COST_SHARE 0.125   // weight of the newest sample in the running costs
#define SMOOTH_LOCK_AFTER 30      // drawn steps over budget in a row: lock (half a second at 60)
#define SMOOTH_UNLOCK_AFTER 120   // steps under UNLOCK_BELOW in a row: unlock
#define SMOOTH_UNLOCK_BELOW 0.85  // of a step
#define SMOOTH_MAX_SKIP 3

typedef struct {
  int mode;      // 0: measure only (never skips), 1, 2
  int max_skip;  // 1..SMOOTH_MAX_SKIP
  double step;   // seconds a logic step stands for (1/60)
} SmoothConfig;

typedef struct {
  SmoothConfig cfg;
  int started, last_skipped, skips_in_row, locked, over_run, under_run;
  double last_wall, last_work;
  double debt;       // seconds of work the game is behind (its thread's time over a step a step, waits not counted;
                     // a game that waits for the display is on time), 0..(max_skip + 1) steps
  double draw_cost;  // running thread seconds of a step that drew (its draw + the next logic pass), 0: no sample yet
  double step_cost;  // running thread seconds of a step that did not draw
  uint64_t steps, draws, skips, lost, locks;  // lost: times the debt was cut at its most (real slow-down)
} Smooth;

// mode outside 0..2 or max_skip outside 1..SMOOTH_MAX_SKIP or step <= 0: 0 (refused, *s is mode 0).
int smooth_init(Smooth *s, int mode, int max_skip, double step);
// At each entry of the draw pass. wall: seconds, monotonic. work: seconds of processor time the game's thread has
// used (waits left out), or a negative number where the system can't say (then wall stands in, which counts the
// game's own waits as work: smooth.c refuses modes 1 and 2 there). -> 1: leave this draw out.
int smooth_step(Smooth *s, double wall, double work);

// ---- the title's profile lines this module reads (the rest are other modules') ----
typedef struct {
  uint32_t draw_pass;     // `skip ADDR draw_pass [R3]`: 0 when not named
  uint32_t skip_result;   // R3 (default 0): what the function returns when left out
  uint32_t start_config;  // `hook ADDR start_config` + `config INDEX NUMBER SECTION SIZE`
  uint32_t cfg_number;
  int has_config;
  uint32_t boost_lo, boost_hi;  // `boost_stages LO HI`: stage numbers that ask for the boost; 0 0 when not named
} SmoothProfile;
// 1 when the text parses (lines this module doesn't know are left alone). why: the first problem.
int smooth_profile_parse(const char *text, SmoothProfile *p, char *why, size_t size);

// ---- the CPU boost ----
enum { SMOOTH_BOOST_OFF, SMOOTH_BOOST_STAGE, SMOOTH_BOOST_LOAD, SMOOTH_BOOST_EITHER };
#define SMOOTH_BOOST_ON_S 2.0      // load: over budget this long -> on
#define SMOOTH_BOOST_OFF_S 10.0    // load: under BOOST_BELOW of a step this long -> off
#define SMOOTH_BOOST_BELOW 0.75    // (the boosted clock is 1.2x: 0.75 boosted = 0.9 of a step at the base clock)
#define SMOOTH_BOOST_HOLD_S 20.0   // once on, on for at least this long (no flapping)
typedef struct {
  int when;  // SMOOTH_BOOST_*
  uint32_t lo, hi;
  int on, have_since;
  double since, over_since, under_since;
  int over, under;
  int by_load;  // the load asked since it went on (then it stays on between the two marks)
  uint64_t changes;
} SmoothBoost;
// "stage" / "boss", "load", "either" / "both" -> SMOOTH_BOOST_*; anything else SMOOTH_BOOST_OFF.
int smooth_boost_when(const char *word);
void smooth_boost_init(SmoothBoost *b, int when, uint32_t lo, uint32_t hi);
// Each step (or each second). stage: the stage number last started, 0 for none. draw_cost: Smooth's (0: none).
// -> 1 while the boost is wanted. A change is counted in b->changes.
int smooth_boost_step(SmoothBoost *b, double wall, uint32_t stage, double draw_cost, double step);
