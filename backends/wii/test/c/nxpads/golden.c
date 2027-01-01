// SPDX-License-Identifier: MPL-2.0
// The single-player path, scripted: run once on the old nx_pads.c and once on the new one, the printed logs must be
// byte-identical. Usage: golden <scenario>; "golden list" prints the scenarios. NX_PLAYERS is what the runner gives.
#include "harness.h"

static const uint32_t kStyles[] = {HidNpadStyleTag_NpadHandheld, HidNpadStyleTag_NpadFullKey, HidNpadStyleTag_NpadJoyDual,
                                   HidNpadStyleTag_NpadJoyLeft, HidNpadStyleTag_NpadJoyRight};
static int npad_of(uint32_t style) { return style == HidNpadStyleTag_NpadHandheld ? HANDHELD : 0; }

static void every_button(int i) {
  for (int bit = 0; bit < 28; bit++) {
    press(i, 1ull << bit), polls(2);
    press(i, 0), poll();
  }
  press(i, ~0ull), polls(2), press(i, 0), poll();
}
static void every_stick(int i) {
  static const int v[][2] = {{32767, 32767}, {-32767, 32767}, {-32767, -32767}, {32767, -32767}, {32767, 0}, {0, -32767},
                             {20000, 9000},  {9000, 20000},   {5000, 5000},     {0, 0}};
  for (size_t k = 0; k < sizeof v / sizeof *v; k++) sticks(i, v[k][0], v[k][1], -v[k][1], v[k][0]), poll();
}
static void combos(int i) {
  const uint64_t plus = HidNpadButton_Plus, minus = HidNpadButton_Minus, up = HidNpadButton_Up, down = HidNpadButton_Down;
  press(i, plus | minus), polls(3);
  press(i, plus), poll(), press(i, plus | up), polls(3), press(i, up), poll(), press(i, 0), poll();
  press(i, up), poll(), press(i, up | plus), poll(), press(i, plus), poll(), press(i, 0), poll();
  press(i, HidNpadButton_L | HidNpadButton_R | plus | minus), polls(70), press(i, 0), poll();
  press(i, minus | down), polls(3), press(i, down), poll(), press(i, 0), poll();
  press(i, HidNpadButton_R), polls(3), press(i, 0), poll(), press(i, HidNpadButton_R), poll(), press(i, 0), poll();
}
static void start(uint32_t style, Attachment attachment, int sideways) {
  plug(npad_of(style), style);
  g_attachment[0] = attachment, g_settings[0].sideways = sideways;
  pads_start();
  drain();
  poll();
}
static void all_of_it(uint32_t style, Attachment attachment, int sideways) {
  start(style, attachment, sideways);
  every_button(npad_of(style)), every_stick(npad_of(style)), combos(npad_of(style));
}

static void sensor(float x, float y, float z, float tx, float ty, float tz, int connected) {
  nxfake_sixaxis.acceleration = (NxfakeVector){x, y, z};
  nxfake_sixaxis.angular_velocity = (NxfakeVector){tx, ty, tz};
  nxfake_sixaxis.attributes = connected ? HidSixAxisSensorAttribute_IsConnected : 0;
}
static void wobble(void) {
  sensor(0, 0, -1, 0, 0, 0, 1), polls(5);
  sensor(0.5f, -0.3f, -0.8f, 0.2f, -0.1f, 0.3f, 1), polls(5);
  sensor(0, 0, 0, 0, 0, 0, 1), polls(2);
  sensor(0, -1, 0, 0, 0, 0, 0), polls(2);
  sensor(0, -1, 0, 0, 0, 0, 1), polls(2);
}

static void scenario(int n) {
  harness_reset();
  if (n < 5) {  // every style, upright with a Nunchuk
    all_of_it(kStyles[n], ATTACHMENT_NUNCHUK, 0);
  } else if (n < 10) {  // every style, a Classic Controller, a button map, the shot chord
    setenv("NX_WII_SHOT_CHORD", "1", 1);
    g_settings[0].buttons.from = PAD_A | PAD_R, g_settings[0].buttons.to[0] = BUTTON_TWO, g_settings[0].buttons.shake = PAD_A;
    all_of_it(kStyles[n - 5], ATTACHMENT_CLASSIC, 0);
  } else if (n == 10) {
    all_of_it(HidNpadStyleTag_NpadFullKey, ATTACHMENT_NONE, 1);
  } else if (n == 11) {  // motion through style changes, a sensor that will not start, a lost pad
    start(HidNpadStyleTag_NpadFullKey, ATTACHMENT_NUNCHUK, 0);
    wobble();
    snprintf(nxfake.fail_call, sizeof nxfake.fail_call, "hidStartSixAxisSensor"), nxfake.fail_rc = 5;
    plug(0, HidNpadStyleTag_NpadJoyDual), wobble();
    poll_after(2500), wobble();
    plug(0, HidNpadStyleTag_NpadJoyRight), wobble();
    plug(0, 0), polls(3);
    plug(HANDHELD, HidNpadStyleTag_NpadHandheld), wobble();
    g_settings[0].sideways = 1, wobble();
    plug(HANDHELD, 0), polls(3);
  } else if (n == 12) {
    setenv("NX_WII_MOTION", "0", 1);
    all_of_it(HidNpadStyleTag_NpadHandheld, ATTACHMENT_NUNCHUK, 1);
    wobble();
  } else if (n == 13) {  // a scripted route
    setenv("NX_WII_INPUT",
           "0.05:pad press a;0.3:pad hold b;0.5:pad release b;0.6:pad stick 1 0.5;0.8:pad stick 0 0;0.9:pad hold plus;"
           "1.0:pad hold dpad_up;1.4:pad release plus;1.5:pad release dpad_up;1.6:accel 0 0 1;1.7:nope x;1.8:pad press zzz",
           1);
    start(HidNpadStyleTag_NpadFullKey, ATTACHMENT_NUNCHUK, 0);
    sensor(0.3f, 0, -0.9f, 0, 0, 0, 1);
    for (int i = 0; i < 40; i++) poll_after(50);
  } else if (n == 14) {  // nothing connected, then one comes and goes
    pads_start(), drain(), polls(3);
    plug(0, HidNpadStyleTag_NpadFullKey), press(0, HidNpadButton_A | HidNpadButton_R), sticks(0, 30000, 0, 0, 0), polls(3);
    plug(0, 0), polls(3);
    plug(0, HidNpadStyleTag_NpadFullKey), press(0, HidNpadButton_R), polls(3);
    plug(HANDHELD, HidNpadStyleTag_NpadHandheld), press(HANDHELD, HidNpadButton_A), sticks(HANDHELD, 100, 30000, 0, 0), polls(3);
  }
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  if (!strcmp(argv[1], "list")) {
    for (int i = 0; i < 15; i++) printf("%d\n", i);
    return 0;
  }
  const char *players = getenv("NX_PLAYERS");  // harness_reset clears the words: it gives this one back
  if (players) setenv("NXPADS_PLAYERS", players, 1);
  scenario(atoi(argv[1]));
  drain();
  fputs(g_log, stdout);
  return 0;
}
