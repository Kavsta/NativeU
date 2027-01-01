// How a host controller stands in for a Wii Remote, with nothing of SDL in it, so every
// mapping and the gyro pointer can be tested with made-up samples. pads.c feeds it.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "input.h"

// A controller's buttons, by where they sit on a Nintendo controller: a on the right of
// the four, b at the bottom, x at the top, y on the left.
enum {
  PAD_A = 1 << 0, PAD_B = 1 << 1, PAD_X = 1 << 2, PAD_Y = 1 << 3, PAD_L = 1 << 4, PAD_R = 1 << 5, PAD_ZL = 1 << 6,
  PAD_ZR = 1 << 7, PAD_PLUS = 1 << 8, PAD_MINUS = 1 << 9, PAD_HOME = 1 << 10, PAD_CAPTURE = 1 << 11,
  PAD_LEFT_STICK = 1 << 12, PAD_RIGHT_STICK = 1 << 13, PAD_UP = 1 << 14, PAD_DOWN = 1 << 15, PAD_LEFT = 1 << 16,
  PAD_RIGHT = 1 << 17,
};

typedef enum { PAD_AS_REMOTE, PAD_AS_CLASSIC, PAD_AS_SIDEWAYS } PadLayout;

// The controller now: its buttons, its sticks (-1 to 1, y growing up) and triggers (0 to 1).
typedef struct {
  uint32_t buttons;
  float left[2], right[2], triggers[2];
  uint32_t stick;  // The left stick as D-pad directions (pad_stick_dpad), used held sideways.
} PadInput;

// A stick as D-pad directions (PAD_UP...): none inside the dead zone, eight ways around it
// (a diagonal from 22.5 to 67.5 degrees), with a margin in size and angle against flicker
// once a direction is held (`before`: the last answer).
uint32_t pad_stick_dpad(float x, float y, uint32_t before);

uint32_t pad_button_named(const char *name);  // 0 for none or an unknown name.

// A player's own buttons (controllers.ini `buttons`, or a title's preset): each listed
// controller button gives these Wii buttons instead of the layout's, and those in `shake`
// shake the remote. The D-pad and stick keep the layout's turn unless listed.
enum { PAD_BUTTON_COUNT = 18 };
typedef struct {
  uint32_t from;                    // The controller buttons listed.
  uint32_t to[PAD_BUTTON_COUNT];    // Wii buttons, by controller button (bit number).
  uint32_t shake;                   // Controller buttons that shake.
} PadButtonMap;
// "a:two, b:one, r:shake, ...": controller button (pad_button_named) : Wii button (a, b,
// one, two, plus, minus, home, up, down, left, right, c, z) or shake. A button may be
// listed more than once to give several. "none" or empty: no map. 1, or 0 with `why`.
int pad_button_map_parse(const char *value, PadButtonMap *map, char *why, size_t why_bytes);
PadLayout pad_layout(Attachment attachment, int sideways);
// The Wii Remote's buttons (and the attachment's) for a controller laid out this way.
uint32_t pad_wii_buttons(const PadInput *pad, PadLayout layout);
// The same with a player's own buttons on top (map may be null).
uint32_t pad_wii_buttons_mapped(const PadInput *pad, PadLayout layout, const PadButtonMap *map);
// The controller buttons that shake the remote: the map's, or R when upright (unused there).
uint32_t pad_shake_buttons(PadLayout layout, const PadButtonMap *map);

// A controller's motion, in SDL's axes (x right, y up, z towards its holder), into the
// remote's (input.h): x to its right, y towards the screen, z out of its face. Held
// sideways, the remote's length runs along the controller's x.
void pad_remote_axes(const float pad[3], int sideways, float remote[3]);

// The Switch's six-axis sensor (nn::hid axes, g read as gravity's pull, turns a second) into SDL's axes,
// g and degrees a second (pad_map.c says how).
void pad_from_nx_sixaxis(const float nx_accel[3], const float nx_turns[3], float accel[3], float gyro[3]);
// pad_remote_axes with the remote's front at the controller's left when held sideways (front_left), as a
// Wii Remote is held sideways with the D-pad under the left thumb; else the same as pad_remote_axes.
void pad_remote_axes_front_left(const float pad[3], int sideways_held, int front_left, float remote[3]);
// [motion] swing_gain and push_direction: a controller's motion in SDL's axes into the
// remote's (as pad_remote_axes), with its motion less gravity made `gain` times bigger, and
// the part of it towards the screen (the remote's +y, a push) turned to `push`, a direction
// in the remote's axes. `rest` is gravity as a unit vector in SDL's axes, or 0 when it isn't
// known yet, which leaves the motion as pad_remote_axes has it.
void pad_swing_motion(const float accel[3], const float rest[3], float gain, const float push[3], int sideways, float remote[3]);
// The gravity swing_gain goes around: slower than the pointer's, and only from samples
// within a tenth of a g of 1 g, so a push doesn't become part of it. *known says whether
// `rest` has a value yet.
void pad_rest_update(float rest[3], int *known, const float accel[3], float seconds);
enum { PAD_REST_MS = 400 };

// The pointer from the gyro, and which way is down from the accelerometer.
typedef struct {
  float x, y;           // Where it points, -1 to 1 across the screen, y growing down.
  float gravity[3];     // Which way is up, in SDL's axes, smoothed: a unit vector.
  float bias[3];        // The gyro's reading when still, in degrees a second.
  float still_seconds;  // How long it has been still.
  float still_sum[3];   // Its readings while still, for the next bias.
  int still_samples;
  int has_gravity;
  int invert_x, invert_y;  // (boomblox-meterzones-0102) the gyro's left-right / up-down turned round (gyro_prefs.h)
} PadPointer;

void pad_pointer_reset(PadPointer *pointer);
void pad_pointer_centre(PadPointer *pointer);
// One sample: accel in g and gyro in degrees a second, both in SDL's axes, `seconds`
// after the last. A turn of PAD_SCREEN_DEGREES / speed reaches the screen's side from its
// middle. Turning left and right is about whichever way is up, however the controller is
// held, as people expect from a pointer.
void pad_pointer_update(PadPointer *pointer, const float accel[3], const float gyro[3], float seconds, float speed, int sideways);
// The remote's roll from gravity: turned clockwise as its holder sees it, in radians.
float pad_roll(const PadPointer *pointer, int sideways);
// A stick moving the pointer, as a mouse would: full tilt crosses the screen in a second or so.
void pad_pointer_stick(PadPointer *pointer, const float stick[2], float seconds, float speed);

enum { PAD_SCREEN_DEGREES = 20 };
