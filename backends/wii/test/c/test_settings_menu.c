// SPDX-License-Identifier: MPL-2.0
// (boomblox-meterzones-0102) The gyro choices (gyro_prefs.c: defaults, speed steps, the file's text both ways, load
// and save through a temporary file, the path words) and the settings screen (settings_menu.c: off unless
// configured, hold to open, a tap still reaches the game late, chords never open it, the game gets nothing while
// open, the rows and their changes, closing saves, a controller gone, the title hint once).
// Compiled with settings_menu.c, gyro_prefs.c and pad_map.c; argv[1] is a scratch folder.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"
#include "gyro_prefs.h"
#include "pad_map.h"
#include "settings_menu.h"

static const float POLL = 0.004f;

// n polls of `buttons` for `player`; returns the last poll's buttons for the game, and or's all into *any.
static uint32_t polls(int player, uint32_t buttons, int n, uint32_t *any) {
  uint32_t out = 0;
  for (int i = 0; i < n; i++) {
    out = settings_menu_poll(player, buttons, POLL, 1);
    if (any) *any |= out;
  }
  return out;
}

static void press(int player, uint32_t button) {
  polls(player, button, 1, 0);
  polls(player, 0, 1, 0);
}

static void configure(int on, const char *title) {
  MenuSettings m;
  menu_settings_defaults(&m);
  m.on = on;
  snprintf(m.title_file, sizeof m.title_file, "%s", title ? title : "");
  settings_menu_reset();
  settings_menu_configure(&m, 0);
}

int main(int count, char **arguments) {
  const char *folder = count > 1 ? arguments[1] : ".";
  char path[512], gyro_path[512];
  snprintf(gyro_path, sizeof gyro_path, "%s/gyro.ini", folder);
  setenv("WII_RECOMP_GYRO_SETTINGS", gyro_path, 1);

  // ---- gyro_prefs ----
  GyroPrefs prefs;
  gyro_prefs_defaults(&prefs);
  for (int p = 0; p < GYRO_PREFS_PLAYERS; p++)
    CHECK(prefs.players[p].on && prefs.players[p].sensitivity == 5 && !prefs.players[p].invert_x && !prefs.players[p].invert_y);
  CHECK(gyro_prefs_scale(5) == 1.0f && gyro_prefs_scale(1) < 0.5f && gyro_prefs_scale(10) > 3);
  CHECK(gyro_prefs_scale(0) == gyro_prefs_scale(1) && gyro_prefs_scale(11) == gyro_prefs_scale(10));
  for (int s = 1; s < 10; s++) CHECK(gyro_prefs_scale(s + 1) > gyro_prefs_scale(s));
  CHECK_EQ(gyro_prefs_parse(&prefs, "[player2]\ngyro = off\nsensitivity = 8\ninvert_x = yes\n# a comment\n[player9]\ngyro = off\n"
                                    "[player1]\nsensitivity = 11\nsensitivity = x\ninvert_y = maybe\nbogus = 1\n  invert_y  =  on  \n"), 4);
  CHECK(!prefs.players[1].on && prefs.players[1].sensitivity == 8 && prefs.players[1].invert_x && !prefs.players[1].invert_y);
  CHECK(prefs.players[0].on && prefs.players[0].sensitivity == 5 && prefs.players[0].invert_y);  // bad values kept the default
  CHECK(prefs.players[2].on && prefs.players[3].on);
  char text[2048];
  int length = gyro_prefs_format(&prefs, text, sizeof text);
  CHECK(length > 0 && strstr(text, "[player2]\ngyro = off\nsensitivity = 8\ninvert_x = yes\ninvert_y = no\n"));
  CHECK_EQ(gyro_prefs_format(&prefs, text, 40), (uint64_t)-1);
  length = gyro_prefs_format(&prefs, text, sizeof text);
  GyroPrefs again;
  gyro_prefs_defaults(&again);
  CHECK_EQ(gyro_prefs_parse(&again, text), 16);
  CHECK(!memcmp(&again, &prefs, sizeof prefs));  // the text and back: the same
  snprintf(path, sizeof path, "%s/prefs.ini", folder);
  remove(path);
  CHECK(!gyro_prefs_load(&again, path) && again.players[1].on);  // none yet: defaults
  CHECK(gyro_prefs_save(&prefs, path));
  CHECK(gyro_prefs_load(&again, path) && !memcmp(&again, &prefs, sizeof prefs));
  char temporary[600];
  snprintf(temporary, sizeof temporary, "%s.new", path);
  FILE *left = fopen(temporary, "r");
  CHECK(!left);  // renamed, not left beside it
  if (left) fclose(left);
  snprintf(path, sizeof path, "%s/no/such/folder/prefs.ini", folder);
  CHECK(!gyro_prefs_save(&prefs, path));
  // The path: the word, else beside controllers.ini.
  gyro_prefs_path(path, sizeof path);
  CHECK(!strcmp(path, gyro_path));
  unsetenv("WII_RECOMP_GYRO_SETTINGS");
  setenv("WII_RECOMP_CONTROLLERS", "/some/home/controllers.ini", 1);
  gyro_prefs_path(path, sizeof path);
  CHECK(!strcmp(path, "/some/home/gyro.ini"));
  setenv("WII_RECOMP_CONTROLLERS", "controllers.ini", 1);
  gyro_prefs_path(path, sizeof path);
  CHECK(!strcmp(path, "gyro.ini"));
  setenv("WII_RECOMP_GYRO_SETTINGS", gyro_path, 1);
  remove(gyro_path);
  gyro_prefs_start();  // none yet: the defaults
  CHECK(gyro_prefs_player(0).on && gyro_prefs_player(9).sensitivity == 5);

  // ---- the screen: off unless configured ----
  settings_menu_reset();
  CHECK_EQ(polls(0, PAD_MINUS, 400, 0), PAD_MINUS);  // never configured: everything passes
  configure(0, 0);
  CHECK(!settings_menu_enabled());
  CHECK_EQ(polls(0, PAD_MINUS, 400, 0), PAD_MINUS);
  CHECK(!settings_menu_is_open());
  MenuSettings m;
  menu_settings_defaults(&m);
  settings_menu_reset();
  settings_menu_configure(&m, "1");  // the word turns it on
  CHECK(settings_menu_enabled());
  m.on = 1;
  settings_menu_configure(&m, "0");  // and off
  CHECK(!settings_menu_enabled());
  snprintf(m.button, sizeof m.button, "nonsense");
  settings_menu_configure(&m, 0);
  CHECK(!settings_menu_enabled());  // no such button: off

  // ---- a tap still reaches the game, late and short; a hold opens ----
  configure(1, 0);
  uint32_t any = 0;
  CHECK_EQ(polls(0, PAD_MINUS | PAD_A, 10, &any), PAD_A);  // held: not the game's (chorded with A: no screen either)
  CHECK(!(any & PAD_MINUS));
  any = 0;
  polls(0, 0, 50, &any);
  CHECK(!(any & PAD_MINUS));  // a chord's release is no tap
  any = 0;
  polls(0, PAD_MINUS, 10, &any);
  CHECK(!(any & PAD_MINUS));
  CHECK_EQ(polls(0, 0, 1, 0), PAD_MINUS);  // let go: the game's press now
  any = 0;
  int pressed_polls = 0;
  for (int i = 0; i < 100; i++) pressed_polls += (polls(0, 0, 1, 0) & PAD_MINUS) != 0;
  CHECK(pressed_polls >= 20 && pressed_polls <= 26);  // ~0.1 s in all, then gone
  CHECK(!settings_menu_is_open());
  // The picture chord takes Minus away while D-pad Down goes down: no tap.
  polls(0, PAD_MINUS, 5, 0);
  CHECK(!(polls(0, PAD_DOWN, 1, 0) & PAD_MINUS));
  any = 0;
  polls(0, 0, 50, &any);
  CHECK(!(any & PAD_MINUS));
  // Another button pressed while Minus is held (Plus = HOME): never the screen.
  polls(0, PAD_MINUS, 5, 0);
  polls(0, PAD_MINUS | PAD_PLUS, 300, 0);
  CHECK(!settings_menu_is_open());
  polls(0, 0, 50, 0);
  // Held 0.8 s: open, for that player, on the Gyro row; the game gets nothing from any controller.
  gyro_prefs_set_player(1, &(GyroPref){1, 5, 0, 0});
  CHECK_EQ(polls(1, PAD_MINUS, 150, 0), 0);
  CHECK(!settings_menu_is_open());
  CHECK_EQ(polls(1, PAD_MINUS, 60, 0), 0);
  CHECK(settings_menu_is_open());
  SettingsMenuView v = settings_menu_view();
  CHECK(v.open && v.player == 1 && v.row == MENU_ROW_GYRO && v.pref.on && v.has_gyro);
  CHECK_EQ(polls(0, PAD_A | PAD_B | PAD_PLUS, 5, 0), 0);  // another controller: nothing reaches the game, it doesn't steer
  CHECK_EQ(polls(1, PAD_MINUS, 30, 0), 0);  // still holding the button that opened it: no close
  CHECK(settings_menu_is_open());
  CHECK_EQ(polls(1, 0, 2, 0), 0);  // let go: no tap owed either
  CHECK(settings_menu_is_open());

  // ---- rows ----
  press(1, PAD_A);  // Gyro: off
  CHECK(!settings_menu_view().pref.on && !gyro_prefs_player(1).on);  // live at once
  press(1, PAD_RIGHT);  // and on again
  CHECK(gyro_prefs_player(1).on);
  press(1, PAD_DOWN);
  CHECK_EQ(settings_menu_view().row, MENU_ROW_SPEED);
  press(1, PAD_RIGHT), press(1, PAD_RIGHT);
  CHECK_EQ(gyro_prefs_player(1).sensitivity, 7);
  for (int i = 0; i < 10; i++) press(1, PAD_RIGHT);
  CHECK_EQ(gyro_prefs_player(1).sensitivity, 10);  // stops at 10
  for (int i = 0; i < 12; i++) press(1, PAD_LEFT);
  CHECK_EQ(gyro_prefs_player(1).sensitivity, 1);  // and at 1
  press(1, PAD_A);  // A does nothing on the speed row
  CHECK_EQ(gyro_prefs_player(1).sensitivity, 1);
  press(1, PAD_DOWN), press(1, PAD_A);
  CHECK(gyro_prefs_player(1).invert_x && !gyro_prefs_player(1).invert_y);
  press(1, PAD_DOWN), press(1, PAD_LEFT);
  CHECK(gyro_prefs_player(1).invert_y);
  press(1, PAD_DOWN);
  CHECK_EQ(settings_menu_view().row, MENU_ROW_DONE);
  press(1, PAD_DOWN);  // wraps to the top
  CHECK_EQ(settings_menu_view().row, MENU_ROW_PLAYER);
  press(1, PAD_UP);
  CHECK_EQ(settings_menu_view().row, MENU_ROW_DONE);
  press(1, PAD_DOWN);
  press(1, PAD_RIGHT);  // Player 3's settings now, changed as player 3's
  CHECK_EQ(settings_menu_view().player, 2);
  press(1, PAD_LEFT), press(1, PAD_LEFT), press(1, PAD_LEFT);
  CHECK_EQ(settings_menu_view().player, 3);  // wraps 1 -> 4
  press(1, PAD_DOWN), press(1, PAD_A);
  CHECK(!gyro_prefs_player(3).on && gyro_prefs_player(1).on);
  // The left stick's directions steer too (filter_pad), and sticks / triggers are kept from the game.
  PadInput state = {.buttons = 0, .left = {0, 1}, .right = {0.5f, 0.5f}, .triggers = {1, 1}, .stick = PAD_UP};
  CHECK(settings_menu_filter_pad(1, &state, POLL, 1));
  CHECK(state.left[1] == 0 && state.right[0] == 0 && state.triggers[1] == 0 && state.buttons == 0 && state.stick == 0);
  CHECK_EQ(settings_menu_view().row, MENU_ROW_PLAYER);
  state = (PadInput){0};
  settings_menu_filter_pad(1, &state, POLL, 1);
  // ---- closing saves; B closes, as does Done ----
  remove(gyro_path);
  CHECK_EQ(polls(1, PAD_B, 20, 0), 0);  // B closes, and while still held it is not the game's
  CHECK(!settings_menu_is_open());
  polls(1, 0, 1, 0);
  GyroPrefs saved;
  CHECK(gyro_prefs_load(&saved, gyro_path));
  CHECK(!saved.players[3].on && saved.players[1].sensitivity == 1 && saved.players[1].invert_x && saved.players[1].invert_y);
  CHECK_EQ(polls(1, PAD_B, 1, 0), PAD_B);  // a fresh B is the game's
  polls(1, 0, 1, 0);
  CHECK_EQ(polls(1, PAD_A, 1, 0), PAD_A);  // the game's buttons again
  polls(1, 0, 1, 0);
  // Open again with nothing changed: closing writes nothing; Done on A closes.
  polls(0, PAD_MINUS, 220, 0);
  CHECK(settings_menu_is_open() && settings_menu_view().player == 0);
  polls(0, 0, 2, 0);
  remove(gyro_path);
  press(0, PAD_UP), press(0, PAD_UP);  // Gyro -> Player -> Done
  CHECK_EQ(settings_menu_view().row, MENU_ROW_DONE);
  CHECK_EQ(polls(0, PAD_A, 30, 0), 0);  // A on Done closes, and the held A never reaches the game (no throw lock)
  CHECK(!settings_menu_is_open());
  CHECK_EQ(polls(0, PAD_A | PAD_X, 1, 0), PAD_X);  // another button pressed meanwhile is the game's
  polls(0, 0, 1, 0);
  CHECK_EQ(polls(0, PAD_A, 1, 0), PAD_A);
  polls(0, 0, 1, 0);
  FILE *none = fopen(gyro_path, "r");
  CHECK(!none);
  if (none) fclose(none);
  // The menu button closes it too; a controller gone closes it (saving) if it drove it.
  polls(2, PAD_MINUS, 220, 0);
  polls(2, 0, 2, 0);
  // Closing with the menu button and holding it on (review): no tap on release, no reopening.
  polls(0, PAD_MINUS, 20, 0);  // another controller holding it at the close too
  CHECK_EQ(polls(2, PAD_MINUS, 300, 0), 0);
  CHECK(!settings_menu_is_open());
  any = 0;
  polls(2, 0, 40, &any);
  polls(0, 0, 40, &any);
  CHECK(!(any & PAD_MINUS));
  CHECK(!settings_menu_is_open());
  polls(2, PAD_MINUS, 220, 0);
  CHECK(settings_menu_is_open());
  polls(2, 0, 2, 0);
  press(2, PAD_A);  // player 3's gyro back on
  settings_menu_leave(0);  // another controller: stays open
  CHECK(settings_menu_is_open());
  settings_menu_leave(2);
  CHECK(!settings_menu_is_open());
  CHECK(gyro_prefs_load(&saved, gyro_path) && saved.players[2].on == gyro_prefs_player(2).on);
  // No gyro on the player's controller: the view says so.
  polls(3, PAD_MINUS, 220, 0);
  settings_menu_poll(3, 0, POLL, 0);
  CHECK(!settings_menu_view().has_gyro);
  press(3, PAD_B);
  CHECK(settings_menu_poll(7, PAD_A, POLL, 1) == PAD_A && settings_menu_poll(-1, PAD_A, POLL, 1) == PAD_A);  // not a player: untouched

  // ---- the title's hint: once, for its time, never while open ----
  configure(1, "Main.mus");
  CHECK(!settings_menu_view().hint);
  settings_menu_file_read("/Sound/Other.mus");
  CHECK(!settings_menu_view().hint);
  settings_menu_file_read("/Sound/Main.mus");
  v = settings_menu_view();
  CHECK(v.hint && !strcmp(v.button, "minus"));
  settings_menu_tick(SETTINGS_HINT_SECONDS - 1);
  CHECK(settings_menu_view().hint);
  settings_menu_tick(1.5f);
  CHECK(!settings_menu_view().hint);
  settings_menu_file_read("/Sound/Main.mus");  // read again (streaming): not again
  CHECK(!settings_menu_view().hint);
  configure(1, "Main.mus");
  settings_menu_file_read("Main.mus");
  polls(0, PAD_MINUS, 220, 0);  // opening ends it
  CHECK(!settings_menu_view().hint);
  configure(0, "Main.mus");
  settings_menu_file_read("Main.mus");
  CHECK(!settings_menu_view().hint);  // the screen off: no hint
  settings_menu_file_read(0);
  configure(1, "");
  settings_menu_file_read("Main.mus");
  CHECK(!settings_menu_view().hint);  // no title file: no hint
  return finish();
}
