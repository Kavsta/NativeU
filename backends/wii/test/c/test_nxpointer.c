// SPDX-License-Identifier: MPL-2.0
// nxpointer.h (boomblox-switch-1231): the Switch's pointer per player, against made-up six-axis samples.
// Built with recomp/runtime/pad_map.c (the turn -> pointer maths it shares with the Mac).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../platform/switch/src/nxpointer.h"

static int failed, passed;
#define CHECK(cond)                                                       \
  do {                                                                    \
    if (cond) passed++;                                                   \
    else failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
  } while (0)
static int near(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static const float FLAT[3] = {0, 1, 0};  // SDL axes: gravity up the y axis, held still and flat
static const float CENTRE[2] = {0, 0};
static const float DT = 1.0f / 60;

static void config(NxPointerConfig *c, const char *mode, const char *speed, const char *dead, const char *smooth,
                   const char *recentre) {
  nxpointer_config(c, 2 /* gyro */, 1.0f, pad_button_named("right_stick"), mode ? mode : "on", speed, dead, smooth, recentre);
}

// n polls of a steady turn (degrees a second about SDL's axes) at DT; returns the last place.
static void turn(NxPointer *p, const NxPointerConfig *c, const float gyro[3], int n, float out[2]) {
  for (int i = 0; i < n; i++) nxpointer_step(p, c, FLAT, gyro, CENTRE, 0, DT, 0, out);
}

static void test_config(void) {
  NxPointerConfig c;
  config(&c, 0, 0, 0, 0, 0);
  CHECK(c.mode == NXPTR_GYRO);
  CHECK(near(c.speed, 1.0f, 1e-6f) && near(c.deadzone, NXPTR_DEFAULT_DEADZONE, 1e-6f) && near(c.smooth, NXPTR_DEFAULT_SMOOTH, 1e-6f));
  CHECK(c.recentre == pad_button_named("right_stick") && c.recentre);
  config(&c, "stick", "2.5", "4", "0", "a");
  CHECK(c.mode == NXPTR_STICK && near(c.speed, 2.5f, 1e-6f) && near(c.deadzone, 4, 1e-6f) && c.smooth == 0);
  CHECK(c.recentre == pad_button_named("a"));
  config(&c, "both", 0, 0, 0, "none");
  CHECK(c.mode == (NXPTR_GYRO | NXPTR_STICK) && c.recentre == 0);
  config(&c, "off", 0, 0, 0, 0);
  CHECK(c.mode == 0);
  config(&c, "none", 0, 0, 0, 0);
  CHECK(c.mode == 0);
  // junk / out of range words keep the default
  config(&c, "sideways", "fast", "-1", "0.99", 0);  // an unknown mode word is off
  CHECK(c.mode == 0 && near(c.speed, 1.0f, 1e-6f) && near(c.deadzone, NXPTR_DEFAULT_DEADZONE, 1e-6f) &&
        near(c.smooth, NXPTR_DEFAULT_SMOOTH, 1e-6f));
  config(&c, 0, "21", "31", "1x", 0);
  CHECK(near(c.speed, 1.0f, 1e-6f) && near(c.deadzone, NXPTR_DEFAULT_DEADZONE, 1e-6f) && near(c.smooth, NXPTR_DEFAULT_SMOOTH, 1e-6f));
  config(&c, 0, "2x", "3 ", "0.5y", 0);  // a number with junk after it is junk
  CHECK(near(c.speed, 1.0f, 1e-6f) && near(c.deadzone, NXPTR_DEFAULT_DEADZONE, 1e-6f) && near(c.smooth, NXPTR_DEFAULT_SMOOTH, 1e-6f));
  config(&c, 0, "0.05", "0", "0.95", 0);  // the edges are allowed
  CHECK(near(c.speed, 0.05f, 1e-6f) && c.deadzone == 0 && near(c.smooth, 0.95f, 1e-6f));
  // controllers.ini: pointer bits and gyro_speed
  nxpointer_config(&c, 4 /* stick */, 3.0f, 0, "on", 0, 0, 0, 0);
  CHECK(c.mode == NXPTR_STICK && near(c.speed, 3.0f, 1e-6f) && c.recentre == 0);
  nxpointer_config(&c, 1 /* mouse only */, 0, 0, "on", 0, 0, 0, 0);
  CHECK(c.mode == NXPTR_GYRO && near(c.speed, 1.0f, 1e-6f));
  nxpointer_config(&c, 0 /* none */, 1, 0, "on", 0, 0, 0, 0);
  CHECK(c.mode == 0);
  nxpointer_config(&c, 6, 1, 0, "on", 0, 0, 0, 0);
  CHECK(c.mode == (NXPTR_GYRO | NXPTR_STICK));
  // the word unset or empty: off whatever the settings say (titles that never asked; review 12-31)
  nxpointer_config(&c, 6, 1, 0, 0, 0, 0, 0, 0);
  CHECK(c.mode == 0);
  nxpointer_config(&c, 2, 1, 0, "", 0, 0, 0, 0);
  CHECK(c.mode == 0);
  // a misspelt recentre button keeps the setting's; none clears it
  nxpointer_config(&c, 2, 1, pad_button_named("right_stick"), "on", 0, 0, 0, "rihgt_stick");
  CHECK(c.recentre == pad_button_named("right_stick"));
  nxpointer_config(&c, 2, 1, pad_button_named("right_stick"), "on", 0, 0, 0, "x");
  CHECK(c.recentre == pad_button_named("x"));
}

static void test_gyro_moves(void) {
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2] = {9, 9};
  // A turn to the left about the way up (SDL +y = up, positive = anticlockwise seen from above) moves it left.
  const float left[3] = {0, 20, 0};
  turn(&p, &c, left, 30, out);  // 20 deg/s for 0.5 s = 10 degrees = half way to the side
  CHECK(near(out[0], -0.5f, 0.02f) && near(out[1], 0, 1e-4f));
  // Tipping the front up (about SDL's x) moves it up (y grows down): 7.5 degrees = 0.5 of the 4:3 height
  nxpointer_reset(&p);
  const float up[3] = {15, 0, 0};
  turn(&p, &c, up, 30, out);
  CHECK(near(out[1], -0.5f, 0.02f) && near(out[0], 0, 1e-4f));
  // speed doubles the distance
  config(&c, 0, "2", "0", "0", 0);
  nxpointer_reset(&p);
  turn(&p, &c, left, 30, out);
  CHECK(near(out[0], -1.0f, 0.03f));
  // a step with mode off sends nothing and leaves out alone
  config(&c, "off", 0, 0, 0, 0);
  out[0] = out[1] = 7;
  CHECK(nxpointer_step(&p, &c, FLAT, left, CENTRE, 0, DT, 0, out) == 0 && out[0] == 7 && out[1] == 7);
}

static void test_sideways(void) {
  // Held sideways the pitch axis is SDL's z: the same tip moves it up.
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  const float tip[3] = {0, 0, 15};
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, FLAT, tip, CENTRE, 0, DT, 1, out);
  CHECK(near(out[1], -0.5f, 0.02f));
  nxpointer_reset(&p);
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, FLAT, tip, CENTRE, 0, DT, 0, out);
  CHECK(near(out[1], 0, 1e-4f));  // upright, z is a roll: no move
}

static void test_deadzone(void) {
  NxPointerConfig c;
  config(&c, 0, 0, "2", "0", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  const float slow[3] = {0, 1.9f, 0};  // under the dead zone: never moves
  turn(&p, &c, slow, 120, out);
  CHECK(out[0] == 0 && out[1] == 0);
  // above it, it moves by (turn - dead zone): 22 - 2 = 20 deg/s for 0.5 s = -0.5
  nxpointer_reset(&p);
  const float fast[3] = {0, 22, 0};
  turn(&p, &c, fast, 30, out);
  CHECK(near(out[0], -0.5f, 0.02f));
  // soft edge: just over the dead zone moves only a little (no jump)
  nxpointer_reset(&p);
  const float edge[3] = {0, 2.2f, 0};
  turn(&p, &c, edge, 60, out);  // 0.2 deg/s for 1 s = 0.01
  CHECK(out[0] < 0 && out[0] > -0.02f);
  // exactly at the dead zone: still
  CHECK(nxpointer_turn_speed(&c, &p.pad, (const float[3]){0, 2, 0}) == 0);
  CHECK(nxpointer_turn_speed(&c, &p.pad, (const float[3]){0, 0, 0}) == 0);
  // the gyro's zero (bias) is taken off before the dead zone
  p.pad.bias[1] = 5;
  CHECK(nxpointer_turn_speed(&c, &p.pad, (const float[3]){0, 6.9f, 0}) == 0);
  CHECK(nxpointer_turn_speed(&c, &p.pad, (const float[3]){0, 9, 0}) > 0);
}

static void test_smoothing(void) {
  NxPointerConfig raw, smooth;
  config(&raw, 0, 0, "0", "0", 0);
  config(&smooth, 0, 0, "0", "0.5", 0);
  NxPointer a, b;
  nxpointer_reset(&a), nxpointer_reset(&b);
  float oa[2], ob[2];
  const float left[3] = {0, 60, 0};
  nxpointer_step(&a, &raw, FLAT, left, CENTRE, 0, DT, 0, oa);
  nxpointer_step(&b, &smooth, FLAT, left, CENTRE, 0, DT, 0, ob);
  CHECK(oa[0] < 0 && near(ob[0], oa[0], 1e-6f));  // the first step follows (nothing to smooth from)
  nxpointer_step(&a, &raw, FLAT, left, CENTRE, 0, DT, 0, oa);
  nxpointer_step(&b, &smooth, FLAT, left, CENTRE, 0, DT, 0, ob);
  CHECK(ob[0] > oa[0] && ob[0] < oa[0] / 2 + 1e-3f);  // behind: half of the new move kept back per 1/60 s
  // still now: the smoothed place catches up
  const float still[3] = {0, 0, 0};
  for (int i = 0; i < 60; i++) nxpointer_step(&b, &smooth, FLAT, still, CENTRE, 0, DT, 0, ob), nxpointer_step(&a, &raw, FLAT, still, CENTRE, 0, DT, 0, oa);
  CHECK(near(ob[0], oa[0], 1e-4f));
  // frame-rate free: four 1/240 s steps keep back what one 1/60 s step does
  NxPointer c1, c4;
  nxpointer_reset(&c1), nxpointer_reset(&c4);
  c1.started = c4.started = 1;
  c1.pad.x = c4.pad.x = 1;  // a jump of the raw place with the smoothed one at 0
  float o1[2], o4[2];
  NxPointerConfig still_cfg = smooth;
  still_cfg.mode = NXPTR_STICK;  // no gyro move, the stick centred: only the smoothing acts
  nxpointer_step(&c1, &still_cfg, 0, 0, CENTRE, 0, 1.0f / 60, 0, o1);
  for (int i = 0; i < 4; i++) nxpointer_step(&c4, &still_cfg, 0, 0, CENTRE, 0, 1.0f / 240, 0, o4);
  CHECK(near(o1[0], 0.5f, 1e-4f) && near(o4[0], o1[0], 1e-3f));
}

static void test_recentre(void) {
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0.5", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  const float left[3] = {0, 30, 0};
  turn(&p, &c, left, 30, out);
  CHECK(out[0] < -0.3f);
  uint32_t rs = pad_button_named("right_stick");
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 0, 0}, CENTRE, rs, DT, 0, out);
  CHECK(out[0] == 0 && out[1] == 0 && p.pad.x == 0 && p.pad.y == 0);  // at once, smoothing or not
  // another button does nothing; no recentre button configured does nothing
  turn(&p, &c, left, 30, out);
  float before = out[0];
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 0, 0}, CENTRE, pad_button_named("a"), DT, 0, out);
  CHECK(out[0] < 0 && near(out[0], before, 0.05f));
  config(&c, 0, 0, "0", "0", "none");
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 0, 0}, CENTRE, rs, DT, 0, out);
  CHECK(out[0] < -0.3f);
}

static void test_stick(void) {
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0", 0);  // gyro mode
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  const float right[2] = {1, 0}, up[2] = {0, 1}, drift[2] = {0.1f, -0.1f};
  // no six-axis sample: the stick moves it (fallback), full tilt 1.5 screens a second
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, 0, 0, right, 0, DT, 0, out);
  CHECK(near(out[0], 0.75f, 0.02f) && near(out[1], 0, 1e-5f));
  // stick up moves it up (y down)
  nxpointer_reset(&p);
  for (int i = 0; i < 20; i++) nxpointer_step(&p, &c, 0, 0, up, 0, DT, 0, out);
  CHECK(out[1] < -0.4f);
  // a sample this poll and gyro mode: the stick is the game's, not the pointer's
  nxpointer_reset(&p);
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, FLAT, (const float[3]){0, 0, 0}, right, 0, DT, 0, out);
  CHECK(out[0] == 0);
  // stick mode: it moves even with a sample, and the gyro does not
  config(&c, "stick", 0, "0", "0", 0);
  nxpointer_reset(&p);
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, FLAT, (const float[3]){0, 40, 0}, right, 0, DT, 0, out);
  CHECK(near(out[0], 0.75f, 0.02f));
  // both: the two add
  config(&c, "both", 0, "0", "0", 0);
  nxpointer_reset(&p);
  for (int i = 0; i < 30; i++) nxpointer_step(&p, &c, FLAT, (const float[3]){0, 20, 0}, right, 0, DT, 0, out);
  CHECK(near(out[0], 0.25f, 0.03f));  // +0.75 stick, -0.5 gyro
  // a resting stick's drift inside the stick dead zone does nothing
  config(&c, "stick", 0, "0", "0", 0);
  nxpointer_reset(&p);
  for (int i = 0; i < 120; i++) nxpointer_step(&p, &c, 0, 0, drift, 0, DT, 0, out);
  CHECK(out[0] == 0 && out[1] == 0);
  // soft stick edge: just over it moves a little
  nxpointer_reset(&p);
  for (int i = 0; i < 60; i++) nxpointer_step(&p, &c, 0, 0, (const float[2]){0.2f, 0}, 0, DT, 0, out);
  CHECK(out[0] > 0 && out[0] < 0.1f);
}

static void test_time(void) {
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  // a long gap is not a long turn; a zero / negative / NaN gap moves nothing
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 20, 0}, CENTRE, 0, 5.0f, 0, out);
  CHECK(near(out[0], -0.1f, 0.01f));
  nxpointer_reset(&p);
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 20, 0}, CENTRE, 0, 0, 0, out);
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 20, 0}, CENTRE, 0, -1, 0, out);
  nxpointer_step(&p, &c, FLAT, (const float[3]){0, 20, 0}, CENTRE, 0, NAN, 0, out);
  CHECK(out[0] == 0 && out[1] == 0);
  // the same for the stick: a 5 s gap moves it 0.1 s worth; a negative or NaN gap not at all (nor backwards)
  const float full[2] = {1, 0};
  nxpointer_reset(&p);
  nxpointer_step(&p, &c, 0, 0, full, 0, 5.0f, 0, out);
  CHECK(near(out[0], 0.15f, 0.01f));
  nxpointer_reset(&p);
  nxpointer_step(&p, &c, 0, 0, full, 0, -1.0f, 0, out);
  nxpointer_step(&p, &c, 0, 0, full, 0, NAN, 0, out);
  CHECK(out[0] == 0 && out[1] == 0);
  // smoothing with a negative gap: never overshoots (nothing taken)
  NxPointerConfig sm;
  config(&sm, "stick", 0, "0", "0.5", 0);
  nxpointer_reset(&p);
  p.started = 1, p.pad.x = 1;
  nxpointer_step(&p, &sm, 0, 0, CENTRE, 0, -0.5f, 0, out);
  CHECK(out[0] >= 0 && out[0] <= 1);
  // it stays within the pointer's reach (pad_map.c's limit) however long it turns
  nxpointer_reset(&p);
  turn(&p, &c, (const float[3]){0, 200, 0}, 600, out);
  CHECK(out[0] >= -1.61f && out[0] <= -1.5f);
}

static void test_bias_learnt(void) {
  // A gyro that reads 2.5 deg/s while still: after pad_map.c's 1 s still, that reading is the zero and it stops drifting.
  NxPointerConfig c;
  config(&c, 0, 0, "0", "0", 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2];
  const float off[3] = {0, 2.5f, 0};
  turn(&p, &c, off, 70, out);
  float after = out[0];
  turn(&p, &c, off, 120, out);
  CHECK(near(out[0], after, 1e-4f) && near(p.pad.bias[1], 2.5f, 1e-3f));
}

// (boomblox-meterzones-0102) the settings screen's choices: speed step, inverted axes, gyro aiming off (the stick aims).
static float moved_by(const NxPointerConfig *c, const float gyro[3], int axis) {
  NxPointer p;
  nxpointer_reset(&p);
  float out[2] = {0, 0};
  turn(&p, c, gyro, 20, out);
  return out[axis];
}
static void test_prefs(void) {
  NxPointerConfig c;
  config(&c, "gyro", 0, "0", "0", 0);
  CHECK(!c.gyro_off && c.scale == 1 && !c.invert_x && !c.invert_y);  // nxpointer_config: on, factor 1
  const float yaw[3] = {0, 30, 0}, pitch[3] = {30, 0, 0};
  float x1 = moved_by(&c, yaw, 0), y1 = moved_by(&c, pitch, 1);
  CHECK(fabsf(x1) > 0.1f && fabsf(y1) > 0.1f);
  nxpointer_prefs(&c, 1, 2.0f, 0, 0);
  CHECK(near(moved_by(&c, yaw, 0), 2 * x1, 1e-3f) && near(moved_by(&c, pitch, 1), 2 * y1, 1e-3f));
  nxpointer_prefs(&c, 1, 0, 0, 0);  // a factor of 0 or less is taken as 1
  CHECK(near(moved_by(&c, yaw, 0), x1, 1e-4f));
  nxpointer_prefs(&c, 1, 1, 1, 0);
  CHECK(near(moved_by(&c, yaw, 0), -x1, 1e-4f) && near(moved_by(&c, pitch, 1), y1, 1e-4f));
  nxpointer_prefs(&c, 1, 1, 0, 1);
  CHECK(near(moved_by(&c, yaw, 0), x1, 1e-4f) && near(moved_by(&c, pitch, 1), -y1, 1e-4f));
  // Off: the gyro moves nothing (gravity and the zero still follow), the right stick aims even in gyro mode.
  nxpointer_prefs(&c, 0, 1, 0, 0);
  CHECK(moved_by(&c, yaw, 0) == 0 && moved_by(&c, pitch, 1) == 0);
  NxPointer p;
  nxpointer_reset(&p);
  float out[2] = {0, 0};
  const float right[2] = {1, 0};
  for (int i = 0; i < 20; i++) nxpointer_step(&p, &c, FLAT, yaw, right, 0, DT, 0, out);
  CHECK(out[0] > 0.1f);
  nxpointer_prefs(&c, 1, 1, 0, 0);  // on again, gyro mode only: the stick does nothing while there is a sample
  nxpointer_reset(&p);
  out[0] = out[1] = 0;
  const float still[3] = {0, 0, 0};
  for (int i = 0; i < 20; i++) nxpointer_step(&p, &c, FLAT, still, right, 0, DT, 0, out);
  CHECK(near(out[0], 0, 1e-6f));
}

int main(void) {
  test_config();
  test_prefs();
  test_gyro_moves();
  test_sideways();
  test_deadzone();
  test_smoothing();
  test_recentre();
  test_stick();
  test_time();
  test_bias_learnt();
  printf("nxpointer: %d passed, %d failed\n", passed, failed);
  if (!failed) printf("ok\n");
  return failed != 0;
}
