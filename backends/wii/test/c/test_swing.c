// Swings for controllers that can't swing like a Wii Remote (swing.c, input.c, hud.c,
// pad_map.c): the meter's sweep and strength, the shape of a made-up swing, the remote
// carrying it in the console's time with its buttons let go at the throw, peak_hold
// keeping a short flick, swing_gain around gravity, and the bar drawn on the picture.
// Compiled with swing.c, input.c, hud.c and pad_map.c.
#include <math.h>
#include <string.h>
#include "harness.h"
#include "hud.h"
#include "input.h"
#include "pad_map.h"
#include "swing.h"

static uint64_t now;
uint64_t time_base(void) { return now; }
const GxBackend *gx_backend;
enum { TICKS_PER_MS = 60750 };

static int near(float got, float want, float within) { return fabsf(got - want) <= within; }

static float accel_now(int axis) {
  PlayerState state;
  input_report_snapshot(0, &state);
  return state.accel[axis];
}

static int pokes;
static uint32_t poked_at_middle;
static void poke(int depth, int x, int y, int width, uint32_t rgba, float depth_value) {
  (void)depth, (void)depth_value;
  pokes++;
  if (y == 420 && x <= 320 && x + width > 320) poked_at_middle = rgba;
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
  CHECK(near(throw_peak_g(&motion, 0), 1.2f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, 1), 4.5f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, 0.5f), 2.625f, 1e-5f));
  CHECK(near(throw_peak_g(&motion, 1.0f / 6), 1.6f, 1e-5f));  // Light to medium over the outer thirds.
  CHECK(near(throw_peak_g(&motion, 1.0f / 3), 2, 1e-5f));
  CHECK(near(throw_peak_g(&motion, 2.0f / 3), 3.25f, 1e-5f));  // Half way from medium to strong.
  CHECK(near(throw_peak_g(&motion, 2), 4.5f, 1e-6f));
  CHECK(near(throw_peak_g(&motion, -1), 1.2f, 1e-6f));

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
  throw_meter_publish(0, &meter, 1);
  view = throw_meter_view();
  CHECK(view.visible && !view.held && view.player == 0);
  // It stays a moment where it stopped, then goes.
  for (int i = 0; i < 100; i++) CHECK(!throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  throw_meter_publish(0, &meter, 1);
  CHECK(!throw_meter_view().visible);
  // Let go at a quarter: medium. At the end: light.
  for (int i = 0; i < 30; i++) throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  CHECK(throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  CHECK(near(peak, throw_peak_g(&motion, 0.5f), 0.1f));
  throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  CHECK(throw_meter_step(&meter, &motion, 0, 0.01f, &peak));
  CHECK(near(peak, 1.2f, 0.01f));
  // Another player's hidden meter leaves the one showing.
  for (int i = 0; i < 3; i++) throw_meter_step(&meter, &motion, 1, 0.01f, &peak);
  throw_meter_publish(1, &meter, 1);
  ThrowMeter idle = {0};
  throw_meter_publish(2, &idle, 1);
  CHECK(throw_meter_view().visible && throw_meter_view().player == 1 && throw_meter_view().held);
  // A lingering meter doesn't cover one that's held; a held one covers a lingering one.
  ThrowMeter lingering = {.shown_for = 0.3f, .position = 0.5f};
  throw_meter_publish(3, &lingering, 1);
  CHECK(throw_meter_view().player == 1);
  throw_meter_publish(1, &idle, 1);
  CHECK(!throw_meter_view().visible);
  throw_meter_publish(3, &lingering, 1);
  CHECK(throw_meter_view().player == 3 && !throw_meter_view().held);
  throw_meter_publish(1, &meter, 1);
  CHECK(throw_meter_view().player == 1);
  throw_meter_publish(1, &idle, 1);
  throw_meter_publish(3, &idle, 1);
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

  // The bar: hidden, nothing; showing, within the picture, the middle strong, the ends light,
  // and the marker where the meter is.
  GxRectangle from = {0, 0, 640, 480};
  HudRun runs[512];
  ThrowMeterView hidden = {0};
  CHECK_EQ(hud_meter_runs(&hidden, &from, runs, 512), 0);
  ThrowMeterView middle = {1, 0, 1, 0, 1, 1};
  int run_count = hud_meter_runs(&middle, &from, runs, 512);
  CHECK(run_count > 40 && run_count < 70);  // Same-colored segments go as one run.
  uint32_t at_middle = 0, at_left = 0, marker = 0;
  for (int i = 0; i < run_count; i++) {
    CHECK(runs[i].x >= 0 && runs[i].x + runs[i].width <= 640 && runs[i].y >= 0 && runs[i].y < 480 && runs[i].width > 0);
    if (runs[i].y == 420 && runs[i].x <= 140 && runs[i].x + runs[i].width > 140) at_left = runs[i].rgba;
    if (runs[i].width == 4 && runs[i].y == 414) marker = (uint32_t)runs[i].x;
  }
  for (int i = 0; i < run_count; i++) {
    if (runs[i].y == 420 && runs[i].width > 4 && runs[i].x <= 320 && runs[i].x + runs[i].width > 320) at_middle = runs[i].rgba;
  }
  CHECK_EQ(at_middle & 0xff, 0xe0);  // Red: strong.
  CHECK_EQ((at_middle >> 8) & 0xff, 0x40);
  CHECK_EQ((at_left >> 8) & 0xff, 0xc0);  // Green: light.
  CHECK_EQ(at_left & 0xff, 0x50);
  CHECK(marker >= 316 && marker <= 320);
  ThrowMeterView right = {1, 0, 1, 1, 0, 1};
  run_count = hud_meter_runs(&right, &from, runs, 512);
  marker = 0;
  for (int i = 0; i < run_count; i++) {
    if (runs[i].width == 4 && runs[i].y == 414) marker = (uint32_t)runs[i].x;
  }
  CHECK_EQ(marker, 128 + 384 - 4);
  // A higher curve keeps the middle strong further out, and the colours follow.
  ThrowMeterView wide = {1, 0, 1, 0, 1, 3};
  run_count = hud_meter_runs(&wide, &from, runs, 512);
  uint32_t at_side = 0;
  for (int i = 0; i < run_count; i++) {
    if (runs[i].y == 420 && runs[i].width > 4 && runs[i].x <= 200 && runs[i].x + runs[i].width > 200) at_side = runs[i].rgba;
  }
  CHECK_EQ(at_side, at_middle);
  run_count = hud_meter_runs(&middle, &from, runs, 512);
  for (int i = 0; i < run_count; i++) {
    if (runs[i].y == 420 && runs[i].width > 4 && runs[i].x <= 200 && runs[i].x + runs[i].width > 200) at_side = runs[i].rgba;
  }
  CHECK_EQ((at_side >> 8) & 0xff, 0xc0);  // With an even curve, medium there: yellow.
  CHECK_EQ(at_side & 0xff, 0xe0);
  // A small picture clips it; a full list stops.
  GxRectangle small = {0, 0, 300, 200};
  run_count = hud_meter_runs(&middle, &small, runs, 512);
  for (int i = 0; i < run_count; i++) CHECK(runs[i].x + runs[i].width <= 300 && runs[i].y < 200);
  CHECK_EQ(hud_meter_runs(&middle, &from, runs, 5), 5);
  GxRectangle huge = {-300, 0, 1200, 480};  // Never past the picture buffer, whatever the copy says.
  run_count = hud_meter_runs(&middle, &huge, runs, 512);
  CHECK(run_count > 0);
  for (int i = 0; i < run_count; i++) CHECK(runs[i].x >= 0 && runs[i].x + runs[i].width <= EFB_WIDTH && runs[i].y < EFB_HEIGHT);
  GxRectangle none = {0, 0, 0, 0};
  CHECK_EQ(hud_meter_runs(&middle, &none, runs, 512), 0);

  // Drawn through the backend's pokes, only while it shows.
  static GxBackend backend;
  backend.poke = poke;
  gx_backend = &backend;
  ThrowMeter showing = {.held = 1, .position = 0, .strength = 1};
  throw_meter_publish(0, &showing, 1);
  hud_draw(&from);
  CHECK(pokes > 40);
  CHECK_EQ(poked_at_middle & 0xff, 0xff);  // The white marker, poked over the middle segment.
  ThrowMeter gone = {0};
  throw_meter_publish(0, &gone, 1);
  pokes = 0;
  hud_draw(&from);
  CHECK_EQ(pokes, 0);
  return finish();
}
