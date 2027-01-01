// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// smooth_logic.h: the parts with no console in them. kirbysmooth, 2026-12-30.
#include "smooth_logic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int smooth_init(Smooth *s, int mode, int max_skip, double step) {
  memset(s, 0, sizeof *s);
  s->cfg.max_skip = 1;
  s->cfg.step = step > 0 ? step : 1.0 / 60.0;
  if (mode < 0 || mode > 2 || max_skip < 1 || max_skip > SMOOTH_MAX_SKIP || !(step > 0)) return 0;
  s->cfg.mode = mode;
  s->cfg.max_skip = max_skip;
  return 1;
}

int smooth_hold(Smooth *s, int on) {
  if ((on != 0 && on != 1) || (on && s->cfg.mode != 1)) return 0;
  s->cfg.hold = on;
  if (!on) s->held = 0;
  return 1;
}

double smooth_free_rate(const Smooth *s) {
  double step = s->cfg.step, drawn = s->draw_cost, left = s->step_cost;
  if (!(drawn > 0) || !(left > 0)) return -1;
  double least = 1.0 / (s->cfg.max_skip + 1);
  double f = drawn <= step ? 1.0 : left >= step ? least : (step - left) / (drawn - left);
  // f is never over 1 here: past the two ends the drawn step is over budget and the left-out one under
  if (f < least) f = least;
  return f / step;
}

static void cost(double *running, double sample) {
  *running = *running > 0 ? *running + (sample - *running) * SMOOTH_COST_SHARE : sample;
}

int smooth_step(Smooth *s, double wall, double work) {
  double step = s->cfg.step;
  s->steps++;
  if (!s->started) {
    s->started = 1;
  } else {
    double took = wall - s->last_wall;
    if (took < 0) took = 0;  // a clock that went back: no debt from it
    double used = work >= 0 && s->last_work >= 0 && work >= s->last_work ? work - s->last_work : took;
    cost(s->last_skipped ? &s->step_cost : &s->draw_cost, used);
    s->debt += used - step;  // by the thread's own time: a step that waited for the display is not late
    if (s->debt < 0) s->debt = 0;
    double most = step * (s->cfg.max_skip + 1);
    if (s->debt > most) {
      s->debt = most;
      s->lost++;
    }
    if (!s->last_skipped) {  // the lock's evidence is the cost of steps that drew
      s->over_run = s->draw_cost > step ? s->over_run + 1 : 0;
    }
    s->under_run = s->draw_cost < step * SMOOTH_UNLOCK_BELOW ? s->under_run + 1 : 0;
    if (s->cfg.mode == 2) {
      if (!s->locked && s->over_run >= SMOOTH_LOCK_AFTER) {
        s->locked = 1;
        s->locks++;
        s->under_run = 0;
      } else if (s->locked && s->under_run >= SMOOTH_UNLOCK_AFTER) {
        s->locked = 0;
        s->over_run = 0;
      }
    }
    if (s->cfg.mode == 1 && s->cfg.hold) {
      double fr = smooth_free_rate(s);
      s->hold_want_run = fr >= 0 && fr < SMOOTH_HOLD_RATE ? s->hold_want_run + 1 : 0;
      // Leaky (review): a step at the leave mark adds one, one under it takes one off, so cost noise in a scene mode 1
      // would draw at ~43 a second can't keep resetting the count. Under budget the free rate is 1 / step (60): at it.
      if (fr >= SMOOTH_HOLD_LEAVE_RATE) s->hold_leave_run++;
      else if (s->hold_leave_run > 0) s->hold_leave_run--;
      if (!s->held && s->over_run >= SMOOTH_LOCK_AFTER && s->hold_want_run >= SMOOTH_HOLD_ENTER_AFTER) {
        s->held = 1;
        s->holds++;
        s->hold_leave_run = 0;
      } else if (s->held && s->hold_leave_run >= SMOOTH_HOLD_LEAVE_AFTER) {
        s->held = 0;
        s->over_run = 0;
        s->hold_want_run = 0;
      }
    }
  }
  s->last_wall = wall;
  s->last_work = work;
  int skip = 0;
  if (s->held) {  // (only mode 1 holds: smooth_hold)
    // never two drawn in a row; more left out in a row only as mode 1 would (max_skip > 1 and the debt says so)
    skip = !s->last_skipped || (s->skips_in_row < s->cfg.max_skip && s->debt >= step * SMOOTH_LATE);
  } else if (s->cfg.mode > 0 && s->skips_in_row < s->cfg.max_skip) {
    skip = s->debt >= step * SMOOTH_LATE || (s->locked && !s->last_skipped);
  }
  if (skip) {
    s->skips_in_row++;
    s->skips++;
  } else {
    s->skips_in_row = 0;
    s->draws++;
  }
  s->last_skipped = skip;
  return skip;
}

static int number(const char *text, int base, unsigned long *out) {
  char *end;
  if (!*text || *text == '-') return 0;
  *out = strtoul(text, &end, base);
  return !*end;
}

int smooth_profile_parse(const char *text, SmoothProfile *p, char *why, size_t size) {
  memset(p, 0, sizeof *p);
  if (size) why[0] = 0;
  if (!text) return snprintf(why, size, "no profile in this build"), 0;
  char line[200];
  while (*text) {
    size_t n = strcspn(text, "\n");
    size_t keep = n < sizeof line - 1 ? n : sizeof line - 1;
    memcpy(line, text, keep);
    line[keep] = 0;
    text += n + (text[n] == '\n');
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    char *words[8];
    int count = 0;
    for (char *w = strtok(line, " \t\r"); w && count < 8; w = strtok(0, " \t\r")) words[count++] = w;
    if (!count) continue;
    unsigned long v[4];
    if (!strcmp(words[0], "skip")) {
      if (count < 3 || count > 4 || !number(words[1], 16, &v[0]) || !v[0] || (v[0] & 3))
        return snprintf(why, size, "skip: want `skip ADDR ROLE [R3]`"), 0;
      if (strcmp(words[2], "draw_pass")) continue;  // another module's skip
      if (p->draw_pass) return snprintf(why, size, "skip draw_pass named twice"), 0;
      v[1] = 0;
      if (count == 4 && (!number(words[3], 0, &v[1]) || v[1] > 0xfffffffful))
        return snprintf(why, size, "skip draw_pass: R3 is not a 32-bit number"), 0;
      p->draw_pass = (uint32_t)v[0];
      p->skip_result = (uint32_t)v[1];
    } else if (!strcmp(words[0], "hook") && count == 3 && !strcmp(words[2], "start_config")) {
      if (!number(words[1], 16, &v[0]) || !v[0]) return snprintf(why, size, "hook start_config: bad address"), 0;
      p->start_config = (uint32_t)v[0];
    } else if (!strcmp(words[0], "config") && count == 5) {
      if (!number(words[2], 0, &v[1]) || !number(words[4], 0, &v[3]) || (v[1] & 3) || v[3] > 256 || v[1] > 252 || v[1] + 4 > v[3])
        return snprintf(why, size, "config: stage number offset out of range"), 0;
      p->cfg_number = (uint32_t)v[1];
      p->has_config = 1;
    } else if (!strcmp(words[0], "boost_stages")) {
      if (count != 3 || !number(words[1], 10, &v[0]) || !number(words[2], 10, &v[1]) || !v[0] || v[1] < v[0] || v[1] > 99999)
        return snprintf(why, size, "boost_stages: want `boost_stages LO HI` (stage numbers, LO <= HI)"), 0;
      p->boost_lo = (uint32_t)v[0];
      p->boost_hi = (uint32_t)v[1];
    }
  }
  return 1;
}

int smooth_boost_when(const char *word) {
  if (!word) return SMOOTH_BOOST_OFF;
  if (!strcmp(word, "stage") || !strcmp(word, "boss")) return SMOOTH_BOOST_STAGE;
  if (!strcmp(word, "load")) return SMOOTH_BOOST_LOAD;
  if (!strcmp(word, "either") || !strcmp(word, "both")) return SMOOTH_BOOST_EITHER;
  return SMOOTH_BOOST_OFF;
}

void smooth_boost_init(SmoothBoost *b, int when, uint32_t lo, uint32_t hi) {
  memset(b, 0, sizeof *b);
  b->when = when >= SMOOTH_BOOST_OFF && when <= SMOOTH_BOOST_EITHER ? when : SMOOTH_BOOST_OFF;
  b->lo = lo;
  b->hi = hi;
}

int smooth_boost_step(SmoothBoost *b, double wall, uint32_t stage, double draw_cost, double step) {
  if (b->when == SMOOTH_BOOST_OFF) return 0;
  int by_stage = b->when != SMOOTH_BOOST_LOAD && b->lo && stage >= b->lo && stage <= b->hi;
  int by_load = 0, load_done = 1;
  if (b->when != SMOOTH_BOOST_STAGE) {
    int over = draw_cost > step, under = draw_cost > 0 && draw_cost < step * SMOOTH_BOOST_BELOW;
    if (over && !b->over) b->over_since = wall;
    if (under && !b->under) b->under_since = wall;
    b->over = over;
    b->under = under;
    by_load = over && wall - b->over_since >= SMOOTH_BOOST_ON_S;
    if (by_load) b->by_load = 1;
    // Between the two marks a boost the load asked for stays as it is; one only a stage asked for doesn't.
    load_done = !b->by_load || (under && wall - b->under_since >= SMOOTH_BOOST_OFF_S);
  }
  int want = b->on;
  if (!b->on) {
    want = by_stage || by_load;
  } else if (!by_stage && !by_load && load_done) {
    want = b->have_since && wall - b->since < SMOOTH_BOOST_HOLD_S;
  }
  if (want != b->on) {
    if (!want) b->by_load = 0;
    b->on = want;
    b->since = wall;
    b->have_since = 1;
    b->changes++;
  }
  return b->on;
}
