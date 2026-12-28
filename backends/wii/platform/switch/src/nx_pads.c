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

static void run_script(void) {
  const char *script = getenv("NX_WII_INPUT");
  if (!script) return;
  if (!start_tick) start_tick = armGetSystemTick();
  double now = (double)(armGetSystemTick() - start_tick) / (double)armGetSystemTickFreq();
  script_now = now;
  nx_wii_input_due(script, script_done, now, run_script_command, 0);
  script_done = now;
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
  state.buttons = nx_pad_buttons(held) | script_held | script_pressed;
  // HOME and Capture belong to the system; the Wii's HOME button is Minus + Plus together.
  if ((held & HidNpadButton_Plus) && (held & HidNpadButton_Minus)) state.buttons = (state.buttons & ~(PAD_PLUS | PAD_MINUS)) | PAD_HOME;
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
