// Swings for controllers that can't swing like a Wii Remote (swing.c, input.c, pad_map.c):
// the meter's sweep and strength, the shape of a made-up swing, the remote carrying it in
// the console's time with its buttons let go at the throw, peak_hold keeping a short flick
// and swing_gain around gravity. The bar drawn on the picture is test_hud.c's.
// Compiled with swing.c, input.c and pad_map.c.
#include <math.h>
#include <string.h>
#include "harness.h"
#include "input.h"
#include "pad_map.h"
#include "swing.h"

static uint64_t now;
uint64_t time_base(void) { return now; }
enum { TICKS_PER_MS = 60750 };

static int near(float got, float want, float within) { return fabsf(got - want) <= within; }

// (boomblox-meterzones-0102) the drawn marker follows the wall clock, not the polls: a fake clock.
static double fake_seconds;
static double fake_clock(void) { return fake_seconds; }

// One hold of the meter, polled every 4 ms except for stalls of `stall_ms` every 50 ms (the Switch's busy
// cores), drawn at the times in `draws` (seconds from the press). Returns the largest gap between the drawn
// marker and where the meter truly is at that time, and fills drawn[] with the drawn places.
static float smooth_run(const double *draws, int draw_count, int stall_ms, float *drawn, int smooth) {
  MotionSettings m;
  motion_defaults(&m);
  ThrowMeter meter = {0};
  float peak, worst = 0;
  double poll = 0, last_poll = 0;
  int d = 0, first = 1;
  while (d < draw_count) {
    // Polls up to the next draw.
    while (poll <= draws[d]) {
      fake_seconds = poll;
      throw_meter_step(&meter, &m, 1, first ? 0 : (float)(poll - last_poll), &peak);
      throw_meter_publish(0, &meter, &m);
      first = 0;
      last_poll = poll;
      int in_stall = stall_ms && ((int)(poll * 1000) % 50) >= 50 - 4;
      poll += in_stall ? stall_ms / 1000.0 : 0.004;
    }
    fake_seconds = draws[d];
    ThrowMeterView v = smooth ? throw_meter_view_at(draws[d]) : throw_meter_view_at(-1);  // -1: as drawn before (no moving on)
    float truth = throw_meter_position((float)draws[d], m.meter_seconds);
    drawn[d] = v.position;
    if (fabsf(v.position - truth) > worst) worst = fabsf(v.position - truth);
    d++;
  }
  meter.held = 0;
  throw_meter_step(&meter, &m, 0, 0.004f, &peak);
  throw_meter_publish(0, &meter, &m);
  meter.shown_for = 0;
  throw_meter_publish(0, &meter, &m);
  return worst;
}

static float accel_now(int axis) {
  PlayerState state;
  input_report_snapshot(0, &state);
  return state.accel[axis];
}

int main(void) {
  MotionSettings motion;
  motion_defaults(&motion);
  CHECK(motion.swing_gain == 1 && !motion.peak_hold && motion.throw_mode == THROW_MOTION);
  CHECK(!strcmp(motion.throw_button, "r"));
  CHECK_EQ(motion.throw_hold, BUTTON_A);
  CHECK(motion.direction[0] == 0 && motion.direction[1] == 0 && motion.direction[2] == -1);  // A chop.
  CHECK(motion.push[0] == 0 && motion.push[1] == 1 && motion.push[2] == 0);
  CHECK(near(motion.light_g, 3.35f, 1e-6f) && near(motion.medium_g, 3.75f, 1e-6f) && near(motion.strong_g, 5.2f, 1e-6f));
  motion.light_g = 1.2f, motion.medium_g = 2, motion.strong_g = 4.5f;  // Round numbers for what follows.

  // The marker starts at the left end, reaches the middle half way, the right end after a
  // whole sweep, and comes back.
  CHECK(near(throw_meter_position(0, 1.2f), -1, 1e-6f));
  CHECK(near(throw_meter_position(0.6f, 1.2f), 0, 1e-5f));
  CHECK(near(throw_meter_position(0.3f, 1.2f), -0.5f, 1e-5f));
  CHECK(near(throw_meter_position(1.2f, 1.2f), 1, 1e-5f));
  CHECK(near(throw_meter_position(1.5f, 1.2f), 0.5f, 1e-5f));
  CHECK(near(throw_meter_position(1.8f, 1.2f), 0, 1e-5f));
  CHECK(near(throw_meter_position(2.4f, 1.2f), -1, 1e-5f));
  CHECK(near(throw_meter_position(1, 0), -1, 0));
  for (float t = 0; t < 5; t += 0.01f) {
    float position = throw_meter_position(t, 0.9f);
    CHECK(position >= -1 && position <= 1);
  }

  // Strong in the middle, medium either side, light at the ends; the curve keeps the middle strong longer.
  CHECK(near(throw_meter_strength(0, 1), 1, 0));
  CHECK(near(throw_meter_strength(0.5f, 1), 0.5f, 1e-6f));
  CHECK(near(throw_meter_strength(-0.5f, 1), 0.5f, 1e-6f));
  CHECK(near(throw_meter_strength(1, 1), 0, 0));
  CHECK(near(throw_meter_strength(-1.5f, 1), 0, 0));
  CHECK(near(throw_meter_strength(0.5f, 2), 0.75f, 1e-6f));
  CHECK(near(throw_meter_strength(0.5f, 0), 0.5f, 1e-6f));  // A curve of 0 is taken as 1.
  // The parts: by default green 56 %, yellow 30 %, red the rest (14 %).
  CHECK(near(motion.meter_zones[0], 0.56f, 1e-6f) && near(motion.meter_zones[1], 0.30f, 1e-6f));
  CHECK(near(motion.strong_from_g, 4.55f, 1e-6f));
  float medium_from, strong_from;
  throw_meter_zone_starts(motion.meter_zones, 1, &medium_from, &strong_from);
  CHECK(near(medium_from, 0.56f, 1e-5f) && near(strong_from, 0.86f, 1e-4f));
  throw_meter_zone_starts(motion.meter_zones, 2, &medium_from, &strong_from);  // by place: the curve moves the strengths
  CHECK(near(medium_from, 1 - 0.44f * 0.44f, 1e-4f) && near(strong_from, 1 - 0.14f * 0.14f, 1e-4f));
  CHECK_EQ(throw_meter_zone(0.55f, 0.56f, 0.86f), METER_LIGHT);
  CHECK_EQ(throw_meter_zone(0.56f, 0.56f, 0.86f), METER_MEDIUM);
  CHECK_EQ(throw_meter_zone(0.85f, 0.56f, 0.86f), METER_MEDIUM);
  CHECK_EQ(throw_meter_zone(0.86f, 0.56f, 0.86f), METER_STRONG);
  // Zones words: two shares, each 0.05..0.9, red at least 0.05; anything else leaves them.
  float zones[2] = {0.1f, 0.2f};
  CHECK(throw_meter_zones_parse("0.4 0.35", zones) && near(zones[0], 0.4f, 1e-6f) && near(zones[1], 0.35f, 1e-6f));
  CHECK(throw_meter_zones_parse(" 0.5\t0.45 ", zones) && near(zones[1], 0.45f, 1e-6f));
  CHECK(!throw_meter_zones_parse("0.5 0.46", zones) && near(zones[0], 0.5f, 1e-6f));  // red 0.04
  CHECK(!throw_meter_zones_parse("0.04 0.3", zones) && !throw_meter_zones_parse("0.3 0.91", zones));
  CHECK(!throw_meter_zones_parse("0.3", zones) && !throw_meter_zones_parse("0.3 0.3 x", zones) && !throw_meter_zones_parse("", zones));
  CHECK(!throw_meter_zones_parse("nan 0.3", zones) && !throw_meter_zones_parse(0, zones));
  CHECK(throw_meter_zones_valid(0.05f, 0.9f) && !throw_meter_zones_valid(0.05f, 0.91f) && throw_meter_zones_valid(0.5f, 0.45f));
  // Peaks by part, with round numbers and the old thirds: each part's peaks stay inside the part,
  // a gap of METER_ZONE_GAP_G (0.15) under the next part's start.
  motion.meter_zones[0] = motion.meter_zones[1] = 1.0f / 3;
  motion.strong_from_g = 3.5f;
  CHECK(near(throw_peak_g(&motion, 0), 1.2f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, 1.0f / 6), 1.525f, 1e-4f));
  CHECK(near(throw_peak_g(&motion, 0.3333f), 1.85f, 2e-3f));    // the light part's top: medium_g less the gap
  CHECK(near(throw_peak_g(&motion, 1.0f / 3 + 1e-4f), 2, 2e-3f)); // the medium part starts at medium_g
  CHECK(near(throw_peak_g(&motion, 0.5f), 2.675f, 1e-3f));
  CHECK(near(throw_peak_g(&motion, 0.6666f), 3.35f, 2e-3f));    // the medium part's top: strong_from_g less the gap
  CHECK(near(throw_peak_g(&motion, 2.0f / 3 + 1e-4f), 3.5f, 2e-3f));
  CHECK(near(throw_peak_g(&motion, 1), 4.5f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, 2), 4.5f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, -1), 1.2f, 1e-6f));
  // The defaults (Boom Blox's measured strengths: light 3.3-3.6, medium 3.75-4.45, strong 4.5+): every
  // strength on the bar gets a peak inside the game's band for the part the bar shows, and never between.
  {
    MotionSettings d;
    motion_defaults(&d);
    float mf, sf;
    throw_meter_zone_starts(d.meter_zones, d.meter_curve, &mf, &sf);
    float last = 0;
    for (int i = 0; i <= 1000; i++) {
      float st = i / 1000.0f, g = throw_peak_g(&d, st);
      int zone = throw_meter_zone(st, mf, sf);
      if (zone == METER_LIGHT) CHECK(g >= 3.3f && g <= 3.6f + 1e-5f);
      if (zone == METER_MEDIUM) CHECK(g >= 3.75f - 1e-5f && g <= 4.45f);
      if (zone == METER_STRONG) CHECK(g >= 4.5f && g <= 5.2f + 1e-5f);
      CHECK(g >= last - 1e-5f);  // never weaker for a stronger place
      last = g;
    }
    // Hold times for the rig route (meter_seconds 1.2, from the bottom end): 0.53 s is in red, 0.50 s and 0.36 s yellow,
    // 0.2 s green. With the 0.56 / 0.30 default a 0.30 s hold (strength 0.5) is green now (it was yellow with 0.4333).
    CHECK_EQ(throw_meter_zone(throw_meter_strength(throw_meter_position(0.53f, 1.2f), 1), mf, sf), METER_STRONG);
    CHECK_EQ(throw_meter_zone(throw_meter_strength(throw_meter_position(0.50f, 1.2f), 1), mf, sf), METER_MEDIUM);
    CHECK_EQ(throw_meter_zone(throw_meter_strength(throw_meter_position(0.20f, 1.2f), 1), mf, sf), METER_LIGHT);
    CHECK_EQ(throw_meter_zone(throw_meter_strength(throw_meter_position(0.36f, 1.2f), 1), mf, sf), METER_MEDIUM);
    CHECK_EQ(throw_meter_zone(throw_meter_strength(throw_meter_position(0.30f, 1.2f), 1), mf, sf), METER_LIGHT);
  }
  motion_defaults(&motion);
  motion.light_g = 1.2f, motion.medium_g = 2, motion.strong_g = 4.5f;

  CHECK(near(motion.swing_seconds, 0.32f, 1e-6f));
  static float swing_default[SWING_SAMPLES_MOST][3];
  int release_default;
  CHECK_EQ(throw_swing(&motion, 3, swing_default, SWING_SAMPLES_MOST, &release_default), 64);
  CHECK_EQ(release_default, 48);
  motion.swing_seconds = 0.25f;
  motion.direction[1] = 1, motion.direction[2] = 0;
  // A swing: 0.25 s is 50 samples. A small pull back first, then the push peaking at the
  // peak, towards the screen, then a stop; the buttons let go where the push ends.
  static float swing[SWING_SAMPLES_MOST][3];
  int release, count = throw_swing(&motion, 3, swing, SWING_SAMPLES_MOST, &release);
  CHECK_EQ(count, 50);
  CHECK_EQ(release, 37);  // The first sample past 0.75 of the way.
  float most = -10, least = 10;
  int most_at = -1, least_at = -1;
  for (int n = 0; n < count; n++) {
    CHECK(swing[n][0] == 0 && swing[n][2] == 0);
    if (swing[n][1] > most) most = swing[n][1], most_at = n;
    if (swing[n][1] < least) least = swing[n][1], least_at = n;
  }
  CHECK(near(most, 3, 0.05f));
  int held = 0;
  for (int n = 0; n < count; n++) held += swing[n][1] > 2.97f;
  CHECK(held >= 12 && held <= 15);  // The push holds its peak through its middle three fifths.
  CHECK(most_at > 15 && most_at < release);  // In the push.
  CHECK(near(least, -1.5f, 0.05f));            // The stop is the larger pull the other way.
  CHECK(least_at >= release);
  CHECK(swing[2][1] < 0 && swing[2][1] > -1);  // The pull back.
  CHECK(fabsf(swing[0][1]) < 0.2f && fabsf(swing[count - 1][1]) < 0.2f);  // Starts and ends gently.
  // Wherever it points, scaled to one: half of each of y and z.
  motion.direction[0] = 0, motion.direction[1] = 2, motion.direction[2] = 2;
  count = throw_swing(&motion, 2, swing, SWING_SAMPLES_MOST, &release);
  CHECK(near(swing[25][1], swing[25][2], 1e-6f));
  CHECK(near(sqrtf(swing[25][1] * swing[25][1] + swing[25][2] * swing[25][2]), 2, 0.05f));
  motion.direction[0] = 0, motion.direction[1] = 0, motion.direction[2] = 0;  // None: towards the screen.
  throw_swing(&motion, 2, swing, SWING_SAMPLES_MOST, &release);
  CHECK(near(swing[25][1], 2, 0.05f) && swing[25][2] == 0);
  motion_defaults(&motion);
  throw_swing(&motion, 2, swing, SWING_SAMPLES_MOST, &release);  // The default: a chop, out of the remote's back.
  CHECK(near(swing[25][2], -2, 0.05f) && swing[25][1] == 0 && swing[25][0] == 0);
  motion.light_g = 1.2f, motion.medium_g = 2, motion.strong_g = 4.5f;
  // Fewer samples than asked for when there's less room, and a few at least.
  CHECK_EQ(throw_swing(&motion, 2, swing, 20, &release), 20);
  motion.swing_seconds = 0.001f;
  CHECK_EQ(throw_swing(&motion, 2, swing, SWING_SAMPLES_MOST, &release), 3);
  motion.swing_seconds = 0.25f;

  // The meter: down, the marker moves; let go half way across, the strongest swing.
  ThrowMeter meter = {0};
  float peak = -1;
  CHECK(!throw_meter_step(&meter, &motion, 1, 0.004f, &peak));
  CHECK(meter.held && near(meter.position, -1, 1e-6f) && near(meter.strength, 0, 1e-6f));
  for (int i = 0; i < 60; i++) CHECK(!throw_meter_step(&meter, &motion, 1, 0.01f, &peak));
  CHECK(near(meter.position, 0, 0.01f));
  CHECK(throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  CHECK(near(peak, 4.5f, 0.05f));
  CHECK(!meter.held && meter.shown_for > 0);
  ThrowMeterView view;
  throw_meter_publish(0, &meter, 0);
  view = throw_meter_view();
  CHECK(view.visible && !view.held && view.player == 0);
  // It stays a moment where it stopped, then goes.
  for (int i = 0; i < 100; i++) CHECK(!throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  throw_meter_publish(0, &meter, 0);
  CHECK(!throw_meter_view().visible);
  // Let go a third of the way in (strength ~0.67, inside the yellow of the 0.56 / 0.30 default): medium. At the end: light.
  for (int i = 0; i < 40; i++) throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  CHECK(throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  CHECK(near(peak, throw_peak_g(&motion, 0.6667f), 0.1f));
  CHECK(throw_meter_zone(0.6667f, 0.56f, 0.86f) == METER_MEDIUM);
  throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  CHECK(throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  CHECK(near(peak, throw_peak_g(&motion, throw_meter_strength(throw_meter_position(0.01f, motion.meter_seconds), 1)), 1e-5f));  // the release poll's 10 ms count
  CHECK(peak < 1.3f);
  // Another player's hidden meter leaves the one showing.
  for (int i = 0; i < 3; i++) throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  throw_meter_publish(1, &meter, 0);
  ThrowMeter idle = {0};
  throw_meter_publish(2, &idle, 0);
  CHECK(throw_meter_view().visible && throw_meter_view().player == 1 && throw_meter_view().held);
  // A lingering meter doesn't cover one that's held; a held one covers a lingering one.
  ThrowMeter lingering = {.shown_for = 0.3f, .position = 0.5f};
  throw_meter_publish(3, &lingering, 0);
  CHECK(throw_meter_view().player == 1);
  throw_meter_publish(1, &idle, 0);
  CHECK(!throw_meter_view().visible);
  throw_meter_publish(3, &lingering, 0);
  CHECK(throw_meter_view().player == 3 && !throw_meter_view().held);
  throw_meter_publish(1, &meter, 0);
  CHECK(throw_meter_view().player == 1);
  throw_meter_publish(1, &idle, 0);
  throw_meter_publish(3, &idle, 0);
  CHECK(!throw_meter_view().visible);

  motion.direction[1] = 1, motion.direction[2] = 0;
  // The remote carries a swing in the console's time, over its own motion, holding A until the release.
  count = throw_swing(&motion, 3, swing, SWING_SAMPLES_MOST, &release);
  now = 1000 * TICKS_PER_MS;
  input_accel(0, (float[3]){0, 0, 1});
  input_swing(0, (const float (*)[3])swing, count, release, BUTTON_A);
  CHECK(input_swinging(0) && !input_swinging(1));
  CHECK(input_buttons(0) & BUTTON_A);
  now += 2 * TICKS_PER_MS;
  CHECK(near(accel_now(1), swing[0][1], 1e-6f) && near(accel_now(2), 1, 1e-6f));
  input_accel(0, (float[3]){0.5f, 0.3f, 0.7f});  // The controller tilts and jerks: the swing is over a flat remote all the same.
  CHECK(near(accel_now(0), 0, 1e-6f) && near(accel_now(1), swing[0][1], 1e-6f) && near(accel_now(2), 1, 1e-6f));
  input_accel(0, (float[3]){0, 0, 1});
  int seen_peak = 0;
  for (int n = 0; n < count; n++) {
    now = 1000 * TICKS_PER_MS + (uint64_t)n * 5 * TICKS_PER_MS + TICKS_PER_MS;
    CHECK(near(accel_now(1), swing[n][1], 1e-6f));
    CHECK(((input_buttons(0) & BUTTON_A) != 0) == (n < release));
    seen_peak |= accel_now(1) > 2.9f;
  }
  CHECK(seen_peak);
  now = 1000 * TICKS_PER_MS + (uint64_t)count * 5 * TICKS_PER_MS;
  CHECK(!input_swinging(0));
  CHECK(near(accel_now(1), 0, 1e-6f));
  CHECK(!(input_buttons(0) & BUTTON_A));
  // Its own buttons go on as ever. A release past the end is the end.
  input_pad_buttons(0, BUTTON_B);
  input_swing(0, (const float (*)[3])swing, count, 500, BUTTON_A);
  CHECK_EQ(input_buttons(0), BUTTON_A | BUTTON_B);
  now += (uint64_t)(count - 1) * 5 * TICKS_PER_MS;
  CHECK_EQ(input_buttons(0), BUTTON_A | BUTTON_B);
  now += 5 * TICKS_PER_MS;
  CHECK_EQ(input_buttons(0), BUTTON_B);
  input_pad_buttons(0, 0);
  input_swing(5, (const float (*)[3])swing, count, release, BUTTON_A);  // No such player: nothing.

  // peak_hold: a report takes the sample furthest from 1 g since the last one, then the newest again.
  input_accel(0, (float[3]){0, 0, 1});
  accel_now(1);
  input_accel(0, (float[3]){0, 2.5f, 1});
  input_accel(0, (float[3]){0, 0.2f, 1});
  CHECK(near(accel_now(1), 0.2f, 1e-6f));  // Off: the newest.
  input_peak_hold(1);
  input_accel(0, (float[3]){0, 2.5f, 1});
  input_motion(0, (float[3]){0, 0.2f, 1}, 0);
  PlayerState other;
  input_snapshot(0, &other);  // Not a report, as a GameCube pad's poll: the newest, and the peak stays.
  CHECK(near(other.accel[1], 0.2f, 1e-6f));
  CHECK(near(accel_now(1), 2.5f, 1e-6f));
  CHECK(near(accel_now(1), 0.2f, 1e-6f));
  input_accel(0, (float[3]){0, 1.5f, 1});  // A bigger one after a smaller one wins.
  input_accel(0, (float[3]){0, 2.5f, 1});
  input_accel(0, (float[3]){0, 0.1f, 1});
  CHECK(near(accel_now(1), 2.5f, 1e-6f));
  input_accel(0, (float[3]){0, -1.5f, 1});  // Furthest the other way counts too.
  input_accel(0, (float[3]){0, 1.0f, 1});
  CHECK(near(accel_now(1), -1.5f, 1e-6f));
  input_peak_hold(0);

  // swing_gain and push_direction, in SDL's axes (y up, z towards the holder) into the remote's.
  float rest[3] = {0}, out[3];
  int known = 0;
  static const float ahead[3] = {0, 1, 0}, down[3] = {0, 0, -1};
  pad_rest_update(rest, &known, (float[3]){0, 1, 0}, 0);
  CHECK(known && near(rest[1], 1, 1e-6f));
  pad_swing_motion((float[3]){0, 1, 0}, rest, 3, ahead, 0, out);  // Still: gravity alone, out of its face.
  CHECK(near(out[0], 0, 1e-6f) && near(out[1], 0, 1e-6f) && near(out[2], 1, 1e-6f));
  pad_swing_motion((float[3]){0.5f, 1, -0.5f}, rest, 3, ahead, 0, out);  // A push right and towards the screen, 3 times.
  CHECK(near(out[0], 1.5f, 1e-6f) && near(out[1], 1.5f, 1e-6f) && near(out[2], 1, 1e-6f));
  pad_swing_motion((float[3]){0.5f, 1, -0.5f}, rest, 1, down, 0, out);  // The push becomes a chop; right stays.
  CHECK(near(out[0], 0.5f, 1e-6f) && near(out[1], 0, 1e-6f) && near(out[2], 0.5f, 1e-6f));
  pad_swing_motion((float[3]){0, 1, -0.5f}, rest, 3, down, 0, out);
  CHECK(near(out[1], 0, 1e-6f) && near(out[2], -0.5f, 1e-6f));
  pad_swing_motion((float[3]){0, 1, 0.5f}, rest, 2, down, 0, out);  // Its stop, back towards the holder, goes up.
  CHECK(near(out[2], 2, 1e-6f));
  pad_swing_motion((float[3]){0, 1.4f, -0.5f}, 0, 3, down, 0, out);  // Gravity not known yet: as it is.
  CHECK(near(out[1], 0.5f, 1e-6f) && near(out[2], 1.4f, 1e-6f));
  pad_swing_motion((float[3]){0.2f, 1.4f, -0.5f}, rest, 1, ahead, 0, out);  // Neither: exactly the plain axes.
  CHECK(near(out[0], 0.2f, 1e-6f) && near(out[1], 0.5f, 1e-6f) && near(out[2], 1.4f, 1e-6f));
  pad_swing_motion((float[3]){0.5f, 1, -0.5f}, rest, 2, ahead, 1, out);  // Sideways: its length along SDL's x.
  float plain[3];
  pad_remote_axes((float[3]){0.5f, 1, -0.5f}, 1, plain);
  CHECK(near(out[0], -1, 1e-6f) && near(out[1], 1, 1e-6f) && near(out[2], 1, 1e-6f));
  CHECK(near(plain[0], -0.5f, 1e-6f) && near(plain[1], 0.5f, 1e-6f));
  pad_swing_motion((float[3]){0, 1, -0.5f}, rest, 1, (float[3]){0, 2, 0}, 0, out);  // An unscaled way ahead is ahead.
  CHECK(near(out[1], 0.5f, 1e-6f));
  // A push doesn't move the rest; a slow tilt does, over its time.
  pad_rest_update(rest, &known, (float[3]){0, 1, -0.5f}, 0.005f);
  CHECK(near(rest[2], 0, 1e-6f));
  pad_rest_update(rest, &known, (float[3]){0.6f, 0.8f, 0}, 0.005f);  // One sample moves it a little, by its time.
  CHECK(rest[0] > 0.005f && rest[0] < 0.02f);
  for (int i = 0; i < 400; i++) pad_rest_update(rest, &known, (float[3]){0.6f, 0.8f, 0}, 0.005f);
  CHECK(near(rest[0], 0.6f, 0.02f) && near(rest[1], 0.8f, 0.02f));
  int unknown = 0;
  float fresh[3] = {0};
  pad_rest_update(fresh, &unknown, (float[3]){0, 2, 0}, 0.005f);
  CHECK(!unknown);

  // (boomblox-meterzones-0102) The drawn marker glides: at ~34 fps with 40 ms spikes, or 60 fps, with the
  // controllers' polls stalled 40 ms at a time, it is where the meter is at the moment of drawing (within
  // float rounding), the same place for the same moment whatever the frame rate, and never goes back while the
  // marker sweeps up. Before (the poll's place), it lagged up to a stall's worth (40 ms = 0.067 of the bar).
  {
    throw_meter_set_clock(fake_clock);
    enum { DRAWS = 30 };
    double slow[DRAWS], fast[DRAWS];
    float drawn_slow[DRAWS], drawn_fast[DRAWS], before[DRAWS];
    double t = 0.010;
    for (int i = 0; i < DRAWS; i++) {
      slow[i] = t;
      t += (i % 7 == 3) ? 0.040 : 0.029;  // ~34 fps, a 40 ms spike every 7th picture
    }
    for (int i = 0; i < DRAWS; i++) fast[i] = slow[i];  // the same moments, drawn in a 60 fps run's schedule
    float worst_slow = smooth_run(slow, DRAWS, 40, drawn_slow, 1);
    float worst_fast = smooth_run(fast, DRAWS, 0, drawn_fast, 1);
    float worst_before = smooth_run(slow, DRAWS, 40, before, 0);
    CHECK(worst_slow < 1e-3f && worst_fast < 1e-3f);
    CHECK(worst_before > 0.03f);  // the old drawing: up to a stall behind
    for (int i = 0; i < DRAWS; i++) CHECK(near(drawn_slow[i], drawn_fast[i], 1e-3f));  // frame-rate free
    for (int i = 1; i < DRAWS && slow[i] < 1.2; i++) CHECK(drawn_slow[i] > drawn_slow[i - 1]);  // monotonic up the bar
    // A poll stalled longer than THROW_METER_AHEAD: the marker stops THROW_METER_AHEAD past the poll's place,
    // so it never runs far from the throw the poll would make.
    MotionSettings m;
    motion_defaults(&m);
    ThrowMeter held = {0};
    float peak;
    fake_seconds = 0;
    throw_meter_step(&held, &m, 1, 0, &peak);
    throw_meter_step(&held, &m, 1, 0.2f, &peak);
    throw_meter_publish(0, &held, &m);
    ThrowMeterView late = throw_meter_view_at(0.5);
    CHECK(near(late.position, throw_meter_position(0.3f, 1.2f), 1e-4f));
    CHECK(near(late.strength, throw_meter_strength(late.position, 1), 1e-6f));
    // The throw itself is the poll's (with its own 4 ms): letting go gives that strength, and the view then stays put.
    CHECK(throw_meter_step(&held, &m, 0, 0.004f, &peak));
    CHECK(near(peak, throw_peak_g(&m, throw_meter_strength(throw_meter_position(0.204f, 1.2f), 1)), 1e-5f));
    throw_meter_publish(0, &held, &m);
    ThrowMeterView let_go = throw_meter_view_at(5);
    CHECK(!let_go.held && near(let_go.position, held.position, 1e-6f));
    held.shown_for = 0;
    throw_meter_publish(0, &held, &m);
    throw_meter_set_clock(0);
    CHECK(throw_meter_clock() > 0);
  }

  // (review) the release poll's own time counts; an old strong_g under strong_from_g never inverts the peaks.
  {
    MotionSettings m;
    motion_defaults(&m);
    ThrowMeter t = {0};
    float peak;
    throw_meter_step(&t, &m, 1, 0, &peak);
    throw_meter_step(&t, &m, 1, 0.4f, &peak);
    CHECK(throw_meter_step(&t, &m, 0, 0.13f, &peak));
    CHECK(near(t.position, throw_meter_position(0.53f, 1.2f), 1e-5f));
    CHECK(peak >= 4.5f);  // 0.53 s: red
    m.strong_g = 4.5f, m.medium_g = 4.45f;
    float last = 0;
    for (int i = 0; i <= 1000; i++) {
      float g = throw_peak_g(&m, i / 1000.0f);
      CHECK(g >= last - 1e-5f);
      last = g;
    }
    CHECK(near(throw_peak_g(&m, 1), 4.5f, 1e-5f));
  }
  return finish();
}
