// The power meter and made-up swings swing.h describes.
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "input.h"
#include "swing.h"

void motion_defaults(MotionSettings *settings) {
  memset(settings, 0, sizeof *settings);
  settings->swing_gain = 1;
  settings->throw_mode = THROW_MOTION;
  strcpy(settings->throw_button, "r");
  settings->throw_hold = BUTTON_A;
  settings->meter_seconds = 1.2f;
  settings->meter_curve = 1;
  // Boom Blox's throws, measured with this swing through its own Wii Remote code: 3.0 g
  // throws nothing, 3.3 to 3.6 g is light, 3.75 to 4.45 g medium and 4.5 g strong.
  settings->light_g = 3.35f;
  settings->medium_g = 3.75f;
  settings->strong_g = 5.2f;
  settings->strong_from_g = 4.55f;  // Over the 4.5 g where Boom Blox's strong throws start.
  settings->meter_zones[0] = METER_ZONE_LIGHT_DEFAULT;
  settings->meter_zones[1] = METER_ZONE_MEDIUM_DEFAULT;
  settings->swing_seconds = 0.32f;
  settings->direction[2] = -1;  // A chop: the remote moving out of its back, as an overhand throw's end does.
  settings->push[1] = 1;
}

float throw_meter_position(float seconds, float sweep_seconds) {
  if (!(sweep_seconds > 0) || !(seconds > 0)) return -1;
  float phase = fmodf(seconds / sweep_seconds, 2);  // 0 to 1 going right, 1 to 2 coming back.
  return phase <= 1 ? -1 + 2 * phase : 3 - 2 * phase;
}

float throw_meter_strength(float position, float curve) {
  float off = fabsf(position);
  if (off > 1) off = 1;
  return 1 - powf(off, curve > 0 ? curve : 1);
}

int throw_meter_zones_valid(float light, float medium) {
  return light >= METER_ZONE_SMALLEST && light <= 0.9f && medium >= METER_ZONE_SMALLEST && medium <= 0.9f &&
         1 - light - medium >= METER_ZONE_SMALLEST - 1e-6f;
}

int throw_meter_zones_parse(const char *text, float zones[2]) {
  if (!text) return 0;
  char *end = 0;
  float light = strtof(text, &end);
  if (end == text) return 0;
  const char *rest = end;
  float medium = strtof(rest, &end);
  if (end == rest) return 0;
  while (*end == ' ' || *end == '\t') end++;
  if (*end || !isfinite(light) || !isfinite(medium) || !throw_meter_zones_valid(light, medium)) return 0;
  zones[0] = light, zones[1] = medium;
  return 1;
}

void throw_meter_zone_starts(const float zones[2], float curve, float *medium_from, float *strong_from) {
  float light = zones ? zones[0] : METER_ZONE_LIGHT_DEFAULT, medium = zones ? zones[1] : METER_ZONE_MEDIUM_DEFAULT;
  if (!throw_meter_zones_valid(light, medium)) light = METER_ZONE_LIGHT_DEFAULT, medium = METER_ZONE_MEDIUM_DEFAULT;
  // Both ends together take `light`, so each end is light / 2 of the bar's length and the
  // medium part starts at |position| = 1 - light; red is |position| under 1 - light - medium.
  float red = 1 - light - medium;
  if (red < 0) red = 0;
  *medium_from = throw_meter_strength(1 - light, curve);
  *strong_from = throw_meter_strength(red, curve);
}

int throw_meter_zone(float strength, float medium_from, float strong_from) {
  return strength >= strong_from ? METER_STRONG : strength >= medium_from ? METER_MEDIUM : METER_LIGHT;
}

static float between(float from, float to, float share) {
  if (share < 0) share = 0;
  if (share > 1) share = 1;
  return from + (to - from) * share;
}

float throw_peak_g(const MotionSettings *settings, float strength) {
  if (strength < 0) strength = 0;
  if (strength > 1) strength = 1;
  float medium_from, strong_from;
  throw_meter_zone_starts(settings->meter_zones, settings->meter_curve, &medium_from, &strong_from);
  // Each part's peaks stay inside the part, so what the bar shows is what the game is sent.
  // Never weaker for a stronger place, whatever an old controllers.ini says (strong_g under strong_from_g, review):
  // each part's range is clamped to start no lower than the part before it ends.
  float light_top = fmaxf(settings->light_g, settings->medium_g - METER_ZONE_GAP_G);
  float medium_from_g = fmaxf(settings->medium_g, light_top);
  float strong_from_g = fmaxf(fminf(settings->strong_from_g, settings->strong_g), medium_from_g);
  float medium_top = fmaxf(medium_from_g, strong_from_g - METER_ZONE_GAP_G);
  float strong_g = fmaxf(settings->strong_g, strong_from_g);
  switch (throw_meter_zone(strength, medium_from, strong_from)) {
  case METER_LIGHT:
    return between(settings->light_g, light_top, strength / medium_from);
  case METER_MEDIUM:
    return between(medium_from_g, medium_top, (strength - medium_from) / (strong_from - medium_from));
  default:
    return strong_from < 1 ? between(strong_from_g, strong_g, (strength - strong_from) / (1 - strong_from)) : strong_g;
  }
}

// The swing's parts, as shares of its time: back, forward, stop; and each one's size
// against the peak.
static const float BACK_SHARE = 0.3f, FORWARD_SHARE = 0.45f, BACK_SIZE = 0.3f, STOP_SIZE = 0.5f, EASE_SHARE = 0.2f;

int throw_swing(const MotionSettings *settings, float peak_g, float samples[][3], int most, int *release) {
  int count = (int)(settings->swing_seconds / SWING_SAMPLE_SECONDS + 0.5f);
  if (count > most) count = most;
  if (count < 3) count = most < 3 ? most : 3;
  float length = sqrtf(settings->direction[0] * settings->direction[0] + settings->direction[1] * settings->direction[1] +
                       settings->direction[2] * settings->direction[2]);
  float way[3] = {0, 1, 0};
  if (length > 0) {
    for (int i = 0; i < 3; i++) way[i] = settings->direction[i] / length;
  }
  float back_end = BACK_SHARE, forward_end = BACK_SHARE + FORWARD_SHARE;
  *release = count;
  for (int n = 0; n < count; n++) {
    float t = (n + 0.5f) / count, size;
    if (t < back_end) size = -BACK_SIZE * sinf((float)M_PI * t / back_end);
    else if (t < forward_end) {
      // The push holds its peak through its middle, easing in and out over a fifth at each end:
      // games add the motion up, so a bare sine's peak reads weaker than a held one.
      float u = (t - back_end) / FORWARD_SHARE, edge = fminf(1, fminf(u, 1 - u) / EASE_SHARE);
      size = 0.5f - 0.5f * cosf((float)M_PI * edge);
    }
    else size = -STOP_SIZE * sinf((float)M_PI * (t - forward_end) / (1 - forward_end));
    if (t >= forward_end && *release == count) *release = n;
    for (int i = 0; i < 3; i++) samples[n][i] = way[i] * size * peak_g;
  }
  return count;
}

int throw_meter_step(ThrowMeter *meter, const MotionSettings *settings, int button_down, float seconds, float *peak_g) {
  if (seconds < 0) seconds = 0;
  if (button_down && !meter->held) {
    meter->held = 1;
    meter->seconds = 0;
  } else if (button_down) {
    meter->seconds += seconds;
  } else if (meter->held) {
    // The release poll's own time counts (review): the throw is where the marker is now, as drawn.
    meter->seconds += seconds;
    meter->position = throw_meter_position(meter->seconds, settings->meter_seconds);
    meter->strength = throw_meter_strength(meter->position, settings->meter_curve);
    meter->held = 0;
    meter->shown_for = THROW_METER_LINGER;
    *peak_g = throw_peak_g(settings, meter->strength);
    return 1;
  } else if (meter->shown_for > 0) {
    meter->shown_for -= seconds;
  }
  if (meter->held) {
    meter->position = throw_meter_position(meter->seconds, settings->meter_seconds);
    meter->strength = throw_meter_strength(meter->position, settings->meter_curve);
  }
  return 0;
}

static double (*test_clock)(void);
void throw_meter_set_clock(double (*clock)(void)) { test_clock = clock; }
double throw_meter_clock(void) {
  if (test_clock) return test_clock();
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static pthread_mutex_t view_lock = PTHREAD_MUTEX_INITIALIZER;
static ThrowMeterView view;
static int hint_offered, meter_used, offered_since_tick;
static float hint_left;  // Seconds.
static char hint_button[16];

void throw_meter_offer(const char *button, int pressed_hold) {
  pthread_mutex_lock(&view_lock);
  if (!meter_used) {
    if (!hint_offered) hint_offered = 1, hint_left = THROW_HINT_FIRST;
    if (pressed_hold && hint_left < THROW_HINT_AGAIN) hint_left = THROW_HINT_AGAIN;
    snprintf(hint_button, sizeof hint_button, "%s", button ? button : "");
    offered_since_tick = 1;
  }
  pthread_mutex_unlock(&view_lock);
}

void throw_meter_hint_tick(float seconds) {
  pthread_mutex_lock(&view_lock);
  if (!offered_since_tick) hint_left = 0;  // Unplugged, or a Classic Controller now: no meter to hint at.
  else if (seconds > 0) hint_left -= seconds;
  offered_since_tick = 0;
  pthread_mutex_unlock(&view_lock);
}

void throw_meter_publish(int player, const ThrowMeter *meter, const MotionSettings *settings) {
  int visible = meter->held || meter->shown_for > 0;
  float curve = settings ? settings->meter_curve : 1, medium_from, strong_from;
  double now = throw_meter_clock();
  throw_meter_zone_starts(settings ? settings->meter_zones : 0, curve, &medium_from, &strong_from);
  pthread_mutex_lock(&view_lock);
  if (meter->held) meter_used = 1;
  // A player's meter that isn't showing only clears the view if the view is theirs.
  int covers = !view.visible || view.player == player || meter->held || !view.held;
  if (visible && covers) {
    view = (ThrowMeterView){.visible = 1, .player = player, .held = meter->held, .position = meter->position,
                            .strength = meter->strength, .curve = curve, .medium_from = medium_from, .strong_from = strong_from,
                            .seconds = meter->seconds, .sweep = settings ? settings->meter_seconds : 1.2f, .published_at = now};
  }
  else if (view.player == player) view.visible = 0;
  pthread_mutex_unlock(&view_lock);
}

ThrowMeterView throw_meter_view_at(double now) {
  pthread_mutex_lock(&view_lock);
  ThrowMeterView copy = view;
  copy.hint = hint_offered && !meter_used && hint_left > 0;
  memcpy(copy.button, hint_button, sizeof copy.button);
  pthread_mutex_unlock(&view_lock);
  // Only the picture moves on: a held meter's marker where the meter is at `now`, by the same sweep as
  // throw_meter_step, so it glides at any frame rate; once let go it stays where the throw was.
  if (copy.visible && copy.held && copy.sweep > 0 && copy.seconds > 0) {  // seconds 0: just pressed (or a made-up view)
    double ahead = now - copy.published_at;
    if (!(ahead > 0)) ahead = 0;
    if (ahead > THROW_METER_AHEAD) ahead = THROW_METER_AHEAD;
    copy.position = throw_meter_position(copy.seconds + (float)ahead, copy.sweep);
    copy.strength = throw_meter_strength(copy.position, copy.curve);
  }
  return copy;
}

ThrowMeterView throw_meter_view(void) { return throw_meter_view_at(throw_meter_clock()); }
