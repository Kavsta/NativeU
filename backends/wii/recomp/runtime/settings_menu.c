// SPDX-License-Identifier: MPL-2.0
// The settings screen settings_menu.h describes.
#include "settings_menu.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "pad_map.h"

void menu_settings_defaults(MenuSettings *menu) {
  memset(menu, 0, sizeof *menu);
  snprintf(menu->button, sizeof menu->button, "minus");
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
  int enabled;
  uint32_t button;
  char button_name[16], title_file[48];
  int open, opener, player, row, dirty;
  GyroPref pref;
  int has_gyro[MENU_PLAYERS];
  // Per controller: the menu button down (and for how long), a tap's press still owed to the game,
  // the menu button to be ignored until let go (it opened the screen), the buttons last poll.
  int down[MENU_PLAYERS], swallow[MENU_PLAYERS], chorded[MENU_PLAYERS];
  float held[MENU_PLAYERS], tap_left[MENU_PLAYERS];
  uint32_t last[MENU_PLAYERS];
  uint32_t kept[MENU_PLAYERS];  // buttons down when the screen closed: not the game's until let go
  float hint_left;
  int hint_shown;
} menu;

void settings_menu_reset(void) {
  pthread_mutex_lock(&lock);
  memset(&menu, 0, sizeof menu);
  pthread_mutex_unlock(&lock);
}

void settings_menu_configure(const MenuSettings *settings, const char *word) {
  MenuSettings defaults;
  if (!settings) menu_settings_defaults(&defaults), settings = &defaults;
  int on = settings->on;
  if (word && !strcmp(word, "0")) on = 0;
  if (word && !strcmp(word, "1")) on = 1;
  uint32_t button = pad_button_named(settings->button);
  pthread_mutex_lock(&lock);
  menu.enabled = on && button;
  menu.button = button;
  snprintf(menu.button_name, sizeof menu.button_name, "%s", settings->button);
  snprintf(menu.title_file, sizeof menu.title_file, "%s", settings->title_file);
  pthread_mutex_unlock(&lock);
  if (on) fprintf(stderr, "controllers: settings screen on: hold %s for gyro settings%s%s\n", settings->button,
                  settings->title_file[0] ? "; hinted at the title, " : "", settings->title_file);
}

int settings_menu_enabled(void) {
  pthread_mutex_lock(&lock);
  int on = menu.enabled;
  pthread_mutex_unlock(&lock);
  return on;
}

int settings_menu_is_open(void) {
  pthread_mutex_lock(&lock);
  int open = menu.open;
  pthread_mutex_unlock(&lock);
  return open;
}

// Called with the lock held, as the screen closes: every button down now (the closing B, A on Done, all held with it,
// on every controller) stays off the game until let go; a held menu button can't start a new hold or tap (review).
static void keep_held_locked(int player, uint32_t buttons) {
  for (int p = 0; p < MENU_PLAYERS; p++) {
    menu.kept[p] = p == player ? buttons : menu.last[p];
    if (menu.kept[p] & menu.button) menu.swallow[p] = 1;
    menu.down[p] = 0;
  }
}

// Called with the lock held.
static void close_locked(void) {
  menu.open = 0;
  if (menu.dirty) {
    menu.dirty = 0;
    pthread_mutex_unlock(&lock);  // the file is written without the lock: the pads' thread only
    gyro_prefs_save_running();
    pthread_mutex_lock(&lock);
  }
}

static void change_locked(int by) {
  GyroPref *p = &menu.pref;
  switch (menu.row) {
  case MENU_ROW_PLAYER:
    menu.player = (menu.player + by + MENU_PLAYERS) % MENU_PLAYERS;
    menu.pref = gyro_prefs_player(menu.player);
    return;
  case MENU_ROW_GYRO: p->on = !p->on; break;
  case MENU_ROW_SPEED: {
    int step = p->sensitivity + by;
    if (step < GYRO_SENSITIVITY_MIN || step > GYRO_SENSITIVITY_MAX) return;
    p->sensitivity = step;
    break;
  }
  case MENU_ROW_INVERT_X: p->invert_x = !p->invert_x; break;
  case MENU_ROW_INVERT_Y: p->invert_y = !p->invert_y; break;
  default: return;
  }
  gyro_prefs_set_player(menu.player, p);
  menu.dirty = 1;
}

// The driving controller's fresh presses.
static void drive_locked(uint32_t pressed) {
  if (pressed & (PAD_B | menu.button)) {
    close_locked();
    return;
  }
  if (pressed & PAD_UP) menu.row = (menu.row + MENU_ROWS - 1) % MENU_ROWS;
  if (pressed & PAD_DOWN) menu.row = (menu.row + 1) % MENU_ROWS;
  if (pressed & PAD_LEFT) change_locked(-1);
  if (pressed & PAD_RIGHT) change_locked(1);
  if (pressed & PAD_A) {
    if (menu.row == MENU_ROW_DONE) close_locked();
    else if (menu.row != MENU_ROW_PLAYER && menu.row != MENU_ROW_SPEED) change_locked(1);
  }
}

uint32_t settings_menu_poll(int player, uint32_t buttons, float seconds, int has_gyro) {
  if (player < 0 || player >= MENU_PLAYERS) return buttons;
  if (!(seconds > 0)) seconds = 0;
  pthread_mutex_lock(&lock);
  if (!menu.enabled) {
    pthread_mutex_unlock(&lock);
    return buttons;
  }
  menu.has_gyro[player] = has_gyro;
  uint32_t pressed = buttons & ~menu.last[player], out;
  menu.last[player] = buttons;
  if (menu.swallow[player] && !(buttons & menu.button)) menu.swallow[player] = 0;
  if (menu.open) {
    if (player == menu.opener) drive_locked(pressed & ~(menu.swallow[player] ? menu.button : 0));
    menu.down[player] = 0, menu.held[player] = 0, menu.tap_left[player] = 0;
    if (!menu.open) keep_held_locked(player, buttons);
    pthread_mutex_unlock(&lock);
    return 0;
  }
  menu.kept[player] &= buttons;
  out = buttons & ~menu.button & ~menu.kept[player];
  if (buttons & menu.button) {
    if (menu.swallow[player]) {
    } else if (!menu.down[player]) {
      menu.down[player] = 1, menu.held[player] = 0, menu.chorded[player] = (buttons & ~menu.button) != 0;
    } else if (pressed & ~menu.button) {
      menu.chorded[player] = 1;  // another button with it: a chord (Plus = HOME, the picture chord), never the screen
    } else if (!menu.chorded[player] && (menu.held[player] += seconds) >= SETTINGS_HOLD_SECONDS) {
      menu.open = 1, menu.opener = player, menu.player = player, menu.row = MENU_ROW_GYRO, menu.dirty = 0;
      menu.pref = gyro_prefs_player(player);
      menu.down[player] = 0, menu.swallow[player] = 1, menu.hint_left = 0;
      pthread_mutex_unlock(&lock);
      fprintf(stderr, "controllers: player %d opened the settings screen\n", player + 1);
      return 0;
    }
  } else if (menu.down[player]) {
    menu.down[player] = 0;
    // A tap: the game gets its press now. Not after a chord, nor when it went with another button's press
    // (a chord that took the menu button away, as the picture chord and HOME do).
    if (!menu.chorded[player] && !(pressed & ~menu.button)) menu.tap_left[player] = SETTINGS_TAP_SECONDS;
  }
  if (menu.tap_left[player] > 0) {
    out |= menu.button;
    menu.tap_left[player] -= seconds;
  }
  pthread_mutex_unlock(&lock);
  return out;
}

int settings_menu_filter_pad(int player, PadInput *state, float seconds, int has_gyro) {
  if (!settings_menu_enabled()) return 0;
  uint32_t steer = settings_menu_is_open() ? state->stick : 0;
  uint32_t out = settings_menu_poll(player, state->buttons | steer, seconds, has_gyro);
  state->buttons = out & (state->buttons | ((out & menu.button) ? menu.button : 0));
  if (!settings_menu_is_open()) return 0;
  state->left[0] = state->left[1] = state->right[0] = state->right[1] = 0;
  state->triggers[0] = state->triggers[1] = 0;
  state->stick = 0;
  return 1;
}

void settings_menu_leave(int player) {
  if (player < 0 || player >= MENU_PLAYERS) return;
  pthread_mutex_lock(&lock);
  menu.down[player] = 0, menu.held[player] = 0, menu.tap_left[player] = 0, menu.last[player] = 0, menu.swallow[player] = 0;
  menu.kept[player] = 0;
  menu.has_gyro[player] = 0;
  if (menu.open && menu.opener == player) {
    close_locked();
    keep_held_locked(player, 0);
  }
  pthread_mutex_unlock(&lock);
}

void settings_menu_tick(float seconds) {
  pthread_mutex_lock(&lock);
  if (menu.hint_left > 0 && seconds > 0) menu.hint_left -= seconds;
  pthread_mutex_unlock(&lock);
}

void settings_menu_file_read(const char *name) {
  if (!name) return;
  pthread_mutex_lock(&lock);
  // Once a run: the title's file is read again and again while its music plays.
  if (menu.enabled && menu.title_file[0] && !menu.hint_shown && strstr(name, menu.title_file))
    menu.hint_shown = 1, menu.hint_left = SETTINGS_HINT_SECONDS;
  pthread_mutex_unlock(&lock);
}

SettingsMenuView settings_menu_view(void) {
  pthread_mutex_lock(&lock);
  SettingsMenuView view = {menu.open, menu.player, menu.row, menu.has_gyro[menu.player], menu.pref,
                           menu.enabled && !menu.open && menu.hint_left > 0, {0}};
  snprintf(view.button, sizeof view.button, "%s", menu.button_name);
  pthread_mutex_unlock(&lock);
  return view;
}
