// SPDX-License-Identifier: MPL-2.0
// nx_pads.c itself (NXPADS_C: a path, included here) on a fake libnx, with recorders for the runtime calls it makes.
// pad_map.c, nx_portable.c and nx_remote_logic.c are the real ones (linked). Every runtime and HID call goes into one
// ordered log, one line each ("hid ..." for libnx's).
#define __SWITCH__ 1
#include <switch.h>
#include <stdarg.h>
#include <stdlib.h>
#include NXPADS_C

static char g_log[4 << 20];
static size_t g_len;
static void put(const char *line) {
  size_t n = strlen(line);
  if (g_len + n + 2 >= sizeof g_log) {
    puts("log full");
    exit(2);
  }
  memcpy(g_log + g_len, line, n);
  g_len += n;
  g_log[g_len++] = '\n';
  g_log[g_len] = 0;
}
static void drain(void) {  // libnx's calls so far, in order, before anything newer
  char line[128];
  for (int i = 0; i < nxfake.calls; i++) {
    snprintf(line, sizeof line, "hid %s", nxfake.log[i]);
    put(line);
  }
  nxfake.calls = 0;
}
__attribute__((format(printf, 1, 2))) static void rec(const char *fmt, ...) {
  char line[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  drain();
  put(line);
}

// ---- the runtime ----
static Attachment g_attachment[PLAYERS];
static PlayerSettings g_settings[PLAYERS];
static uint32_t g_buttons[PLAYERS];
static int g_connected[PLAYERS];
static float g_nunchuk[PLAYERS][2], g_classic[PLAYERS][4], g_accel[PLAYERS][3], g_roll[PLAYERS];

void nx_wii_log(const char *format, ...) {
  char line[560];
  va_list ap;
  va_start(ap, format);
  vsnprintf(line, sizeof line, format, ap);
  va_end(ap);
  rec("log %s", line);
}
// (best-0101) the buffered log of the hot threads (nx_wii.h): recorded like the plain one here.
void nx_wii_log_soon(const char *format, ...) {
  char line[560];
  va_list ap;
  va_start(ap, format);
  vsnprintf(line, sizeof line, format, ap);
  va_end(ap);
  rec("log %s", line);
}
static void bad_player(int p) {
  if (p < 0 || p >= PLAYERS) {
    printf("FAIL: a runtime call for player %d\n", p);
    exit(3);
  }
}
void input_connect(int p, int c) { bad_player(p), rec("connect %d %d", p, c), g_connected[p] = c; }
void input_pad_buttons(int p, uint32_t b) { bad_player(p), rec("buttons %d 0x%x", p, b), g_buttons[p] = b; }
void input_attach(int p, Attachment a) { bad_player(p), rec("attach %d %d", p, (int)a), g_attachment[p] = a; }
Attachment input_attachment(int p) { return bad_player(p), rec("attachment? %d", p), g_attachment[p]; }
void input_classic_sticks(int p, const float l[2], const float r[2]) {
  bad_player(p);
  rec("classic %d %.6g %.6g %.6g %.6g", p, l[0], l[1], r[0], r[1]);
  g_classic[p][0] = l[0], g_classic[p][1] = l[1], g_classic[p][2] = r[0], g_classic[p][3] = r[1];
}
void input_nunchuk_stick(int p, float x, float y) {
  bad_player(p), rec("nunchuk %d %.6g %.6g", p, x, y), g_nunchuk[p][0] = x, g_nunchuk[p][1] = y;
}
void input_shake(int p) { bad_player(p), rec("shake %d", p); }
void input_pad_sampled(int p) { bad_player(p), rec("sampled %d", p); }
void input_motion(int p, const float a[3], float roll) {
  bad_player(p), rec("motion %d %.6g %.6g %.6g roll %.6g", p, a[0], a[1], a[2], roll);
  memcpy(g_accel[p], a, sizeof g_accel[p]), g_roll[p] = roll;
}
void input_gyro(int p, const float g[3]) { bad_player(p), rec("gyro %d %.6g %.6g %.6g", p, g[0], g[1], g[2]); }
static float g_pointer[PLAYERS][2];
static int g_pointer_sent[PLAYERS];
void input_pointer(int p, float x, float y) {  // (boomblox-switch-1231)
  bad_player(p), rec("pointer %d %.4g %.4g", p, x, y);
  g_pointer[p][0] = x, g_pointer[p][1] = y, g_pointer_sent[p]++;
}
int input_run_command(const char *command) { return rec("run %s", command), strncmp(command, "nope", 4) != 0; }
const PlayerSettings *controllers_player(int p) { return bad_player(p), rec("player? %d", p), &g_settings[p]; }
static uint64_t g_hidden;
uint64_t nx_remote_buttons(uint64_t held) { return rec("exitkeys 0x%llx", (unsigned long long)held), nx_exit_hidden(&g_hidden, held); }
void nx_remote_args(NxRemoteArgs *out) { memset(out, 0, sizeof *out); }
static double g_mark = -1;
double nx_remote_mark_seconds(void) { return g_mark; }
int nx_wii_shot_request(void) { return rec("shot"), 1; }
// (boomblox-nxmeter-1231) [motion] for the throw meter (nxmeter.h; swing.c is the real one): defaults unless a test
// sets throw = meter; the made-up swing is recorded, and a test may say a swing is still running.
static MotionSettings g_motion;
static int g_swinging[PLAYERS];
const MotionSettings *controllers_motion(void) { return &g_motion; }
int input_swinging(int p) { return bad_player(p), g_swinging[p]; }
void input_swing(int p, const float samples[][3], int count, int release, uint32_t hold) {
  (void)samples;
  bad_player(p), rec("swing %d %d %d 0x%x", p, count, release, hold);
}

// ---- the scripted console ----
static uint64_t g_ms = 1000;
static void harness_reset(void) {
  nxfake_reset();
  nxfake.now_ns = g_ms * 1000000ull;
  motion_defaults(&g_motion);
  memset(&nxfake_sixaxis, 0, sizeof nxfake_sixaxis);
  unsetenv("NX_PLAYERS"), unsetenv("NX_JOY_ROTATE"), unsetenv("NX_JOY_AUTOSPLIT"), unsetenv("NX_P2_SYNTH"), unsetenv("NX_P2_SYNTH_START_S");
  unsetenv("NX_WII_INPUT"), unsetenv("NX_WII_INPUT_FILE"), unsetenv("NX_WII_MOTION"), unsetenv("NX_WII_TILT_INVERT");
  unsetenv("NX_WII_SHOT_CHORD"), unsetenv("NX_POINTER"), unsetenv("NX_POINTER_SPEED"), unsetenv("NX_POINTER_DEADZONE");
  unsetenv("NX_POINTER_SMOOTH"), unsetenv("NX_POINTER_RECENTRE");
  if (getenv("NXPADS_PLAYERS")) setenv("NX_PLAYERS", getenv("NXPADS_PLAYERS"), 1);  // golden: the runner's word
}
enum { HANDHELD = 8 };  // index of the handheld npad (0..7 = No1..No8)
static void plug(int i, uint32_t style) {
  memset(&nxfake.npad[i], 0, sizeof nxfake.npad[i]);
  nxfake.npad[i].style = style;
}
static void press(int i, uint64_t b) { nxfake.npad[i].buttons = b; }
static void sticks(int i, int lx, int ly, int rx, int ry) {
  nxfake.npad[i].sticks[0] = (HidAnalogStickState){lx, ly};
  nxfake.npad[i].sticks[1] = (HidAnalogStickState){rx, ry};
}
static void poll_after(uint64_t ms) {
  g_ms += ms;
  nxfake.now_ns = g_ms * 1000000ull;
  pads_poll();
  drain();
}
static void poll(void) { poll_after(16); }
static void polls(int n) {
  while (n--) poll();
}
