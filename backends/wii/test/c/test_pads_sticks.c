// kirby3p2: every controller's left stick moves its own player, as player 1's does (pads.c with SDL's virtual
// controllers, the controller file the app ships: argv[1]). Only the stick is used, never the D-pad. With the old
// file (argv[2] = "old": player 1's section only) players 2 and 3 get no direction from the stick: the bug.
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "harness.h"
#include "controllers.h"
#include "input.h"
#include "pads.h"
#include <SDL3/SDL.h>

// Only the virtual controllers: a real one connected to the machine running the test would take a player.
static void virtual_only(void) {
  SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE);
  SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_MFI, "0", SDL_HINT_OVERRIDE);
  SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_IOKIT, "0", SDL_HINT_OVERRIDE);
  const char *each[] = {SDL_HINT_JOYSTICK_HIDAPI_SWITCH, SDL_HINT_JOYSTICK_HIDAPI_SWITCH2, SDL_HINT_JOYSTICK_HIDAPI_JOY_CONS,
                        SDL_HINT_JOYSTICK_HIDAPI_PS4, SDL_HINT_JOYSTICK_HIDAPI_PS5, SDL_HINT_JOYSTICK_HIDAPI_XBOX};
  for (size_t i = 0; i < sizeof each / sizeof *each; i++) SDL_SetHintWithPriority(each[i], "0", SDL_HINT_OVERRIDE);
}

static _Atomic uint64_t now;
uint64_t time_base(void) { return now; }

static void run(float seconds) {
  for (int i = 0; i < (int)(seconds * 250); i++) {
    pads_poll();
    now += 4 * 60750;
    nanosleep(&(struct timespec){0, 4000000}, 0);
  }
}

static void send(const char *line) {
  CHECK(pads_command(line));
  run(0.05f);
}

static char *slurp(const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  static char text[16384];
  size_t n = fread(text, 1, sizeof text - 1, file);
  fclose(file);
  text[n] = 0;
  return text;
}

enum { DIRECTIONS = BUTTON_LEFT | BUTTON_RIGHT | BUTTON_UP | BUTTON_DOWN };

int main(int argc, char **argv) {
  int old = argc > 2 && !strcmp(argv[2], "old");
  char error[256];
  const char *text = slurp(argv[1]);
  CHECK(text != 0);
  CHECK_EQ(controllers_load_text(text, error, sizeof error), 0);
  virtual_only();
  pads_start();
  input_connect(0, 1);
  for (int p = 0; p < 4; p++) input_attach(p, controllers_player(p)->attachment);
  send("pad add pro\n");
  send("pad add pro\n");
  send("pad add pro\n");
  CHECK(input_connected(0) && input_connected(1) && input_connected(2));
  // Held sideways, the remote's D-pad turns a quarter: stick right = the remote's down, left = up (right and left on
  // the screen), stick up = the remote's right, down = its left.
  static const struct { float x, y; uint32_t want; } ways[] = {
    {1, 0, BUTTON_DOWN}, {-1, 0, BUTTON_UP}, {0, 1, BUTTON_RIGHT}, {0, -1, BUTTON_LEFT},
    {0.6f, 0, BUTTON_DOWN}, {0.2f, 0, 0},  // past the dead zone (0.3) and inside it
  };
  for (size_t way = 0; way < sizeof ways / sizeof *ways; way++) {
    for (int p = 1; p <= 3; p++) {
      char line[64];
      snprintf(line, sizeof line, "pad stick %d left %.2f %.2f\n", p, ways[way].x, ways[way].y);
      send(line);
      // This player only: the others' sticks are at rest.
      for (int q = 0; q < 3; q++) {
        uint32_t got = input_buttons(q) & DIRECTIONS;
        if (q == p - 1) {
          if (old && q > 0) CHECK_EQ(got, 0);
          else CHECK_EQ(got, ways[way].want);
        } else {
          CHECK_EQ(got, 0);
        }
      }
      snprintf(line, sizeof line, "pad stick %d left 0 0\n", p);
      send(line);
      CHECK_EQ(input_buttons(p - 1) & DIRECTIONS, 0);
    }
  }
  // All three at once, different ways: each its own.
  send("pad stick 1 left 1 0\n");
  send("pad stick 2 left -1 0\n");
  send("pad stick 3 left 1 0\n");
  if (old) {
    CHECK_EQ(input_buttons(0) & DIRECTIONS, BUTTON_DOWN);
    CHECK_EQ(input_buttons(1) & DIRECTIONS, 0);
    CHECK_EQ(input_buttons(2) & DIRECTIONS, 0);
  } else {
    CHECK_EQ(input_buttons(0) & DIRECTIONS, BUTTON_DOWN);
    CHECK_EQ(input_buttons(1) & DIRECTIONS, BUTTON_UP);
    CHECK_EQ(input_buttons(2) & DIRECTIONS, BUTTON_DOWN);
  }
  return finish();
}
