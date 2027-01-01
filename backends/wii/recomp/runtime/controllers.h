// The console's controller settings: controllers.ini in the console folder (beside the
// program without one), or the file WII_RECOMP_CONTROLLERS names. The console writes it
// with every setting at its default, commented out, the first time it runs, so there's
// nothing to set up; a line with a mistake stops the console and says which line.
#pragma once
#include <stddef.h>
#include "input.h"
#include "pad_map.h"
#include "swing.h"
#include "settings_menu.h"

enum { SOURCE_KEYBOARD = 1, SOURCE_MOUSE = 2, SOURCE_PAD = 4 };
enum { POINTER_MOUSE = 1, POINTER_GYRO = 2, POINTER_STICK = 4 };

typedef struct {
  int sources;          // SOURCE_*: what drives this player.
  char pad[64];         // A controller kept for this player, by serial number, or "" for the next one.
  Attachment attachment;
  int motionplus;       // A Wii MotionPlus between the remote and its attachment.
  int sideways;         // A controller held sideways, as a Wii Remote alone is in some games.
  int pointer;          // POINTER_*: what moves the pointer.
  float gyro_speed;
  char recenter[16];    // The controller button that brings the pointer back to the middle.
  PadButtonMap buttons; // The player's own buttons (pad_map.h), over the layout's.
} PlayerSettings;

// The keyboard's controls, each bound to keys in [keys].
typedef enum {
  KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_A, KEY_B, KEY_ONE, KEY_TWO, KEY_PLUS, KEY_MINUS, KEY_HOME,
  KEY_L, KEY_R, KEY_ZL, KEY_ZR, KEY_C, KEY_Z,
  KEY_STICK_UP, KEY_STICK_DOWN, KEY_STICK_LEFT, KEY_STICK_RIGHT,
  KEY_SHAKE, KEY_NEXT_ATTACHMENT, KEY_MOTIONPLUS, KEY_BOARD, KEY_LEAN_LEFT, KEY_LEAN_RIGHT, KEY_LEAN_FORWARD, KEY_LEAN_BACK,
  KEY_CONTROLS,
} KeyControl;

// Reads the file, writing it first if it isn't there, and sets the players up. Stops the
// console on a mistake.
void controllers_start(void);
// Back to every default, then the settings in `text`. Returns 0, or the line that's wrong
// with why in `error`. For tests, and used by controllers_start.
int controllers_load_text(const char *text, char *error, size_t error_bytes);
const char *controllers_default_text(void);
enum { CONTROLLERS_ACROSS_LINES = -1000000 };  // A mistake across lines (only one keyboard...).
// A title's preset (the same format) under the file: defaults, then `preset`, then `text`.
// Returns 0, or the line that's wrong (negative: the preset's line) with why in `error`.
int controllers_load_layers(const char *preset, const char *text, char *error, size_t error_bytes);
// The preset built into the program, or 0 (a build option; weak).
extern const char *controllers_preset;

const PlayerSettings *controllers_player(int player);
int controllers_keyboard_player(void);  // Which player the keyboard drives, or -1.
int controllers_mouse_player(void);
int controllers_board(void);  // Whether the simulated board is there, in games made for one.
// [motion]: swing_gain, peak_hold and the power meter (swing.h).
const MotionSettings *controllers_motion(void);
// [pads] join = press: a controller takes a player at its first button press, not when it connects.
int controllers_join_on_press(void);
// [menu]: the settings screen (settings_menu.h).
const MenuSettings *controllers_menu(void);
// The WII_RECOMP_METER_ZONES word (controllers_start passes getenv's) over [motion] meter_zones: 1 taken, 0 unset,
// -1 not two valid shares (logged, the setting kept). For tests too.
int controllers_zones_word(MotionSettings *motion, const char *word);
// The controls a key works (GLFW key codes), into `controls`; returns how many.
int controllers_controls_for(int key, KeyControl controls[], int most);
const char *controllers_control_name(KeyControl control);
