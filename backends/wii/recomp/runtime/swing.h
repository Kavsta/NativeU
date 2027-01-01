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
//     middle, medium either side, light at the ends. How much of the bar each part takes is
//     meter_zones (green = light, yellow = medium; red, strong, is what is left).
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
  // Where the strong (red) part starts: its peaks go from strong_from_g at its edges to strong_g in the middle.
  // The light part's peaks stop METER_ZONE_GAP_G under medium_g and the medium part's that far under this, so
  // a throw never lands between two of the game's strengths (Boom Blox: 3.3-3.6 light, 3.75-4.45 medium, 4.5+ strong).
  float strong_from_g;
  // Shares of the bar's length: [0] the light (green) ends together, [1] the medium (yellow) parts together;
  // the strong (red) middle is the rest. Each 0.05 to 0.9, and the red middle at least 0.05.
  float meter_zones[2];
  float swing_seconds;   // The whole made-up swing: back, forward, stop.
  float direction[3];    // Which way the made-up swing goes, in the remote's axes (input.h): 0 0 -1 is down, out of its back.
  float push[3];         // Where a controller's own push towards the screen goes, in the remote's axes: 0 1 0 leaves it.
} MotionSettings;

void motion_defaults(MotionSettings *settings);

// Bar shares for the light and medium parts: the old thirds each made 30 % bigger; red keeps the rest (13 %).
#define METER_ZONE_LIGHT_DEFAULT 0.4333f
#define METER_ZONE_MEDIUM_DEFAULT 0.4333f
#define METER_ZONE_SMALLEST 0.05f
static const float METER_ZONE_GAP_G = 0.15f;
// 1 when light and medium are shares the bar can take (each METER_ZONE_SMALLEST to 0.9, red at least
// METER_ZONE_SMALLEST), else 0.
int throw_meter_zones_valid(float light, float medium);
// "<light> <medium>" (controllers.ini meter_zones, or the WII_RECOMP_METER_ZONES word) into zones[2]:
// 1, or 0 with nothing changed when it isn't two valid shares.
int throw_meter_zones_parse(const char *text, float zones[2]);
// The strengths (throw_meter_strength) where the medium and the strong parts start, for these shares and
// meter_curve: the bar's parts are by position, so the curve moves the strengths, not the colours.
void throw_meter_zone_starts(const float zones[2], float curve, float *medium_from, float *strong_from);
enum { METER_LIGHT, METER_MEDIUM, METER_STRONG };
// Which part a strength is in, for those starts.
int throw_meter_zone(float strength, float medium_from, float strong_from);

// The marker's place on the bar `seconds` after the button went down: -1 (the left end) to 1,
// back and forth, a whole bar each `sweep_seconds`. It starts at the left end.
float throw_meter_position(float seconds, float sweep_seconds);
// 1 in the middle, falling to 0 at the ends.
float throw_meter_strength(float position, float curve);
// The swing's peak for a strength, in g over gravity, by the part of the bar it is in
// (meter_zones): light from light_g to METER_ZONE_GAP_G under medium_g; medium from medium_g
// to that gap under strong_from_g; strong from strong_from_g to strong_g in the middle.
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
  float medium_from, strong_from;  // throw_meter_zone_starts of the settings: the bar's colours and the label.
  // For drawing the marker smoothly (boomblox-meterzones-0102): the meter's held time and sweep when it was
  // published, and the clock then (throw_meter_clock). The view moves the marker on by the time since, so it
  // follows the wall clock at draw time, not the controllers' polls; the throw itself is the poll's.
  float seconds, sweep;
  double published_at;
  // The first-time hint ("Hold R to throw"), and the button it names (throw_button).
  int hint;
  char button[16];
} ThrowMeterView;
// `settings` gives the curve and the parts (meter_zones); 0 = the defaults.
void throw_meter_publish(int player, const ThrowMeter *meter, const MotionSettings *settings);
ThrowMeterView throw_meter_view(void);
// The view as drawn at `now` (throw_meter_clock's seconds): a held meter's marker and strength moved on by the
// time since it was published, at most THROW_METER_AHEAD (a stalled poll doesn't run the marker away from the
// throw it would make). throw_meter_view() is this at throw_meter_clock().
static const float THROW_METER_AHEAD = 0.1f;
ThrowMeterView throw_meter_view_at(double now);
// A monotonic clock in seconds; tests may put their own (0 = the system's again).
double throw_meter_clock(void);
void throw_meter_set_clock(double (*clock)(void));

// The hint: a controller that runs a meter offers it each poll, saying whether its
// throw_hold button (A) was just pressed; the controllers' poll ticks the hint's time once,
// however many offer it. The hint shows for THROW_HINT_FIRST seconds after the first offer,
// and again for THROW_HINT_AGAIN after each press of A, until the meter is first held; then
// never again. With no controller offering it any more, it goes at once.
static const float THROW_HINT_FIRST = 10, THROW_HINT_AGAIN = 6;
void throw_meter_offer(const char *button, int pressed_hold);
void throw_meter_hint_tick(float seconds);
