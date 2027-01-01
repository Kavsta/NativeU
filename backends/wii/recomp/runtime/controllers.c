// The controller settings controllers.h describes: their defaults, the file the console
// writes from them, reading it back, and setting the players up.
#include <GLFW/glfw3.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "controllers.h"
#include "settings_file.h"
#include "settings_menu.h"
#include "gyro_prefs.h"

enum { KEYS_PER_CONTROL = 4, LIST_MOST = 8 };

static const char *control_names[KEY_CONTROLS] = {
  "up", "down", "left", "right", "a", "b", "one", "two", "plus", "minus", "home",
  "l", "r", "zl", "zr", "c", "z",
  "stick_up", "stick_down", "stick_left", "stick_right",
  "shake", "next_attachment", "motionplus", "board", "lean_left", "lean_right", "lean_forward", "lean_back",
};

static const struct { const char *name; int key; } key_names[] = {
  {"up", GLFW_KEY_UP}, {"down", GLFW_KEY_DOWN}, {"left", GLFW_KEY_LEFT}, {"right", GLFW_KEY_RIGHT},
  {"enter", GLFW_KEY_ENTER}, {"backspace", GLFW_KEY_BACKSPACE}, {"space", GLFW_KEY_SPACE}, {"tab", GLFW_KEY_TAB},
  {"escape", GLFW_KEY_ESCAPE}, {"minus", GLFW_KEY_MINUS}, {"equal", GLFW_KEY_EQUAL}, {"comma", GLFW_KEY_COMMA},
  {"period", GLFW_KEY_PERIOD}, {"slash", GLFW_KEY_SLASH}, {"semicolon", GLFW_KEY_SEMICOLON}, {"apostrophe", GLFW_KEY_APOSTROPHE},
  {"left_bracket", GLFW_KEY_LEFT_BRACKET}, {"right_bracket", GLFW_KEY_RIGHT_BRACKET}, {"backslash", GLFW_KEY_BACKSLASH},
  {"grave", GLFW_KEY_GRAVE_ACCENT}, {"left_shift", GLFW_KEY_LEFT_SHIFT}, {"right_shift", GLFW_KEY_RIGHT_SHIFT},
  {"left_control", GLFW_KEY_LEFT_CONTROL}, {"right_control", GLFW_KEY_RIGHT_CONTROL}, {"left_alt", GLFW_KEY_LEFT_ALT},
  {"right_alt", GLFW_KEY_RIGHT_ALT}, {"insert", GLFW_KEY_INSERT}, {"delete", GLFW_KEY_DELETE}, {"home_key", GLFW_KEY_HOME},
  {"end", GLFW_KEY_END}, {"page_up", GLFW_KEY_PAGE_UP}, {"page_down", GLFW_KEY_PAGE_DOWN},
};

// The controller buttons, by where they sit on a Nintendo controller, for recenter.
static const char *pad_buttons[] = {
  "a", "b", "x", "y", "l", "r", "zl", "zr", "plus", "minus", "home", "capture", "left_stick", "right_stick",
  "dpad_up", "dpad_down", "dpad_left", "dpad_right",
};

static const char *default_keys[KEY_CONTROLS] = {
  "up", "down", "left", "right", "enter", "backspace", "1", "2", "equal", "minus", "h",
  "x", "c", "z", "v", "c", "z",
  "up", "down", "left", "right",
  "q", "f2", "f3", "space", "a", "d", "w", "s",
};

static struct {
  int ready;  // Defaults set, at least.
  PlayerSettings players[PLAYERS];
  int board;
  MotionSettings motion;  // [motion]
  int join_on_press;  // [pads] join = press: a controller is no one's until its first button press.
  MenuSettings menu;      // [menu]
  char remote_mode[16];
  int keys[KEY_CONTROLS][KEYS_PER_CONTROL];
  int key_counts[KEY_CONTROLS];
} settings;

const char *controllers_control_name(KeyControl control) { return control >= 0 && control < KEY_CONTROLS ? control_names[control] : "?"; }

// A key by its name in [keys]: a letter, a digit, f1 to f12, or one of the names above.
static int key_named(const char *name) {
  size_t length = strlen(name);
  if (length == 1 && name[0] >= 'a' && name[0] <= 'z') return GLFW_KEY_A + (name[0] - 'a');
  if (length == 1 && name[0] >= '0' && name[0] <= '9') return GLFW_KEY_0 + (name[0] - '0');
  if (name[0] == 'f' && length <= 3) {
    char *end;
    long number = strtol(name + 1, &end, 10);
    if (!*end && number >= 1 && number <= 12) return GLFW_KEY_F1 + (int)number - 1;
  }
  for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++) {
    if (!strcmp(name, key_names[i].name)) return key_names[i].key;
  }
  return -1;
}

static int bind_keys(KeyControl control, const char *value, char *why, size_t why_bytes) {
  char parts[LIST_MOST][32];
  int count = settings_list(value, parts, KEYS_PER_CONTROL);
  if (count < 0) {
    snprintf(why, why_bytes, "%s takes at most %d keys", control_names[control], KEYS_PER_CONTROL);
    return 0;
  }
  int keys[KEYS_PER_CONTROL];
  for (int i = 0; i < count; i++) {
    keys[i] = strcmp(parts[i], "none") ? key_named(parts[i]) : -1;
    if (keys[i] < 0 && strcmp(parts[i], "none")) {
      snprintf(why, why_bytes, "%s isn't a key: use a letter, a digit, f1 to f12, or a name such as enter, space or left_shift", parts[i]);
      return 0;
    }
  }
  memcpy(settings.keys[control], keys, sizeof keys);
  settings.key_counts[control] = count;
  return 1;
}

static void set_defaults(void) {
  memset(&settings, 0, sizeof settings);
  for (int p = 0; p < PLAYERS; p++) {
    PlayerSettings *player = &settings.players[p];
    player->sources = p == 0 ? SOURCE_KEYBOARD | SOURCE_MOUSE | SOURCE_PAD : SOURCE_PAD;
    player->attachment = ATTACHMENT_NUNCHUK;
    player->pointer = p == 0 ? POINTER_MOUSE | POINTER_GYRO : POINTER_GYRO;
    player->gyro_speed = 1;
    strcpy(player->recenter, "right_stick");
  }
  settings.ready = 1;
  settings.board = 1;
  motion_defaults(&settings.motion);
  menu_settings_defaults(&settings.menu);
  strcpy(settings.remote_mode, "auto");
  for (int c = 0; c < KEY_CONTROLS; c++) {
    char why[128];
    bind_keys((KeyControl)c, default_keys[c], why, sizeof why);
  }
}

static int one_of(const char *value, const char *const *names, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (!strcmp(value, names[i])) return (int)i;
  }
  return -1;
}

static int yes_or_no(const char *value, int *out, const char *key, char *why, size_t why_bytes) {
  if (!strcmp(value, "yes") || !strcmp(value, "no")) {
    *out = !strcmp(value, "yes");
    return 1;
  }
  snprintf(why, why_bytes, "%s is yes or no", key);
  return 0;
}

static int player_key(PlayerSettings *player, const char *key, const char *value, char *why, size_t why_bytes) {
  char parts[LIST_MOST][32];
  if (!strcmp(key, "source")) {
    int count = settings_list(value, parts, LIST_MOST);
    player->sources = 0;
    player->pad[0] = 0;
    for (int i = 0; i < count; i++) {
      if (!strcmp(parts[i], "keyboard")) player->sources |= SOURCE_KEYBOARD;
      else if (!strcmp(parts[i], "mouse")) player->sources |= SOURCE_MOUSE;
      else if (!strcmp(parts[i], "pad")) player->sources |= SOURCE_PAD;
      else if (!strncmp(parts[i], "pad:", 4) && parts[i][4]) {
        player->sources |= SOURCE_PAD;
        snprintf(player->pad, sizeof player->pad, "%s", parts[i] + 4);
      } else if (strcmp(parts[i], "none")) {
        snprintf(why, why_bytes, "source is keyboard, mouse, pad, pad:<serial number> or none, not %s", parts[i]);
        return 0;
      }
    }
    return 1;
  }
  if (!strcmp(key, "attachment")) {
    if (input_attachment_named(value, &player->attachment)) return 1;
    snprintf(why, why_bytes, "attachment is none, nunchuk or classic");
    return 0;
  }
  if (!strcmp(key, "sideways")) return yes_or_no(value, &player->sideways, key, why, why_bytes);
  if (!strcmp(key, "buttons")) return pad_button_map_parse(value, &player->buttons, why, why_bytes);
  if (!strcmp(key, "motionplus")) return yes_or_no(value, &player->motionplus, key, why, why_bytes);
  if (!strcmp(key, "pointer")) {
    int count = settings_list(value, parts, LIST_MOST);
    player->pointer = 0;
    for (int i = 0; i < count; i++) {
      if (!strcmp(parts[i], "mouse")) player->pointer |= POINTER_MOUSE;
      else if (!strcmp(parts[i], "gyro")) player->pointer |= POINTER_GYRO;
      else if (!strcmp(parts[i], "stick")) player->pointer |= POINTER_STICK;
      else if (strcmp(parts[i], "none")) {
        snprintf(why, why_bytes, "pointer is mouse, gyro, stick or none, not %s", parts[i]);
        return 0;
      }
    }
    return 1;
  }
  if (!strcmp(key, "gyro_speed")) {
    char *end;
    errno = 0;
    float speed = strtof(value, &end);
    if (*end || errno || !(speed > 0 && speed <= 20)) {
      snprintf(why, why_bytes, "gyro_speed is a number above 0, up to 20");
      return 0;
    }
    player->gyro_speed = speed;
    return 1;
  }
  if (!strcmp(key, "recenter")) {
    if (one_of(value, pad_buttons, sizeof pad_buttons / sizeof *pad_buttons) < 0 && strcmp(value, "none")) {
      snprintf(why, why_bytes, "recenter is a controller button: a, b, x, y, l, r, zl, zr, plus, minus, home, capture, left_stick, right_stick, a dpad_ direction, or none");
      return 0;
    }
    snprintf(player->recenter, sizeof player->recenter, "%s", value);
    return 1;
  }
  snprintf(why, why_bytes, "a player's settings are source, attachment, motionplus, sideways, buttons, pointer, gyro_speed and recenter");
  return 0;
}

// A number from `low` to `high`, both included.
static int number_in(const char *value, float low, float high, float *out, const char *key, char *why, size_t why_bytes) {
  char *end;
  errno = 0;
  float number = strtof(value, &end);
  if (end == value || *end || errno || !(number >= low && number <= high)) {
    snprintf(why, why_bytes, "%s is a number from %g to %g", key, low, high);
    return 0;
  }
  *out = number;
  return 1;
}

static const struct { const char *name; uint32_t button; } wii_buttons[] = {
  {"a", BUTTON_A}, {"b", BUTTON_B}, {"one", BUTTON_ONE}, {"two", BUTTON_TWO}, {"plus", BUTTON_PLUS}, {"minus", BUTTON_MINUS},
  {"c", BUTTON_NUNCHUK_C}, {"z", BUTTON_NUNCHUK_Z},
};

static int motion_key(MotionSettings *motion, const char *key, const char *value, char *why, size_t why_bytes) {
  char parts[LIST_MOST][32];
  if (!strcmp(key, "swing_gain")) return number_in(value, 0.1f, 8, &motion->swing_gain, key, why, why_bytes);
  if (!strcmp(key, "peak_hold")) return yes_or_no(value, &motion->peak_hold, key, why, why_bytes);
  if (!strcmp(key, "throw")) {
    if (!strcmp(value, "motion") || !strcmp(value, "meter")) {
      motion->throw_mode = !strcmp(value, "meter") ? THROW_METER : THROW_MOTION;
      return 1;
    }
    snprintf(why, why_bytes, "throw is motion (the controller's own) or meter (a power meter on the throw button)");
    return 0;
  }
  if (!strcmp(key, "throw_button")) {
    if (one_of(value, pad_buttons, sizeof pad_buttons / sizeof *pad_buttons) < 0) {
      snprintf(why, why_bytes, "throw_button is a controller button: a, b, x, y, l, r, zl, zr, plus, minus, home, capture, left_stick, right_stick or a dpad_ direction");
      return 0;
    }
    snprintf(motion->throw_button, sizeof motion->throw_button, "%s", value);
    return 1;
  }
  if (!strcmp(key, "throw_hold")) {
    int count = settings_list(value, parts, LIST_MOST);
    uint32_t hold = 0;
    for (int i = 0; i < count; i++) {
      size_t b = 0;
      while (b < sizeof wii_buttons / sizeof *wii_buttons && strcmp(parts[i], wii_buttons[b].name)) b++;
      if (b < sizeof wii_buttons / sizeof *wii_buttons) hold |= wii_buttons[b].button;
      else if (strcmp(parts[i], "none")) {
        snprintf(why, why_bytes, "throw_hold is Wii Remote buttons: a, b, one, two, plus, minus, c, z, or none");
        return 0;
      }
    }
    if (count < 0) {
      snprintf(why, why_bytes, "throw_hold takes at most %d buttons", LIST_MOST);
      return 0;
    }
    motion->throw_hold = hold;
    return 1;
  }
  if (!strcmp(key, "meter_seconds")) return number_in(value, 0.2f, 10, &motion->meter_seconds, key, why, why_bytes);
  if (!strcmp(key, "meter_curve")) return number_in(value, 0.1f, 10, &motion->meter_curve, key, why, why_bytes);
  if (!strcmp(key, "light_g")) return number_in(value, 0, 6, &motion->light_g, key, why, why_bytes);
  if (!strcmp(key, "medium_g")) return number_in(value, 0, 6, &motion->medium_g, key, why, why_bytes);
  if (!strcmp(key, "strong_g")) return number_in(value, 0, 6, &motion->strong_g, key, why, why_bytes);
  if (!strcmp(key, "strong_from_g")) return number_in(value, 0, 6, &motion->strong_from_g, key, why, why_bytes);
  if (!strcmp(key, "meter_zones")) {
    if (throw_meter_zones_parse(value, motion->meter_zones)) return 1;
    snprintf(why, why_bytes, "meter_zones is two shares of the bar, light (green) then medium (yellow), each 0.05 to 0.9, "
             "leaving at least 0.05 for strong (red): 0.4333 0.4333");
    return 0;
  }
  if (!strcmp(key, "swing_seconds")) return number_in(value, 0.05f, 0.6f, &motion->swing_seconds, key, why, why_bytes);
  if (!strcmp(key, "swing_direction") || !strcmp(key, "push_direction")) {
    float way[3];
    char end;
    if (sscanf(value, "%f %f %f %c", &way[0], &way[1], &way[2], &end) != 3 || (way[0] == 0 && way[1] == 0 && way[2] == 0) ||
        !isfinite(way[0]) || !isfinite(way[1]) || !isfinite(way[2])) {
      snprintf(why, why_bytes, "%s is three numbers, x y z in the remote's axes, not all 0: 0 1 0 is towards the screen", key);
      return 0;
    }
    memcpy(!strcmp(key, "swing_direction") ? motion->direction : motion->push, way, sizeof way);
    return 1;
  }
  snprintf(why, why_bytes, "[motion] has swing_gain, push_direction, peak_hold, throw, throw_button, throw_hold, meter_seconds, meter_curve, light_g, medium_g, strong_g, strong_from_g, meter_zones, swing_seconds and swing_direction");
  return 0;
}

static int on_key(void *context, const char *section, const char *key, const char *value, char *why, size_t why_bytes) {
  (void)context;
  int player;
  char end;
  if (sscanf(section, "player%d%c", &player, &end) == 1 && player >= 1 && player <= PLAYERS) {
    return player_key(&settings.players[player - 1], key, value, why, why_bytes);
  }
  if (!strcmp(section, "remotes")) {
    static const char *modes[] = {"auto", "real", "simulated", "loopback"};
    if (!strcmp(key, "mode") && one_of(value, modes, 4) >= 0) {
      snprintf(settings.remote_mode, sizeof settings.remote_mode, "%s", value);
      return 1;
    }
    snprintf(why, why_bytes, "[remotes] has mode = auto, real, simulated or loopback");
    return 0;
  }
  if (!strcmp(section, "board")) {
    if (!strcmp(key, "source") && (!strcmp(value, "keyboard") || !strcmp(value, "none"))) {
      settings.board = !strcmp(value, "keyboard");
      return 1;
    }
    snprintf(why, why_bytes, "[board] has source = keyboard or none");
    return 0;
  }
  if (!strcmp(section, "motion")) return motion_key(&settings.motion, key, value, why, why_bytes);
  if (!strcmp(section, "pads")) {
    if (!strcmp(key, "join") && (!strcmp(value, "connect") || !strcmp(value, "press"))) {
      settings.join_on_press = !strcmp(value, "press");
      return 1;
    }
    snprintf(why, why_bytes, "[pads] has join = connect or press");
    return 0;
  }
  if (!strcmp(section, "menu")) {
    MenuSettings *menu = &settings.menu;
    if (!strcmp(key, "settings")) return yes_or_no(value, &menu->on, key, why, why_bytes);
    if (!strcmp(key, "button")) {
      if (one_of(value, pad_buttons, sizeof pad_buttons / sizeof *pad_buttons) < 0) {
        snprintf(why, why_bytes, "[menu] button is a controller button: a, b, x, y, l, r, zl, zr, plus, minus, left_stick, right_stick or a dpad_ direction");
        return 0;
      }
      snprintf(menu->button, sizeof menu->button, "%s", value);
      return 1;
    }
    if (!strcmp(key, "title_file")) {
      if (strlen(value) >= sizeof menu->title_file) {
        snprintf(why, why_bytes, "[menu] title_file is at most %d letters", (int)sizeof menu->title_file - 1);
        return 0;
      }
      snprintf(menu->title_file, sizeof menu->title_file, "%s", !strcmp(value, "none") ? "" : value);
      return 1;
    }
    snprintf(why, why_bytes, "[menu] has settings (yes or no), button and title_file");
    return 0;
  }
  if (!strcmp(section, "keys")) {
    int control = one_of(key, control_names, KEY_CONTROLS);
    if (control < 0) {
      snprintf(why, why_bytes, "%s isn't a control: they're listed in the file the console writes", key);
      return 0;
    }
    return bind_keys((KeyControl)control, value, why, why_bytes);
  }
  snprintf(why, why_bytes, "the sections are [remotes], [player1] to [player%d], [motion], [pads], [board] and [keys]", PLAYERS);
  return 0;
}

// Only one player can have the keyboard, or the mouse.
static int check(char *error, size_t error_bytes) {
  for (int source = SOURCE_KEYBOARD; source <= SOURCE_MOUSE; source <<= 1) {
    int holders = 0;
    for (int p = 0; p < PLAYERS; p++) holders += (settings.players[p].sources & source) != 0;
    if (holders > 1) {
      snprintf(error, error_bytes, "only one player can have the %s", source == SOURCE_KEYBOARD ? "keyboard" : "mouse");
      return 0;
    }
  }
  return 1;
}

int controllers_load_text(const char *text, char *error, size_t error_bytes) {
  set_defaults();
  int line = settings_parse(text, on_key, 0, error, error_bytes);
  if (!line && !check(error, error_bytes)) return -1;  // A mistake across lines, not in one.
  return line;
}

__attribute__((weak)) const char *controllers_preset = 0;  // Not const: never folded.

int controllers_load_layers(const char *preset, const char *text, char *error, size_t error_bytes) {
  set_defaults();
  if (preset) {
    int line = settings_parse(preset, on_key, 0, error, error_bytes);
    if (line) return line > 0 ? -line : line;
  }
  int line = settings_parse(text, on_key, 0, error, error_bytes);
  if (!line && !check(error, error_bytes)) return CONTROLLERS_ACROSS_LINES;
  return line;
}

const char *controllers_default_text(void) {
  static char text[12288];
  size_t at = 0;
#define PUT(...) at += (size_t)snprintf(text + at, sizeof text - at, __VA_ARGS__)
  PUT("# NativeU's controllers. Every setting is shown at its default, after a #. To change\n"
      "# one, take its # away and edit it. The environment variables WII_RECOMP_REMOTES and\n"
      "# WII_RECOMP_ATTACHMENT, when set, win over [remotes] mode and player 1's attachment.\n\n"
      "[remotes]\n"
      "# Real Wii Remotes and Balance Boards: auto takes real ones as they link and simulates\n"
      "# the rest; real, simulated or loopback.\n"
      "# mode = auto\n");
  for (int p = 0; p < PLAYERS; p++) {
    PUT("\n[player%d]\n", p + 1);
    if (p == 0) {
      PUT("# What drives this player: keyboard, mouse, pad (the next controller to connect),\n"
          "# pad:<serial number> (that one controller), or none. Several, with commas.\n");
    }
    PUT("# source = %s\n", p == 0 ? "keyboard, mouse, pad" : "pad");
    if (p == 0) PUT("# What's plugged into the remote: none, nunchuk or classic. F2 changes it while playing.\n");
    PUT("# attachment = nunchuk\n");
    if (p == 0) PUT("# A Wii MotionPlus between the remote and its attachment, for the games that use one: yes or no. F3 changes it.\n");
    PUT("# motionplus = no\n");
    if (p == 0) PUT("# A controller held sideways, as a Wii Remote alone is in some games: yes or no.\n");
    PUT("# sideways = no\n");
    if (p == 0) {
      PUT("# The player's own buttons, over the layout's: controller:wii pairs, with commas. Controller\n"
          "# buttons: a, b, x, y, l, r, zl, zr, plus, minus, left_stick, right_stick, dpad_up/down/left/right.\n"
          "# Wii buttons: a, b, one, two, plus, minus, home, up, down, left, right, c, z, or shake.\n"
          "# A title may come with its own (the program's preset); a line here wins over it.\n"
          "# For example, a remote held sideways: buttons = a:two, b:one, x:two, y:one, l:a, zl:b, r:shake, zr:shake\n");
    }
    PUT("# buttons = none\n");
    if (p == 0) PUT("# What moves the pointer: mouse, gyro, stick (a controller's right stick) or none.\n");
    PUT("# pointer = %s\n", p == 0 ? "mouse, gyro" : "gyro");
    if (p == 0) PUT("# How fast the gyro moves the pointer, and the button that brings it back to the middle.\n");
    PUT("# gyro_speed = 1.0\n# recenter = right_stick\n");
  }
  PUT("\n[motion]\n"
      "# For controllers that can't swing as a Wii Remote does. A Wii Remote swung hard reads 3 g\n"
      "# or more; a controller held in both hands and pushed reads far less, so games take it for\n"
      "# a weak swing. swing_gain makes a controller's own motion bigger, around gravity, from 0.1\n"
      "# to 8; peak_hold (yes or no) keeps the strongest sample between the remote's reports.\n"
      "# swing_gain = 1.0\n"
      "# Where a push towards the screen goes, in the remote's axes (x right, y towards the screen,\n"
      "# z out of its face), for games that read a throw as a chop: 0 0 -1 makes a push a chop down.\n"
      "# push_direction = 0 1 0\n"
      "# peak_hold = no\n"
      "# throw: motion leaves swings to the controller's own motion. meter shows a power meter\n"
      "# while throw_button is held, its marker sweeping from end to end; letting go swings the\n"
      "# remote, strong with the marker in the middle, medium either side and light at the ends.\n"
      "# throw_hold is held on the remote with it, until the swing lets go.\n"
      "# throw = motion\n"
      "# throw_button = r\n"
      "# throw_hold = a\n"
      "# The meter: seconds from end to end, and how strength falls from the middle, as\n"
      "# 1 - |position|^meter_curve (1 is even; higher keeps the middle strong for longer).\n"
      "# meter_seconds = 1.2\n"
      "# meter_curve = 1.0\n"
      "# How much of the bar is light (green, the two ends together) and medium (yellow, both\n"
      "# sides together); strong (red, the middle) is the rest. The word WII_RECOMP_METER_ZONES\n"
      "# (the same two numbers) wins over this line.\n"
      "# meter_zones = 0.4333 0.4333\n"
      "# The swing it makes: its peak in g (0 to 6) at the ends, where the medium part starts and in\n"
      "# the middle, its length in seconds, and its way in the remote's axes (x right, y towards the\n"
      "# screen, z out of its face).\n"
      "# light_g = 3.35\n"
      "# medium_g = 3.75\n"
      "# strong_g = 5.2\n"
      "# Where the strong part starts, in g; light stops 0.15 g under medium_g and medium 0.15 g\n"
      "# under this, so no throw falls between two of the game's strengths.\n"
      "# strong_from_g = 4.55\n"
      "# swing_seconds = 0.32\n"
      "# swing_direction = 0 0 -1\n");
  PUT("\n[pads]\n"
      "# When a controller becomes a player: connect (in the order they connect) or press (in the\n"
      "# order of their first button press, which is swallowed; a controller that is connected\n"
      "# but never used, such as a driver's stand-in, then takes no one's place).\n"
      "# join = connect\n");
  PUT("\n[menu]\n"
      "# A settings screen of the console's own over the game, for each player's gyro aiming (on or\n"
      "# off, speed, inverted axes), kept in gyro.ini beside this file, never in the game's save:\n"
      "# turn settings to yes, then hold `button` (minus) a moment; a tap is still the button.\n"
      "# title_file is part of a disc file's name read at the game's title, where a hint shows\n"
      "# (none for no hint). The word WII_RECOMP_SETTINGS_MENU (0 or 1) wins over settings.\n"
      "# settings = no\n"
      "# button = minus\n"
      "# title_file = none\n");
  PUT("\n[board]\n"
      "# The simulated Balance Board, in games made for one: keyboard, or none.\n"
      "# source = keyboard\n\n"
      "[keys]\n"
      "# The keyboard's controls, for the player it drives, and their keys: letters, digits,\n"
      "# f1 to f12, up, down, left, right, enter, backspace, space, tab, escape, minus, equal,\n"
      "# left_shift and so on, or none. Up to %d keys each, with commas.\n", KEYS_PER_CONTROL);
  for (int c = 0; c < KEY_CONTROLS; c++) PUT("# %s = %s\n", control_names[c], default_keys[c]);
#undef PUT
  return text;
}

// Before the file is read, as in tests, everything is at its default.
static void ready(void) {
  if (!settings.ready) set_defaults();
}

const PlayerSettings *controllers_player(int player) {
  ready();
  return &settings.players[player >= 0 && player < PLAYERS ? player : 0];
}

static int player_with(int source) {
  for (int p = 0; p < PLAYERS; p++) {
    if (controllers_player(p)->sources & source) return p;
  }
  return -1;
}

int controllers_keyboard_player(void) { return player_with(SOURCE_KEYBOARD); }
int controllers_mouse_player(void) { return player_with(SOURCE_MOUSE); }
int controllers_board(void) {
  ready();
  return settings.board;
}
const MenuSettings *controllers_menu(void) {
  ready();
  return &settings.menu;
}
const MotionSettings *controllers_motion(void) {
  ready();
  return &settings.motion;
}

int controllers_join_on_press(void) {
  ready();
  return settings.join_on_press;
}


int controllers_controls_for(int key, KeyControl controls[], int most) {
  ready();
  int count = 0;
  for (int c = 0; c < KEY_CONTROLS && count < most; c++) {
    for (int i = 0; i < settings.key_counts[c]; i++) {
      if (settings.keys[c][i] == key) {
        controls[count++] = (KeyControl)c;
        break;
      }
    }
  }
  return count;
}

int controllers_zones_word(MotionSettings *motion, const char *word) {
  if (!word || !*word) return 0;
  if (throw_meter_zones_parse(word, motion->meter_zones)) {
    fprintf(stderr, "controllers: the throw meter's parts from WII_RECOMP_METER_ZONES: light %.3f, medium %.3f, strong %.3f\n",
            (double)motion->meter_zones[0], (double)motion->meter_zones[1], (double)(1 - motion->meter_zones[0] - motion->meter_zones[1]));
    return 1;
  }
  fprintf(stderr, "controllers: WII_RECOMP_METER_ZONES is two shares of the bar (light medium, e.g. 0.4333 0.4333), not \"%s\": "
          "kept light %.3f, medium %.3f\n", word, (double)motion->meter_zones[0], (double)motion->meter_zones[1]);
  return -1;
}

static void stop(const char *path, int line, const char *why) {
  if (line > 0) fprintf(stderr, "stop: %s line %d: %s\n", path, line, why);
  else fprintf(stderr, "stop: %s: %s\n", path, why);
  exit(1);
}

void controllers_start(void) {
  const char *path = getenv("WII_RECOMP_CONTROLLERS");
  if (!path) path = "controllers.ini";
  FILE *file = fopen(path, "r");
  if (!file) {
    file = fopen(path, "w");
    if (!file) stop(path, 0, strerror(errno));
    fputs(controllers_default_text(), file);
    fclose(file);
    fprintf(stderr, "controllers: wrote %s with every setting at its default\n", path);
    file = fopen(path, "r");
    if (!file) stop(path, 0, strerror(errno));
  }
  static char text[65536];
  size_t bytes = fread(text, 1, sizeof text - 1, file);
  int too_long = !feof(file);
  fclose(file);
  if (too_long) stop(path, 0, "it's longer than a settings file can be");
  text[bytes] = 0;
  char error[256];
  int line = controllers_load_layers(controllers_preset, text, error, sizeof error);
  if (line == CONTROLLERS_ACROSS_LINES) stop(path, 0, error);
  if (line < 0) stop("the title's controller preset", -line, error);
  if (line) stop(path, line, error);
  if (controllers_preset) fprintf(stderr, "controllers: the title's preset, then %s\n", path);
  setenv("WII_RECOMP_REMOTES", settings.remote_mode, 0);  // For remote_link.c, unless it's set already.
  input_board_enable(settings.board);
  input_peak_hold(settings.motion.peak_hold);
  controllers_zones_word(&settings.motion, getenv("WII_RECOMP_METER_ZONES"));
  // (boomblox-meterzones-0102) the settings screen and the player's gyro choices (their own file)
  settings_menu_configure(&settings.menu, getenv("WII_RECOMP_SETTINGS_MENU"));
  gyro_prefs_start();
  // Players with a keyboard or mouse are there from the start; the others come with a controller.
  const char *chosen = getenv("WII_RECOMP_ATTACHMENT");
  for (int p = 0; p < PLAYERS; p++) {
    const PlayerSettings *player = &settings.players[p];
    input_connect(p, (player->sources & (SOURCE_KEYBOARD | SOURCE_MOUSE)) != 0);
    Attachment attachment = player->attachment;
    if (p == 0 && chosen && !input_attachment_named(chosen, &attachment)) {
      fprintf(stderr, "stop: WII_RECOMP_ATTACHMENT is none, nunchuk or classic, not %s\n", chosen);
      exit(1);
    }
    input_attach(p, attachment);
    input_attach_motionplus(p, player->motionplus);
  }
}
