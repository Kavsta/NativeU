// SPDX-License-Identifier: MPL-2.0
// The player's own gyro choices, set on the settings screen (settings_menu.h) and kept in a small file of
// their own (gyro.ini beside controllers.ini, or WII_RECOMP_GYRO_SETTINGS), never in the game's save
// (boomblox-meterzones-0102). Per player: gyro aiming on or off, a speed step and inverted axes. Nothing of SDL
// or libnx: the Mac's pads.c and the Switch's nx_pads.c both read it, and every part is tested on the host.
//
// What they change: on = the controller's gyro moves the pointer (off: only the right stick does, as for a
// controller without one); sensitivity 1..10 scales gyro_speed (5 = as set, gyro_prefs_scale); invert_x /
// invert_y turn the gyro's left-right / up-down the other way. The right stick and the recentre button are as
// they were.
//
// The file, written whole each save (a temporary file, then renamed over the old):
//   [player1]
//   gyro = on
//   sensitivity = 5
//   invert_x = no
//   invert_y = no
// Unknown lines and bad values are skipped (the default kept): a hand-edited file never stops the game.
#pragma once
#include <stddef.h>

enum { GYRO_PREFS_PLAYERS = 4, GYRO_SENSITIVITY_MIN = 1, GYRO_SENSITIVITY_MAX = 10, GYRO_SENSITIVITY_DEFAULT = 5 };

typedef struct {
  int on;           // gyro aiming
  int sensitivity;  // GYRO_SENSITIVITY_MIN..MAX
  int invert_x, invert_y;
} GyroPref;

typedef struct {
  GyroPref players[GYRO_PREFS_PLAYERS];
} GyroPrefs;

void gyro_prefs_defaults(GyroPrefs *prefs);
// The speed factor for a sensitivity step: 1 at 5, 0.3 at 1, 3.5 at 10 (steps grow by about a third).
float gyro_prefs_scale(int sensitivity);
// The file's text into prefs (over what they hold): how many settings were taken.
int gyro_prefs_parse(GyroPrefs *prefs, const char *text);
// prefs as the file's text; the length written, or -1 if `bytes` is too small.
int gyro_prefs_format(const GyroPrefs *prefs, char *out, size_t bytes);
// The file: defaults then the file, 1 if it was read, 0 when there is none (the defaults kept).
int gyro_prefs_load(GyroPrefs *prefs, const char *path);
// 1 when written (temporary file, then renamed), else 0.
int gyro_prefs_save(const GyroPrefs *prefs, const char *path);
// The file's path: WII_RECOMP_GYRO_SETTINGS, else gyro.ini in controllers.ini's folder (WII_RECOMP_CONTROLLERS's).
void gyro_prefs_path(char *out, size_t bytes);

// The running game's copy, any thread: loaded once by gyro_prefs_start, changed by the settings screen.
void gyro_prefs_start(void);
GyroPref gyro_prefs_player(int player);
void gyro_prefs_set_player(int player, const GyroPref *pref);
// Writes the running copy to its file; 1 when written.
int gyro_prefs_save_running(void);
