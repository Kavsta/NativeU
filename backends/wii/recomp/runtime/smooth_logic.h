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
// The hold (mode 1 only, smooth_hold; word SMOOTH_HOLD=1, lastround K3 12-31): mode 1 far over budget mixes 16.7 and
//   33.3 ms gaps (a drawn step now and then follows another when the debt dipped). The hold draws every other step
//   exactly (never two drawn in a row; with max_skip 1, the default, never two left out in a row either; a larger
//   max_skip may still leave out more in a row where mode 1's debt rule would). It starts once LOCK_AFTER drawn steps
//   in a row ran over budget AND, for HOLD_ENTER_AFTER steps in a row, mode 1's own picture rate as the running costs
//   give it (smooth_free_rate) was under HOLD_RATE: a scene a little over budget keeps mode 1's ~40-59 pictures
//   (mode 2's lock halves those). It ends once HOLD_LEAVE_AFTER more steps had a free rate of HOLD_LEAVE_RATE or more
//   (under budget it is 1 / step) than under it, counted from the start of the hold and never below 0 (2 s at the
//   least). Between the marks (38..42) a held scene stays held: the hysteresis. Not a counted second of pictures:
//   that is noisy (one slow second would start a hold) and, once held, says nothing about the free rate.
//   (The free rate is mode 1's balance; at the max_skip floor the real rate is lower still: only the log shows it.)
//   It never leaves out fewer draws than mode 1 would, so the game is never slower for it.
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
#define SMOOTH_HOLD_RATE_TEXT "38"   // (the log's words; test_recomp_smooth checks it is HOLD_RATE)
#define SMOOTH_HOLD_RATE 38.0        // pictures a second mode 1 would draw: under this (and over budget) the hold may start
#define SMOOTH_HOLD_ENTER_AFTER 60   // steps in a row under HOLD_RATE
#define SMOOTH_HOLD_LEAVE_RATE 42.0  // free rate at or over this counts towards the end
#define SMOOTH_HOLD_LEAVE_AFTER 120  // the leave count (+1 at LEAVE_RATE, -1 under it, floor 0) that ends the hold

typedef struct {
  int mode;      // 0: measure only (never skips), 1, 2
  int max_skip;  // 1..SMOOTH_MAX_SKIP
  double step;   // seconds a logic step stands for (1/60)
  int hold;      // the hold (mode 1): smooth_hold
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
  int held;                  // the hold is on
  int hold_want_run;         // steps in a row whose free rate was under HOLD_RATE
  int hold_leave_run;        // the leave count: +1 a step at HOLD_LEAVE_RATE, -1 under it, never below 0
  uint64_t holds;            // times the hold started
} Smooth;

// mode outside 0..2 or max_skip outside 1..SMOOTH_MAX_SKIP or step <= 0: 0 (refused, *s is mode 0).
int smooth_init(Smooth *s, int mode, int max_skip, double step);
// At each entry of the draw pass. wall: seconds, monotonic. work: seconds of processor time the game's thread has
// used (waits left out), or a negative number where the system can't say (then wall stands in, which counts the
// game's own waits as work: smooth.c refuses modes 1 and 2 there). -> 1: leave this draw out.
int smooth_step(Smooth *s, double wall, double work);
// The hold on (1) or off (0), after smooth_init. Only mode 1 holds: 0 (refused, nothing changed) for another mode or
// a value other than 0 / 1; 1 when taken.
int smooth_hold(Smooth *s, int on);
// Pictures a second mode 1 would draw at the running costs: the share f of steps drawn where the debt balances,
// f (draw_cost - step) = (1 - f) (step - step_cost), kept within 1 / (max_skip + 1) .. 1; over 1 / step. -1 while
// either cost has no sample (nothing left out yet: under budget, or just started).
double smooth_free_rate(const Smooth *s);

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
