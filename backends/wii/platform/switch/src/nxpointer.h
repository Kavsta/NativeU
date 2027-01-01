// SPDX-License-Identifier: MPL-2.0
// nxpointer: the Wii Remote's pointer from a Switch controller, one per player (boomblox-switch-1231). C99, no libnx:
// the glue (nx_pads.c) hands it the player's six-axis sample (SDL axes, g and degrees a second, pad_from_nx_sixaxis),
// the right stick and the buttons pressed this poll; it returns where the pointer is, -1..1 across the screen, y down
// (input_pointer's form). The turn -> pointer maths is pad_map.c's (pad_pointer_update / _stick / _centre), so the
// Switch points as the Mac does; this adds the dead zone, the smoothing, the recentre button and the stick fallback.
//
// Per player (controllers.ini, or the title's preset): pointer = gyro / stick / none (mouse means nothing here),
// gyro_speed, recenter. Words (env.txt), for every player, over the settings:
//   NX_POINTER=on|gyro|stick|both|off  what moves it. Unset = off: titles that never asked get no pointer from the
//                                    Switch layer (review 12-31); on = each player's `pointer` setting (preset / ini)
//   NX_POINTER_SPEED=<0.05..20>      a turn of 20 degrees / speed reaches the screen's side from its middle (default
//                                    the player's gyro_speed, 1.0)
//   NX_POINTER_DEADZONE=<0..30>      degrees a second of turn below which the pointer stays put (default 1.0); a soft
//                                    edge (turn - dead zone), so there is no jump when it starts to move
//   NX_POINTER_SMOOTH=<0..0.95>      how much of the old place is kept every 1/60 s (default 0.25; 0 = raw)
//   NX_POINTER_RECENTRE=<button>     the controller button that brings it back to the middle (default the player's
//                                    recenter: right_stick; `none` = no button)
// The right stick moves the pointer when the mode has `stick`, and also whenever this poll has no six-axis sample
// (no sensor: an emulator, a controller without one, motion off) or the player turned gyro aiming off on the
// settings screen (nxpointer_prefs), so it can always be reached.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../../recomp/runtime/pad_map.h"

enum { NXPTR_GYRO = 1, NXPTR_STICK = 2 };

typedef struct {
  int mode;            // NXPTR_GYRO | NXPTR_STICK, 0 = off (the pointer is never sent)
  float speed;         // pad_pointer_update's speed
  float deadzone;      // degrees a second
  float smooth;        // kept share every 1/60 s
  uint32_t recentre;   // PAD_* button(s); 0 = none
  float stick_dead;    // the right stick's own dead zone (radial, 0..1)
  // (boomblox-meterzones-0102) the player's own choices from the settings screen (gyro_prefs.h), put in each poll by
  // nxpointer_prefs: gyro aiming off (the right stick aims then, as without a sensor), the speed step's factor on
  // `speed`, inverted axes. Zeroed by nxpointer_config = on, factor 1 after nxpointer_prefs(c, 1, 1, 0, 0).
  int gyro_off;
  float scale;
  int invert_x, invert_y;
} NxPointerConfig;

typedef struct {
  PadPointer pad;      // gravity, the gyro's zero, the raw place
  float x, y;          // the smoothed place, what is sent
  int started;         // x, y follow pad from the first step
} NxPointer;

#define NXPTR_DEFAULT_DEADZONE 1.0f
#define NXPTR_DEFAULT_SMOOTH 0.25f
#define NXPTR_STICK_DEAD 0.15f

static inline void nxpointer_reset(NxPointer *p) {
  memset(p, 0, sizeof *p);
  pad_pointer_reset(&p->pad);
}

// A number word within [lo, hi]; else `fallback` (unset, empty, junk or out of range).
static inline float nxpointer_number(const char *word, float lo, float hi, float fallback) {
  if (!word || !*word) return fallback;
  char *end = 0;
  float v = strtof(word, &end);
  if (end == word || *end || !(v >= lo && v <= hi)) return fallback;
  return v;
}

// ini_pointer: the player's POINTER_* bits (controllers.h: MOUSE 1, GYRO 2, STICK 4); ini_speed: gyro_speed;
// ini_recentre: the recenter button (pad_button_named, 0 = none). w_*: the words above (0 = unset).
static inline void nxpointer_config(NxPointerConfig *c, int ini_pointer, float ini_speed, uint32_t ini_recentre,
                                    const char *w_mode, const char *w_speed, const char *w_dead, const char *w_smooth,
                                    const char *w_recentre) {
  c->mode = ((ini_pointer & 2) ? NXPTR_GYRO : 0) | ((ini_pointer & 4) ? NXPTR_STICK : 0);
  if (!ini_pointer) c->mode = 0;
  else if (!c->mode) c->mode = NXPTR_GYRO;  // mouse only (the Mac's player 1 default without gyro): gyro here
  if (!w_mode || !*w_mode) c->mode = 0;  // off unless asked (the Mac's defaults give every player gyro)
  else {
    if (!strcmp(w_mode, "on")) {
    } else if (!strcmp(w_mode, "gyro")) c->mode = NXPTR_GYRO;
    else if (!strcmp(w_mode, "stick")) c->mode = NXPTR_STICK;
    else if (!strcmp(w_mode, "both")) c->mode = NXPTR_GYRO | NXPTR_STICK;
    else c->mode = 0;  // off, none, or a word it doesn't know
  }
  float speed = ini_speed > 0 ? ini_speed : 1.0f;
  c->speed = nxpointer_number(w_speed, 0.05f, 20.0f, speed);
  c->deadzone = nxpointer_number(w_dead, 0.0f, 30.0f, NXPTR_DEFAULT_DEADZONE);
  c->smooth = nxpointer_number(w_smooth, 0.0f, 0.95f, NXPTR_DEFAULT_SMOOTH);
  c->recentre = ini_recentre;
  if (w_recentre && *w_recentre) {  // none = no button; a name it doesn't know keeps the setting's
    uint32_t named = pad_button_named(w_recentre);
    if (!strcmp(w_recentre, "none")) c->recentre = 0;
    else if (named) c->recentre = named;
  }
  c->stick_dead = NXPTR_STICK_DEAD;
  c->gyro_off = 0, c->scale = 1, c->invert_x = c->invert_y = 0;
}

// The player's settings-screen choices over the config (each poll: they may change while the game runs).
static inline void nxpointer_prefs(NxPointerConfig *c, int gyro_on, float scale, int invert_x, int invert_y) {
  c->gyro_off = !gyro_on;
  c->scale = scale > 0 ? scale : 1;
  c->invert_x = invert_x, c->invert_y = invert_y;
}

// The speed for this sample: 0 inside the dead zone, then growing from 0 (turn - dead zone, as a share of the turn),
// so the pointer moves by (turn - dead zone) and never jumps at the edge.
static inline float nxpointer_turn_speed(const NxPointerConfig *c, const PadPointer *pad, const float gyro[3]) {
  float t0 = gyro[0] - pad->bias[0], t1 = gyro[1] - pad->bias[1], t2 = gyro[2] - pad->bias[2];
  float turn = sqrtf(t0 * t0 + t1 * t1 + t2 * t2);
  if (!(turn > c->deadzone)) return 0;
  return c->speed * (turn - c->deadzone) / turn;
}

// One poll, `seconds` after the last. accel / gyro: this poll's six-axis sample, or 0 when there is none.
// stick: the right stick (-1..1, +y up). pressed: PAD_* buttons newly down. Writes the place to out[2] and returns 1
// when the pointer is to be sent (mode on), else 0 (out untouched).
static inline int nxpointer_step(NxPointer *p, const NxPointerConfig *c, const float *accel, const float *gyro,
                                 const float stick[2], uint32_t pressed, float seconds, int sideways, float out[2]) {
  if (!c->mode) return 0;
  if (!(seconds > 0)) seconds = 0;
  if (seconds > 0.1f) seconds = 0.1f;  // a gap is not a turn (pad_pointer_update clamps the same)
  int sample = accel && gyro;
  if (sample) {
    // Gravity and the gyro's zero always follow the controller; only the speed says whether the pointer moves.
    float speed = (c->mode & NXPTR_GYRO) && !c->gyro_off ? nxpointer_turn_speed(c, &p->pad, gyro) * c->scale : 0;
    p->pad.invert_x = c->invert_x, p->pad.invert_y = c->invert_y;
    pad_pointer_update(&p->pad, accel, gyro, seconds, speed, sideways);
  }
  if ((c->mode & NXPTR_STICK) || !sample || c->gyro_off) {
    float sx = stick[0], sy = stick[1], length = sqrtf(sx * sx + sy * sy);
    if (length > c->stick_dead) {
      float keep = (length - c->stick_dead) / ((1 - c->stick_dead) * length);
      float moved[2] = {sx * keep, sy * keep};
      pad_pointer_stick(&p->pad, moved, seconds, c->speed);
    }
  }
  if (c->recentre && (pressed & c->recentre)) {
    pad_pointer_centre(&p->pad);
    p->x = p->y = 0;
    p->started = 1;
  }
  if (!p->started || c->smooth <= 0) {
    p->x = p->pad.x, p->y = p->pad.y;
    p->started = 1;
  } else {
    float take = 1 - powf(c->smooth, seconds * 60);  // frame-rate free: the same feel at any poll rate
    p->x += (p->pad.x - p->x) * take;
    p->y += (p->pad.y - p->y) * take;
  }
  out[0] = p->x, out[1] = p->y;
  return 1;
}
