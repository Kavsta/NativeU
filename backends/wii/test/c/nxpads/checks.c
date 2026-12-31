// SPDX-License-Identifier: MPL-2.0
// The nxplayers adapter in nx_pads.c (NX_PLAYERS > 1), on the fake console of harness.h: each test is a fresh process
// (nx_pads.c's statics). "checks" runs the tests; "checks <name>" runs one (stuck_tilt / handheld_sensor_for_pro: bugs
// these found, fixed 12-30).
#include <sys/wait.h>
#include <unistd.h>

#include "harness.h"

static int g_checks, g_failed;
static const char *g_test = "?";
static void check_at(int ok, const char *what, int line) {
  g_checks++;
  if (!ok) g_failed++, printf("FAIL: %s: %s (line %d)\n", g_test, what, line);
}
#define check(ok, what) check_at((ok) != 0, what, __LINE__)

static size_t mark(void) { return drain(), g_len; }
static int count(size_t from, const char *part) {  // lines since `from` that start with `part`
  int n = 0;
  size_t len = strlen(part);
  for (const char *at = g_log + from; *at;) {
    if (!strncmp(at, part, len)) n++;
    const char *end = strchr(at, '\n');
    at = end ? end + 1 : at + strlen(at);
  }
  return n;
}
static int exact(size_t from, const char *line) {
  char whole[160];
  snprintf(whole, sizeof whole, "%s\n", line);
  return count(from, whole);
}

#define FULL HidNpadStyleTag_NpadFullKey
#define DUAL HidNpadStyleTag_NpadJoyDual
#define LEFTJ HidNpadStyleTag_NpadJoyLeft
#define RIGHTJ HidNpadStyleTag_NpadJoyRight
#define HELD HidNpadStyleTag_NpadHandheld

static void start_with(int players, int auto_split) {
  char word[4];
  harness_reset();
  snprintf(word, sizeof word, "%d", players);
  setenv("NX_PLAYERS", word, 1);
  if (!auto_split) setenv("NX_JOY_AUTOSPLIT", "0", 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start();
  drain();
}
static void start(int players) { start_with(players, 1); }
static uint32_t wii(uint32_t pad_bits, PadLayout layout) {
  PadInput in = {0};
  in.buttons = pad_bits;
  return pad_wii_buttons(&in, layout);
}

static void join_leave(int players) {
  start(players);
  plug(HANDHELD, HELD);
  size_t m = mark();
  polls(3);
  check(count(m, "connect") == 0, "player 1 is there from the start: no input_connect");
  for (int p = 1; p < players; p++) {
    char on[32], off[32], none[32];
    snprintf(on, sizeof on, "connect %d 1", p), snprintf(off, sizeof off, "connect %d 0", p);
    snprintf(none, sizeof none, "buttons %d 0x0", p);
    plug(p, FULL);
    m = mark();
    polls(10);
    check(exact(m, on) == 1 && count(m, "connect") == 1, "arrival: connect(p,1) once, no other connect");
    press(p, HidNpadButton_A), poll();
    plug(p, 0);
    m = mark();
    polls(10);
    check(exact(m, off) == 1 && count(m, "connect") == 1, "leave: connect(p,0) once");
    const char *a = strstr(g_log + m, none), *b = strstr(g_log + m, off);
    check(a && b && a < b, "leave: the buttons are released before the disconnect");
    check(g_buttons[p] == 0 && !g_connected[p], "leave: nothing left held");
    plug(p, FULL);
    m = mark();
    polls(10);
    check(exact(m, on) == 1 && count(m, "connect") == 1, "the same id back: the same player, connect once");
  }
  m = mark();
  plug(players, FULL), polls(5);  // one controller too many
  check(count(m, "connect") == 0, "a controller beyond NX_PLAYERS joins nobody");
  for (int i = 0; i < PLAYERS; i++) check(g_connected[i] == (i >= 1 && i < players), "the connected set is P2..Pn");
}
static void t_join_leave_2(void) { join_leave(2); }
static void t_join_leave_3(void) { join_leave(3); }
static void t_join_leave_4(void) { join_leave(4); }

static void t_isolation(void) {
  start(4);
  plug(HANDHELD, HELD), plug(0, FULL), plug(1, FULL);
  polls(2);
  press(HANDHELD, HidNpadButton_X), sticks(HANDHELD, 32767, 0, 0, 0);
  press(0, HidNpadButton_B), sticks(0, 0, -32767, 0, 0);
  size_t m = mark();
  polls(3);
  check(g_buttons[0] == wii(PAD_X, PAD_AS_REMOTE), "P1 gets its own buttons only");
  check(g_buttons[1] == wii(PAD_B, PAD_AS_REMOTE), "P2 gets its own buttons only");
  check(g_buttons[2] == 0, "P3 gets nothing");
  check(g_nunchuk[0][0] == 1 && g_nunchuk[0][1] == 0, "P1's stick is P1's");
  check(g_nunchuk[1][0] == 0 && g_nunchuk[1][1] == -1, "P2's stick is P2's");
  check(g_nunchuk[2][0] == 0 && g_nunchuk[2][1] == 0, "P3's stick is still");
  check(exact(m, "sampled 0") == 3 && exact(m, "sampled 1") == 3 && exact(m, "sampled 2") == 3 && exact(m, "sampled 3") == 0,
        "each connected player sampled once a poll");
  press(0, 0), sticks(0, 0, 0, 0, 0), polls(2);
  check(g_buttons[1] == 0 && g_buttons[0] == wii(PAD_X, PAD_AS_REMOTE), "P2 lets go, P1 keeps holding");
  press(HANDHELD, 0), press(1, HidNpadButton_A), polls(2);
  check(g_buttons[0] == 0 && g_buttons[1] == 0 && g_buttons[2] == wii(PAD_A, PAD_AS_REMOTE), "No2's A is P3's alone");
}

static void t_per_player_layout(void) {
  start(3);
  g_attachment[1] = ATTACHMENT_CLASSIC;
  g_settings[2].sideways = 1;
  g_settings[1].buttons.from = PAD_Y, g_settings[1].buttons.to[3] = BUTTON_PLUS;
  plug(HANDHELD, HELD), plug(0, FULL), plug(1, FULL);
  polls(2);
  press(0, HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Y), sticks(0, 32767, 0, 0, -32767);
  sticks(1, 0, 32767, 0, 0);
  size_t m = mark();
  polls(2);
  PadInput in = {0};
  in.buttons = PAD_ZL | PAD_ZR | PAD_Y, in.triggers[0] = 1, in.triggers[1] = 1;
  in.stick = pad_stick_dpad(1, 0, 0);
  check(g_buttons[1] == pad_wii_buttons_mapped(&in, PAD_AS_CLASSIC, &g_settings[1].buttons), "P2: its Classic layout and map");
  check(g_classic[1][0] == 1 && g_classic[1][1] == 0 && g_classic[1][2] == 0 && g_classic[1][3] == -1, "P2: both Classic sticks");
  check(count(m, "nunchuk 1") == 0 && count(m, "classic 0") == 0, "P2's sticks go to P2's attachment only");
  check(g_buttons[2] == BUTTON_RIGHT, "P3 sideways (its own setting): stick up = the remote's right");
  check(count(m, "nunchuk 2") == 0 && count(m, "classic 2") == 0, "P3 sideways: no attachment stick written");
  check(g_buttons[0] == 0, "none of it reaches P1");
  check(count(m, "player? 1") > 0 && count(m, "player? 2") > 0, "each player's own settings read");
}

static void t_shake(void) {
  start(2);
  plug(HANDHELD, HELD), plug(0, FULL);
  polls(2);
  press(0, HidNpadButton_R);
  size_t m = mark();
  polls(5);
  check(exact(m, "shake 1") == 1 && count(m, "shake 0") == 0, "P2's R shakes P2 once while held");
  press(0, 0), poll(), press(0, HidNpadButton_R), poll();
  check(exact(m, "shake 1") == 2, "and again on the next press");
  press(0, 0), press(HANDHELD, HidNpadButton_R);
  m = mark();
  polls(3);
  check(exact(m, "shake 0") == 1 && count(m, "shake 1") == 0, "P1's R shakes P1 alone");
  // (review 12-30) P2 leaves holding R and comes back holding it: a new press for the game (a new shake)
  press(HANDHELD, 0), press(0, HidNpadButton_R), polls(2);
  plug(0, 0), polls(2);
  plug(0, FULL), press(0, HidNpadButton_R);
  m = mark();
  polls(2);
  check(exact(m, "shake 1") == 1, "P2 back holding R: one new shake (its last buttons forgotten on leaving)");
}

static void single_attachment(int p, int first_id) {
  char none[32], back[32];
  snprintf(none, sizeof none, "attach %d %d", p, ATTACHMENT_NONE);
  snprintf(back, sizeof back, "attach %d %d", p, ATTACHMENT_NUNCHUK);
  plug(first_id, RIGHTJ);
  size_t m = mark();
  polls(10);
  check(exact(m, none) == 1 && count(m, "attach ") == 1, "a single Joy-Con: ATTACHMENT_NONE, once");
  check(g_attachment[p] == ATTACHMENT_NONE, "and stays so");
  press(first_id, HidNpadButton_X), sticks(first_id, 0, 0, 0, 32767);
  poll();
  PadInput in = {0};
  in.buttons = PAD_A, in.stick = pad_stick_dpad(1, 0, 0);
  check(g_buttons[p] == pad_wii_buttons(&in, PAD_AS_SIDEWAYS), "held sideways: X is A, its stick's up is the player's right");
  press(first_id, 0), sticks(first_id, 0, 0, 0, 0);
  plug(first_id, DUAL);  // the pair again
  m = mark();
  polls(10);
  check(exact(m, back) == 1 && count(m, "attach ") == 1, "the pair again: the saved attachment back, once");
  press(first_id, HidNpadButton_A), poll();
  check(g_buttons[p] == wii(PAD_A, PAD_AS_REMOTE), "upright again");
  press(first_id, 0);
  plug(first_id, LEFTJ), polls(3);
  check(g_attachment[p] == ATTACHMENT_NONE, "single again: none again");
  plug(first_id, DUAL), polls(3);
  check(g_attachment[p] == ATTACHMENT_NUNCHUK, "and back again");
}
static void t_single_p1(void) {
  start_with(2, 0);  // a pair that stays a pair (NX_JOY_AUTOSPLIT=0) and singles: the attachment saved and put back
  single_attachment(0, 0);
}
static void t_single_p2(void) {
  start_with(3, 0);
  plug(HANDHELD, HELD), polls(2);
  single_attachment(1, 1);
  check(g_attachment[0] == ATTACHMENT_NUNCHUK && g_attachment[2] == ATTACHMENT_NUNCHUK, "other players' attachments untouched");
}
static void t_split_through_adapter(void) {
  start(2);
  plug(0, DUAL), polls(2);
  press(0, HidNpadButton_LeftSL | HidNpadButton_LeftSR);
  size_t m = mark();
  for (int i = 0; i < 40; i++) poll();
  check(count(m, "hid hidSetNpadJoyAssignmentModeSingleByDefault(0)") == 1, "SL + SR: the adapter makes the split call");
  press(0, 0), polls(5);
  check(exact(m, "connect 1 1") == 1, "the right Joy-Con joins as P2");
  check(g_attachment[0] == ATTACHMENT_NONE && g_attachment[1] == ATTACHMENT_NONE, "both single: nothing plugged in");
}

// USER 12-30 HW (d63e515): started handheld, Joy-Cons taken off -> one pair on No2 for P1. Now it splits by itself.
static void t_auto_split(void) {
  start(2);
  plug(HANDHELD, HELD), polls(2);
  size_t m = mark();
  plug(HANDHELD, 0), plug(1, DUAL);
  for (int i = 0; i < 30; i++) poll();
  check(count(m, "hid hidSetNpadJoyAssignmentModeSingleByDefault(1)") == 1, "taken off: the adapter splits the pair by itself");
  check(count(m, "log [players] P1: No2, Joy-Cons held apart: two players") == 1, "and logs it");
  polls(5);
  check(exact(m, "connect 1 1") == 1, "the right Joy-Con joins as P2");
  check(g_attachment[0] == ATTACHMENT_NONE && g_attachment[1] == ATTACHMENT_NONE, "both single, sideways: nothing plugged in");
  start_with(2, 0);
  plug(1, DUAL), polls(40);
  check(count(0, "hidSetNpadJoyAssignmentModeSingleByDefault") == 0, "NX_JOY_AUTOSPLIT=0: the pair stays one player");
}
static void t_p1_disconnect(void) {
  start(2);
  plug(0, FULL), plug(1, FULL), polls(2);
  press(0, HidNpadButton_A), sticks(0, 32767, 32767, 32767, 0), polls(2);
  press(1, HidNpadButton_B);
  plug(0, 0);
  size_t m = mark();
  polls(10);
  check(exact(m, "buttons 0 0x0") == 1 && count(m, "buttons 0") == 1, "P1 gone: buttons released once, not every poll");
  check(exact(m, "classic 0 0 0 0 0") == 1 && count(m, "classic 0") == 1, "classic sticks centred once");
  check(exact(m, "nunchuk 0 0 0") == 1 && count(m, "nunchuk 0") == 1, "nunchuk stick centred once");
  check(count(m, "sampled 0") == 0 && count(m, "connect 0") == 0, "nothing else for P1");
  check(count(m, "exitkeys") == 10, "P1 gone: the exit combos still read, from the other players (review 12-30)");
  check(exact(m, "sampled 1") == 10 && g_buttons[1] == wii(PAD_B, PAD_AS_REMOTE), "P2 plays on");
  plug(0, FULL), press(0, HidNpadButton_X), polls(2);
  check(g_buttons[0] == wii(PAD_X, PAD_AS_REMOTE), "P1 back");
  plug(0, 0);
  m = mark();
  polls(5);
  check(exact(m, "buttons 0 0x0") == 1 && count(m, "nunchuk 0") == 1, "a second disconnect releases once again");
}

static void t_applet(void) {
  start(3);
  plug(0, FULL), plug(1, FULL), polls(2);
  press(1, HidNpadButton_A), press(0, HidNpadButton_L | HidNpadButton_R | HidNpadButton_Minus);
  int polls_taken = 0;
  size_t m = 0;
  while (polls_taken < 100 && !nxfake.applet_shown) m = mark(), poll(), polls_taken++;
  check(nxfake.applet_shown == 1 && polls_taken > 55, "L + R + Minus 1 s: the applet, after a second");
  const char *r0 = strstr(g_log + m, "buttons 0 0x0\n"), *r1 = strstr(g_log + m, "buttons 1 0x0\n"),
             *r2 = strstr(g_log + m, "buttons 2 0x0\n"), *applet = strstr(g_log + m, "hid hidLaShowControllerSupport(min 3, max 3)");
  check(r0 && r1 && r2 && applet && r0 < applet && r1 < applet && r2 < applet, "every player released before the applet");
  check(count(m, "buttons ") == 3, "buttons: the three releases and nothing else in that poll");
  check(count(m, "nunchuk") == 3 && count(m, "classic") == 3, "every player's sticks centred for the applet (review 12-30)");
  check(count(m, "sampled") + count(m, "connect") + count(m, "attach") +
                count(m, "shake") + count(m, "motion") + count(m, "gyro") + count(m, "player?") + count(m, "exitkeys") ==
            0,
        "nothing else is done in the applet's poll");
  press(0, 0), press(1, 0);
  m = mark();
  polls(3);
  check(g_connected[1] == 1 && count(m, "connect") == 0, "after it the same controllers are the same players, no flap");
  check(exact(m, "sampled 0") == 3 && exact(m, "sampled 1") == 3, "and play on");
}

static void tilt(void) {
  nxfake_sixaxis.acceleration = (NxfakeVector){0.6f, 0, -0.8f};
  nxfake_sixaxis.attributes = HidSixAxisSensorAttribute_IsConnected;
}
static void t_motion(void) {
  start(4);
  tilt();
  plug(0, FULL), plug(1, FULL);
  size_t m = mark();
  polls(5);
  check(count(m, "motion 0") == 5 && count(m, "gyro 0") == 5, "P1 on No1: its motion read");
  // (boomblox-switch-1231) P2 reads its own controller's sensor now (was flat); nobody plays P3
  check(count(m, "motion 1") == 5 && count(m, "gyro 1") == 5, "P2 on No2: its own motion read");
  check(count(m, "hid hidGetSixAxisSensorStates(1010)") == 5, "from No2's own sensor");
  check(count(m, "motion 2") + count(m, "gyro 2") == 0, "never for a player nobody is");
  plug(0, 0), plug(1, 0), polls(2);
  plug(HANDHELD, HELD);
  m = mark();
  polls(5);
  check(count(m, "motion 0") == 5, "P1 handheld: its motion read");
}
static void t_motion_p1_elsewhere(void) {
  start(2);
  tilt();
  plug(1, FULL);  // No2 alone: it is player 1
  size_t m = mark();
  polls(5);
  check(g_buttons[0] == 0 && count(m, "sampled 0") == 5, "No2 is P1");
  check(count(m, "motion") + count(m, "gyro") + count(m, "hid hidGetSixAxisSensorStates") == 0,
        "P1 not on handheld / No1: no sensor read, no motion");
  plug(2, FULL), press(2, HidNpadButton_A), polls(3);
  check(count(m, "motion 0") == 0, "still none for P1");
  check(count(m, "motion 1") == 3, "P2 on No3: its own sensor (boomblox-switch-1231)");
}

static void t_exit_and_home(void) {
  start(2);
  plug(HANDHELD, HELD), plug(0, FULL), polls(2);
  press(0, HidNpadButton_Plus | HidNpadButton_Up);
  size_t m = mark();
  polls(3);
  check(exact(m, "exitkeys 0x2400") == 3, "P2's Plus + Up reaches the exit combos too (review 12-30: any player)");
  check(g_buttons[1] == wii(PAD_PLUS | PAD_UP, PAD_AS_REMOTE), "it is P2's game input");
  press(0, 0), press(HANDHELD, HidNpadButton_Plus | HidNpadButton_Minus);
  m = mark();
  polls(2);
  check(g_buttons[0] == BUTTON_HOME, "P1's Plus + Minus is HOME");
  check(exact(m, "exitkeys 0xc00") == 2, "and the exit sees P1's buttons");
}

static void t_script_is_p1(void) {
  harness_reset();
  setenv("NX_PLAYERS", "2", 1);
  setenv("NX_WII_INPUT", "0.02:pad hold a;0.02:pad stick 1 0", 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start(), drain();
  plug(HANDHELD, HELD), plug(0, FULL), polls(10);
  check(g_buttons[0] == wii(PAD_A, PAD_AS_REMOTE) && g_nunchuk[0][0] == 1, "a route drives P1 over the controller's stick");
  check(g_buttons[1] == 0 && g_nunchuk[1][0] == 0, "and nobody else");
}

static void t_stop_on(void) {
  harness_reset();
  setenv("NX_PLAYERS", "2", 1);
  pads_start(), drain();
  plug(HANDHELD, HELD), polls(2);
  size_t m = mark();
  nx_pads_stop();
  drain();
  check(count(m, "hid hidSetNpadJoyHoldType(0)") == 1, "stop: the hold type back");
  check(count(m, "log [players] exit:") == 1, "stop: logged");
  m = mark();
  nx_pads_stop(), nx_pads_stop();
  drain();
  check(g_len == m, "stop: once");
}
void nx_pads_stop_quiet(void);
static void t_stop_quiet(void) {  // the crash / abort / last-way-out stop: the same put-back, no log line
  harness_reset();
  setenv("NX_PLAYERS", "2", 1);
  pads_start(), drain();
  plug(HANDHELD, HELD), polls(2);
  size_t m = mark();
  nx_pads_stop_quiet();
  drain();
  check(count(m, "hid hidSetNpadJoyHoldType(0)") == 1, "quiet stop: the hold type back");
  check(count(m, "log ") == 0, "quiet stop: no log line (stdio's lock may be held)");
  m = mark();
  nx_pads_stop();
  drain();
  check(g_len == m, "quiet stop, then the logged one: once");
}
static void t_stop_off(void) {
  harness_reset();
  setenv("NX_PLAYERS", "1", 1);
  pads_start(), drain();
  plug(HANDHELD, HELD), polls(2);
  size_t m = mark();
  nx_pads_stop();
  drain();
  check(g_len == m, "NX_PLAYERS=1: stop does nothing");
  check(!nxp.started && count(0, "hid hidSetNpadJoy") + count(0, "hid hidGetNpadJoy") == 0, "no nxplayers HID set-up at all");
}

// ---- known bugs: these checks fail on the current source ----
// P1's tilt stays latched when P1 comes back on an id motion is not read from (motion_poll returns before its reset).
static void x_stuck_tilt(void) {
  start(2);
  tilt();
  plug(0, FULL), polls(5);
  check(g_accel[0][0] != 0, "tilted first");
  plug(0, 0), polls(3);
  plug(1, FULL), polls(10);  // the same kind of controller as No2: player 1 again
  check(g_accel[0][0] == 0 && g_accel[0][1] == 0 && g_accel[0][2] == 1, "P1 on No2: the remote reads flat again");
}
// P1 is a Pro Controller on No1 and the attached Joy-Cons are P2: P1 reads the console's (P2's) sensor.
static void x_handheld_sensor_for_pro(void) {
  start(2);
  tilt();
  plug(0, FULL), polls(3);
  plug(HANDHELD, HELD), polls(1);
  size_t m = mark();
  polls(3);
  check(count(m, "connect 1") == 0 && g_connected[1], "the attached Joy-Cons are P2");
  // (boomblox-switch-1231) P2 itself reads it now, once a poll: a second read a poll would be P1's
  check(count(m, "hid hidGetSixAxisSensorStates(32020)") == 3, "P1 does not read P2's (the handheld) sensor");
  check(count(m, "motion 1") == 3, "P2 (the handheld) its own motion");
}

// ---- the pointer (nxpointer.h, boomblox-switch-1231) ----
static void pointer_settings(int mode) {
  setenv("NX_POINTER", "on", 1);  // the Switch default is off (review 12-31)
  for (int i = 0; i < PLAYERS; i++) {
    g_settings[i].pointer = mode, g_settings[i].gyro_speed = 1;
    strcpy(g_settings[i].recenter, "right_stick");
  }
}
static void turning(float turns_y) {  // still and flat, turning about the console's own up axis (libnx: turns a second)
  nxfake_sixaxis.acceleration = (NxfakeVector){0, 0, -1};
  nxfake_sixaxis.angular_velocity = (NxfakeVector){0, 0, turns_y};
  nxfake_sixaxis.attributes = HidSixAxisSensorAttribute_IsConnected;
}
static void t_pointer_off_by_default(void) {
  for (int i = 0; i < PLAYERS; i++) g_settings[i].pointer = 2;  // the Mac's default (gyro) but no NX_POINTER word
  start(2);
  turning(0.1f);
  plug(HANDHELD, HELD), plug(0, FULL), polls(5);
  check(count(0, "pointer") == 0 && g_pointer_sent[0] + g_pointer_sent[1] == 0, "no pointer setting: nothing sent");
  check(count(0, "log controllers: pointer off") == 1, "and it says so");
}
static void t_pointer_gyro_p1(void) {
  harness_reset();
  pointer_settings(2);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start(), drain();  // NX_PLAYERS=1: the single-controller path
  turning(0);
  plug(HANDHELD, HELD);
  size_t m = mark();
  polls(5);
  check(exact(m, "pointer 0 0 0") == 5, "still: sent every poll, in the middle");
  turning(0.05f);  // 18 degrees a second
  polls(20);
  float moved = g_pointer[0][0];
  check(moved != 0 && g_pointer[0][1] > -0.01f && g_pointer[0][1] < 0.01f, "a turn about up moves it across, not up / down");
  turning(-0.05f), polls(40);
  check(g_pointer[0][0] * moved < 0, "the other way back past the middle");
  // the recentre button (the right stick's click) puts it back at once
  press(HANDHELD, HidNpadButton_StickR), turning(0), poll();
  check(g_pointer[0][0] == 0 && g_pointer[0][1] == 0, "recentred");
}
static void t_pointer_stick_fallback(void) {
  harness_reset();
  pointer_settings(2);  // gyro only
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NONE;
  setenv("NX_WII_MOTION", "0", 1);  // no sensor at all
  pads_start(), drain();
  plug(0, FULL), sticks(0, 0, 0, JOYSTICK_MAX, 0), polls(20);
  check(g_pointer[0][0] > 0.3f, "no six-axis sample: the right stick moves it");
  check(count(0, "hid hidGetSixAxisSensorStates") == 0, "motion off reads no sensor");
}
static void t_pointer_players(void) {
  harness_reset();
  pointer_settings(2);  // before pads_start reads them
  setenv("NX_PLAYERS", "2", 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start(), drain();
  turning(0.05f);
  plug(0, FULL), plug(1, FULL), polls(20);
  check(g_pointer_sent[0] == 20 && g_pointer_sent[1] == 20, "both players' pointers sent each poll");
  check(g_pointer[1][0] != 0 && g_pointer[1][0] == g_pointer[0][0], "P2's from its own sensor (the same turn here)");
  // P2's controller goes: no more pointer for it
  plug(1, 0), polls(2);
  int before = g_pointer_sent[1];
  polls(3);
  check(g_pointer_sent[1] == before, "a player who left gets no pointer");
}
static void t_pointer_route_wins(void) {
  harness_reset();
  pointer_settings(2);
  setenv("NX_WII_INPUT", "0.02:pointer 0.5 0.5", 1);
  pads_start(), drain();
  turning(0.05f);
  plug(HANDHELD, HELD), polls(10);
  check(count(0, "run pointer 0.5 0.5") == 1, "the route's pointer line ran");
  int sent = g_pointer_sent[0];
  polls(5);
  check(g_pointer_sent[0] == sent && sent <= 2, "after it the gyro sends nothing (the route points)");
}
static void t_motion_off_players(void) {  // NX_WII_MOTION=0: no player's sensor is read, everyone flat
  harness_reset();
  setenv("NX_PLAYERS", "2", 1);
  setenv("NX_WII_MOTION", "0", 1);
  pads_start(), drain();
  tilt();
  plug(0, FULL), plug(1, FULL), polls(5);
  check(count(0, "hid hidStartSixAxisSensor") + count(0, "hid hidGetSixAxisSensorStates") == 0, "no sensor started or read");
  check(count(0, "motion 1") + count(0, "gyro 1") == 0, "P2 sends no motion");
}
static void t_p2_tilt_pointer_off(void) {  // (review 12-31) P2's roll from its own gravity, the pointer off or not
  start(2);
  tilt();
  plug(0, FULL), plug(1, FULL), polls(10);
  check(g_pointer_sent[1] == 0, "no pointer word: nothing sent");
  check(g_roll[1] != 0 && g_roll[1] == g_roll[0], "P2 tilted: its remote rolls as P1's does");
}
static void t_pointer_route_other_player(void) {  // (review 12-31) "p2 pointer" is a route pointing too
  harness_reset();
  pointer_settings(2);
  setenv("NX_PLAYERS", "2", 1);
  setenv("NX_WII_INPUT", "0.02:p2 pointer 0.5 0.5", 1);
  pads_start(), drain();
  turning(0.05f);
  plug(0, FULL), plug(1, FULL), polls(10);
  int sent = g_pointer_sent[0] + g_pointer_sent[1];
  polls(5);
  check(g_pointer_sent[0] + g_pointer_sent[1] == sent, "after it the gyro sends nothing");
}
static void t_pointer_words(void) {
  harness_reset();
  pointer_settings(2);
  setenv("NX_POINTER", "off", 1);
  pads_start(), drain();
  unsetenv("NX_POINTER");
  turning(0.05f);
  plug(HANDHELD, HELD), polls(5);
  check(g_pointer_sent[0] == 0, "NX_POINTER=off: nothing sent");
}


// ---- (boomblox-nxmeter-1231) the throw meter (nxmeter.h) through nx_pads.c ----
static void start_meter(int players) {
  harness_reset();
  g_motion.throw_mode = THROW_METER;
  char word[4];
  snprintf(word, sizeof word, "%d", players);
  setenv("NX_PLAYERS", word, 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start();
}

// Player 1, the single-controller path (NX_PLAYERS=1): hold R = A held + the bar, let go = one swing; R never shakes.
static void t_meter_p1(void) {
  size_t m0 = mark();
  start_meter(1);
  check(count(m0, "log controllers: player 1 throws with the meter: hold r") == 1, "P1's join line names the button");
  plug(HANDHELD, HELD), polls(2);
  ThrowMeterView v = throw_meter_view();
  check(v.hint && !strcmp(v.button, "r") && !v.visible, "the hint shows before the meter is used");
  press(HANDHELD, HidNpadButton_R);
  size_t m = mark();
  polls(10);
  v = throw_meter_view();
  check(v.visible && v.held && v.player == 0, "R held: P1's bar is up, held");
  check(!v.hint, "the hint goes once the meter is held");
  check((g_buttons[0] & BUTTON_A) && !(g_buttons[0] & ~(uint32_t)BUTTON_A), "R held holds A (throw_hold) and nothing else");
  check(count(m, "shake") == 0, "R runs the meter, never a shake");
  check(count(m, "swing") == 0, "no swing while held");
  float at = v.position;
  check(at > -1 && at < 1, "the marker has left the end in 160 ms");
  press(HANDHELD, 0);
  m = mark();
  poll();
  check(count(m, "swing 0 ") == 1, "let go: one swing for P1");
  check(count(m, "log controllers: player 1 throws with the meter at") == 1, "the throw is logged");
  char hold[32];
  snprintf(hold, sizeof hold, " 0x%x", (unsigned)BUTTON_A);
  check(strstr(g_log + m, hold) != 0, "the swing holds A until it lets go");
  v = throw_meter_view();
  check(v.visible && !v.held, "the bar lingers, not held");
  check(!(g_buttons[0] & BUTTON_A), "A is let go by the pad (the swing holds it in input.c)");
  polls(60);
  check(!throw_meter_view().visible, "the bar goes after its linger");
  polls(700);
  check(!throw_meter_view().hint, "the hint never comes back once used");
}

// NX_PLAYERS=1: the controller goes mid-hold: no throw, the bar goes, and A (the meter's hold) is let go.
static void t_meter_p1_gone(void) {
  start_meter(1);
  plug(HANDHELD, HELD), polls(2), press(HANDHELD, HidNpadButton_R), polls(6);
  check(g_buttons[0] & BUTTON_A, "held: A down");
  size_t m = mark();
  plug(HANDHELD, 0), polls(3);
  check(g_buttons[0] == 0 && !throw_meter_view().visible && count(m, "swing") == 0, "gone mid-hold: A let go, no bar, no throw");
}

// A Classic Controller has no meter: R is the Classic's own, and nothing shows.
static void t_meter_classic(void) {
  start_meter(1);
  g_attachment[0] = ATTACHMENT_CLASSIC;
  plug(HANDHELD, HELD), press(HANDHELD, HidNpadButton_R);
  size_t m = mark();
  polls(10), press(HANDHELD, 0), polls(2);
  check(count(m, "swing") == 0 && !throw_meter_view().visible, "no meter with a Classic Controller");
  check(count(m, "buttons 0 ") >= 1, "buttons still go to the game");
}

// Not throw = meter (the default): R shakes as before, no swing, no hint.
static void t_meter_off(void) {
  size_t m0 = mark();
  harness_reset();
  setenv("NX_PLAYERS", "1", 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK;
  pads_start();
  check(count(m0, "log controllers: player 1 throws") == 0, "no meter line");
  plug(HANDHELD, HELD), polls(2), press(HANDHELD, HidNpadButton_R);
  size_t m = mark();
  polls(5), press(HANDHELD, 0), polls(2);
  check(exact(m, "shake 0") == 1 && count(m, "swing") == 0, "R shakes once, no swing");
  check(!throw_meter_view().hint && !throw_meter_view().visible, "nothing shows");
}

// A swing still running: holding R again does not start a new meter until it is over.
static void t_meter_waits_for_swing(void) {
  start_meter(1);
  plug(HANDHELD, HELD), polls(2);
  g_swinging[0] = 1;
  press(HANDHELD, HidNpadButton_R);
  size_t m = mark();
  polls(5);
  check(!throw_meter_view().visible && !(g_buttons[0] & BUTTON_A), "no meter while the last swing runs");
  g_swinging[0] = 0;
  polls(5);
  check(throw_meter_view().visible && (g_buttons[0] & BUTTON_A), "the meter starts once it is over");
  press(HANDHELD, 0), poll();
  check(count(m, "swing 0 ") == 1, "one swing");
}

// Players 2-4 (NX_PLAYERS > 1): their own meter and swing; leaving while held takes the bar away.
static void t_meter_players(void) {
  size_t m0 = mark();
  start_meter(3);
  plug(HANDHELD, HELD), plug(0, FULL), plug(1, FULL), polls(3);
  check(count(m0, "log controllers: player 2 throws with the meter") == 1 && count(m0, "log controllers: player 3 throws with the meter") == 1,
        "players 2 and 3 get the join line");
  press(1, HidNpadButton_R);
  size_t m = mark();
  polls(8);
  ThrowMeterView v = throw_meter_view();
  check(v.visible && v.held && v.player == 2, "P3's bar while P3 holds R");
  check((g_buttons[2] & BUTTON_A) && !(g_buttons[0] & BUTTON_A) && !(g_buttons[1] & BUTTON_A), "only P3 holds A");
  press(1, 0), poll();
  check(count(m, "swing 2 ") == 1 && count(m, "swing 0 ") == 0 && count(m, "swing 1 ") == 0, "P3's swing only");
  check(count(m, "shake") == 0, "no shake");
  press(0, HidNpadButton_R), polls(4);
  check(throw_meter_view().player == 1 && throw_meter_view().held, "P2's held bar covers P3's lingering one");
  plug(0, 0), polls(10);
  v = throw_meter_view();
  check(!(v.visible && v.player == 1), "P2 leaves while holding: P2's bar goes");
  polls(40);
  check(!throw_meter_view().visible, "and P3's lingering one ends too");
  m = mark();
  plug(0, FULL), polls(3);
  check(count(m, "swing") == 0, "P2 back: no throw from the old hold");
}

// A route drives the meter and the pointer's right stick for player 1 ("pad hold r", "pad rstick").
static void t_meter_route(void) {
  harness_reset();
  g_motion.throw_mode = THROW_METER;
  setenv("NX_PLAYERS", "1", 1);
  setenv("NX_POINTER", "stick", 1);
  setenv("NX_WII_INPUT", "0.05:pad rstick 1 0;0.30:pad rstick 0 0;0.40:pad hold r;0.70:pad release r;0.80:pad press right_stick", 1);
  for (int i = 0; i < PLAYERS; i++) g_attachment[i] = ATTACHMENT_NUNCHUK, g_settings[i].pointer = POINTER_STICK,
                                  snprintf(g_settings[i].recenter, sizeof g_settings[i].recenter, "right_stick");
  pads_start();
  plug(HANDHELD, HELD);
  size_t m = mark();
  polls(18);  // 0.29 s
  check(g_pointer_sent[0] > 0 && g_pointer[0][0] > 0.2f, "the route's right stick moves P1's pointer right");
  float x = g_pointer[0][0];
  polls(4);
  check(g_pointer[0][0] == x || fabsf(g_pointer[0][0] - x) < 0.05f, "stick back to the middle: the pointer stays");
  polls(10);  // ~0.6 s: R held by the route
  check(throw_meter_view().held && (g_buttons[0] & BUTTON_A), "the route's held R runs the meter");
  polls(16);  // ~0.77 s
  check(count(m, "swing 0 ") == 1, "the route's let-go throws");
  polls(8);  // ~0.9 s
  check(fabsf(g_pointer[0][0]) < 1e-3f && fabsf(g_pointer[0][1]) < 1e-3f, "the route's right-stick press recentres");
  sticks(HANDHELD, 0, 0, -32767, 0), polls(10);
  check(g_pointer[0][0] < -0.2f, "the route let go of the right stick: the controller's own moves the pointer");
}

// The hint: up 10 s after the meter is offered, gone after; back 6 s after a press of A (throw_hold) while unused.
static void t_meter_hint(void) {
  start_meter(1);
  plug(HANDHELD, HELD), polls(2);
  check(throw_meter_view().hint, "the hint is up");
  polls(560);  // ~9 s
  check(throw_meter_view().hint, "still up at 9 s");
  polls(80);  // ~10.3 s
  check(!throw_meter_view().hint, "gone after 10 s");
  press(HANDHELD, HidNpadButton_A), poll(), press(HANDHELD, 0), poll();
  check(throw_meter_view().hint, "back after a press of A");
  polls(400);  // ~6.4 s
  check(!throw_meter_view().hint, "gone 6 s later");
  plug(HANDHELD, 0), polls(3);
  check(!throw_meter_view().hint, "no controller: no hint");
}

static const struct { const char *name; void (*run)(void); } kTests[] = {
  {"pointer_off_by_default", t_pointer_off_by_default}, {"pointer_gyro_p1", t_pointer_gyro_p1}, {"pointer_stick_fallback", t_pointer_stick_fallback},
  {"motion_off_players", t_motion_off_players}, {"p2_tilt_pointer_off", t_p2_tilt_pointer_off}, {"pointer_route_other_player", t_pointer_route_other_player}, {"pointer_players", t_pointer_players}, {"pointer_route_wins", t_pointer_route_wins}, {"pointer_words", t_pointer_words},
  {"join_leave_2", t_join_leave_2}, {"join_leave_3", t_join_leave_3}, {"join_leave_4", t_join_leave_4}, {"isolation", t_isolation}, {"per_player_layout", t_per_player_layout}, {"shake", t_shake},
  {"single_p1", t_single_p1}, {"single_p2", t_single_p2}, {"split_through_adapter", t_split_through_adapter},
  {"p1_disconnect", t_p1_disconnect}, {"auto_split", t_auto_split}, {"applet", t_applet}, {"motion", t_motion}, {"motion_p1_elsewhere", t_motion_p1_elsewhere},
  {"exit_and_home", t_exit_and_home}, {"script_is_p1", t_script_is_p1}, {"stop_on", t_stop_on}, {"stop_off", t_stop_off},
  {"stuck_tilt", x_stuck_tilt}, {"handheld_sensor_for_pro", x_handheld_sensor_for_pro}, {"stop_quiet", t_stop_quiet},
  {"meter_p1", t_meter_p1}, {"meter_classic", t_meter_classic}, {"meter_off", t_meter_off}, {"meter_waits_for_swing", t_meter_waits_for_swing},
  {"meter_players", t_meter_players}, {"meter_route", t_meter_route}, {"meter_hint", t_meter_hint}, {"meter_p1_gone", t_meter_p1_gone},
};

int main(int argc, char **argv) {
  int total = 0, failed = 0;
  for (size_t i = 0; i < sizeof kTests / sizeof *kTests; i++) {
    int xfail = !strncmp(kTests[i].name, "xfail_", 6);
    if (argc > 1 ? strcmp(argv[1], kTests[i].name) != 0 : xfail) continue;
    int out[2];
    if (pipe(out)) return 2;
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
      g_test = kTests[i].name;
      kTests[i].run();
      int result[2] = {g_checks, g_failed};
      if (write(out[1], result, sizeof result) != sizeof result) _exit(2);
      fflush(stdout);
      _exit(0);
    }
    close(out[1]);
    int result[2] = {0, 0}, status = 0;
    int got = read(out[0], result, sizeof result) == sizeof result;
    close(out[0]);
    waitpid(child, &status, 0);
    if (!got || !WIFEXITED(status) || WEXITSTATUS(status)) printf("FAIL: %s: the test died\n", kTests[i].name), result[1]++;
    total += result[0], failed += result[1];
  }
  printf("nxpads: %d checks, %d failed\n", total, failed);
  return failed || !total ? 1 : 0;
}
