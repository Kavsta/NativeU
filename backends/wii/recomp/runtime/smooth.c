// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// smooth.h: the hooks, the clocks, the words and the log lines. The decisions are smooth_logic.c's.
#include "smooth.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

#include "cpu.h"
#include "smooth_logic.h"
#include "title.h"

void (*smooth_boost_apply)(int on);

static Smooth smooth;
static SmoothBoost boost;
static SmoothProfile profile;
static uint32_t stage;
static int log_seconds, was_locked, was_held;
// The test burn: up to 4 phases of (logic, draw) seconds, each burn_phase_s long, in turn.
static double burn_logic_s[4], burn_draw_s[4], burn_phase_s, burn_start;
static int burn_phases;
// The second being logged.
static double second_start, last_draw, gap_sum, gap_squares, gap_most;
static unsigned second_steps, second_draws, second_gaps;

static const char *word(const char *name) {
  char full[64];
  snprintf(full, sizeof full, "NX_WII_%s", name);
  const char *value = getenv(full);
  if (!value || !*value) {
    snprintf(full, sizeof full, "WII_RECOMP_%s", name);
    value = getenv(full);
  }
  return value && *value ? value : 0;
}

static double wall_now(void) {
#ifdef __SWITCH__
  return (double)armGetSystemTick() / (double)armGetSystemTickFreq();
#else
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + t.tv_nsec / 1e9;
#endif
}

// Processor seconds this thread has used, or -1 where the system can't say.
static double work_now(void) {
#if defined(__SWITCH__)
  u64 ticks = 0;
  if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, threadGetCurHandle(), UINT64_MAX))) return -1;
  return (double)ticks / (double)armGetSystemTickFreq();
#elif defined(__APPLE__) || defined(__linux__)
  struct timespec t;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return -1;
  return (double)t.tv_sec + t.tv_nsec / 1e9;
#else
  return -1;
#endif
}

#ifndef __SWITCH__
static int burn_phase(double wall) {
  if (!burn_start) burn_start = wall;
  return burn_phases > 1 ? (int)((wall - burn_start) / burn_phase_s) % burn_phases : 0;
}
static void burn(double seconds) {
  if (seconds <= 0) return;
  double until = work_now() + seconds, wall_until = wall_now() + seconds * 4;
  volatile unsigned spin = 0;
  while (work_now() < until && wall_now() < wall_until) {
    for (int i = 0; i < 2000; i++) spin += (unsigned)i;
  }
}
#else
static int burn_phase(double wall) { (void)wall; return 0; }
static void burn(double seconds) { (void)seconds; }
#endif

static void boost_check(double wall) {
  uint64_t before = boost.changes;
  int on = smooth_boost_step(&boost, wall, stage, smooth.draw_cost, smooth.cfg.step);
  if (boost.changes == before) return;
  fprintf(stderr, "smooth: CPU boost %s (stage %u, drawn step %.1f ms of %.1f)%s\n", on ? "on" : "off", stage,
          smooth.draw_cost * 1e3, smooth.cfg.step * 1e3, smooth_boost_apply ? "" : ": no clock control here, not applied");
  if (smooth_boost_apply) smooth_boost_apply(on);
}

static void second_line(double wall, int skip) {
  if (!second_start) second_start = wall;
  second_steps++;
  if (!skip) {
    if (last_draw) {
      double gap = wall - last_draw;
      gap_sum += gap, gap_squares += gap * gap, second_gaps++;
      if (gap > gap_most) gap_most = gap;
    }
    last_draw = wall;
    second_draws++;
  }
  double took = wall - second_start;
  if (took < 1.0) return;
  double mean = second_gaps ? gap_sum / second_gaps : 0;
  double spread = second_gaps ? gap_squares / second_gaps - mean * mean : 0;
  fprintf(stderr, "smooth: second steps %u draws %u speed %.0f%% gap ms mean %.1f sd %.1f max %.1f debt %.1f cost draw %.1f "
          "step %.1f%s stage %u boost %d lost %llu phase %d\n", second_steps, second_draws, second_steps * smooth.cfg.step / took * 100.0,
          mean * 1e3, sqrt(spread > 0 ? spread : 0) * 1e3, gap_most * 1e3, smooth.debt * 1e3, smooth.draw_cost * 1e3,
          smooth.step_cost * 1e3, smooth.locked ? " locked" : smooth.held ? " held" : "", stage, boost.on, (unsigned long long)smooth.lost,
          burn_phases ? burn_phase(wall) : -1);
  second_start = wall;
  second_steps = second_draws = second_gaps = 0;
  gap_sum = gap_squares = gap_most = 0;
}

// The title's `skip` entries call this first (swhd_ppc.h PPC_ENTRY_SKIP): 1 = the function returns at once.
static int skip_hook(Cpu *c, uint32_t address) {
  if (address != profile.draw_pass) return 0;
  int phase = burn_phases ? burn_phase(wall_now()) : 0;
  if (burn_phases) burn(burn_logic_s[phase]);
  double wall = wall_now();
  int skip = smooth_step(&smooth, wall, work_now());
  if (smooth.locked != was_locked) {
    was_locked = smooth.locked;
    fprintf(stderr, "smooth: %s (drawn step %.1f ms of %.1f, step %llu)\n", was_locked ? "every other picture from here"
            : "every picture again", smooth.draw_cost * 1e3, smooth.cfg.step * 1e3, (unsigned long long)smooth.steps);
  }
  if (smooth.held != was_held) {
    was_held = smooth.held;
    fprintf(stderr, "smooth: %s (drawn step %.1f ms, left-out step %.1f, of %.1f; free rate %.0f pictures a second, step %llu)\n",
            was_held ? "hold: every other picture from here" : "hold ended: every picture again", smooth.draw_cost * 1e3,
            smooth.step_cost * 1e3, smooth.cfg.step * 1e3, smooth_free_rate(&smooth), (unsigned long long)smooth.steps);
  }
  boost_check(wall);
  if (log_seconds) second_line(wall, skip);
  if (skip) {
    c->r[3] = profile.skip_result;  // what the game's own "no picture this step" path returns
    return 1;
  }
  if (burn_phases) burn(burn_draw_s[phase]);
  return 0;
}

// The title's `hook` entries (swhd_ppc.h PPC_ENTRY_HOOK, the watcher's pointer): the stage being started.
static void watch_hook(Cpu *c, uint32_t address) {
  if (address != profile.start_config || !profile.has_config) return;
  uint32_t at = c->r[3] + profile.cfg_number;
  uint8_t *h = c->r[3] && !(at & 3) ? host(at) : 0;
  if (!h || !host(at + 3)) return;
  uint32_t v;
  memcpy(&v, h, 4);
  uint32_t number = __builtin_bswap32(v);
  if (number == stage) return;
  stage = number;
  fprintf(stderr, "smooth: stage%03u started%s\n", stage,
          boost.lo && stage >= boost.lo && stage <= boost.hi ? " (a boost stage)" : "");
  boost_check(wall_now());
}

void smooth_start(void) {
  const char *mode_word = word("SMOOTH"), *boost_word = word("CPU_BOOST");
  if (!mode_word && !boost_word) return;
  int (*volatile *skip_at)(Cpu *, uint32_t) = title_symbol("wii_entry_skip");
  void (*volatile *watch_at)(Cpu *, uint32_t) = title_symbol("wii_entry_watch");
  const char *text = title_symbol("wii_entry_hook_profile");
  char why[120];
  if (!text || !smooth_profile_parse(text, &profile, why, sizeof why)) {
    fprintf(stderr, "smooth: refused: %s\n", text ? why : "this title was translated without entry hooks (--entry-hooks)");
    return;
  }
  // "0", "1" or "2" only; anything else is refused (-1), not read as 0.
  int mode = !mode_word ? 0 : (mode_word[0] >= '0' && mode_word[0] <= '2' && !mode_word[1]) ? mode_word[0] - '0' : -1;
  const char *most = word("SMOOTH_MAX_SKIP");
  int most_n = !most ? 1 : (most[0] >= '1' && most[0] <= '9' && !most[1]) ? most[0] - '0' : -1;
  if (!smooth_init(&smooth, mode, most_n, 1.0 / 60.0)) {
    fprintf(stderr, "smooth: SMOOTH=%s SMOOTH_MAX_SKIP=%s refused: modes 1 or 2, 1 to %d in a row\n", mode_word ? mode_word : "",
            most ? most : "", SMOOTH_MAX_SKIP);
    mode = 0;
  }
  // SMOOTH_HOLD=1: the even half rate when far over budget (mode 1 only; "0" / "1", anything else refused).
  const char *hold_word = word("SMOOTH_HOLD");
  int hold = !hold_word ? 0 : !strcmp(hold_word, "1") ? 1 : !strcmp(hold_word, "0") ? 0 : -1;
  if (hold && !smooth_hold(&smooth, hold)) {
    fprintf(stderr, "smooth: SMOOTH_HOLD=%s refused: 0 or 1, with SMOOTH=1 only\n", hold_word);
  }
  if (mode && (!profile.draw_pass || !skip_at)) {
    fprintf(stderr, "smooth: SMOOTH=%d refused: the title's profile names no `skip ADDR draw_pass`\n", mode);
    smooth_init(&smooth, 0, 1, 1.0 / 60.0);
    mode = 0;
  }
  int when = smooth_boost_when(boost_word);
  if (boost_word && when == SMOOTH_BOOST_OFF) fprintf(stderr, "smooth: CPU_BOOST=%s refused: stage, load or either\n", boost_word);
  if (when != SMOOTH_BOOST_LOAD && when != SMOOTH_BOOST_OFF && (!profile.boost_lo || !profile.start_config || !profile.has_config || !watch_at)) {
    fprintf(stderr, "smooth: CPU_BOOST=%s: the title's profile names no `boost_stages` (or no start_config hook): %s\n", boost_word,
            when == SMOOTH_BOOST_EITHER ? "by load only" : "off");
    when = when == SMOOTH_BOOST_EITHER ? SMOOTH_BOOST_LOAD : SMOOTH_BOOST_OFF;
  }
  if (when != SMOOTH_BOOST_OFF && (!profile.draw_pass || !skip_at)) {
    // By stage too: the boost is looked at again at every step (its hold ends there), not only when a stage starts.
    fprintf(stderr, "smooth: CPU_BOOST needs the profile's `skip ADDR draw_pass` (the boost is judged at each step there): off\n");
    when = SMOOTH_BOOST_OFF;
  }
  if ((when == SMOOTH_BOOST_LOAD || when == SMOOTH_BOOST_EITHER) && work_now() < 0) {
    fprintf(stderr, "smooth: CPU_BOOST by load refused: this system doesn't tell a thread's processor time%s\n",
            when == SMOOTH_BOOST_EITHER ? " (by stage only)" : "");
    when = when == SMOOTH_BOOST_EITHER ? SMOOTH_BOOST_STAGE : SMOOTH_BOOST_OFF;
  }
  smooth_boost_init(&boost, when, profile.boost_lo, profile.boost_hi);
  const char *log_word = word("SMOOTH_LOG");
  log_seconds = log_word && !strcmp(log_word, "1") && profile.draw_pass && skip_at;
  if (!mode && when == SMOOTH_BOOST_OFF && !log_seconds) return;  // SMOOTH=0 with the log: measures, never skips
  if (mode && work_now() < 0) {
    fprintf(stderr, "smooth: SMOOTH=%d refused: this system doesn't tell a thread's processor time\n", mode);
    smooth_init(&smooth, 0, 1, 1.0 / 60.0);
    mode = 0;
    if (when == SMOOTH_BOOST_OFF && !log_seconds) return;
  }
#ifndef __SWITCH__
  // WII_RECOMP_SMOOTH_TEST_BURN=<phase s>:<logic ms>,<draw ms>[;<logic ms>,<draw ms>...] (up to 4 phases, in turn)
  const char *burn_word = getenv("WII_RECOMP_SMOOTH_TEST_BURN");
  if (burn_word && profile.draw_pass && skip_at) {
    char *end;
    burn_phase_s = strtod(burn_word, &end);
    while (burn_phase_s >= 1 && burn_phases < 4 && (*end == ':' || *end == ';')) {
      double logic = strtod(end + 1, &end);
      if (*end != ',') break;
      double draw = strtod(end + 1, &end);
      if (logic < 0 || draw < 0 || logic > 100 || draw > 100) break;
      burn_logic_s[burn_phases] = logic / 1e3, burn_draw_s[burn_phases] = draw / 1e3, burn_phases++;
    }
    if (*end || !burn_phases) {
      fprintf(stderr, "smooth: TEST burn word refused: want <phase s>:<logic ms>,<draw ms>[;...] (4 phases at most)\n");
      burn_phases = 0;
    } else {
      fprintf(stderr, "smooth: TEST: %d burn phases of %.0f s (ms spun in every step, more in every drawn step):", burn_phases, burn_phase_s);
      for (int i = 0; i < burn_phases; i++) fprintf(stderr, " %.1f,%.1f", burn_logic_s[i] * 1e3, burn_draw_s[i] * 1e3);
      fprintf(stderr, "\n");
    }
  }
#endif
  if (skip_at && profile.draw_pass) *skip_at = skip_hook;  // mode 0 with a boost: measures only
  if (watch_at && when != SMOOTH_BOOST_OFF && when != SMOOTH_BOOST_LOAD) *watch_at = watch_hook;
  fprintf(stderr, "smooth: on: mode %d (at most %d draws left out in a row, late at %.2f of a step%s), draw pass %08x; CPU boost %s",
          mode, smooth.cfg.max_skip, SMOOTH_LATE, smooth.cfg.hold ? "; hold: every other one when mode 1 would draw under " SMOOTH_HOLD_RATE_TEXT " a second" : "",
          profile.draw_pass,
          when == SMOOTH_BOOST_OFF ? "off" : when == SMOOTH_BOOST_STAGE ? "by stage" : when == SMOOTH_BOOST_LOAD ? "by load" : "by stage or load");
  if (when != SMOOTH_BOOST_OFF && when != SMOOTH_BOOST_LOAD) fprintf(stderr, " (stages %u-%u)", profile.boost_lo, profile.boost_hi);
  fprintf(stderr, "\n");
}
