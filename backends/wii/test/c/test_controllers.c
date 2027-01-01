#include <math.h>
// The controller settings (controllers.c, settings_file.c): the file the console writes
// reads back as every default, each kind of mistake is caught on its line, the keyboard
// works the controls it's bound to, and the console writes the file on its first run and
// sets the players up from it. Compiled with controllers.c, settings_file.c and input.c.
// The argument is a folder to write files in.
#include <GLFW/glfw3.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "harness.h"
#include "controllers.h"
#include "settings_file.h"

uint64_t time_base(void) { return 0; }

static int line_of(const char *text) {
  char error[256];
  return controllers_load_text(text, error, sizeof error);
}

static int bound(int key, KeyControl control) {
  KeyControl controls[KEY_CONTROLS];
  int count = controllers_controls_for(key, controls, KEY_CONTROLS);
  for (int i = 0; i < count; i++) {
    if (controls[i] == control) return 1;
  }
  return 0;
}

int main(int count, char **arguments) {
  // The reader on its own: sections, comments, trimming, lists.
  char parts[4][32];
  CHECK_EQ(settings_list(" a, b ,,c ", parts, 4), 3);
  CHECK(!strcmp(parts[1], "b") && !strcmp(parts[2], "c"));
  CHECK_EQ(settings_list("a,b,c", parts, 2), -1);

  // Before any file, everything is at its default: the keyboard and mouse on player 1,
  // a Nunchuk in every remote, the board there.
  CHECK_EQ(controllers_keyboard_player(), 0);
  CHECK_EQ(controllers_mouse_player(), 0);
  CHECK_EQ(controllers_player(1)->sources, SOURCE_PAD);
  CHECK_EQ(controllers_player(3)->attachment, ATTACHMENT_NUNCHUK);
  CHECK_EQ(controllers_player(0)->pointer, POINTER_MOUSE | POINTER_GYRO);
  CHECK(controllers_board());
  CHECK(bound(GLFW_KEY_ENTER, KEY_A));
  CHECK(bound(GLFW_KEY_UP, KEY_UP) && bound(GLFW_KEY_UP, KEY_STICK_UP));
  CHECK(bound(GLFW_KEY_C, KEY_R) && bound(GLFW_KEY_C, KEY_C));
  CHECK(bound(GLFW_KEY_F2, KEY_NEXT_ATTACHMENT));
  CHECK(bound(GLFW_KEY_F3, KEY_MOTIONPLUS));

  // The written file is all comments, so it reads as the defaults; with the #s taken
  // away, it reads the same again, so every default it shows is a setting it accepts.
  const char *text = controllers_default_text();
  CHECK_EQ(line_of(text), 0);
  static char uncommented[16384];
  size_t at = 0;
  for (const char *line = text; *line;) {
    size_t length = strcspn(line, "\n");
    // Explanations are "# Words"; settings are "# key = value".
    const char *equals = memchr(line, '=', length);
    int setting = line[0] == '#' && equals && !memchr(line, '.', (size_t)(equals - line)) && !memchr(line, ':', length);
    const char *from = setting ? line + 2 : line;
    size_t bytes = length - (size_t)(from - line);
    if (!setting && line[0] == '#') bytes = 0;
    memcpy(uncommented + at, from, bytes);
    at += bytes;
    uncommented[at++] = '\n';
    line += length + (line[length] == '\n');
  }
  uncommented[at] = 0;
  char error[256];
  CHECK_EQ(controllers_load_text(uncommented, error, sizeof error), 0);
  CHECK(strstr(uncommented, "[player4]\nsource = pad\nattachment = nunchuk\n") != 0);  // Taken from the file, not the defaults.
  CHECK(strstr(uncommented, "zr = v\n") != 0);

  // Settings change what they say.
  CHECK_EQ(line_of("[player1]\nsource = pad\n[player2]\nsource = keyboard, pad:ABC123  # the blue one\n"
                   "attachment = classic\nmotionplus = yes\npointer = stick\ngyro_speed = 2.5\nrecenter = capture\nsideways = yes\n"
                   "[keys]\na = space, enter\nshake = none\n[board]\nsource = none\n[remotes]\nmode = real\n"), 0);
  CHECK_EQ(controllers_keyboard_player(), 1);
  CHECK_EQ(controllers_mouse_player(), -1);
  const PlayerSettings *second = controllers_player(1);
  CHECK_EQ(second->sources, SOURCE_KEYBOARD | SOURCE_PAD);
  CHECK(!strcmp(second->pad, "ABC123"));
  CHECK_EQ(second->attachment, ATTACHMENT_CLASSIC);
  CHECK_EQ(second->motionplus, 1);
  CHECK_EQ(controllers_player(0)->motionplus, 0);
  CHECK_EQ(second->pointer, POINTER_STICK);
  CHECK(second->gyro_speed == 2.5f);
  CHECK(!strcmp(second->recenter, "capture"));
  CHECK_EQ(second->sideways, 1);
  CHECK(!controllers_board());
  CHECK(bound(GLFW_KEY_SPACE, KEY_A) && bound(GLFW_KEY_ENTER, KEY_A));
  CHECK(!bound(GLFW_KEY_Q, KEY_SHAKE));
  CHECK(bound(GLFW_KEY_SPACE, KEY_BOARD));  // Space still steps on the board too.

  // [motion]: defaults, every setting, and its mistakes; a fresh load is back to the defaults.
  const MotionSettings *motion = controllers_motion();
  CHECK(motion->swing_gain == 1 && !motion->peak_hold && motion->throw_mode == THROW_MOTION);
  CHECK(!strcmp(motion->throw_button, "r") && motion->throw_hold == BUTTON_A);
  CHECK_EQ(line_of("[motion]\nswing_gain = 2.5\npeak_hold = yes\nthrow = meter\nthrow_button = zr\nthrow_hold = a, b\n"
                   "meter_seconds = 0.8\nmeter_curve = 2\nlight_g = 1\nmedium_g = 2.5\nstrong_g = 4\nswing_seconds = 0.3\nswing_direction = 0 1 -1\npush_direction = 0 0 -1\n"), 0);
  CHECK(motion->swing_gain == 2.5f && motion->peak_hold && motion->throw_mode == THROW_METER);
  CHECK(!strcmp(motion->throw_button, "zr"));
  CHECK_EQ(motion->throw_hold, BUTTON_A | BUTTON_B);
  CHECK(motion->meter_seconds == 0.8f && motion->meter_curve == 2 && motion->light_g == 1 && motion->medium_g == 2.5f && motion->strong_g == 4);
  CHECK(motion->swing_seconds == 0.3f && motion->direction[1] == 1 && motion->direction[2] == -1);
  CHECK(motion->push[0] == 0 && motion->push[1] == 0 && motion->push[2] == -1);
  CHECK_EQ(line_of("[motion]\nthrow = meter\nthrow = motion\n"), 0);
  CHECK(motion->throw_mode == THROW_MOTION);
  CHECK_EQ(line_of("[motion]\nthrow_hold = none\n"), 0);
  CHECK_EQ(motion->throw_hold, 0);
  CHECK_EQ(line_of("[board]\nsource = none\n"), 0);
  CHECK(motion->swing_gain == 1 && motion->throw_mode == THROW_MOTION && motion->throw_hold == BUTTON_A);
  CHECK(motion->push[1] == 1 && motion->push[2] == 0 && motion->direction[2] == -1);
  CHECK_EQ(line_of("[motion]\nswing_gain = 9\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_gain = 0\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_gain = big\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_gain =\n"), 2);
  CHECK_EQ(line_of("[motion]\npeak_hold = sometimes\n"), 2);
  CHECK_EQ(line_of("[motion]\nthrow = button\n"), 2);
  CHECK_EQ(line_of("[motion]\nthrow_button = q\n"), 2);
  CHECK_EQ(line_of("[motion]\nthrow_hold = home\n"), 2);
  CHECK_EQ(line_of("[motion]\nmeter_seconds = 0.1\n"), 2);
  CHECK_EQ(line_of("[motion]\nstrong_g = 6.5\n"), 2);
  CHECK_EQ(line_of("[motion]\nmedium_g = -1\n"), 2);
  CHECK_EQ(line_of("[motion]\npush_direction = 0 0 0\n"), 2);
  CHECK_EQ(line_of("[motion]\npush_direction = 0 nan 1\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_direction = inf 0 0\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_seconds = 1\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_direction = 0 1\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_direction = 0 0 0\n"), 2);
  CHECK_EQ(line_of("[motion]\nswing_direction = 0 1 0 2\n"), 2);
  CHECK_EQ(line_of("[motion]\nwobble = yes\n"), 2);
  // (boomblox-meterzones-0102) meter_zones / strong_from_g, the zones word, and [menu].
  CHECK_EQ(line_of("[board]\nsource = none\n"), 0);
  CHECK(fabsf(motion->meter_zones[0] - 0.4333f) < 1e-6f && fabsf(motion->meter_zones[1] - 0.4333f) < 1e-6f && motion->strong_from_g == 4.55f);
  CHECK_EQ(line_of("[motion]\nmeter_zones = 0.3 0.5\nstrong_from_g = 4.6\n"), 0);
  CHECK(motion->meter_zones[0] == 0.3f && motion->meter_zones[1] == 0.5f && motion->strong_from_g == 4.6f);
  CHECK_EQ(line_of("[motion]\nmeter_zones = 0.5 0.5\n"), 2);
  CHECK_EQ(line_of("[motion]\nmeter_zones = 0.4\n"), 2);
  CHECK_EQ(line_of("[motion]\nstrong_from_g = 7\n"), 2);
  {
    MotionSettings word_motion;
    motion_defaults(&word_motion);
    CHECK_EQ(controllers_zones_word(&word_motion, 0), 0);
    CHECK_EQ(controllers_zones_word(&word_motion, ""), 0);
    CHECK_EQ(controllers_zones_word(&word_motion, "0.2 0.2"), 1);
    CHECK(word_motion.meter_zones[0] == 0.2f && word_motion.meter_zones[1] == 0.2f);
    CHECK_EQ(controllers_zones_word(&word_motion, "0.9 0.9"), (uint64_t)-1);
    CHECK(word_motion.meter_zones[0] == 0.2f);  // kept
  }
  const MenuSettings *menu = controllers_menu();
  CHECK_EQ(line_of("[board]\nsource = none\n"), 0);
  CHECK(!menu->on && !strcmp(menu->button, "minus") && !menu->title_file[0]);
  CHECK_EQ(line_of("[menu]\nsettings = yes\nbutton = zl\ntitle_file = Main.mus\n"), 0);
  CHECK(menu->on && !strcmp(menu->button, "zl") && !strcmp(menu->title_file, "Main.mus"));
  CHECK_EQ(line_of("[menu]\ntitle_file = none\n"), 0);
  CHECK(!menu->title_file[0]);
  CHECK_EQ(line_of("[menu]\nsettings = perhaps\n"), 2);
  CHECK_EQ(line_of("[menu]\nbutton = q\n"), 2);
  CHECK_EQ(line_of("[menu]\ntitle_file = a-name-that-is-far-too-long-for-the-title-file-field-xx\n"), 2);
  CHECK_EQ(line_of("[menu]\ncolour = red\n"), 2);
  CHECK(strstr(controllers_default_text(), "[motion]\n") && strstr(controllers_default_text(), "# throw = motion\n"));
  // [pads] join: connect by default, press when asked, and back to connect on a fresh load.
  CHECK(!controllers_join_on_press());
  CHECK_EQ(line_of("[pads]\njoin = press\n"), 0);
  CHECK(controllers_join_on_press());
  CHECK_EQ(line_of("[pads]\njoin = connect\n"), 0);
  CHECK(!controllers_join_on_press());
  CHECK_EQ(line_of("[pads]\njoin = press\n"), 0);
  CHECK_EQ(line_of("[board]\nsource = none\n"), 0);
  CHECK(!controllers_join_on_press());
  CHECK_EQ(line_of("\n[pads]\njoin = later\n"), 3);
  CHECK_EQ(line_of("[pads]\nwhen = press\n"), 2);
  CHECK(strstr(controllers_default_text(), "[pads]\n") && strstr(controllers_default_text(), "# join = connect\n"));

  // Each mistake is caught on its own line.
  CHECK_EQ(line_of("[player1]\nsource = keyboard\n[player5]\nsource = pad\n"), 4);
  CHECK_EQ(line_of("\n[player1]\nattachment = guitar\n"), 3);
  CHECK_EQ(line_of("[player2]\ncolour = red\n"), 2);
  CHECK_EQ(line_of("[player2]\nsource = joystick\n"), 2);
  CHECK_EQ(line_of("[player2]\ngyro_speed = fast\n"), 2);
  CHECK_EQ(line_of("[player2]\ngyro_speed = 0\n"), 2);
  CHECK_EQ(line_of("[player2]\nrecenter = q\n"), 2);
  CHECK_EQ(line_of("[player2]\nsideways = maybe\n"), 2);
  CHECK_EQ(line_of("[player2]\nmotionplus = inside\n"), 2);
  CHECK_EQ(line_of("[keys]\njump = space\n"), 2);
  CHECK_EQ(line_of("[keys]\na = hyperspace\n"), 2);
  CHECK_EQ(line_of("[keys]\na = a, b, c, d, e\n"), 2);
  CHECK_EQ(line_of("[remotes]\nmode = some\n"), 2);
  CHECK_EQ(line_of("[board]\nsource = pad\n"), 2);
  CHECK_EQ(line_of("[sound]\n"), 0);  // An empty section is no mistake yet...
  CHECK_EQ(line_of("[sound]\nvolume = 3\n"), 2);  // ...but its settings are.
  CHECK_EQ(line_of("[player1\n"), 1);
  CHECK_EQ(line_of("source keyboard\n"), 1);
  CHECK_EQ(line_of(" = keyboard\n"), 1);
  // Two players can't share the keyboard: not one line's mistake.
  CHECK_EQ(line_of("[player2]\nsource = keyboard\n"), -1);
  CHECK_EQ(line_of(""), 0);

  // The console's first run writes the file, and the players are set up from it.
  char path[1024];
  snprintf(path, sizeof path, "%s/controllers.ini", arguments[1]);
  setenv("WII_RECOMP_CONTROLLERS", path, 1);
  unsetenv("WII_RECOMP_REMOTES");
  unsetenv("WII_RECOMP_ATTACHMENT");
  controllers_start();
  FILE *file = fopen(path, "r");
  CHECK(file != 0);
  if (file) fclose(file);
  CHECK(input_connected(0));
  CHECK(!input_connected(1));
  CHECK_EQ(input_attachment(0), ATTACHMENT_NUNCHUK);
  CHECK(!input_motionplus(0));
  CHECK(!strcmp(getenv("WII_RECOMP_REMOTES"), "auto"));
  CHECK(input_board_enabled());

  // A file with a mistake stops the console, naming the line.
  file = fopen(path, "w");
  fputs("[player1]\nsource = keyboard\nattachment = harmonica\n", file);
  fclose(file);
  pid_t child = fork();
  if (!child) {
    freopen("/dev/null", "w", stderr);
    controllers_start();
    _exit(0);
  }
  int status;
  waitpid(child, &status, 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 1);

  // A title's preset under the file: the preset's settings, and the file's win.
  {
    char error[256];
    const char *preset = "[player1]\nsideways = yes\nattachment = none\nbuttons = a:two, b:one, r:shake\n";
    CHECK(controllers_load_layers(preset, "", error, sizeof error) == 0);
    const PlayerSettings *one = controllers_player(0);
    CHECK(one->sideways && one->attachment == ATTACHMENT_NONE);
    CHECK(one->buttons.from == (PAD_A | PAD_B | PAD_R) && one->buttons.to[0] == BUTTON_TWO && one->buttons.shake == PAD_R);
    CHECK(controllers_load_layers(preset, "[player1]\nsideways = no\nbuttons = none\n", error, sizeof error) == 0);
    CHECK(!controllers_player(0)->sideways && controllers_player(0)->buttons.from == 0);
    CHECK(controllers_player(0)->attachment == ATTACHMENT_NONE);  // Not in the file: the preset's.
    CHECK(controllers_load_layers(0, "# all at their defaults\n", error, sizeof error) == 0);
    CHECK(!controllers_player(0)->sideways && controllers_player(0)->attachment == ATTACHMENT_NUNCHUK);
    // A preset's mistake: its line, negative; the file's: its line.
    CHECK(controllers_load_layers("[player1]\n\nbuttons = a:nine\n", "", error, sizeof error) == -3 && strstr(error, "nine"));
    CHECK(controllers_load_layers(preset, "[player1]\nbuttons = q:two\n", error, sizeof error) == 2);
    CHECK(controllers_load_layers(0, "[player1]\nsource = keyboard\n[player2]\nsource = keyboard\n", error, sizeof error)
          == CONTROLLERS_ACROSS_LINES);
    // The file the console writes says how.
    CHECK(strstr(controllers_default_text(), "# buttons = none") != 0);
    CHECK(controllers_load_text(controllers_default_text(), error, sizeof error) == 0);
  }
  return finish();
}
