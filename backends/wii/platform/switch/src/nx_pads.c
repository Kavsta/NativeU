// SPDX-License-Identifier: MPL-2.0
// Switch: Switch controllers as Wii Remotes (pads.h), through libnx's pad API and the
// SDL-free mapping in pad_map.c. Player 1 is the handheld or first controller.
//
// Held sideways, as some games play: the profile's `sideways` (controllers.ini) or a single
// Joy-Con turns the layout (pad_map.c). R shakes the remote, as on the Mac, unless the
// player's `buttons` (or the title's preset, NX_WII_CONTROLLERS_PRESET) say otherwise.
// Six-axis motion (kirbyplay1230): libnx's sensor (handheld, Pro Controller, the right Joy-Con of a pair,
// or a single Joy-Con) through pad_from_nx_sixaxis into input_motion/input_gyro, as pads.c does on the
// Mac, so tilting the Switch tilts the remote (Kirby's tank in 2-1). Held sideways the remote's front is
// at the left, as the sideways D-pad has it; NX_WII_TILT_INVERT=1 puts it at the right (the Mac's turn,
// pad_remote_axes). NX_WII_MOTION=0 turns motion off (the remote then reads flat and still).
// (nxinput-1230) NX_PLAYERS=2..4: every controller its own player through nxplayers.h, the player assignment shared
// with swhd-base's Wii U runtime (connection order, stable slots, a single Joy-Con sideways, SL + SR splits a Joy-Con
// pair, L + R + Minus 1 s the controller applet); players 2-4 join their Wii Remotes (input_connect) as their
// controllers come and leave as they go. NX_PLAYERS=1 (default): the old single-controller path.
// (boomblox-switch-1231) The Wii Remote's pointer for games that point (nxpointer.h): every player's gyro (P1 through the
// sensor above; players 2-4 through their own controller's sensor, NX_PLAYERS > 1, which also gives them motion), the
// right stick when there is no sensor or NX_POINTER says stick, a recentre button; words NX_POINTER, NX_POINTER_SPEED,
// NX_POINTER_DEADZONE, NX_POINTER_SMOOTH, NX_POINTER_RECENTRE (nxpointer.h). A route's own `pointer` lines win.
// (boomblox-nxmeter-1231) [motion] throw = meter (the title's preset or controllers.ini): every player's throw button runs
// the power meter and letting go swings the remote, as pads.c on the Mac (nxmeter.h); hud.c draws the bar. Routes:
// "pad rstick <x> <y>" holds player 1's right stick (the pointer's), as "pad stick" the left.
// (boomblox-meterzones-0102) the settings screen (settings_menu.h, [menu] settings = on): the menu button held opens it,
// the game gets nothing while it is open; each player's gyro choices (gyro_prefs.h) go into their pointer each poll.
// Upright motion now goes through [motion] swing_gain / push_direction as on the Mac (it went straight before).
// TODO(switch): rumble (hidSendVibrationValues).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/controllers.h"
#include "../../../recomp/runtime/input.h"
#include "../../../recomp/runtime/pad_map.h"
#include "../../../recomp/runtime/pads.h"
#include "nx_dev.h"
#include "../../../recomp/runtime/gyro_prefs.h"
#include "../../../recomp/runtime/settings_menu.h"
#include "nx_remote.h"
#include "nx_wii.h"
#define NXPLAYERS_IMPLEMENTATION
#include "nxplayers.h"
#include "nxpointer.h"
#define NXMETER_LOG nx_wii_log
#include "nxmeter.h"

_Static_assert(NXP_A == HidNpadButton_A && NXP_DOWN == HidNpadButton_Down && NXP_RIGHT_SR == HidNpadButton_RightSR,
               "nxplayers' buttons are libnx's");
_Static_assert(NXP_STYLE_JOYRIGHT == HidNpadStyleTag_NpadJoyRight && NXP_STYLE_HANDHELD == HidNpadStyleTag_NpadHandheld,
               "nxplayers' styles are libnx's");
static NxpHost nxp;
static int nxp_players = 1;
static int nxp_joined[NXP_MAX_PLAYERS];
static Attachment nxp_saved_attachment[NXP_MAX_PLAYERS];
static int nxp_single_now[NXP_MAX_PLAYERS];
static int nxp_p1_motion = 1;  // player 1's controller is the handheld or No1 one (the sensors motion_sample reads)
static uint32_t nxp_last_stick[NXP_MAX_PLAYERS], nxp_last_buttons[NXP_MAX_PLAYERS];
static void nxp_log_line(void *user, const char *line) {
  (void)user;
  nx_wii_log("%s", line);
}

static PadState pad;
static uint32_t last_buttons, last_stick;
static int started;
static int shot_chord_on, shot_chord_held;  // NX_WII_SHOT_CHORD=1: Minus + D-pad Down takes a picture.

// ---- six-axis motion ----
static int motion_on = 1, motion_front_left = 1, motion_logged, motion_published, motion_scripted;
static uint64_t motion_retry_tick;  // A controller sensor that would not start is tried again after this.
static HidSixAxisSensorHandle motion_handles[2];  // [0] handheld, [1] the first controller's, for its style now.
static uint32_t motion_style;                      // The style motion_handles[1] was started for.
static int motion_handheld_started;
static PadPointer motion_pointer;
static float motion_accel[3], motion_gyro[3];  // (boomblox-switch-1231) player 1's sample this poll, for the pointer

// ---- the pointer (nxpointer.h) ----
static NxPointer pointers[NXP_MAX_PLAYERS];
static NxPointerConfig pointer_config[NXP_MAX_PLAYERS];
static uint64_t pointer_tick[NXP_MAX_PLAYERS];
static int pointer_scripted;
static int other_published[NXP_MAX_PLAYERS];
static PadPointer other_motion[NXP_MAX_PLAYERS];  // players 2-4: gravity + the gyro's zero, pointer or not (review 12-31)  // players 2-4: motion sent from their sensor
// Players 2-4's sensors (NX_PLAYERS > 1), by nxplayers' device: started for the style it had.
static HidSixAxisSensorHandle device_sensor[NXP_DEVICES];

// ---- the throw meter (nxmeter.h) ----
static NxMeter meters[NXP_MAX_PLAYERS];
static uint64_t meter_tick;
static float poll_seconds;  // since the last poll, by the system clock (the meter's sweep)
static uint32_t device_sensor_style[NXP_DEVICES];
// (boomblox-meterzones-0102) whether each player's controller gave a six-axis sample last poll (the settings screen's
// "No gyro" line), and gravity for [motion] swing_gain (as pads.c on the Mac), per player.
static int had_sample[NXP_MAX_PLAYERS];
static float swing_rest[NXP_MAX_PLAYERS][3];
static int swing_rest_known[NXP_MAX_PLAYERS];

// The remote's motion from a sample in SDL's axes: upright, through [motion] swing_gain / push_direction as the Mac does
// (a push becomes a chop for Boom Blox's throws); sideways as before (pad_remote_axes_front_left).
static void swing_remote(int player, const float accel[3], int sideways, float remote[3]) {
  const MotionSettings *motion = controllers_motion();
  pad_rest_update(swing_rest[player], &swing_rest_known[player], accel, (float)pads_wait_seconds());
  if (sideways) pad_remote_axes_front_left(accel, sideways, motion_front_left, remote);
  else pad_swing_motion(accel, swing_rest_known[player] ? swing_rest[player] : 0, motion->swing_gain, motion->push, 0, remote);
}
static uint64_t device_sensor_retry[NXP_DEVICES];

static int word_is(const char *name, const char *value) {
  const char *word = getenv(name);
  return word && !strcmp(word, value);
}

// The first controller's sensor for its style: a pair's right Joy-Con (pads.c takes the same one).
static int start_controller_sensor(uint32_t style) {
  HidSixAxisSensorHandle handles[2];
  HidNpadStyleTag tag = (style & HidNpadStyleTag_NpadFullKey) ? HidNpadStyleTag_NpadFullKey
                        : (style & HidNpadStyleTag_NpadJoyDual) ? HidNpadStyleTag_NpadJoyDual
                        : (style & HidNpadStyleTag_NpadJoyLeft) ? HidNpadStyleTag_NpadJoyLeft
                        : (style & HidNpadStyleTag_NpadJoyRight) ? HidNpadStyleTag_NpadJoyRight : 0;
  if (!tag) return 0;
  int count = tag == HidNpadStyleTag_NpadJoyDual ? 2 : 1;
  if (R_FAILED(hidGetSixAxisSensorHandles(handles, count, HidNpadIdType_No1, tag))) return 0;
  motion_handles[1] = handles[count - 1];
  return R_SUCCEEDED(hidStartSixAxisSensor(motion_handles[1]));
}

static void motion_start(void) {
  motion_on = !word_is("NX_WII_MOTION", "0");
  motion_front_left = !word_is("NX_WII_TILT_INVERT", "1");
  pad_pointer_reset(&motion_pointer);
  if (!motion_on) {
    nx_wii_log("controllers: motion off (NX_WII_MOTION=0): the remote reads flat and still");
    return;
  }
  if (R_SUCCEEDED(hidGetSixAxisSensorHandles(&motion_handles[0], 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld)))
    motion_handheld_started = R_SUCCEEDED(hidStartSixAxisSensor(motion_handles[0]));
  nx_wii_log("controllers: six-axis motion on (handheld sensor %s), sideways front at the %s (NX_WII_TILT_INVERT=1 swaps)",
             motion_handheld_started ? "started" : "NOT started", motion_front_left ? "left" : "right");
}

// The newest sample of the controller in use, into the player's remote. 0 when there is none.
static int motion_sample(int player, int sideways);
static int motion_poll(int player, int sideways) {
  if (!motion_on || motion_scripted) return 0;  // A route's own motion lines win (input.c's accel/roll/gyro).
  // (nxinput-1230) nxp_p1_motion: P1 on No2+, no sensor read here: flat and still below, not the last tilt (review 12-30).
  if (nxp_p1_motion && motion_sample(player, sideways)) return motion_published = 1;
  if (motion_published) {  // Lost (controller changed, sensor gone): flat and still, not the last tilt.
    motion_published = 0;
    input_motion(player, (const float[3]){0, 0, 1}, 0);
    input_gyro(player, (const float[3]){0, 0, 0});
  }
  return 0;
}

static int motion_sample(int player, int sideways) {
  HidSixAxisSensorHandle handle;
  // (nxinput-1230, review 12-30) NX_PLAYERS > 1: player 1's own controller, not whatever else sits on handheld / No1
  if (nxp_players > 1 ? nxp.core.players[0].device == NXP_HANDHELD : padIsHandheld(&pad)) {
    if (!motion_handheld_started) return 0;
    handle = motion_handles[0];
  } else {
    uint32_t style = (nxp_players > 1 ? nxp.core.players[0].style : padGetStyleSet(&pad)) & ~(uint32_t)HidNpadStyleTag_NpadHandheld;
    // A single Joy-Con's sensor axes are its own, not turned for the sideways grip: not mapped yet
    // (unchecked on hardware), so it reads flat rather than tilting the wrong way.
    if (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) return 0;
    if (style != motion_style) {
      if (motion_style) hidStopSixAxisSensor(motion_handles[1]);
      motion_style = 0;
      uint64_t now = armGetSystemTick();
      if (now < motion_retry_tick) return 0;
      if (!start_controller_sensor(style)) {
        motion_retry_tick = now + armNsToTicks(2000000000ull);  // Every 2 s, not every poll.
        return 0;
      }
      motion_style = style;
    }
    handle = motion_handles[1];
  }
  HidSixAxisSensorState state;
  if (hidGetSixAxisSensorStates(handle, &state, 1) < 1 || !(state.attributes & HidSixAxisSensorAttribute_IsConnected)) return 0;
  float pull = state.acceleration.x * state.acceleration.x + state.acceleration.y * state.acceleration.y +
               state.acceleration.z * state.acceleration.z;
  if (pull < 0.01f) return 0;  // All zeros (no sensor, an emulator without motion): not a free fall.
  float nx_accel[3] = {state.acceleration.x, state.acceleration.y, state.acceleration.z};
  float nx_turns[3] = {state.angular_velocity.x, state.angular_velocity.y, state.angular_velocity.z};
  float accel[3], gyro[3], remote[3], turn[3], turn_remote[3];
  pad_from_nx_sixaxis(nx_accel, nx_turns, accel, gyro);
  if (!motion_logged && (accel[0] != 0 || accel[1] != 0 || accel[2] != 0)) {
    motion_logged = 1;
    nx_wii_log("controllers: first six-axis sample: %.2f %.2f %.2f g, %.1f %.1f %.1f deg/s (SDL axes)", accel[0], accel[1], accel[2],
               gyro[0], gyro[1], gyro[2]);
  }
  // Gravity, smoothed, for the remote's roll; the gyro's zero while still (pad_map.c).
  pad_pointer_update(&motion_pointer, accel, gyro, (float)pads_wait_seconds(), 1, sideways);
  memcpy(motion_accel, accel, sizeof motion_accel), memcpy(motion_gyro, gyro, sizeof motion_gyro);
  swing_remote(player, accel, sideways, remote);
  float roll = pad_roll(&motion_pointer, sideways);
  input_motion(player, remote, sideways && motion_front_left ? -roll : roll);
  for (int i = 0; i < 3; i++) turn[i] = gyro[i] - motion_pointer.bias[i];
  pad_remote_axes_front_left(turn, sideways, motion_front_left, turn_remote);
  input_gyro(player, turn_remote);
  return 1;
}

static void pointer_start(void) {
  for (int player = 0; player < NXP_MAX_PLAYERS; player++) {
    const PlayerSettings *settings = controllers_player(player);
    nxpointer_reset(&pointers[player]);
    nxpointer_config(&pointer_config[player], settings->pointer, settings->gyro_speed, pad_button_named(settings->recenter),
                     getenv("NX_POINTER"), getenv("NX_POINTER_SPEED"), getenv("NX_POINTER_DEADZONE"), getenv("NX_POINTER_SMOOTH"),
                     getenv("NX_POINTER_RECENTRE"));
  }
  const NxPointerConfig *c = &pointer_config[0];
  nx_wii_log("controllers: pointer %s%s%s (P1), speed %.2f, dead zone %.1f deg/s, smoothing %.2f, recentre %s; the right stick "
             "moves it when a poll has no six-axis sample (NX_POINTER, NX_POINTER_SPEED / _DEADZONE / _SMOOTH / _RECENTRE)",
             c->mode ? "" : "off", (c->mode & NXPTR_GYRO) ? "gyro" : "", (c->mode & NXPTR_STICK) ? "+stick" : "", c->speed,
             c->deadzone, c->smooth, c->recentre ? "on" : "none");
}

// The player's pointer this poll (accel / gyro: the sample, or 0), sent unless a route points by itself.
static void pointer_poll(int player, const float *accel, const float *gyro, const float right[2], uint32_t pressed,
                         int sideways, PadLayout layout) {
  if (pointer_scripted || layout == PAD_AS_CLASSIC) return;  // a Classic Controller has no pointer; its right stick is its own
  uint64_t now = armGetSystemTick();
  float seconds = pointer_tick[player] ? (float)armTicksToNs(now - pointer_tick[player]) / 1e9f : 0;
  pointer_tick[player] = now;
  float out[2];
  GyroPref pref = gyro_prefs_player(player);  // the settings screen's choices, live
  nxpointer_prefs(&pointer_config[player], pref.on, gyro_prefs_scale(pref.sensitivity), pref.invert_x, pref.invert_y);
  if (nxpointer_step(&pointers[player], &pointer_config[player], accel, gyro, right, pressed, seconds, sideways, out))
    input_pointer(player, out[0], out[1]);
}

// Starts device d's sensor for its style (a pair: the right Joy-Con's, as for player 1); retried every 2 s if it won't.
static int other_sensor_start(int d, HidNpadStyleTag tag) {
  if (device_sensor_style[d]) hidStopSixAxisSensor(device_sensor[d]);
  device_sensor_style[d] = 0;
  uint64_t now = armGetSystemTick();
  if (now < device_sensor_retry[d]) return 0;
  HidSixAxisSensorHandle handles[2];
  int count = tag == HidNpadStyleTag_NpadJoyDual ? 2 : 1;
  if (R_FAILED(hidGetSixAxisSensorHandles(handles, count, nxp_npad_id(d), tag)) || R_FAILED(hidStartSixAxisSensor(handles[count - 1]))) {
    device_sensor_retry[d] = now + armNsToTicks(2000000000ull);
    return 0;
  }
  device_sensor[d] = handles[count - 1];
  device_sensor_style[d] = (uint32_t)tag;
  return 1;
}

// Players 2-4's six-axis sample (NX_PLAYERS > 1): their own controller's sensor, as motion_sample reads player 1's.
// 0 when there is none (a single Joy-Con: its axes are not turned for the sideways grip, as for player 1).
static int other_sample(const NxpPlayer *p, float accel[3], float gyro[3]) {
  int d = p->device;
  if (!motion_on || d < 0 || d >= NXP_DEVICES || d > NXP_HANDHELD) return 0;
  uint32_t style = p->style;
  HidNpadStyleTag tag = (style & HidNpadStyleTag_NpadFullKey) ? HidNpadStyleTag_NpadFullKey
                        : (style & HidNpadStyleTag_NpadJoyDual) ? HidNpadStyleTag_NpadJoyDual : 0;
  HidSixAxisSensorHandle handle;
  if (d == NXP_HANDHELD) {  // the console's own sensor: motion_start's, started once and never stopped (P1 may use it too)
    if (!motion_handheld_started) return 0;
    handle = motion_handles[0];
  } else if (!tag) {
    return 0;
  } else {
    if (device_sensor_style[d] != (uint32_t)tag && !other_sensor_start(d, tag)) return 0;
    handle = device_sensor[d];
  }
  HidSixAxisSensorState state;
  if (hidGetSixAxisSensorStates(handle, &state, 1) < 1 || !(state.attributes & HidSixAxisSensorAttribute_IsConnected))
    return 0;
  float pull = state.acceleration.x * state.acceleration.x + state.acceleration.y * state.acceleration.y +
               state.acceleration.z * state.acceleration.z;
  if (pull < 0.01f) return 0;
  float nx_accel[3] = {state.acceleration.x, state.acceleration.y, state.acceleration.z};
  float nx_turns[3] = {state.angular_velocity.x, state.angular_velocity.y, state.angular_velocity.z};
  pad_from_nx_sixaxis(nx_accel, nx_turns, accel, gyro);
  return 1;
}

// libnx's buttons, by where they sit, as pad_map.h names them.
uint32_t nx_pad_buttons(uint64_t held) {
  static const struct { uint64_t nx; uint32_t pad; } pairs[] = {
    {HidNpadButton_A, PAD_A}, {HidNpadButton_B, PAD_B}, {HidNpadButton_X, PAD_X}, {HidNpadButton_Y, PAD_Y},
    {HidNpadButton_L, PAD_L}, {HidNpadButton_R, PAD_R}, {HidNpadButton_ZL, PAD_ZL}, {HidNpadButton_ZR, PAD_ZR},
    {HidNpadButton_Plus, PAD_PLUS}, {HidNpadButton_Minus, PAD_MINUS}, {HidNpadButton_StickL, PAD_LEFT_STICK},
    {HidNpadButton_StickR, PAD_RIGHT_STICK}, {HidNpadButton_Up, PAD_UP}, {HidNpadButton_Down, PAD_DOWN},
    {HidNpadButton_Left, PAD_LEFT}, {HidNpadButton_Right, PAD_RIGHT},
    // A single Joy-Con held sideways: its SL/SR are its shoulders.
    {HidNpadButton_LeftSL | HidNpadButton_RightSL, PAD_L}, {HidNpadButton_LeftSR | HidNpadButton_RightSR, PAD_R},
  };
  uint32_t out = 0;
  for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) {
    if (held & pairs[i].nx) out |= pairs[i].pad;
  }
  return out;
}

static float stick_axis(int32_t value) { return (float)value / (float)JOYSTICK_MAX; }

void pads_start(void) {
  nxp_players = nxp_players_word(getenv("NX_PLAYERS"));
  if (nxp_players > 1) {
    nxp_host_start(&nxp, nxp_players);
    nx_wii_log("controllers: NX_PLAYERS=%d: each controller its own player (single Joy-Cons sideways%s); SL + SR on a Joy-Con pair "
               "splits it (a pair taken off splits by itself%s), L + R + Minus 1 s opens the controller applet%s",
               nxp_players, nxp.core.rotate_single ? "" : ", NX_JOY_ROTATE=0: unturned", nxp.core.auto_split ? "" : ": NX_JOY_AUTOSPLIT=0, off", nxp.synth ? "; NX_P2_SYNTH=1: scripted P2" : "");
  } else {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  }
  padInitializeDefault(&pad);
  started = 1;
  nx_wii_log("controllers: libnx pads, player 1 = handheld or first controller");
  motion_start();
  pointer_start();
  nxmeter_join_log(0, controllers_motion());
  const char *chord = nx_wii_dev_word("NX_WII_SHOT_CHORD");  // Dev builds only (nx_dev.h).
  shot_chord_on = chord && !strcmp(chord, "1");
  if (shot_chord_on) nx_wii_log("controllers: Minus + D-pad Down takes a picture (NX_WII_SHOT_CHORD=1, up to %d a run)", NX_WII_SHOT_CHORD_MAX);
}

double pads_wait_seconds(void) { return 0.004; }

int pads_command(const char *line) {
  (void)line;
  return 0;  // TODO(switch): virtual pads for scripted routes (pads.c's "pad ..." lines).
}

// NX_WII_INPUT: a scripted route (nx_wii_input_due), for rig and hardware runs nobody plays.
static uint64_t start_tick;
static double script_done;

// "pad press <button>" (for 0.2 s), "pad hold <button>", "pad release <button>" and
// "pad stick <x> <y>" work the controller itself, through the player's mapping, as a person
// would; other commands are the Wii's (input.c).
static uint32_t script_held, script_pressed;
static double script_press_until, script_now;
static float script_stick[2], script_rstick[2];
static int script_stick_on, script_rstick_on;

static int pad_script_command(const char *command) {
  char verb[16], what[32];
  float x, y;
  if (sscanf(command, "pad stick %f %f", &x, &y) == 2) {
    script_stick[0] = x, script_stick[1] = y;
    script_stick_on = x != 0 || y != 0;
    return 1;
  }
  if (sscanf(command, "pad rstick %f %f", &x, &y) == 2) {
    script_rstick[0] = x, script_rstick[1] = y;
    script_rstick_on = x != 0 || y != 0;
    return 1;
  }
  if (sscanf(command, "pad %15s %31s", verb, what) != 2) return 0;
  uint32_t button = pad_button_named(what);
  if (!button) return 0;
  if (!strcmp(verb, "press")) script_pressed |= button, script_press_until = script_now + 0.2;
  else if (!strcmp(verb, "hold")) script_held |= button;
  else if (!strcmp(verb, "release")) script_held &= ~button;
  else return 0;
  return 1;
}

static void run_script_command(const char *command, void *user) {
  (void)user;
  int known = !strncmp(command, "pad ", 4) ? pad_script_command(command) : input_run_command(command);
  const char *bare = command;  // input.c's "pN " prefix (a route for another player)
  int skipped = 0, number;
  if (sscanf(command, " p%d %n", &number, &skipped) == 1 && skipped) bare = command + skipped;
  if (known && !strncmp(bare, "pointer", 7)) pointer_scripted = 1;
  if (known && bare != command && (!strncmp(bare, "accel", 5) || !strncmp(bare, "roll", 4) || !strncmp(bare, "gyro", 4) ||
                                   !strncmp(bare, "motion", 6)))
    motion_scripted = 1;
  if (known && (!strncmp(command, "accel", 5) || !strncmp(command, "roll", 4) || !strncmp(command, "gyro", 4) || !strncmp(command, "motion", 6)))
    motion_scripted = 1;
  nx_wii_log_soon("input: %s%s", command, known ? "" : " (not known)");  // The game's pad read: no SD write here.
}

// NX_WII_INPUT and the route file NX_WII_INPUT_FILE (a plain name: the arm's folder; one entry a line,
// '#' comments), split once: entries timed from the start, and those whose time starts with 'm',
// timed from the level mark (NX_WII_MARK_FILE, nx_remote.h).
static char *from_start, *from_mark;
static double mark_done = -1;
static int script_read;

static void read_script(void) {
  script_read = 1;
  const char *words = getenv("NX_WII_INPUT"), *file = getenv("NX_WII_INPUT_FILE");
  size_t size = (words ? strlen(words) : 0) + 2;
  char *file_text = 0;
  if (file && *file) {
    char path[300];
    NxRemoteArgs remote;
    nx_remote_args(&remote);
    if (!strchr(file, '/') && remote.remote) snprintf(path, sizeof path, NX_REMOTE_ARMS "%s/%s", remote.arm, file);
    else snprintf(path, sizeof path, "%s", file);
    FILE *in = fopen(path, "rb");
    if (in) {
      file_text = calloc(1, 64 << 10);
      if (file_text && fread(file_text, 1, (64 << 10) - 1, in) == (64 << 10) - 1 && fgetc(in) != EOF)
        nx_wii_log("input: route file %s is over 64 KiB: only its start is used", path);
      fclose(in);
    }
    nx_wii_log("input: route file %s %s", path, file_text ? "read" : "NOT READABLE");
    if (file_text) size += strlen(file_text);
  }
  char *all = calloc(1, size), *start = calloc(1, size), *mark = calloc(1, size);
  if (!all || !start || !mark) return;
  snprintf(all, size, "%s%s%s", words ? words : "", words && file_text ? "\n" : "", file_text ? file_text : "");
  int entries = nx_remote_route_split(all, start, size, mark, size);
  free(all);
  free(file_text);
  from_start = *start ? start : 0, from_mark = *mark ? mark : 0;
  if (entries) nx_wii_log("input: %d route entries (%s from the start, %s from the level mark)", entries, from_start ? "some" : "none",
                          from_mark ? "some" : "none");
}

static void run_script(void) {
  if (!script_read) read_script();
  if (!from_start && !from_mark) return;
  if (!start_tick) start_tick = armGetSystemTick();
  double now = (double)(armGetSystemTick() - start_tick) / (double)armGetSystemTickFreq();
  script_now = now;
  if (from_start) nx_wii_input_due(from_start, script_done, now, run_script_command, 0);
  script_done = now;
  double since_mark = nx_remote_mark_seconds();
  if (from_mark && since_mark >= 0) {
    nx_wii_input_due(from_mark, mark_done, since_mark, run_script_command, 0);
    mark_done = since_mark;
  }
  if (script_pressed && now >= script_press_until) script_pressed = 0;
}

// (nxinput-1230) a player's buttons let go and sticks centred (leaving, the applet); the next press counts as one
static void nxp_release(int player) {
  static const float centre[2] = {0, 0};
  input_pad_buttons(player, 0);
  input_classic_sticks(player, centre, centre);
  input_nunchuk_stick(player, 0, 0);
  if (player > 0) nxp_last_buttons[player] = 0, nxp_last_stick[player] = 0;
  nxmeter_leave(&meters[player], player);  // (boomblox-nxmeter-1231) no bar left up, no throw from the old hold
  settings_menu_leave(player);
  had_sample[player] = 0, swing_rest_known[player] = 0;
}

// (nxinput-1230) players 2-4: join / leave with their controllers; buttons and sticks through the player's mapping
// (pad_map.c), as player 1's; motion stays flat for them.
static void other_players(void) {
  for (int player = 1; player < nxp_players; player++) {
    const NxpPlayer *p = &nxp.core.players[player];
    if (p->connected != nxp_joined[player]) {
      nxp_joined[player] = p->connected;
      if (!p->connected) nxp_release(player);
      // (review 12-31) a new controller: no place, gravity or gyro zero carried over from the last one
      nxpointer_reset(&pointers[player]), pad_pointer_reset(&other_motion[player]), pointer_tick[player] = 0;
      input_connect(player, p->connected);
      nx_wii_log("controllers: player %d %s", player + 1, p->connected ? nxp_style_name(p->style) : "left");
      if (p->connected) nxmeter_join_log(player, controllers_motion());
    }
    if (!p->connected) continue;
    // a single Joy-Con is a bare remote held sideways: nothing plugged in while it is (the player's own setting back after)
    if (p->single != nxp_single_now[player]) {
      if (p->single) nxp_saved_attachment[player] = input_attachment(player), input_attach(player, ATTACHMENT_NONE);
      else input_attach(player, nxp_saved_attachment[player]);
      nxp_single_now[player] = p->single;
    }
    const PlayerSettings *settings = controllers_player(player);
    int sideways = p->single || settings->sideways;
    PadLayout layout = pad_layout(input_attachment(player), sideways);
    PadInput state = {0};
    state.buttons = nx_pad_buttons(p->buttons);
    state.left[0] = p->lx, state.left[1] = p->ly, state.right[0] = p->rx, state.right[1] = p->ry;
    state.stick = nxp_last_stick[player] = pad_stick_dpad(state.left[0], state.left[1], nxp_last_stick[player]);
    state.triggers[0] = (p->buttons & NXP_ZL) ? 1.0f : 0.0f;
    state.triggers[1] = (p->buttons & NXP_ZR) ? 1.0f : 0.0f;
    // (boomblox-meterzones-0102) the screen open: a meter being charged is dropped, never thrown (review)
    if (settings_menu_filter_pad(player, &state, poll_seconds, had_sample[player])) nxmeter_leave(&meters[player], player);
    uint32_t pressed = state.buttons & ~nxp_last_buttons[player];
    nxp_last_buttons[player] = state.buttons;
    uint32_t throw_button;
    input_pad_buttons(player, nxmeter_poll(&meters[player], player, controllers_motion(), &state, layout, &settings->buttons,
                                           poll_seconds, &throw_button));
    if (layout == PAD_AS_CLASSIC) input_classic_sticks(player, state.left, state.right);
    else if (layout == PAD_AS_REMOTE) input_nunchuk_stick(player, state.left[0], state.left[1]);
    if (pressed & pad_shake_buttons(layout, &settings->buttons) & ~throw_button) input_shake(player);
    // (boomblox-switch-1231) their own sensor: motion (was flat) and the pointer; gravity / the gyro's zero from the pointer's
    float accel[3], gyro[3];
    int sample = !motion_scripted && other_sample(p, accel, gyro);
    had_sample[player] = sample;
    pointer_poll(player, sample ? accel : 0, sample ? gyro : 0, state.right, pressed, sideways, layout);
    if (sample) pad_pointer_update(&other_motion[player], accel, gyro, (float)pads_wait_seconds(), 1, sideways);
    if (!sample && !motion_scripted && other_published[player]) {  // lost (controller changed, sensor gone): flat and still, not the last tilt
      other_published[player] = 0;
      input_motion(player, (const float[3]){0, 0, 1}, 0);
      input_gyro(player, (const float[3]){0, 0, 0});
    }
    if (sample) {
      other_published[player] = 1;
      float remote[3], turn[3], turn_remote[3];
      const PadPointer *pp = &other_motion[player];
      swing_remote(player, accel, sideways, remote);
      float roll = pad_roll(pp, sideways);
      input_motion(player, remote, sideways && motion_front_left ? -roll : roll);
      for (int i = 0; i < 3; i++) turn[i] = gyro[i] - pp->bias[i];
      pad_remote_axes_front_left(turn, sideways, motion_front_left, turn_remote);
      input_gyro(player, turn_remote);
    }
    input_pad_sampled(player);
  }
}

// (nxinput-1230) the exit, any thread (also after a crash: hid's own calls only): NX_PLAYERS > 1 puts the Joy-Cons'
// assignment and hold type back as the console had them (nxplayers.h nxp_host_stop). Once; nothing with NX_PLAYERS=1.
void nx_pads_stop(void) {
  if (nxp_players > 1) nxp_host_stop(&nxp, nxp_log_line, 0);
}
// The same from a crash / abort / the last way out: no log (stdio's lock may be held by the thread that crashed).
void nx_pads_stop_quiet(void) {
  if (nxp_players > 1) nxp_host_stop(&nxp, 0, 0);
}

static void poll_players(void);
void pads_poll(void) {
  if (!started) return;
  uint64_t now = armGetSystemTick();
  poll_seconds = meter_tick ? (float)armTicksToNs(now - meter_tick) / 1e9f : 0;
  meter_tick = now;
  poll_players();
  throw_meter_hint_tick(poll_seconds);  // once a poll, after every player offered the meter or didn't
  settings_menu_tick(poll_seconds);
}

static void poll_players(void) {
  run_script();
  padUpdate(&pad);
  const NxpPlayer *p1 = 0;
  uint64_t others_held = 0;
  if (nxp_players > 1) {
    NxpAction act = nxp_host_poll(&nxp, nxp_log_line, 0);
    if (act.kind == NXP_ACT_APPLET) {  // it blocks this thread: nobody holds anything meanwhile
      for (int i = 0; i < nxp_players; i++) nxp_release(i);
      nxp_host_act(&nxp, act, nxp_log_line, 0);
      return;
    }
    nxp_host_act(&nxp, act, nxp_log_line, 0);
    other_players();
    p1 = &nxp.core.players[0];
    nxp_p1_motion = p1->device == NXP_HANDHELD || p1->device == 0;
    // (review 12-30) the exit combos from every player's buttons: player 1 may be away, or a single Joy-Con
    for (int i = 1; i < nxp_players; i++) others_held |= nxp.core.players[i].buttons;
    static int p1_was = 1;
    if (!p1->connected) {
      if (p1_was) nxp_release(0);  // let go of what player 1 held, sticks centred
      p1_was = 0;
      uint32_t scripted = script_held | script_pressed;
      (void)nx_remote_buttons(nx_exit_keys(others_held, (scripted & PAD_PLUS) != 0, (scripted & PAD_UP) != 0));
      return;
    }
    p1_was = 1;
    if (p1->single != nxp_single_now[0]) {
      if (p1->single) nxp_saved_attachment[0] = input_attachment(0), input_attach(0, ATTACHMENT_NONE);
      else input_attach(0, nxp_saved_attachment[0]);
      nxp_single_now[0] = p1->single;
    }
  } else if (!padIsConnected(&pad)) {
    if (meters[0].meter.held || meters[0].meter.shown_for > 0) {  // gone mid-throw: the meter's A let go too (review)
      nxmeter_leave(&meters[0], 0);
      input_pad_buttons(0, 0);
    }
    settings_menu_leave(0);
    return;
  }
  int player = 0;
  const PlayerSettings *settings = controllers_player(player);
  Attachment attachment = input_attachment(player);
  uint32_t style = padGetStyleSet(&pad);
  int single_joycon = p1 ? p1->single : (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) != 0;
  int sideways = single_joycon || settings->sideways;
  PadLayout layout = pad_layout(attachment, sideways);
  PadInput state = {0};
  uint64_t held = p1 ? p1->buttons : padGetButtons(&pad);
  uint32_t scripted = script_held | script_pressed;
  // The exit combos, from the real buttons and a rig route's Plus / Up.
  uint64_t exit_keys = nx_remote_buttons(nx_exit_keys(held | others_held, (scripted & PAD_PLUS) != 0, (scripted & PAD_UP) != 0));
  state.buttons = nx_pad_buttons(held) | script_held | script_pressed;
  // HOME and Capture belong to the system; the Wii's HOME button is Minus + Plus together.
  if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) state.buttons = (state.buttons & ~(PAD_PLUS | PAD_MINUS)) | PAD_HOME;
  // Once Plus + D-pad Up are down together they are the exit's, not the game's, until let go.
  if (exit_keys & NX_KEY_PLUS) state.buttons &= ~PAD_PLUS;
  if (exit_keys & NX_KEY_UP) state.buttons &= ~PAD_UP;
  // The picture chord: a shot the moment both are down; neither reaches the game while both are held.
  if (nx_wii_shot_chord(shot_chord_on, state.buttons, &shot_chord_held) && !nx_wii_shot_request())
    nx_wii_log("shot: the run's %d chord pictures are taken already", NX_WII_SHOT_CHORD_MAX);
  // Each of the two stays the chord's until it is let go, so letting one go first gives the game no press.
  static uint32_t chord_masked;
  if (shot_chord_held) chord_masked = PAD_MINUS | PAD_DOWN;
  chord_masked &= state.buttons;
  state.buttons &= ~chord_masked;
  HidAnalogStickState left = padGetStickPos(&pad, 0), right = padGetStickPos(&pad, 1);
  state.left[0] = stick_axis(left.x), state.left[1] = stick_axis(left.y);  // libnx's y already grows up.
  state.right[0] = stick_axis(right.x), state.right[1] = stick_axis(right.y);
  if (p1) state.left[0] = p1->lx, state.left[1] = p1->ly, state.right[0] = p1->rx, state.right[1] = p1->ry;
  if (script_stick_on) state.left[0] = script_stick[0], state.left[1] = script_stick[1];
  if (script_rstick_on) state.right[0] = script_rstick[0], state.right[1] = script_rstick[1];
  state.stick = last_stick = pad_stick_dpad(state.left[0], state.left[1], last_stick);
  state.triggers[0] = (held & HidNpadButton_ZL) ? 1.0f : 0.0f;
  state.triggers[1] = (held & HidNpadButton_ZR) ? 1.0f : 0.0f;
  if (settings_menu_filter_pad(player, &state, poll_seconds, had_sample[0])) nxmeter_leave(&meters[0], player);  // (boomblox-meterzones-0102)
  uint32_t pressed = state.buttons & ~last_buttons;
  last_buttons = state.buttons;
  uint32_t throw_button;
  input_pad_buttons(player, nxmeter_poll(&meters[0], player, controllers_motion(), &state, layout, &settings->buttons,
                                         poll_seconds, &throw_button));
  if (layout == PAD_AS_CLASSIC) input_classic_sticks(player, state.left, state.right);
  else if (layout == PAD_AS_REMOTE) input_nunchuk_stick(player, state.left[0], state.left[1]);
  if (pressed & pad_shake_buttons(layout, &settings->buttons) & ~throw_button) input_shake(player);
  int sampled = motion_poll(player, sideways);
  had_sample[0] = sampled;
  pointer_poll(player, sampled ? motion_accel : 0, sampled ? motion_gyro : 0, state.right, pressed, sideways, layout);
  input_pad_sampled(player);
}
