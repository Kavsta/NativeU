// The power meter and made-up swings swing.h describes.
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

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

float throw_peak_g(const MotionSettings *settings, float strength) {
  if (strength < 0) strength = 0;
  if (strength > 1) strength = 1;
  // Light to medium over the bar's outer thirds, as it's drawn, then medium to strong
  // through the rest, so the middle of the medium part lands half way.
  if (strength < 1.0f / 3) return settings->light_g + (settings->medium_g - settings->light_g) * strength * 3;
  return settings->medium_g + (settings->strong_g - settings->medium_g) * (strength - 1.0f / 3) * 1.5f;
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

void throw_meter_publish(int player, const ThrowMeter *meter, float curve) {
  int visible = meter->held || meter->shown_for > 0;
  pthread_mutex_lock(&view_lock);
  if (meter->held) meter_used = 1;
  // A player's meter that isn't showing only clears the view if the view is theirs.
  int covers = !view.visible || view.player == player || meter->held || !view.held;
  if (visible && covers) view = (ThrowMeterView){1, player, meter->held, meter->position, meter->strength, curve};
  else if (view.player == player) view.visible = 0;
  pthread_mutex_unlock(&view_lock);
}

ThrowMeterView throw_meter_view(void) {
  pthread_mutex_lock(&view_lock);
  ThrowMeterView copy = view;
  copy.hint = hint_offered && !meter_used && hint_left > 0;
  memcpy(copy.button, hint_button, sizeof copy.button);
  pthread_mutex_unlock(&view_lock);
  return copy;
}
