// SPDX-License-Identifier: MPL-2.0
// nxmeter.h (boomblox-nxmeter-1231): the Switch's throw meter per player, against made-up polls. Built with
// recomp/runtime/swing.c (the meter, the swing, the view) and pad_map.c (the buttons); input_swing / input_swinging are
// recorded here, so the swing a let-go sends can be read back.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../platform/switch/src/nxmeter.h"

static int failed, passed;
#define CHECK(cond)                                                       \
  do {                                                                    \
    if (cond) passed++;                                                   \
    else failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
  } while (0)

static int swings, swing_player = -1, swing_count, swing_release, swinging[PLAYERS];
static uint32_t swing_hold;
static float swing_peak;
void input_swing(int player, const float samples[][3], int count, int release, uint32_t hold) {
  swings++, swing_player = player, swing_count = count, swing_release = release, swing_hold = hold;
  swing_peak = 0;
  for (int i = 0; i < count; i++) {
    float size = sqrtf(samples[i][0] * samples[i][0] + samples[i][1] * samples[i][1] + samples[i][2] * samples[i][2]);
    if (size > swing_peak) swing_peak = size;
  }
}
int input_swinging(int player) { return swinging[player]; }

static const float DT = 1.0f / 60;

// n polls with these controller buttons; returns the last poll's Wii buttons.
static uint32_t polls(NxMeter *m, int player, const MotionSettings *s, uint32_t buttons, PadLayout layout, int n,
                      uint32_t *throw_button) {
  PadInput in = {0};
  in.buttons = buttons;
  if (buttons & PAD_ZL) in.triggers[0] = 1;
  if (buttons & PAD_ZR) in.triggers[1] = 1;
  uint32_t wii = 0;
  for (int i = 0; i < n; i++) {
    wii = nxmeter_poll(m, player, s, &in, layout, 0, DT, throw_button);
    throw_meter_hint_tick(DT);
  }
  return wii;
}

static MotionSettings meter_settings(void) {
  MotionSettings s;
  motion_defaults(&s);
  s.throw_mode = THROW_METER;
  return s;
}

static void test_throw_button(void) {
  MotionSettings s = meter_settings();
  CHECK(nxmeter_throw_button(&s, PAD_AS_REMOTE) == PAD_R);
  CHECK(nxmeter_throw_button(&s, PAD_AS_SIDEWAYS) == PAD_R);
  CHECK(nxmeter_throw_button(&s, PAD_AS_CLASSIC) == 0);
  CHECK(nxmeter_throw_button(0, PAD_AS_REMOTE) == 0);
  snprintf(s.throw_button, sizeof s.throw_button, "zr");
  CHECK(nxmeter_throw_button(&s, PAD_AS_REMOTE) == PAD_ZR);
  snprintf(s.throw_button, sizeof s.throw_button, "nothing");
  CHECK(nxmeter_throw_button(&s, PAD_AS_REMOTE) == 0);
  MotionSettings off;
  motion_defaults(&off);
  CHECK(nxmeter_throw_button(&off, PAD_AS_REMOTE) == 0);
}

// Hold R: A is held and the bar is up; let go: one swing for that player, holding A, with a peak in the light..strong
// range; the bar lingers then goes.
static void test_hold_and_throw(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  uint32_t tb = 0;
  int before = swings;
  uint32_t wii = polls(&m, 1, &s, PAD_R, PAD_AS_REMOTE, 20, &tb);
  CHECK(tb == PAD_R);
  CHECK(wii == BUTTON_A);  // R is not a remote button any more; A is held by the meter
  ThrowMeterView v = throw_meter_view();
  CHECK(v.visible && v.held && v.player == 1);
  CHECK(swings == before);
  wii = polls(&m, 1, &s, 0, PAD_AS_REMOTE, 1, &tb);
  CHECK(swings == before + 1 && swing_player == 1 && swing_hold == BUTTON_A);
  CHECK(swing_count > 0 && swing_release > 0 && swing_release <= swing_count);
  CHECK(swing_peak >= s.light_g - 0.01f && swing_peak <= s.strong_g + 0.01f);
  CHECK(!(wii & BUTTON_A));  // the pad lets go; input.c holds A through the swing
  v = throw_meter_view();
  CHECK(v.visible && !v.held);
  polls(&m, 1, &s, 0, PAD_AS_REMOTE, 60, &tb);
  CHECK(!throw_meter_view().visible);
}

// The marker in the middle (half a sweep: meter_seconds / 2) throws strong; at an end, light.
static void test_strength_by_time(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  int n_middle = (int)lroundf(s.meter_seconds / 2 / DT);
  polls(&m, 0, &s, PAD_R, PAD_AS_REMOTE, n_middle, 0);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 1, 0);
  float strong = swing_peak;
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 60, 0);
  polls(&m, 0, &s, PAD_R, PAD_AS_REMOTE, 1, 0);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 1, 0);
  float light = swing_peak;
  CHECK(strong > s.medium_g && light < s.medium_g && strong > light);
}

// Masking: the throw button's own Wii button is gone (R upright gives none; ZR as the throw button drops B), other
// buttons go through, the trigger's analog value is cleared with it.
static void test_masking(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  PadInput plain = {0};
  plain.buttons = PAD_A;
  uint32_t a_alone = pad_wii_buttons(&plain, PAD_AS_REMOTE);
  uint32_t wii = polls(&m, 0, &s, PAD_R | PAD_A, PAD_AS_REMOTE, 3, 0);
  CHECK((wii & a_alone) == a_alone);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 80, 0);
  snprintf(s.throw_button, sizeof s.throw_button, "zr");
  PadInput zr = {0};
  zr.buttons = PAD_ZR, zr.triggers[1] = 1;
  uint32_t zr_wii = pad_wii_buttons(&zr, PAD_AS_REMOTE);
  CHECK(zr_wii != 0);  // ZR is B on its own
  NxMeter m2 = {0};
  wii = polls(&m2, 0, &s, PAD_ZR, PAD_AS_REMOTE, 3, 0);
  CHECK(!(wii & zr_wii & ~(uint32_t)BUTTON_A) && (wii & BUTTON_A));
  polls(&m2, 0, &s, 0, PAD_AS_REMOTE, 80, 0);
  snprintf(s.throw_button, sizeof s.throw_button, "zl");
  PadInput zl = {0};
  zl.buttons = PAD_ZL, zl.triggers[0] = 1;
  uint32_t zl_wii = pad_wii_buttons(&zl, PAD_AS_REMOTE);
  NxMeter m3 = {0};
  wii = polls(&m3, 0, &s, PAD_ZL, PAD_AS_REMOTE, 3, 0);
  CHECK(zl_wii != 0 && !(wii & zl_wii & ~(uint32_t)BUTTON_A));
  polls(&m3, 0, &s, 0, PAD_AS_REMOTE, 80, 0);
  // throw_hold is the settings', not always A
  snprintf(s.throw_button, sizeof s.throw_button, "r");
  s.throw_hold = BUTTON_B;
  NxMeter m4 = {0};
  wii = polls(&m4, 0, &s, PAD_R, PAD_AS_REMOTE, 3, 0);
  CHECK(wii == BUTTON_B);
  polls(&m4, 0, &s, 0, PAD_AS_REMOTE, 1, 0);
  CHECK(swing_hold == BUTTON_B);
  polls(&m4, 0, &s, 0, PAD_AS_REMOTE, 80, 0);
}

// A player's own map still applies to the other buttons.
static void test_map(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  PadButtonMap map = {0};
  char why[64];
  CHECK(pad_button_map_parse("y:two", &map, why, sizeof why));
  PadInput in = {0};
  in.buttons = PAD_Y | PAD_R;
  uint32_t wii = nxmeter_poll(&m, 0, &s, &in, PAD_AS_REMOTE, &map, DT, 0);
  CHECK((wii & BUTTON_TWO) && (wii & BUTTON_A));
  in.buttons = 0;
  nxmeter_poll(&m, 0, &s, &in, PAD_AS_REMOTE, &map, DT, 0);
  for (int i = 0; i < 80; i++) nxmeter_poll(&m, 0, &s, &in, PAD_AS_REMOTE, &map, DT, 0);
}

// No meter: Classic layout, or throw = motion: R goes to the remote as the layout has it, nothing shows, no swing.
static void test_no_meter(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  uint32_t tb = 123;
  int before = swings;
  PadInput r = {0};
  r.buttons = PAD_R;
  uint32_t wii = polls(&m, 0, &s, PAD_R, PAD_AS_CLASSIC, 5, &tb);
  CHECK(tb == 0 && wii == pad_wii_buttons(&r, PAD_AS_CLASSIC));
  polls(&m, 0, &s, 0, PAD_AS_CLASSIC, 2, &tb);
  CHECK(swings == before && !throw_meter_view().visible);
  MotionSettings off;
  motion_defaults(&off);
  tb = 123;
  wii = polls(&m, 0, &off, PAD_R, PAD_AS_REMOTE, 5, &tb);
  CHECK(tb == 0 && wii == pad_wii_buttons(&r, PAD_AS_REMOTE));
  polls(&m, 0, &off, 0, PAD_AS_REMOTE, 2, &tb);
  CHECK(swings == before && !throw_meter_view().visible);
}

// Held, then the layout turns Classic (plugged in): the meter stops and its bar goes, no throw.
static void test_classic_mid_hold(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  int before = swings;
  polls(&m, 2, &s, PAD_R, PAD_AS_REMOTE, 10, 0);
  CHECK(throw_meter_view().visible && throw_meter_view().player == 2);
  polls(&m, 2, &s, PAD_R, PAD_AS_CLASSIC, 1, 0);
  CHECK(!m.meter.held && !(throw_meter_view().visible && throw_meter_view().player == 2));
  polls(&m, 2, &s, 0, PAD_AS_REMOTE, 2, 0);
  CHECK(swings == before);
}

// A swing still running: holding R doesn't start the meter until it's over; then it does.
static void test_waits_for_swing(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  swinging[3] = 1;
  uint32_t wii = polls(&m, 3, &s, PAD_R, PAD_AS_REMOTE, 5, 0);
  CHECK(!m.meter.held && wii == 0);
  swinging[3] = 0;
  wii = polls(&m, 3, &s, PAD_R, PAD_AS_REMOTE, 2, 0);
  CHECK(m.meter.held && wii == BUTTON_A);
  swinging[3] = 1;  // already held: a swing elsewhere doesn't stop it
  wii = polls(&m, 3, &s, PAD_R, PAD_AS_REMOTE, 2, 0);
  CHECK(m.meter.held);
  swinging[3] = 0;
  polls(&m, 3, &s, 0, PAD_AS_REMOTE, 80, 0);
}

// Leaving mid-hold: no throw, and that player's bar goes.
static void test_leave(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  int before = swings;
  polls(&m, 1, &s, PAD_R, PAD_AS_REMOTE, 10, 0);
  CHECK(throw_meter_view().visible);
  nxmeter_leave(&m, 1);
  CHECK(!throw_meter_view().visible && !m.meter.held && m.last_wii == 0);
  polls(&m, 1, &s, 0, PAD_AS_REMOTE, 3, 0);
  CHECK(swings == before);
}

// The hint, before the meter is ever held: 10 s from the first offer, 6 s again after a fresh press of A (not while A
// stays down), named by the throw button; it ends at once with no controller offering it.
static void test_hint(void) {
  MotionSettings s = meter_settings();
  NxMeter m = {0};
  CHECK(!throw_meter_view().hint);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 1, 0);
  ThrowMeterView v = throw_meter_view();
  CHECK(v.hint && !strcmp(v.button, "r"));
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 9 * 60, 0);
  CHECK(throw_meter_view().hint);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 70, 0);
  CHECK(!throw_meter_view().hint);
  polls(&m, 0, &s, PAD_A, PAD_AS_REMOTE, 1, 0);
  CHECK(throw_meter_view().hint);
  polls(&m, 0, &s, PAD_A, PAD_AS_REMOTE, 7 * 60, 0);  // A kept down: no fresh press, it runs out
  CHECK(!throw_meter_view().hint);
  polls(&m, 0, &s, 0, PAD_AS_REMOTE, 1, 0);
  polls(&m, 0, &s, PAD_A, PAD_AS_REMOTE, 1, 0);
  CHECK(throw_meter_view().hint);
  throw_meter_hint_tick(DT);  // a poll with no controller offering it
  CHECK(!throw_meter_view().hint);
  // Gone holding A and back holding it: a fresh press (its last buttons forgotten on leaving), so the hint again.
  nxmeter_leave(&m, 0);
  polls(&m, 0, &s, PAD_A, PAD_AS_REMOTE, 1, 0);
  CHECK(throw_meter_view().hint);
}

int main(void) {
  test_hint();
  test_throw_button();
  test_hold_and_throw();
  test_strength_by_time();
  test_masking();
  test_map();
  test_no_meter();
  test_classic_mid_hold();
  test_waits_for_swing();
  test_leave();
  printf("%d passed, %d failed\n", passed, failed);
  if (failed) return 1;
  printf("ok\n");
  return 0;
}
