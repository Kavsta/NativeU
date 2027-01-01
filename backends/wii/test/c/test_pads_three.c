// kirby3p: three controllers, three players (pads.c, with SDL's virtual controllers standing in for real ones).
// Each controller reaches its own player and no other; the third can come and go (hot-plug) without the first two
// noticing; with two controllers player 3 is not there at all. Compiled as test_pads_virtual.c is.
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

int main(void) {
  virtual_only();
  pads_start();
  input_connect(0, 1);  // As controllers_start leaves player 1 with the defaults.
  for (int p = 0; p < 3; p++) input_attach(p, ATTACHMENT_NONE);
  // Two controllers: players 1 and 2, and no player 3 or 4.
  send("pad add pro\n");
  send("pad add pro\n");
  CHECK(input_connected(0) && input_connected(1) && !input_connected(2) && !input_connected(3));
  send("pad hold 1 a\n");
  send("pad hold 2 b\n");
  uint32_t one = input_buttons(0), two = input_buttons(1);
  CHECK(one && two && one != two);
  CHECK_EQ(input_buttons(2), 0);
  // The third arrives while the others hold their buttons: player 3 joins, players 1 and 2 are as they were.
  send("pad add pro\n");
  CHECK(input_connected(0) && input_connected(1) && input_connected(2) && !input_connected(3));
  CHECK_EQ(input_buttons(0), one);
  CHECK_EQ(input_buttons(1), two);
  CHECK_EQ(input_buttons(2), 0);
  // Its buttons reach player 3 only.
  send("pad hold 3 a\n");
  CHECK_EQ(input_buttons(2), one);  // the same button as controller 1's, on its own player
  CHECK_EQ(input_buttons(0), one);
  CHECK_EQ(input_buttons(1), two);
  send("pad release 1 a\n");
  CHECK_EQ(input_buttons(0), 0);
  CHECK_EQ(input_buttons(2), one);
  send("pad release 3 a\n");
  send("pad hold 3 b\n");
  CHECK_EQ(input_buttons(2), two);
  CHECK_EQ(input_buttons(1), two);
  CHECK_EQ(input_buttons(0), 0);
  // It leaves: player 3 goes, with nothing held; player 2 still holds its button.
  send("pad remove 3\n");
  CHECK(input_connected(0) && input_connected(1) && !input_connected(2));
  CHECK_EQ(input_buttons(2), 0);
  CHECK_EQ(input_buttons(1), two);
  // And comes back: player 3 again, not a fourth.
  send("pad add pro\n");
  CHECK(input_connected(2) && !input_connected(3));
  send("pad hold 3 a\n");
  CHECK_EQ(input_buttons(2), one);
  CHECK_EQ(input_buttons(1), two);
  return finish();
}
