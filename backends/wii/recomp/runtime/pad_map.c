// The mappings and the gyro pointer pad_map.h describes.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pad_map.h"

static const struct { const char *name; uint32_t button; } names[] = {
  {"a", PAD_A}, {"b", PAD_B}, {"x", PAD_X}, {"y", PAD_Y}, {"l", PAD_L}, {"r", PAD_R}, {"zl", PAD_ZL}, {"zr", PAD_ZR},
  {"plus", PAD_PLUS}, {"minus", PAD_MINUS}, {"home", PAD_HOME}, {"capture", PAD_CAPTURE},
  {"left_stick", PAD_LEFT_STICK}, {"right_stick", PAD_RIGHT_STICK},
  {"dpad_up", PAD_UP}, {"dpad_down", PAD_DOWN}, {"dpad_left", PAD_LEFT}, {"dpad_right", PAD_RIGHT},
};

uint32_t pad_button_named(const char *name) {
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    if (!strcmp(name, names[i].name)) return names[i].button;
  }
  return 0;
}

PadLayout pad_layout(Attachment attachment, int sideways) {
  if (attachment == ATTACHMENT_CLASSIC) return PAD_AS_CLASSIC;
  return sideways ? PAD_AS_SIDEWAYS : PAD_AS_REMOTE;
}

typedef struct { uint32_t from, to; } Pair;

static uint32_t mapped(uint32_t buttons, const Pair *pairs, size_t count) {
  uint32_t out = 0;
  for (size_t i = 0; i < count; i++) {
    if (buttons & pairs[i].from) out |= pairs[i].to;
  }
  return out;
}

// Upright, as a remote pointed at the screen with a Nunchuk in the other hand: the
// right-hand side is the remote, with B under the finger on ZR, and the left-hand
// shoulders are the Nunchuk's C and Z. The Classic Controller's buttons sit where a
// Nintendo controller's do; its x and y are the remote's 1 and 2 in input.h. Sideways,
// the D-pad turns a quarter, so the way that's up in the hand is the remote's right.
static const Pair remote[] = {
  {PAD_A, BUTTON_A}, {PAD_B, BUTTON_B}, {PAD_ZR, BUTTON_B}, {PAD_Y, BUTTON_ONE}, {PAD_X, BUTTON_TWO},
  {PAD_PLUS, BUTTON_PLUS}, {PAD_MINUS, BUTTON_MINUS}, {PAD_HOME, BUTTON_HOME},
  {PAD_UP, BUTTON_UP}, {PAD_DOWN, BUTTON_DOWN}, {PAD_LEFT, BUTTON_LEFT}, {PAD_RIGHT, BUTTON_RIGHT},
  {PAD_L, BUTTON_NUNCHUK_C}, {PAD_ZL, BUTTON_NUNCHUK_Z},
};
static const Pair classic[] = {
  {PAD_A, BUTTON_A}, {PAD_B, BUTTON_B}, {PAD_X, BUTTON_ONE}, {PAD_Y, BUTTON_TWO},
  {PAD_L, BUTTON_CLASSIC_L}, {PAD_R, BUTTON_CLASSIC_R}, {PAD_ZL, BUTTON_CLASSIC_ZL}, {PAD_ZR, BUTTON_CLASSIC_ZR},
  {PAD_PLUS, BUTTON_PLUS}, {PAD_MINUS, BUTTON_MINUS}, {PAD_HOME, BUTTON_HOME},
  {PAD_UP, BUTTON_UP}, {PAD_DOWN, BUTTON_DOWN}, {PAD_LEFT, BUTTON_LEFT}, {PAD_RIGHT, BUTTON_RIGHT},
};
static const Pair sideways[] = {
  {PAD_B, BUTTON_ONE}, {PAD_A, BUTTON_TWO}, {PAD_X, BUTTON_A}, {PAD_Y, BUTTON_B},
  {PAD_PLUS, BUTTON_PLUS}, {PAD_MINUS, BUTTON_MINUS}, {PAD_HOME, BUTTON_HOME},
  {PAD_LEFT, BUTTON_UP}, {PAD_UP, BUTTON_RIGHT}, {PAD_RIGHT, BUTTON_DOWN}, {PAD_DOWN, BUTTON_LEFT},
};

static const float STICK_ON = 0.3f, STICK_OFF = 0.22f;  // How far a stick goes to press a direction, and to let go.
static const float SECTOR_MARGIN = 6;                     // Degrees past a held direction's edge before it turns.

static const uint32_t ways[8] = {
  PAD_RIGHT, PAD_RIGHT | PAD_UP, PAD_UP, PAD_UP | PAD_LEFT, PAD_LEFT, PAD_LEFT | PAD_DOWN, PAD_DOWN, PAD_DOWN | PAD_RIGHT,
};

uint32_t pad_stick_dpad(float x, float y, uint32_t before) {
  float size = sqrtf(x * x + y * y);
  if (size < (before ? STICK_OFF : STICK_ON)) return 0;
  float degrees = atan2f(y, x) * 57.29578f;
  if (degrees < 0) degrees += 360;
  int way = (int)floorf((degrees + 22.5f) / 45) % 8;
  for (int held = 0; held < 8; held++) {
    if (ways[held] != before || held == way) continue;
    float off = fabsf(degrees - held * 45.0f);
    if (off > 180) off = 360 - off;
    if (off < 22.5f + SECTOR_MARGIN) return before;  // Still near the held way.
  }
  return ways[way];
}

static const struct { const char *name; uint32_t button; } wii_names[] = {
  {"a", BUTTON_A}, {"b", BUTTON_B}, {"one", BUTTON_ONE}, {"two", BUTTON_TWO}, {"plus", BUTTON_PLUS},
  {"minus", BUTTON_MINUS}, {"home", BUTTON_HOME}, {"up", BUTTON_UP}, {"down", BUTTON_DOWN}, {"left", BUTTON_LEFT},
  {"right", BUTTON_RIGHT}, {"c", BUTTON_NUNCHUK_C}, {"z", BUTTON_NUNCHUK_Z},
};

static int bit_of(uint32_t button) {
  for (int i = 0; i < PAD_BUTTON_COUNT; i++) {
    if (button == 1u << i) return i;
  }
  return -1;
}

int pad_button_map_parse(const char *value, PadButtonMap *map, char *why, size_t why_bytes) {
  memset(map, 0, sizeof *map);
  if (!strcmp(value, "none")) return 1;
  for (const char *at = value; *at;) {
    while (*at == ' ' || *at == ',') at++;
    if (!*at) break;
    char item[48];
    size_t length = strcspn(at, ",");
    while (length && at[length - 1] == ' ') length--;
    if (length >= sizeof item) length = sizeof item - 1;
    memcpy(item, at, length);
    item[length] = 0;
    at += strcspn(at, ",");
    char *colon = strchr(item, ':');
    if (!colon) {
      snprintf(why, why_bytes, "buttons are listed as controller:wii, such as a:two, not %s", item);
      return 0;
    }
    *colon = 0;
    const char *target = colon + 1;
    int bit = bit_of(pad_button_named(item));
    if (bit < 0) {
      snprintf(why, why_bytes, "%s isn't a controller button", item);
      return 0;
    }
    uint32_t wii = 0;
    int shake = !strcmp(target, "shake");
    for (size_t i = 0; !shake && i < sizeof wii_names / sizeof *wii_names; i++) {
      if (!strcmp(target, wii_names[i].name)) wii = wii_names[i].button;
    }
    if (!shake && !wii) {
      snprintf(why, why_bytes, "%s isn't a Wii button (a, b, one, two, plus, minus, home, a direction, c, z) or shake", target);
      return 0;
    }
    map->from |= 1u << bit;
    if (shake) map->shake |= 1u << bit;
    else map->to[bit] |= wii;
  }
  return 1;
}

uint32_t pad_wii_buttons_mapped(const PadInput *pad, PadLayout layout, const PadButtonMap *map) {
  uint32_t buttons = pad->buttons;
  if (layout == PAD_AS_SIDEWAYS) buttons |= pad->stick;  // One stick and few buttons: the stick works the D-pad too.
  uint32_t own = map ? buttons & map->from : 0, out = 0;
  for (int i = 0; i < PAD_BUTTON_COUNT; i++) {
    if (own & 1u << i) out |= map->to[i];
  }
  buttons &= ~own;
  if (layout == PAD_AS_SIDEWAYS) return out | mapped(buttons, sideways, sizeof sideways / sizeof *sideways);
  if (layout == PAD_AS_CLASSIC) return out | mapped(buttons, classic, sizeof classic / sizeof *classic);
  return out | mapped(buttons, remote, sizeof remote / sizeof *remote);
}

uint32_t pad_wii_buttons(const PadInput *pad, PadLayout layout) { return pad_wii_buttons_mapped(pad, layout, 0); }

uint32_t pad_shake_buttons(PadLayout layout, const PadButtonMap *map) {
  if (layout == PAD_AS_CLASSIC) return 0;
  uint32_t usual = layout == PAD_AS_REMOTE ? PAD_R : 0;
  return map ? (usual & ~map->from) | map->shake : usual;
}

void pad_remote_axes(const float pad[3], int sideways_held, float remote[3]) {
  if (sideways_held) {
    remote[0] = pad[2];
    remote[1] = pad[0];
  } else {
    remote[0] = pad[0];
    remote[1] = -pad[2];
  }
  remote[2] = pad[1];
}

// The Switch's six-axis sensor (libnx HidSixAxisSensorState, nn::hid's axes: x right, y towards the
// controller's top, z out of its face; acceleration in g read as gravity's pull, so flat and face up is
// (0, 0, -1); turns in turns a second) into SDL's axes, g and degrees a second, as pads.c gets them: the
// inverse of yuzu/Citron's SDL -> nn::hid conversion (input_common sdl_driver.cpp UpdateMotion).
void pad_from_nx_sixaxis(const float nx_accel[3], const float nx_turns[3], float accel[3], float gyro[3]) {
  accel[0] = -nx_accel[0], accel[1] = -nx_accel[2], accel[2] = nx_accel[1];
  gyro[0] = nx_turns[0] * 360, gyro[1] = nx_turns[2] * 360, gyro[2] = -nx_turns[1] * 360;
}

// As pad_remote_axes, but held sideways the remote's front may be at the controller's left: a Wii Remote
// held sideways the usual way, D-pad under the left thumb, 1 and 2 under the right. That is the remote of
// pad_remote_axes turned half a turn about its face, so its x and y change sign.
void pad_remote_axes_front_left(const float pad[3], int sideways_held, int front_left, float remote[3]) {
  pad_remote_axes(pad, sideways_held, remote);
  if (sideways_held && front_left) remote[0] = -remote[0], remote[1] = -remote[1];
}

void pad_swing_motion(const float accel[3], const float rest[3], float gain, const float push[3], int sideways, float remote[3]) {
  pad_remote_axes(accel, sideways, remote);
  float length = sqrtf(push[0] * push[0] + push[1] * push[1] + push[2] * push[2]);
  int straight = push[0] == 0 && push[2] == 0 && push[1] > 0;
  if (!rest || (gain == 1 && (straight || !(length > 0)))) return;
  float difference[3], moved[3], still[3];
  for (int i = 0; i < 3; i++) difference[i] = accel[i] - rest[i];
  pad_remote_axes(difference, sideways, moved);
  pad_remote_axes(rest, sideways, still);
  if (length > 0) {
    float towards = moved[1];
    moved[1] = 0;
    for (int i = 0; i < 3; i++) moved[i] += towards * push[i] / length;
  }
  for (int i = 0; i < 3; i++) remote[i] = still[i] + moved[i] * gain;
}

void pad_rest_update(float rest[3], int *known, const float accel[3], float seconds) {
  float size = sqrtf(accel[0] * accel[0] + accel[1] * accel[1] + accel[2] * accel[2]);
  if (!(size > 0.9f && size < 1.1f) || seconds < 0) return;
  float weight = *known ? seconds * 1000 / PAD_REST_MS : 1;
  if (weight > 1) weight = 1;
  for (int i = 0; i < 3; i++) rest[i] += (accel[i] / size - rest[i]) * weight;
  float length = sqrtf(rest[0] * rest[0] + rest[1] * rest[1] + rest[2] * rest[2]);
  for (int i = 0; i < 3; i++) rest[i] /= length;
  *known = 1;
}

enum { STILL_SECONDS = 1 };
static const float STILL_DEGREES = 3, STILL_G = 0.05f, GRAVITY_SECONDS = 0.08f, POINTER_LIMIT = 1.6f;
static const float VERTICAL_SHARE = 0.75f;  // The Wii's picture is 4:3: up and down is three quarters as far.

void pad_pointer_reset(PadPointer *pointer) {
  memset(pointer, 0, sizeof *pointer);
  pointer->gravity[1] = 1;
}

void pad_pointer_centre(PadPointer *pointer) { pointer->x = pointer->y = 0; }

static float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float clamp(float value, float limit) { return value < -limit ? -limit : value > limit ? limit : value; }

void pad_pointer_update(PadPointer *pointer, const float accel[3], const float gyro[3], float seconds, float speed, int sideways_held) {
  if (!(seconds > 0)) return;
  if (seconds > 0.1f) seconds = 0.1f;  // A gap in the samples isn't a turn.
  float size = sqrtf(dot(accel, accel));
  // Gravity, from samples that are mostly gravity, not a swing.
  if (size > 0.7f && size < 1.3f) {
    float weight = pointer->has_gravity ? seconds / GRAVITY_SECONDS : 1;
    if (weight > 1) weight = 1;
    for (int i = 0; i < 3; i++) pointer->gravity[i] += (accel[i] / size - pointer->gravity[i]) * weight;
    float length = sqrtf(dot(pointer->gravity, pointer->gravity));
    for (int i = 0; i < 3; i++) pointer->gravity[i] /= length;
    pointer->has_gravity = 1;
  }
  // A gyro reads a little even when still, and it drifts. While the controller is still
  // for a second, what it reads becomes the zero.
  float turn[3];
  int still = fabsf(size - 1) < STILL_G;
  for (int i = 0; i < 3; i++) {
    turn[i] = gyro[i] - pointer->bias[i];
    still = still && fabsf(turn[i]) < STILL_DEGREES;
  }
  if (still) {
    for (int i = 0; i < 3; i++) pointer->still_sum[i] += gyro[i];
    pointer->still_samples++;
    pointer->still_seconds += seconds;
    if (pointer->still_seconds >= STILL_SECONDS) {
      for (int i = 0; i < 3; i++) pointer->bias[i] = pointer->still_sum[i] / (float)pointer->still_samples;
      memset(pointer->still_sum, 0, sizeof pointer->still_sum);
      pointer->still_samples = 0;
      pointer->still_seconds = 0;
    }
  } else {
    memset(pointer->still_sum, 0, sizeof pointer->still_sum);
    pointer->still_samples = 0;
    pointer->still_seconds = 0;
  }
  // Turning left about the way up moves the pointer left; tipping the front up moves it up.
  static const float upright_across[3] = {1, 0, 0}, sideways_across[3] = {0, 0, 1};
  float yaw = dot(turn, pointer->gravity), pitch = dot(turn, sideways_held ? sideways_across : upright_across);
  if (pointer->invert_x) yaw = -yaw;
  if (pointer->invert_y) pitch = -pitch;
  pointer->x = clamp(pointer->x - yaw * seconds * speed / PAD_SCREEN_DEGREES, POINTER_LIMIT);
  pointer->y = clamp(pointer->y - pitch * seconds * speed / (PAD_SCREEN_DEGREES * VERTICAL_SHARE), POINTER_LIMIT);
}

float pad_roll(const PadPointer *pointer, int sideways_held) {
  float down[3];
  pad_remote_axes(pointer->gravity, sideways_held, down);
  return atan2f(-down[0], down[2]);
}

void pad_pointer_stick(PadPointer *pointer, const float stick[2], float seconds, float speed) {
  pointer->x = clamp(pointer->x + stick[0] * seconds * speed * 1.5f, 1);
  pointer->y = clamp(pointer->y - stick[1] * seconds * speed * 1.5f, 1);
}
