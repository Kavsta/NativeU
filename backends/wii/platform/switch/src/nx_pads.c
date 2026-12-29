// Switch: Switch controllers as Wii Remotes (pads.h), through libnx's pad API and the
// SDL-free mapping in pad_map.c. Player 1 is the handheld or first controller.
//
// Held sideways, as some games play: the profile's `sideways` (controllers.ini) or a single
// Joy-Con turns the layout (pad_map.c). R shakes the remote, as on the Mac, unless the
// player's `buttons` (or the title's preset, NX_WII_CONTROLLERS_PRESET) say otherwise.
// TODO(switch): six-axis motion (hidGetSixAxisSensorStates) into pad_pointer_update and
// input_motion/input_gyro, for games that tilt or point; rumble (hidSendVibrationValues);
// players 2-4.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#include "../../../recomp/runtime/controllers.h"
#include "../../../recomp/runtime/input.h"
#include "../../../recomp/runtime/pad_map.h"
#include "../../../recomp/runtime/pads.h"
#include "nx_remote.h"
#include "nx_wii.h"

static PadState pad;
static uint32_t last_buttons, last_stick;
static int started;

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
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad);
  started = 1;
  nx_wii_log("controllers: libnx pads, player 1 = handheld or first controller");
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
static float script_stick[2];
static int script_stick_on;

static int pad_script_command(const char *command) {
  char verb[16], what[32];
  float x, y;
  if (sscanf(command, "pad stick %f %f", &x, &y) == 2) {
    script_stick[0] = x, script_stick[1] = y;
    script_stick_on = x != 0 || y != 0;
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
  nx_wii_log("input: %s%s", command, known ? "" : " (not known)");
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

void pads_poll(void) {
  if (!started) return;
  run_script();
  padUpdate(&pad);
  if (!padIsConnected(&pad)) return;
  int player = 0;
  const PlayerSettings *settings = controllers_player(player);
  Attachment attachment = input_attachment(player);
  uint32_t style = padGetStyleSet(&pad);
  int single_joycon = (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) != 0;
  int sideways = single_joycon || settings->sideways;
  PadLayout layout = pad_layout(attachment, sideways);
  PadInput state = {0};
  uint64_t held = padGetButtons(&pad);
  uint32_t scripted = script_held | script_pressed;
  // The exit combos, from the real buttons and a rig route's Plus / Up.
  uint64_t exit_keys = nx_remote_buttons(nx_exit_keys(held, (scripted & PAD_PLUS) != 0, (scripted & PAD_UP) != 0));
  state.buttons = nx_pad_buttons(held) | script_held | script_pressed;
  // HOME and Capture belong to the system; the Wii's HOME button is Minus + Plus together.
  if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) state.buttons = (state.buttons & ~(PAD_PLUS | PAD_MINUS)) | PAD_HOME;
  // Once Plus + D-pad Up are down together they are the exit's, not the game's, until let go.
  if (exit_keys & NX_KEY_PLUS) state.buttons &= ~PAD_PLUS;
  if (exit_keys & NX_KEY_UP) state.buttons &= ~PAD_UP;
  HidAnalogStickState left = padGetStickPos(&pad, 0), right = padGetStickPos(&pad, 1);
  state.left[0] = stick_axis(left.x), state.left[1] = stick_axis(left.y);  // libnx's y already grows up.
  state.right[0] = stick_axis(right.x), state.right[1] = stick_axis(right.y);
  if (script_stick_on) state.left[0] = script_stick[0], state.left[1] = script_stick[1];
  state.stick = last_stick = pad_stick_dpad(state.left[0], state.left[1], last_stick);
  state.triggers[0] = (held & HidNpadButton_ZL) ? 1.0f : 0.0f;
  state.triggers[1] = (held & HidNpadButton_ZR) ? 1.0f : 0.0f;
  uint32_t pressed = state.buttons & ~last_buttons;
  last_buttons = state.buttons;
  input_pad_buttons(player, pad_wii_buttons_mapped(&state, layout, &settings->buttons));
  if (layout == PAD_AS_CLASSIC) input_classic_sticks(player, state.left, state.right);
  else if (layout == PAD_AS_REMOTE) input_nunchuk_stick(player, state.left[0], state.left[1]);
  if (pressed & pad_shake_buttons(layout, &settings->buttons)) input_shake(player);
  input_pad_sampled(player);
}
