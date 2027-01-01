// SPDX-License-Identifier: MPL-2.0
// A small settings screen of the runtime's own, drawn over the game by hud.c (never a change to the game's
// files or its save), for the gyro choices of gyro_prefs.h (boomblox-meterzones-0102). Config-gated: controllers.ini
// (or the title's preset) [menu] settings = on; the word WII_RECOMP_SETTINGS_MENU=0 / 1 wins. Off, nothing here
// touches a button.
//
// Opening: hold the menu button (`[menu] button`, minus) for SETTINGS_HOLD_SECONDS on any controller. The button
// is kept from the game while it is held; let go sooner and the game gets a short press of it, so a tap still
// works as before. When the title's file is read (`[menu] title_file`, e.g. the title music), a hint "Hold MINUS /
// gyro settings" shows for SETTINGS_HINT_SECONDS: that is how the title menu leads to it.
//
// While it is open the game gets no buttons from any controller. The controller that opened it drives it:
//   D-pad (or left stick) up / down  row       left / right  change it      A  change / Done      B or the menu button  close
// Rows: Player (1-4: whose settings), Gyro (on / off), Speed (1-10), Invert X, Invert Y, Done. A change takes at
// once (it is felt while the screen is open, as the pointer still moves); closing saves the file if anything
// changed. The screen says when the player's controller has no gyro (the right stick aims then anyway).
#pragma once
#include <stdint.h>

#include "gyro_prefs.h"
#include "pad_map.h"

static const float SETTINGS_HOLD_SECONDS = 0.8f, SETTINGS_TAP_SECONDS = 0.1f, SETTINGS_HINT_SECONDS = 12;
enum { MENU_ROW_PLAYER, MENU_ROW_GYRO, MENU_ROW_SPEED, MENU_ROW_INVERT_X, MENU_ROW_INVERT_Y, MENU_ROW_DONE, MENU_ROWS };
enum { MENU_PLAYERS = GYRO_PREFS_PLAYERS };

typedef struct {
  int on;                // [menu] settings
  char button[16];       // [menu] button: a controller button's name (pad_map.c)
  char title_file[48];   // [menu] title_file: part of a disc file's path read at the title; "" = no hint
} MenuSettings;
void menu_settings_defaults(MenuSettings *menu);

// Sets the screen up (controllers_start's [menu] and the word): off unless asked.
void settings_menu_configure(const MenuSettings *menu, const char *word);
int settings_menu_enabled(void);

// One poll of `player`'s controller: its buttons (PAD_*, the left stick's D-pad directions may be or'ed in),
// `seconds` since its last poll, and whether it has a gyro now. Returns the buttons the game is to get: all but
// the menu button while it is held, a short press of it after a tap, none while the screen is open.
uint32_t settings_menu_poll(int player, uint32_t buttons, float seconds, int has_gyro);
// The same over a whole controller state (pad_map.h): its buttons filtered as above (the left stick's D-pad
// directions steer the screen too), and while the screen is open its sticks centred and triggers let go, so the
// game sees nothing of it. Returns 1 while the screen is open.
int settings_menu_filter_pad(int player, PadInput *state, float seconds, int has_gyro);
// A controller gone: whatever it held is let go; the screen closes (saving) if it was the one driving it.
void settings_menu_leave(int player);
int settings_menu_is_open(void);
// The controllers' poll, once after every player: the hint's time.
void settings_menu_tick(float seconds);
// A disc file the game reads (drive.c's hook): the title's file brings the hint up.
void settings_menu_file_read(const char *name);

typedef struct {
  int open, player, row, has_gyro;  // player: whose settings are shown; has_gyro: that player's controller
  GyroPref pref;
  int hint;                         // the title's "Hold MINUS / gyro settings"
  char button[16];
} SettingsMenuView;
SettingsMenuView settings_menu_view(void);  // any thread

// For tests: back to closed and unconfigured.
void settings_menu_reset(void);
