// Controllers with [pads] join = press (pads.c through SDL's virtual controllers): a
// controller that is connected first but never pressed takes no one's place, the first one
// pressed becomes player 1, its joining press never reaches the game, and the idle one
// becomes player 2 when it is pressed at last. Compiled with pads.c, pad_map.c, input.c,
// controllers.c and settings_file.c, and SDL3.
#include <math.h>
#include <time.h>
#include "harness.h"
#include "controllers.h"
#include "input.h"
#include "pads.h"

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
  char error[256];
  CHECK_EQ(controllers_load_text("[player1]\nsource = pad\n[pads]\njoin = press\n", error, sizeof error), 0);
  CHECK(controllers_join_on_press());
  input_connect(0, 0);  // As controllers_start leaves a player whose only source is a controller.
  pads_start();
  send("pad add joycons\n");  // Connected first, as a driver's stand-in is, and never used.
  send("pad add pro\n");
  CHECK(!input_connected(0) && !input_connected(1));
  // A stick alone doesn't join.
  send("pad stick 1 left 1 0\n");
  CHECK(!input_connected(0));
  send("pad stick 1 left 0 0\n");
  // The Pro Controller's first press makes it player 1; the press itself is swallowed.
  send("pad hold 2 a\n");
  CHECK(input_connected(0));
  CHECK(!input_connected(1));
  CHECK_EQ(input_buttons(0), 0);
  send("pad release 2 a\n");
  CHECK_EQ(input_buttons(0), 0);
  // After it is let go, its buttons are the game's.
  send("pad hold 2 a\n");
  CHECK_EQ(input_buttons(0), BUTTON_A);
  send("pad release 2 a\n");
  CHECK_EQ(input_buttons(0), 0);
  // Its gyro moves player 1's pointer.
  send("pad turn 2 10 0\n");
  run(0.3f);
  PlayerState state;
  input_snapshot(0, &state);
  CHECK(state.pointer_x > 0.4f);
  // The idle pair joins as player 2 with its own first press (a trigger counts).
  send("pad hold 1 zr\n");
  CHECK(input_connected(1));
  CHECK_EQ(input_buttons(1), 0);
  send("pad release 1 zr\n");
  send("pad hold 1 b\n");
  CHECK(input_buttons(1) != 0);
  send("pad release 1 b\n");
  // Leaving frees the slot as before.
  send("pad remove 2\n");
  CHECK(!input_connected(0));
  send("pad remove 1\n");
  CHECK(!input_connected(1));

  // Only player 1 takes a controller now. A second press while it's taken finds no one;
  // once player 1's controller goes, the waiting one's next press (not its held one) joins.
  CHECK_EQ(controllers_load_text("[player1]\nsource = pad\n[player2]\nsource = none\n[player3]\nsource = none\n"
                                 "[player4]\nsource = none\n[pads]\njoin = press\n", error, sizeof error), 0);
  send("pad add pro\n");    // Virtual 1, in the slot the pair left: it waits again.
  send("pad add joycons\n");  // Virtual 2.
  CHECK(!input_connected(0));
  // Turned while it waits: that only calibrates it, and its pointer starts from the middle.
  send("pad turn 1 10 0\n");
  run(0.3f);
  // A joining press of two buttons stays swallowed until both are let go.
  send("pad hold 1 a\n");
  CHECK(input_connected(0));
  input_snapshot(0, &state);
  CHECK(fabsf(state.pointer_x) < 0.05f);
  send("pad hold 1 b\n");
  send("pad release 1 a\n");
  CHECK_EQ(input_buttons(0), 0);
  send("pad release 1 b\n");
  send("pad hold 1 b\n");
  CHECK_EQ(input_buttons(0), BUTTON_B);
  send("pad release 1 b\n");
  send("pad hold 2 a\n");  // No player is free.
  CHECK(!input_connected(1));
  send("pad remove 1\n");
  CHECK(!input_connected(0));
  CHECK(!input_connected(0));  // Still held from before: that's not a new press.
  send("pad release 2 a\n");
  send("pad hold 2 x\n");
  CHECK(input_connected(0));
  CHECK_EQ(input_buttons(0), 0);
  send("pad release 2 x\n");
  send("pad remove 2\n");
  // A waiting controller that leaves says so and touches no player.
  send("pad add pro\n");
  send("pad remove 1\n");
  CHECK(!input_connected(0));
  return finish();
}
