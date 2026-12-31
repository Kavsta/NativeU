// runtime/smooth_logic.c on a synthetic game loop: no game bytes, no clock.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../recomp/runtime/smooth_logic.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define P (1.0 / 60.0)

// A fixed-step game's loop as the profile's title runs it on this runtime: logic, the draw pass (the hook at its
// entry), then a wait for the next retrace unless one went by since the step's top (a late picture doesn't wait),
// and at the top a wait only when no retrace went by since the last top.
typedef struct {
  double t, work, top;
  unsigned steps, draws, most_in_row, in_row, drawn_in_row, most_drawn_in_row, gaps, short_gaps;
  double gap_most, gap_least, last_draw, gap_sum, gap_squares;
} Loop;
// Cost spread (lastround K3): each step's logic and draw cost times 1 + jitter * u, u in [-1, 1) from a fixed LCG, so
// runs are repeatable. 0 (the default): the costs as given.
static double jitter;
static unsigned jitter_seed = 12345;
static double jittered(double cost) {
  if (!jitter) return cost;
  jitter_seed = jitter_seed * 1103515245u + 12345u;
  double u = ((jitter_seed >> 8) & 0xffff) / 32768.0 - 1.0;
  return cost * (1.0 + jitter * u);
}
static double next_retrace(double t) { return (floor(t / P + 1e-9) + 1) * P; }
static void run(Loop *l, Smooth *s, double logic, double draw, int steps, int with_work) {
  for (int i = 0; i < steps; i++) {
    if (floor(l->t / P + 1e-9) == floor(l->top / P + 1e-9) && l->steps) l->t = next_retrace(l->t);
    l->top = l->t;
    double lg = jittered(logic), dr = jittered(draw);
    l->t += lg, l->work += lg;
    l->steps++;
    if (smooth_step(s, l->t, with_work ? l->work : -1.0)) {
      if (++l->in_row > l->most_in_row) l->most_in_row = l->in_row;
      l->drawn_in_row = 0;
      continue;
    }
    l->in_row = 0;
    if (++l->drawn_in_row > l->most_drawn_in_row) l->most_drawn_in_row = l->drawn_in_row;
    if (l->draws) {
      double gap = l->t - l->last_draw;
      l->gap_sum += gap, l->gap_squares += gap * gap, l->gaps++;
      if (gap < 1.25 * P) l->short_gaps++;  // a one-step gap
      if (gap > l->gap_most) l->gap_most = gap;
      if (!l->gap_least || gap < l->gap_least) l->gap_least = gap;
    }
    l->last_draw = l->t;
    l->draws++;
    l->t += dr, l->work += dr;
    if (floor(l->t / P + 1e-9) == floor(l->top / P + 1e-9)) l->t = next_retrace(l->t);
  }
}
static Loop fresh(void) { Loop l; memset(&l, 0, sizeof l); return l; }
static double speed(const Loop *l) { return l->steps * P / l->t; }
static double gap_sd(const Loop *l) {
  double mean = l->gap_sum / l->gaps, v = l->gap_squares / l->gaps - mean * mean;
  return sqrt(v > 0 ? v : 0);
}
// A loop that goes on from where `from` ended (its clock and thread time), its own counts from 0.
static Loop after(const Loop *from) {
  Loop l = fresh();
  l.t = l.top = from->t, l.work = from->work, l.steps = 1;
  return l;
}

static int test_init(void) {
  Smooth s;
  CHECK(smooth_init(&s, 0, 1, P) && s.cfg.mode == 0);
  CHECK(smooth_init(&s, 1, 1, P) && s.cfg.mode == 1 && s.cfg.max_skip == 1);
  CHECK(smooth_init(&s, 2, 3, P) && s.cfg.mode == 2 && s.cfg.max_skip == 3 && s.cfg.step == P);
  CHECK(!smooth_init(&s, 3, 1, P) && s.cfg.mode == 0 && s.cfg.max_skip == 1 && s.cfg.step == P);
  CHECK(!smooth_init(&s, -1, 1, P) && s.cfg.mode == 0);
  CHECK(!smooth_init(&s, 1, 0, P) && s.cfg.mode == 0);
  CHECK(!smooth_init(&s, 1, 4, P) && s.cfg.mode == 0);
  CHECK(!smooth_init(&s, 1, 1, 0) && s.cfg.mode == 0 && s.cfg.step > 0.016 && s.cfg.step < 0.017);
  CHECK(!smooth_init(&s, 1, 1, -1) && s.cfg.mode == 0);
  return 0;
}

static int test_under_budget_never_skips(void) {
  for (int mode = 0; mode <= 2; mode++) {
    Smooth s;
    smooth_init(&s, mode, 3, P);
    Loop l = fresh();
    run(&l, &s, 0.006, 0.006, 600, 1);
    CHECK(s.skips == 0 && s.draws == 600 && s.steps == 600 && l.draws == 600);
    CHECK(speed(&l) > 0.995 && speed(&l) < 1.005);
    CHECK(s.debt < 1e-9 && !s.locked && s.lost == 0);
    CHECK(fabs(s.draw_cost - 0.012) < 1e-6 && s.step_cost == 0);
    CHECK(fabs(l.gap_most - P) < 1e-6 && fabs(l.gap_least - P) < 1e-6);
  }
  return 0;
}

static int test_mode0_only_measures(void) {
  Smooth s;
  smooth_init(&s, 0, 1, P);
  Loop l = fresh();
  run(&l, &s, 0.0126, 0.0169, 300, 1);
  CHECK(s.skips == 0 && s.draws == 300 && !s.locked && s.locks == 0);
  CHECK(fabs(s.draw_cost - 0.0295) < 1e-6);
  CHECK(speed(&l) > 0.55 && speed(&l) < 0.58);  // 29.5 ms a step: 56 % game speed, what the skip is for
  CHECK(s.over_run >= SMOOTH_LOCK_AFTER);       // the evidence is kept though nothing acts on it
  return 0;
}

static int test_catch_up_a_little_over(void) {
  // 19 ms a picture (10.6 + 8.4): one retrace missed a picture without the skip.
  Smooth s;
  smooth_init(&s, 1, 1, P);
  Loop l = fresh();
  run(&l, &s, 0.0106, 0.0084, 1200, 1);
  CHECK(speed(&l) > 0.99 && speed(&l) < 1.005);
  CHECK(l.most_in_row == 1);
  CHECK(s.skips * 2 <= s.steps && s.skips * 4 >= s.steps);  // every other picture at the worst, 1 in 4 at least
  CHECK(s.steps == 1200 && s.draws + s.skips == 1200);
  CHECK(s.lost == 0);
  CHECK(l.gap_most < 2 * P + 1e-6);
  CHECK(s.step_cost > 0.0105 && s.step_cost < 0.0107);
  CHECK(s.draw_cost > 0.0189 && s.draw_cost < 0.0191);
  return 0;
}

static int test_catch_up_far_over(void) {
  // A boss: 12.6 ms logic, 16.9 ms draw. One skip a picture is not enough for full speed: 2 steps in 42.1 ms.
  Smooth s;
  smooth_init(&s, 1, 1, P);
  Loop l = fresh();
  run(&l, &s, 0.0126, 0.0169, 1200, 1);
  CHECK(l.most_in_row == 1);
  CHECK(s.draws >= 599 && s.draws <= 601 && s.skips >= 599);  // strictly every other
  CHECK(speed(&l) > 0.78 && speed(&l) < 0.80);  // 2 steps a 42.1 ms pair: 79 %, against 56 % without
  CHECK(s.lost > 0);                            // the debt it can't pay is dropped, not kept
  CHECK(s.debt <= 2 * P + 1e-12);
  // Three in a row: 97 % at 15 pictures a second (4 steps a 67.3 ms round).
  smooth_init(&s, 1, 3, P);
  l = fresh();
  run(&l, &s, 0.0126, 0.0169, 1200, 1);
  CHECK(l.most_in_row == 3);
  CHECK(speed(&l) > 0.96 && speed(&l) < 0.98);
  CHECK(s.debt <= 4 * P + 1e-12);
  // Two in a row sits between.
  Smooth two;
  smooth_init(&two, 1, 2, P);
  Loop m = fresh();
  run(&m, &two, 0.0126, 0.0169, 1200, 1);
  CHECK(m.most_in_row == 2 && speed(&m) > 0.84 && speed(&m) < 0.87);
  // A lighter boss (10.5 + 10.7: two steps and a draw fit in two steps): full speed with one in a row, and more
  // allowed in a row changes nothing (no draw is left out that doesn't have to be).
  for (int most = 1; most <= 3; most++) {
    smooth_init(&s, 1, most, P);
    l = fresh();
    run(&l, &s, 0.0105, 0.0107, 1200, 1);
    CHECK(speed(&l) > 0.995 && l.most_in_row == 1 && s.lost == 0);
    CHECK(s.draws > 650 && s.draws < 720);  // ~35 pictures a second
  }
  return 0;
}

static int test_late_mark(void) {
  // Thread time = wall time here (a game that never waits).
  Smooth s;
  smooth_init(&s, 1, 1, P);
  CHECK(!smooth_step(&s, 10.0, 10.0));                           // the first call has nothing to compare with
  CHECK(!smooth_step(&s, 10.0 + P, 10.0 + P) && s.debt < 1e-12); // on time
  double t = 10.0 + P + P * 1.74;
  CHECK(!smooth_step(&s, t, t));                                 // 0.74 of a step late: drawn
  CHECK(fabs(s.debt - 0.74 * P) < 1e-9);
  t += P * 1.02;
  CHECK(smooth_step(&s, t, t));                                  // now 0.76: left out
  CHECK(s.skips == 1 && s.last_skipped && s.skips_in_row == 1);
  t += 4 * P;
  CHECK(!smooth_step(&s, t, t));                                 // never two in a row at max_skip 1, however late
  CHECK(s.skips_in_row == 0 && s.draws == 4);
  // Exactly at the mark counts as late.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  CHECK(smooth_step(&s, 1.0 + SMOOTH_LATE, 1.0 + SMOOTH_LATE));
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  CHECK(!smooth_step(&s, 1.0 + SMOOTH_LATE - 0.001, 1.0 + SMOOTH_LATE - 0.001));
  // Waiting is not lateness: 1.9 steps of wall time with 0.4 of work leaves no debt.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  CHECK(!smooth_step(&s, 1.9, 0.4) && s.debt == 0);
  CHECK(!smooth_step(&s, 3.8, 0.8) && s.debt == 0 && s.skips == 0);
  // Time made up is not saved: an early step leaves the debt at 0, not below.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 0.5, 0.5);
  CHECK(s.debt == 0);
  CHECK(!smooth_step(&s, 2.2, 2.2) && fabs(s.debt - 0.7) < 1e-9);
  // A skipped step that was quicker than a step pays debt back.
  CHECK(smooth_step(&s, 3.3, 3.3) && fabs(s.debt - 0.8) < 1e-9);
  CHECK(!smooth_step(&s, 3.7, 3.7) && fabs(s.debt - 0.2) < 1e-9);
  // A clock that goes back adds no debt and no negative cost.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 5, -1);
  CHECK(!smooth_step(&s, 4, -1) && s.debt == 0 && s.draw_cost == 0);
  // No thread time: the wall time stands in for the debt too.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, -1);
  CHECK(smooth_step(&s, 1.8, -1) && fabs(s.debt - 0.8) < 1e-9);
  // The most debt kept is (max_skip + 1) steps; cutting it is counted.
  smooth_init(&s, 1, 2, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 100, 100);
  CHECK(s.debt == 3.0 && s.lost == 1);
  smooth_step(&s, 104, 104);
  CHECK(s.debt == 3.0 && s.lost == 2);
  smooth_step(&s, 104.5, 104.5);
  CHECK(s.debt == 2.5 && s.lost == 2);
  smooth_step(&s, 108.5, 108.5);
  CHECK(s.debt == 3.0 && s.lost == 3);
  smooth_init(&s, 1, 2, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 4, 4);  // exactly at the most: not cut
  CHECK(s.debt == 3.0 && s.lost == 0);
  return 0;
}

static int test_costs(void) {
  Smooth s;
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 10);
  smooth_step(&s, 1, 10.5);
  CHECK(s.draw_cost == 0.5 && s.step_cost == 0);  // the first sample as it is
  smooth_step(&s, 2, 11.3);
  CHECK(fabs(s.draw_cost - (0.5 + 0.3 * SMOOTH_COST_SHARE)) < 1e-12);
  // No processor time (negative), or one that went back: the wall time stands in.
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, -1);
  smooth_step(&s, 0.25, -1);
  CHECK(s.draw_cost == 0.25);
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 5);
  smooth_step(&s, 0.25, 4);
  CHECK(s.draw_cost == 0.25);
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, -1);
  smooth_step(&s, 0.25, 4);
  CHECK(s.draw_cost == 0.25);
  // Thread time of exactly 0, and a step that used none, are readings like any other (not "no reading").
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  CHECK(!smooth_step(&s, 1.9, 0) && s.debt == 0);
  CHECK(!smooth_step(&s, 3.8, 0.1) && s.debt == 0);
  // A skipped step's cost goes to step_cost.
  smooth_init(&s, 1, 1, 1.0);
  smooth_step(&s, 0, 0);
  CHECK(smooth_step(&s, 2, 1.9));
  CHECK(s.draw_cost == 1.9 && s.step_cost == 0);
  smooth_step(&s, 2.4, 2.3);
  CHECK(fabs(s.step_cost - 0.4) < 1e-12 && s.draw_cost == 1.9);
  return 0;
}

static int test_lock(void) {
  // 18.5 ms drawn steps (9 + 9.5): over budget, and two steps + one draw (27.5 ms) fit in two steps.
  Smooth s;
  smooth_init(&s, 2, 1, P);
  Loop l = fresh();
  run(&l, &s, 0.009, 0.0095, 30, 1);
  CHECK(!s.locked);  // 29 costs seen so far, fewer of them drawn
  run(&l, &s, 0.009, 0.0095, 60, 1);
  CHECK(s.locked && s.locks == 1);
  Loop even = fresh();
  even.t = even.top = l.t, even.work = l.work, even.steps = 1;
  run(&even, &s, 0.009, 0.0095, 600, 1);
  CHECK(even.draws == 300 && even.most_in_row == 1);                    // every other, exactly
  CHECK(fabs(even.gap_most - 2 * P) < 1e-6 && fabs(even.gap_least - 2 * P) < 1e-6);  // an even 30
  CHECK((even.steps - 1) * P / (even.t - l.t) > 0.995);                 // at full speed
  CHECK(s.locked && s.locks == 1);
  // Mode 1 in the same scene: the same speed, uneven gaps.
  Smooth one;
  smooth_init(&one, 1, 1, P);
  Loop u = fresh();
  run(&u, &one, 0.009, 0.0095, 690, 1);
  CHECK(!one.locked && one.locks == 0 && speed(&u) > 0.99);
  // The scene gets light: under 0.85 of a step for 120 steps in a row, then every picture again.
  Loop light = fresh();
  light.t = light.top = even.t, light.work = even.work, light.steps = 1;
  run(&light, &s, 0.005, 0.005, 100, 1);
  CHECK(s.locked);
  run(&light, &s, 0.005, 0.005, 200, 1);
  CHECK(!s.locked && s.locks == 1);
  uint64_t skips = s.skips;
  run(&light, &s, 0.005, 0.005, 300, 1);
  CHECK(s.skips == skips);
  // Between the two marks (0.85..1.0 of a step) nothing changes either way.
  smooth_init(&s, 2, 1, P);
  l = fresh();
  run(&l, &s, 0.007, 0.008, 600, 1);  // 15 ms: 0.9 of a step
  CHECK(!s.locked && s.skips == 0);
  smooth_init(&s, 2, 1, P);
  l = fresh();
  run(&l, &s, 0.009, 0.0095, 200, 1);
  CHECK(s.locked);
  run(&l, &s, 0.007, 0.008, 600, 1);
  CHECK(s.locked && s.locks == 1);
  // Mode 2 with more in a row: the lock's extra skips still follow the debt.
  smooth_init(&s, 2, 3, P);
  l = fresh();
  run(&l, &s, 0.0126, 0.0169, 1200, 1);
  CHECK(s.locked && speed(&l) > 0.96 && l.most_in_row == 3);
  // The run counters themselves: only steps that drew count towards the lock, and it engages at exactly LOCK_AFTER.
  smooth_init(&s, 2, 1, 1.0);
  smooth_step(&s, 0, 0);
  int i = 1;
  for (; s.over_run < SMOOTH_LOCK_AFTER - 1; i++) smooth_step(&s, i * 1.5, i * 1.5);
  CHECK(!s.locked && s.steps > (uint64_t)SMOOTH_LOCK_AFTER + 10 && s.skips > 10);
  for (; s.over_run < SMOOTH_LOCK_AFTER && i < 1000; i++) smooth_step(&s, i * 1.5, i * 1.5);
  CHECK(s.locked && s.locks == 1 && s.under_run == 0 && s.over_run == SMOOTH_LOCK_AFTER);
  // In mode 1 the same evidence locks nothing.
  smooth_init(&s, 1, 1, 1.0);
  for (i = 0; i < 200; i++) smooth_step(&s, i * 1.5, i * 1.5);
  CHECK(!s.locked && s.locks == 0 && s.over_run > SMOOTH_LOCK_AFTER);
  // One cheap drawn step doesn't end the run (the running cost stays over); a cheap stretch does.
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 0);
  for (i = 1; i <= 10; i++) smooth_step(&s, i, i * 1.5);
  CHECK(s.over_run == 10);
  smooth_step(&s, 11, 15.0);
  CHECK(s.over_run == 11 && s.draw_cost > 1.0);
  for (i = 12; i < 80; i++) smooth_step(&s, i, 15.0);
  CHECK(s.over_run == 0 && s.draw_cost < 1.0);
  // The unlock run: exactly UNLOCK_AFTER steps under the mark.
  smooth_init(&s, 2, 1, 1.0);
  s.locked = 1, s.started = 1, s.draw_cost = 0.5, s.last_work = 0, s.last_wall = 0;
  for (i = 1; i < SMOOTH_UNLOCK_AFTER; i++) smooth_step(&s, i, i * 0.5);
  CHECK(s.locked && s.under_run == SMOOTH_UNLOCK_AFTER - 1);
  smooth_step(&s, i, i * 0.5);
  CHECK(!s.locked && s.over_run == 0);
  // Exactly at the unlock mark is not under it; exactly a step is not over it.
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 1, SMOOTH_UNLOCK_BELOW);
  CHECK(s.under_run == 0 && s.over_run == 0);
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 1, 1.0);
  CHECK(s.over_run == 0 && s.under_run == 0);
  smooth_init(&s, 0, 1, 1.0);
  smooth_step(&s, 0, 0);
  smooth_step(&s, 1, 0.5);
  CHECK(s.under_run == 1 && s.over_run == 0);
  return 0;
}

static int test_profile(void) {
  SmoothProfile p;
  char why[120];
  CHECK(smooth_profile_parse("hook 80058428 enter_code\nhook 8005857C start_config\nstage_table -0x2388 0x5F8 51 0x30 0 4\n"
                             "config 0x10 0x14 0x18 0x20\nlevel_from 100\nskip 80646850 draw_pass 0\nboost_stages 301 307\n",
                             &p, why, sizeof why));
  CHECK(p.draw_pass == 0x80646850 && p.skip_result == 0 && p.start_config == 0x8005857C && p.cfg_number == 0x14 && p.has_config);
  CHECK(p.boost_lo == 301 && p.boost_hi == 307 && !why[0]);
  CHECK(smooth_profile_parse("  skip 80001000 draw_pass 0x7 # a comment\n\n# only a comment\nskip 80002000 other\n", &p, why, sizeof why));
  CHECK(p.draw_pass == 0x80001000 && p.skip_result == 7 && !p.start_config && !p.has_config && !p.boost_lo && !p.boost_hi);
  CHECK(smooth_profile_parse("skip 80001000 draw_pass\n", &p, why, sizeof why) && p.skip_result == 0 && p.draw_pass == 0x80001000);
  CHECK(smooth_profile_parse("", &p, why, sizeof why) && !p.draw_pass);
  CHECK(smooth_profile_parse("some other line 1 2 3\n", &p, why, sizeof why) && !p.draw_pass);
  CHECK(smooth_profile_parse("boost_stages 5 5\n", &p, why, sizeof why) && p.boost_lo == 5 && p.boost_hi == 5);
  CHECK(smooth_profile_parse("config 0 0 4 4\n", &p, why, sizeof why) && p.has_config && p.cfg_number == 0);
  CHECK(smooth_profile_parse("config 0 252 4 256\n", &p, why, sizeof why) && p.cfg_number == 252);
  CHECK(smooth_profile_parse("skip 80001000 draw_pass 0xffffffff\n", &p, why, sizeof why) && p.skip_result == 0xffffffffu);
  CHECK(smooth_profile_parse("hook zz9 other\nhook 8005857C start_config\nhook 80058428 enter_code\n", &p, why, sizeof why));
  CHECK(p.start_config == 0x8005857C);
  CHECK(smooth_profile_parse("config 0x10 0x14 0x18\nother 1 2 3 4\n", &p, why, sizeof why) && !p.has_config);
  CHECK(smooth_profile_parse("boost_stages 1 99999\na b c d e f g h i j k l\n", &p, why, sizeof why) && p.boost_hi == 99999);
  CHECK(!smooth_profile_parse(0, &p, why, sizeof why) && why[0]);
  const char *bad[] = {"skip 80001000\n", "skip 80001002 draw_pass\n", "skip 0 draw_pass\n", "skip zz draw_pass\n",
                       "skip 80001000 draw_pass x\n", "skip 80001000 draw_pass 0 1\n", "skip 80001000 draw_pass\nskip 80002000 draw_pass\n",
                       "hook 0 start_config\n", "hook zz start_config\n", "config 0x10 0x1e 0x18 0x20\n", "config 0x10 0x15 0x18 0x20\n",
                       "config 0x10 0x14 0x18 0x104\n", "config 0x10 x 0x18 0x20\n", "config 0x10 0x14 0x18 x\n", "boost_stages 301\n",
                       "boost_stages 307 301\n", "boost_stages 0 3\n", "boost_stages a b\n", "boost_stages 1 100000\n",
                       "boost_stages 1 2 3\n", "skip -80001000 draw_pass\n", "boost_stages 3 x\n", "config 0x10 -4 0x18 0x20\n",
                       "config 0 0x20 0 0x20\n", "config 0 0x12 0 0x20\n", "config 0 0x1d 0 0x20\n",
                       "skip 80001000 draw_pass 0x100000000\n", "skip 80001000 draw_pass 09\n", "config 0 0xfffffffffffffffc 0 0x20\n",
                       "config 0 256 0 256\n"};
  for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
    why[0] = 0;
    if (smooth_profile_parse(bad[i], &p, why, sizeof why) || !why[0]) {
      fprintf(stderr, "accepted: %s", bad[i]);
      return 1;
    }
  }
  // A long line is cut, not overrun; a line with many words keeps its first eight.
  char longline[600];
  memset(longline, 'a', sizeof longline - 1);
  longline[sizeof longline - 1] = 0;
  CHECK(smooth_profile_parse(longline, &p, why, sizeof why));
  for (int n = 198; n <= 202; n++) {  // around the line buffer's size
    longline[n] = 0;
    CHECK(smooth_profile_parse(longline, &p, why, sizeof why));
    longline[n] = 'a';
  }
  CHECK(smooth_profile_parse("skip 80001000 draw_pass 1 # 5 6 7 8 9 10\nboost_stages 2 3", &p, why, sizeof why) && p.boost_hi == 3 && p.skip_result == 1);
  return 0;
}

static int test_boost(void) {
  SmoothBoost b;
  CHECK(smooth_boost_when("stage") == SMOOTH_BOOST_STAGE && smooth_boost_when("boss") == SMOOTH_BOOST_STAGE);
  CHECK(smooth_boost_when("load") == SMOOTH_BOOST_LOAD && smooth_boost_when("either") == SMOOTH_BOOST_EITHER);
  CHECK(smooth_boost_when("both") == SMOOTH_BOOST_EITHER && smooth_boost_when("1") == SMOOTH_BOOST_OFF);
  CHECK(smooth_boost_when(0) == SMOOTH_BOOST_OFF && smooth_boost_when("") == SMOOTH_BOOST_OFF);
  // Off: never.
  smooth_boost_init(&b, SMOOTH_BOOST_OFF, 301, 307);
  CHECK(!smooth_boost_step(&b, 0, 303, 1.0, P) && b.changes == 0);
  smooth_boost_init(&b, 7, 301, 307);
  CHECK(b.when == SMOOTH_BOOST_OFF);
  smooth_boost_init(&b, -1, 301, 307);
  CHECK(b.when == SMOOTH_BOOST_OFF);
  // By stage: on at once inside the range (ends included), whatever the load; off outside after the hold.
  smooth_boost_init(&b, SMOOTH_BOOST_STAGE, 301, 307);
  CHECK(!smooth_boost_step(&b, 100, 0, 0, P) && !smooth_boost_step(&b, 101, 300, 0.05, P) && !smooth_boost_step(&b, 102, 308, 0.05, P));
  CHECK(b.changes == 0);
  CHECK(smooth_boost_step(&b, 103, 301, 0, P) && b.changes == 1 && b.since == 103);
  CHECK(smooth_boost_step(&b, 104, 307, 0, P) && b.changes == 1);
  CHECK(smooth_boost_step(&b, 110, 101, 0, P));                       // left the boss 7 s after it went on: held
  CHECK(smooth_boost_step(&b, 103 + SMOOTH_BOOST_HOLD_S - 0.01, 101, 0, P));
  CHECK(!smooth_boost_step(&b, 103 + SMOOTH_BOOST_HOLD_S, 101, 0, P) && b.changes == 2);
  CHECK(!smooth_boost_step(&b, 200, 101, 1.0, P) && b.changes == 2);  // by stage only: load doesn't ask
  CHECK(!smooth_boost_step(&b, 210, 101, 1.0, P) && b.changes == 2 && !b.over && !b.by_load);
  CHECK(smooth_boost_step(&b, 300, 304, 0, P) && b.changes == 3);
  CHECK(!smooth_boost_step(&b, 400, 3, 0, P) && b.changes == 4);       // long after: off at once
  smooth_boost_init(&b, SMOOTH_BOOST_STAGE, 301, 307);
  CHECK(smooth_boost_step(&b, 0, 307, 0, P));                          // the last stage of the range, first thing
  smooth_boost_init(&b, SMOOTH_BOOST_STAGE, 301, 307);
  CHECK(smooth_boost_step(&b, 0, 301, 0, P));
  smooth_boost_init(&b, SMOOTH_BOOST_STAGE, 0, 0);                     // no stages named: never
  CHECK(!smooth_boost_step(&b, 0, 0, 0, P) && !smooth_boost_step(&b, 1, 301, 0, P));
  // By load: over budget for 2 s on; under 0.75 of a step for 10 s (and on for 20 s) off.
  smooth_boost_init(&b, SMOOTH_BOOST_LOAD, 301, 307);
  CHECK(!smooth_boost_step(&b, 50, 303, 0, P));                        // a boss stage doesn't ask by load
  CHECK(!smooth_boost_step(&b, 100, 0, P * 1.2, P));
  CHECK(!smooth_boost_step(&b, 101.99, 0, P * 1.2, P));
  CHECK(smooth_boost_step(&b, 102, 0, P * 1.2, P) && b.changes == 1);
  CHECK(smooth_boost_step(&b, 103, 0, P * 0.9, P));                    // between the marks: as it is
  CHECK(smooth_boost_step(&b, 104, 0, P * 0.5, P));
  CHECK(smooth_boost_step(&b, 113.99, 0, P * 0.5, P));                 // under for 9.99 s
  CHECK(smooth_boost_step(&b, 114, 0, P * 0.5, P));                    // under for 10 s but on for 12: held
  CHECK(smooth_boost_step(&b, 121.99, 0, P * 0.5, P));
  CHECK(!smooth_boost_step(&b, 122, 0, P * 0.5, P) && b.changes == 2);
  // A short spike doesn't turn it on; the 2 s start again after a dip.
  CHECK(!smooth_boost_step(&b, 200, 0, P * 1.5, P));
  CHECK(!smooth_boost_step(&b, 201, 0, P * 0.99, P));
  CHECK(!smooth_boost_step(&b, 201.5, 0, P * 1.5, P));
  CHECK(!smooth_boost_step(&b, 203, 0, P * 1.5, P));
  CHECK(smooth_boost_step(&b, 203.5, 0, P * 1.5, P) && b.changes == 3);
  // Under, then back in the band, then under again: the 10 s start again.
  CHECK(smooth_boost_step(&b, 230, 0, P * 0.5, P));
  CHECK(smooth_boost_step(&b, 239, 0, P * 0.8, P));
  CHECK(smooth_boost_step(&b, 240, 0, P * 0.5, P));
  CHECK(smooth_boost_step(&b, 249.9, 0, P * 0.5, P));
  CHECK(!smooth_boost_step(&b, 250, 0, P * 0.5, P) && b.changes == 4);
  // No cost sample yet (0) is neither over nor under.
  smooth_boost_init(&b, SMOOTH_BOOST_LOAD, 0, 0);
  CHECK(!smooth_boost_step(&b, 0, 0, 0, P) && !b.under && !b.over);
  // Exactly a step is not over; exactly 0.75 is not under.
  CHECK(!smooth_boost_step(&b, 1, 0, P, P) && !b.over);
  CHECK(!smooth_boost_step(&b, 2, 0, P * SMOOTH_BOOST_BELOW, P) && !b.under);
  // Either: the stage turns it on, the load keeps it on after the boss while over budget.
  smooth_boost_init(&b, SMOOTH_BOOST_EITHER, 301, 307);
  CHECK(smooth_boost_step(&b, 10, 305, P * 0.5, P) && b.changes == 1);
  CHECK(smooth_boost_step(&b, 40, 305, P * 1.3, P));
  CHECK(smooth_boost_step(&b, 100, 101, P * 1.3, P));
  CHECK(smooth_boost_step(&b, 101, 101, P * 0.6, P));
  CHECK(smooth_boost_step(&b, 110.9, 101, P * 0.6, P));
  CHECK(!smooth_boost_step(&b, 111, 101, P * 0.6, P) && b.changes == 2);
  CHECK(smooth_boost_step(&b, 120, 0, P * 1.1, P) == 0);
  CHECK(smooth_boost_step(&b, 122, 0, P * 1.1, P) == 1 && b.changes == 3);  // and by load alone
  // (review) a boost only a stage asked for ends after the boss though the load sits between the marks ...
  smooth_boost_init(&b, SMOOTH_BOOST_EITHER, 301, 307);
  CHECK(smooth_boost_step(&b, 0, 301, P * 0.8, P));
  CHECK(smooth_boost_step(&b, 10, 101, P * 0.8, P));
  CHECK(!smooth_boost_step(&b, SMOOTH_BOOST_HOLD_S, 101, P * 0.8, P) && b.changes == 2);
  CHECK(!smooth_boost_step(&b, 3600, 101, P * 0.8, P) && b.changes == 2);
  // ... one the load asked for stays there, and its mark is forgotten when it goes off.
  smooth_boost_init(&b, SMOOTH_BOOST_EITHER, 301, 307);
  CHECK(!smooth_boost_step(&b, 0, 101, P * 1.2, P) && smooth_boost_step(&b, 2, 101, P * 1.2, P) && b.by_load);
  CHECK(smooth_boost_step(&b, 100, 101, P * 0.8, P) && smooth_boost_step(&b, 3600, 101, P * 0.8, P));
  CHECK(smooth_boost_step(&b, 3601, 101, P * 0.5, P) && !smooth_boost_step(&b, 3611, 101, P * 0.5, P) && !b.by_load);
  CHECK(smooth_boost_step(&b, 3700, 303, P * 0.8, P) && !smooth_boost_step(&b, 3800, 101, P * 0.8, P));
  return 0;
}


static int test_hold(void) {
  Smooth s;
  // The word: mode 1 only, 0 or 1 only; off is always taken.
  smooth_init(&s, 0, 1, P);
  CHECK(!smooth_hold(&s, 1) && !s.cfg.hold && smooth_hold(&s, 0));
  smooth_init(&s, 2, 1, P);
  CHECK(!smooth_hold(&s, 1) && !s.cfg.hold);
  smooth_init(&s, 1, 1, P);
  CHECK(!smooth_hold(&s, 2) && !smooth_hold(&s, -1) && !s.cfg.hold);
  CHECK(smooth_hold(&s, 1) && s.cfg.hold == 1 && !s.held);
  s.held = 1;
  CHECK(smooth_hold(&s, 0) && !s.cfg.hold && !s.held);
  // HW costs of job 540 (boss 307, defaults: drawn step 24.0 ms, skipped 10.4) with a +-35 % spread a step: mode 1
  // mixes one- and two-step gaps; the hold keeps every other one, at no less game speed.
  double mode1_sd = 1, mode1_speed = 1;
  for (int arm = 0; arm < 2; arm++) {
    jitter = 0.35, jitter_seed = 777;
    smooth_init(&s, 1, 1, P);
    if (arm) CHECK(smooth_hold(&s, 1));
    Loop warm = fresh();
    run(&warm, &s, 0.0104, 0.0136, 240, 1);
    Loop l = after(&warm);
    run(&l, &s, 0.0104, 0.0136, 3600, 1);
    double sp = (l.steps - 1) * P / (l.t - warm.t);
    if (!arm) {
      CHECK(!s.held && s.holds == 0);
      CHECK(l.most_drawn_in_row >= 2 && l.short_gaps > 5);  // the mix the hold is for
      mode1_sd = gap_sd(&l);
      mode1_speed = sp;
    } else {
      CHECK(s.held && s.holds == 1);
      CHECK(l.most_drawn_in_row == 1 && l.most_in_row == 1);  // every other, exactly
      CHECK(sp >= mode1_speed - 0.002);                           // no slower than mode 1
      CHECK(l.short_gaps == 0 && gap_sd(&l) < mode1_sd);    // never a one-step gap, evener
    }
  }
  // Job 541's level 137 (drawn 22.2, skipped 10.8: two steps and a draw fit in two steps): an even 30 at full speed.
  jitter = 0;
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  Loop l = fresh();
  run(&l, &s, 0.0108, 0.0114, 240, 1);
  CHECK(s.held && s.holds == 1);
  Loop even = after(&l);
  run(&even, &s, 0.0108, 0.0114, 600, 1);
  CHECK(even.draws == 300 && even.most_in_row == 1 && even.most_drawn_in_row == 1);
  CHECK(fabs(even.gap_most - 2 * P) < 1e-6 && fabs(even.gap_least - 2 * P) < 1e-6);
  CHECK((even.steps - 1) * P / (even.t - l.t) > 0.995);
  // A little over budget (19 ms: mode 1 draws ~44 a second): over budget, but the rate mark keeps the hold off.
  for (int j = 0; j < 2; j++) {
    jitter = j ? 0.2 : 0, jitter_seed = 99;
    smooth_init(&s, 1, 1, P);
    smooth_hold(&s, 1);
    l = fresh();
    run(&l, &s, 0.0106, 0.0084, 1800, 1);
    CHECK(s.holds == 0 && !s.held && s.over_run >= SMOOTH_LOCK_AFTER);
    CHECK(smooth_free_rate(&s) >= SMOOTH_HOLD_RATE && speed(&l) > 0.98);
  }
  jitter = 0;
  // Leaving: under a step for HOLD_LEAVE_AFTER steps in a row (2 s), then every picture again; 0.9 of a step is under.
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  l = fresh();
  run(&l, &s, 0.0108, 0.0114, 240, 1);
  CHECK(s.held);
  Loop light = after(&l);
  run(&light, &s, 0.007, 0.008, 100, 1);  // 15 ms drawn steps
  CHECK(s.held);
  run(&light, &s, 0.007, 0.008, 100, 1);
  CHECK(!s.held && s.holds == 1 && s.over_run == 0);
  uint64_t skips = s.skips;
  run(&light, &s, 0.007, 0.008, 600, 1);
  CHECK(s.skips == skips && !s.held && s.holds == 1);  // no flapping back: under budget nothing is held or left out
  // The free rate: mode 1's balance of the running costs (step 1 s).
  smooth_init(&s, 1, 1, 1.0);
  CHECK(smooth_free_rate(&s) == -1);
  s.draw_cost = 2.0;
  CHECK(smooth_free_rate(&s) == -1);  // nothing left out yet
  s.step_cost = 0.5;
  CHECK(smooth_free_rate(&s) == 0.5);  // 1/3 of steps by the balance, under max_skip 1's floor of every other
  s.draw_cost = 1.0;
  CHECK(smooth_free_rate(&s) == 1.0);  // exactly a step: every picture
  s.draw_cost = 1.5, s.step_cost = 1.0;
  CHECK(smooth_free_rate(&s) == 0.5);  // left-out steps over budget too: every other at most (max_skip 1)
  s.draw_cost = 10.0, s.step_cost = 0.9;
  CHECK(fabs(smooth_free_rate(&s) - 0.5) < 1e-12);  // under the max_skip floor: the floor
  smooth_init(&s, 1, 3, 1.0);
  s.draw_cost = 10.0, s.step_cost = 0.9;
  CHECK(fabs(smooth_free_rate(&s) - 0.25) < 1e-12);
  s.draw_cost = 2.0, s.step_cost = 0.6;
  CHECK(fabs(smooth_free_rate(&s) - 0.4 / 1.4) < 1e-12);
  // HW costs: 540 (307) 24.0 / 10.4 -> under 30; 541 (137) 22.2 / 10.8 -> ~31; a 19 ms level (8.4 + 10.6) -> ~43.
  smooth_init(&s, 1, 1, P);
  s.draw_cost = 0.0240, s.step_cost = 0.0104;
  CHECK(fabs(smooth_free_rate(&s) - 30.0) < 1e-9);
  s.draw_cost = 0.0222, s.step_cost = 0.0108;
  CHECK(smooth_free_rate(&s) > 30 && smooth_free_rate(&s) < 32);
  s.draw_cost = 0.0190, s.step_cost = 0.0106;
  CHECK(smooth_free_rate(&s) > 43 && smooth_free_rate(&s) < 44);
  // The marks exactly (costs fed by hand). Leaving: under budget the free rate is 1 / step, at the mark; the hold
  // ends at a leave count of HOLD_LEAVE_AFTER.
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  s.started = 1, s.held = 1, s.draw_cost = 0.5 * P, s.step_cost = 0.5 * P, s.last_work = 0, s.last_wall = 0;
  int i = 1;
  for (; i < SMOOTH_HOLD_LEAVE_AFTER; i++) smooth_step(&s, i * P, i * 0.5 * P);
  CHECK(s.held && s.hold_leave_run == SMOOTH_HOLD_LEAVE_AFTER - 1);
  smooth_step(&s, i * P, i * 0.5 * P);
  CHECK(!s.held && s.over_run == 0 && s.hold_want_run == 0 && s.holds == 0);
  // A drawn step of exactly a step is at budget: free rate 1 / step, counts.
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  s.started = 1, s.held = 1, s.draw_cost = P, s.step_cost = 0.5 * P, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.5 * P, 0.5 * P);
  CHECK(s.draw_cost == P && s.hold_leave_run == 1 && s.held);
  // The count leaks: one step under the leave mark takes one off (not back to 0), and it never goes below 0.
  s.hold_leave_run = 5, s.draw_cost = 2 * P, s.step_cost = 0.9 * P, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.9 * P, 0.9 * P);  // free rate 30
  CHECK(s.hold_leave_run == 4 && s.held);
  s.hold_leave_run = 0, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.9 * P, 0.9 * P);
  CHECK(s.hold_leave_run == 0);
  // A free rate exactly at LEAVE_RATE counts, a little under it doesn't.
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  {
    // free = (P - left) / (drawn - left) / P = LEAVE_RATE -> drawn = left + (P - left) / (LEAVE_RATE * P)
    double left = 0.010, drawn = left + (P - left) / (SMOOTH_HOLD_LEAVE_RATE * P);
    s.started = 1, s.held = 1, s.draw_cost = drawn, s.step_cost = left, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
    smooth_step(&s, left, left);  // a left-out step that cost exactly the running cost: costs unchanged
    CHECK(fabs(smooth_free_rate(&s) - SMOOTH_HOLD_LEAVE_RATE) < 1e-6);
    CHECK(s.hold_leave_run == 1 || smooth_free_rate(&s) < SMOOTH_HOLD_LEAVE_RATE);  // (float: the exact case below)
    s.draw_cost = drawn * 1.01, s.hold_leave_run = 0, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
    smooth_step(&s, left, left);
    CHECK(s.hold_leave_run == 0 && s.held);
  }
  // Entering: both runs. Over budget with a free rate under the mark, from exactly ENTER_AFTER steps on.
  smooth_init(&s, 1, 1, 1.0);
  smooth_hold(&s, 1);
  s.started = 1, s.over_run = SMOOTH_LOCK_AFTER, s.draw_cost = 2.0, s.step_cost = 0.9, s.hold_want_run = SMOOTH_HOLD_ENTER_AFTER - 2;
  s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.9, 0.9);  // free 0.5 / step = 0.5: under 38
  CHECK(!s.held && s.hold_want_run == SMOOTH_HOLD_ENTER_AFTER - 1);
  s.last_skipped = 1;
  smooth_step(&s, 1.8, 1.8);
  CHECK(s.held && s.holds == 1 && s.hold_want_run == SMOOTH_HOLD_ENTER_AFTER && s.hold_leave_run == 0);
  // The want run alone is not enough (over_run under LOCK_AFTER), nor the over run alone.
  smooth_init(&s, 1, 1, 1.0);
  smooth_hold(&s, 1);
  s.started = 1, s.over_run = SMOOTH_LOCK_AFTER - 2, s.draw_cost = 2.0, s.step_cost = 0.9, s.hold_want_run = 1000;
  s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.9, 0.9);
  CHECK(!s.held);
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  s.started = 1, s.over_run = 1000, s.draw_cost = 0.0190, s.step_cost = 0.0106, s.hold_want_run = 1000;
  s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 0.0106, 0.0106);  // free ~43: the want run ends
  CHECK(!s.held && s.hold_want_run == 0);
  // The same scene without the word: never held (mode 1 as before).
  smooth_init(&s, 1, 1, 1.0);
  s.started = 1, s.over_run = 1000, s.draw_cost = 2.0, s.step_cost = 0.9, s.hold_want_run = 1000, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, 2, 2);
  CHECK(!s.held && s.holds == 0 && s.hold_want_run == 1000);
  // While held: never two drawn in a row whatever the debt; with max_skip 2 the debt may still add a second skip.
  smooth_init(&s, 1, 2, 1.0);
  smooth_hold(&s, 1);
  s.started = 1, s.held = 1, s.draw_cost = 2.0, s.step_cost = 2.0, s.last_work = 0, s.last_wall = 0, s.last_skipped = 0;
  CHECK(smooth_step(&s, 0.1, 0.1));             // after a draw: left out (no debt at all)
  CHECK(!smooth_step(&s, 0.2, 0.2));            // no debt: drawn
  CHECK(smooth_step(&s, 3.2, 3.2));             // debt 2: left out
  CHECK(smooth_step(&s, 3.3, 3.3) && s.skips_in_row == 2);  // still late, max_skip 2: a second one
  CHECK(!smooth_step(&s, 6.3, 6.3));            // max_skip reached: drawn
  CHECK(s.held);
  // The late mark while held (max_skip 2): exactly at it is late, a little under it is not.
  smooth_init(&s, 1, 2, 1.0);
  smooth_hold(&s, 1);
  s.started = 1, s.held = 1, s.draw_cost = 2.0, s.step_cost = 2.0, s.last_wall = 0, s.last_work = 0;
  s.last_skipped = 1, s.skips_in_row = 1, s.debt = SMOOTH_LATE;
  CHECK(smooth_step(&s, 1.0, 1.0) && s.debt == SMOOTH_LATE);
  smooth_init(&s, 1, 2, 1.0);
  smooth_hold(&s, 1);
  s.started = 1, s.held = 1, s.draw_cost = 2.0, s.step_cost = 2.0, s.last_wall = 0, s.last_work = 0;
  s.last_skipped = 1, s.skips_in_row = 1, s.debt = 0.9;
  CHECK(smooth_step(&s, 1.0, 1.0));  // 0.9 of a step behind: late (the mark is 0.75, not a whole step)
  s.last_skipped = 1, s.skips_in_row = 1, s.debt = SMOOTH_LATE - 0.01, s.last_wall = 0, s.last_work = 0;
  CHECK(!smooth_step(&s, 1.0, 1.0));
  // A drawn cost of 0 is no sample, like a left-out one of 0.
  smooth_init(&s, 1, 1, 1.0);
  s.draw_cost = 0, s.step_cost = 0.5;
  CHECK(smooth_free_rate(&s) == -1);
  // The rate marks exactly: with left-out steps over budget the free rate is the floor, 0.5 / step.
  smooth_init(&s, 1, 1, 0.5 / SMOOTH_HOLD_RATE);
  smooth_hold(&s, 1);
  s.draw_cost = 4 * s.cfg.step, s.step_cost = 2 * s.cfg.step;
  CHECK(smooth_free_rate(&s) == SMOOTH_HOLD_RATE);
  s.started = 1, s.over_run = 0, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, s.step_cost, s.step_cost);
  CHECK(s.hold_want_run == 0);  // exactly at the mark is not under it
  smooth_init(&s, 1, 1, 0.5 / SMOOTH_HOLD_LEAVE_RATE);
  smooth_hold(&s, 1);
  s.draw_cost = 4 * s.cfg.step, s.step_cost = 2 * s.cfg.step;
  CHECK(smooth_free_rate(&s) == SMOOTH_HOLD_LEAVE_RATE);
  s.started = 1, s.held = 1, s.last_skipped = 1, s.last_wall = 0, s.last_work = 0;
  smooth_step(&s, s.step_cost, s.step_cost);
  CHECK(s.hold_leave_run == 1);  // exactly at the leave mark counts
  // (review) Heavy, held, then a 19 ms scene (free rate ~43) with the +-35 % spread: the hold lets go within 10 s
  // and doesn't come back (cost noise must not keep resetting the leave count).
  jitter = 0.35, jitter_seed = 4242;
  smooth_init(&s, 1, 1, P);
  smooth_hold(&s, 1);
  l = fresh();
  run(&l, &s, 0.0104, 0.0136, 600, 1);
  CHECK(s.held && s.holds == 1);
  Loop lv = after(&l);
  int let_go = 0;
  for (i = 0; i < 600 && s.held; i++) run(&lv, &s, 0.0106, 0.0084, 1, 1);
  let_go = !s.held;
  CHECK(let_go);
  Loop rest = after(&lv);
  run(&rest, &s, 0.0106, 0.0084, 3600, 1);
  CHECK(s.holds == 1 && !s.held && (rest.steps - 1) * P / (rest.t - lv.t) > 0.98 && rest.draws > 2400);
  jitter = 0;
  return 0;
}

int main(void) {
  if (test_init() || test_under_budget_never_skips() || test_mode0_only_measures() || test_catch_up_a_little_over() ||
      test_catch_up_far_over() || test_late_mark() || test_costs() || test_lock() || test_profile() || test_boost() || test_hold())
    return 1;
  puts("smooth logic ok");
  return 0;
}
