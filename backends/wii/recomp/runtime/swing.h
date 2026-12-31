// Swings and throws for controllers that can't swing like a Wii Remote: the settings in
// controllers.ini's [motion], the power meter, and the motion a made-up swing sends. Nothing
// of SDL or the window in it, so every part can be tested with made-up times.
//
// A Wii Remote swung hard reads 3 g and more for a tenth of a second. A Pro Controller held
// in both hands and pushed towards the screen reads 1 to 1.5 g, so games that measure a
// swing by its motion take it for a weak one, or none. Two ways help:
//   - swing_gain makes the controller's own motion bigger, around gravity, and peak_hold
//     keeps the strongest sample between the remote's reports, so a short flick isn't lost.
//   - throw = meter: holding the throw button shows a bar with a marker sweeping across it.
//     Letting go makes a swing whose strength is where the marker was: strong in the
//     middle, medium either side, light at the ends.
#pragma once
#include <stdint.h>

enum { THROW_MOTION, THROW_METER };
#include "input.h"
enum { SWING_SAMPLES_MOST = INPUT_SWING_MOST };  // At 5 ms each: swings up to 0.64 s.
static const float SWING_SAMPLE_SECONDS = INPUT_SWING_SAMPLE_MS / 1000.0f;

typedef struct {
  float swing_gain;      // How much bigger the controller's own motion is made, around gravity. 1 leaves it.
  int peak_hold;         // The strongest sample between two of the remote's reports, not the newest.
  int throw_mode;        // THROW_MOTION or THROW_METER.
  char throw_button[16]; // The controller button that runs the meter, by name (pad_map.c).
  uint32_t throw_hold;   // Wii Remote buttons (input.h) held while the meter runs and until the swing lets go.
  float meter_seconds;   // From one end of the bar to the other.
  float meter_curve;     // Strength falls from the middle as 1 - |position|^curve: 1 is even, more keeps it strong longer.
  // The swing's peak in g over gravity: at the bar's ends, where its medium part starts, and in its middle.
  float light_g, medium_g, strong_g;
  float swing_seconds;   // The whole made-up swing: back, forward, stop.
  float direction[3];    // Which way the made-up swing goes, in the remote's axes (input.h): 0 0 -1 is down, out of its back.
  float push[3];         // Where a controller's own push towards the screen goes, in the remote's axes: 0 1 0 leaves it.
} MotionSettings;

void motion_defaults(MotionSettings *settings);

// The marker's place on the bar `seconds` after the button went down: -1 (the left end) to 1,
// back and forth, a whole bar each `sweep_seconds`. It starts at the left end.
float throw_meter_position(float seconds, float sweep_seconds);
// 1 in the middle, falling to 0 at the ends.
float throw_meter_strength(float position, float curve);
// The swing's peak for a strength, in g over gravity: light_g to medium_g over the bar's
// outer thirds (strength below 1/3), then on to strong_g in the middle.
float throw_peak_g(const MotionSettings *settings, float strength);

// The motion a swing adds to the remote's, one sample each SWING_SAMPLE_SECONDS, in g along
// the remote's axes: a short pull back, a push forward peaking at `peak_g`, and a stop.
// Returns how many samples; *release is the first one after the push, where the buttons the
// meter held let go, as a hand lets go of a ball at the end of the throw.
int throw_swing(const MotionSettings *settings, float peak_g, float samples[][3], int most, int *release);

// One player's meter, run by its controller's polls.
typedef struct {
  int held;              // The throw button is down and the marker is moving.
  float seconds;         // Since it went down.
  float position, strength;
  float shown_for;       // After letting go, how long the bar stays with the marker where it stopped.
} ThrowMeter;
static const float THROW_METER_LINGER = 0.6f;

// One poll, `seconds` after the last, with the throw button down or not. Returns 1 when it
// was let go, with the swing's peak in *peak_g.
int throw_meter_step(ThrowMeter *meter, const MotionSettings *settings, int button_down, float seconds, float *peak_g);

// What the screen shows: one meter at a time, the last published, though a lingering
// meter never covers one being held. Any thread.
typedef struct {
  int visible, player, held;
  float position, strength;
  float curve;  // meter_curve, so the bar's colours fall where the strengths do.
  // The first-time hint ("Hold R to throw"), and the button it names (throw_button).
  int hint;
  char button[16];
} ThrowMeterView;
void throw_meter_publish(int player, const ThrowMeter *meter, float curve);
ThrowMeterView throw_meter_view(void);

// The hint: a controller that runs a meter offers it each poll, saying whether its
// throw_hold button (A) was just pressed; the controllers' poll ticks the hint's time once,
// however many offer it. The hint shows for THROW_HINT_FIRST seconds after the first offer,
// and again for THROW_HINT_AGAIN after each press of A, until the meter is first held; then
// never again. With no controller offering it any more, it goes at once.
static const float THROW_HINT_FIRST = 10, THROW_HINT_AGAIN = 6;
void throw_meter_offer(const char *button, int pressed_hold);
void throw_meter_hint_tick(float seconds);
