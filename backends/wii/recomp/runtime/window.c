// The game's window. The Mac needs it created and serviced on the main thread;
// drawing happens on the game's thread.
#ifdef GX_WITH_VULKAN
#include <vulkan/vulkan.h>
#define GLFW_INCLUDE_VULKAN
#else
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <dlfcn.h>
#endif

#include "console.h"
#include "controllers.h"
#include "gx_backend.h"
#include "hardware.h"
#include "dock_icon.h"
#include "pads.h"
#include "input.h"
#include "ios.h"
#include "window_place.h"
#include "window_title.h"

enum { WINDOW_HEIGHT = 720, POWER_OFF_SECONDS = 5 };

static GLFWwindow *window;
static int frame_width, frame_height;

// What each keyboard control presses on the keyboard's player's remote. C and Z work the
// Nunchuk's buttons, and by default the same keys work the Classic Controller's R and ZL;
// each attachment reads only its own.
static const uint32_t control_buttons[KEY_CONTROLS] = {
  [KEY_UP] = BUTTON_UP, [KEY_DOWN] = BUTTON_DOWN, [KEY_LEFT] = BUTTON_LEFT, [KEY_RIGHT] = BUTTON_RIGHT,
  [KEY_A] = BUTTON_A, [KEY_B] = BUTTON_B, [KEY_ONE] = BUTTON_ONE, [KEY_TWO] = BUTTON_TWO, [KEY_PLUS] = BUTTON_PLUS,
  [KEY_MINUS] = BUTTON_MINUS, [KEY_HOME] = BUTTON_HOME, [KEY_L] = BUTTON_CLASSIC_L, [KEY_R] = BUTTON_CLASSIC_R,
  [KEY_ZL] = BUTTON_CLASSIC_ZL, [KEY_ZR] = BUTTON_CLASSIC_ZR, [KEY_C] = BUTTON_NUNCHUK_C, [KEY_Z] = BUTTON_NUNCHUK_Z,
};

// Full screen: F11 or Alt+Enter switch, WII_RECOMP_FULLSCREEN=1 starts in it. The whole
// monitor the window is on, at its own mode, so a TV or a game console box shows the game
// alone, above whatever menu started it; the pointer hides there, as the mouse is only a
// remote's pointer. The window comes back where and as big as it was.
static int fullscreen, windowed_x, windowed_y, windowed_width, windowed_height;

static GLFWmonitor *monitor_of_window(void) {
  int count = 0, x, y, width, height;
  GLFWmonitor **monitors = glfwGetMonitors(&count);
  glfwGetWindowPos(window, &x, &y);
  glfwGetWindowSize(window, &width, &height);
  int center_x = x + width / 2, center_y = y + height / 2;
  for (int i = 0; i < count; i++) {
    int mx, my;
    const GLFWvidmode *mode = glfwGetVideoMode(monitors[i]);
    glfwGetMonitorPos(monitors[i], &mx, &my);
    if (mode && center_x >= mx && center_x < mx + mode->width && center_y >= my && center_y < my + mode->height) return monitors[i];
  }
  return glfwGetPrimaryMonitor();
}

static void set_fullscreen(int on) {
  if (on == fullscreen) return;
  if (on) {
    glfwGetWindowPos(window, &windowed_x, &windowed_y);
    glfwGetWindowSize(window, &windowed_width, &windowed_height);
    GLFWmonitor *monitor = monitor_of_window();
    const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : 0;
    if (!mode) return;
    glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
  } else {
    glfwSetWindowMonitor(window, 0, windowed_x, windowed_y, windowed_width, windowed_height, GLFW_DONT_CARE);
    glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
  }
  fullscreen = on;
}

static int scripted(void);

static void on_key(GLFWwindow *from, int key, int scancode, int action, int mods) {
  (void)from; (void)scancode;
  if (action == GLFW_REPEAT || scripted()) return;  // Keys typed for another window can't press HOME in a scripted run.
  if (action == GLFW_PRESS && (key == GLFW_KEY_F11 || (key == GLFW_KEY_ENTER && (mods & GLFW_MOD_ALT)))) {
    set_fullscreen(!fullscreen);
    return;
  }
  int down = action == GLFW_PRESS, player = controllers_keyboard_player();
  KeyControl controls[KEY_CONTROLS];
  int count = controllers_controls_for(key, controls, KEY_CONTROLS);
  // The stick keys tilt the Classic Controller's left stick, which games such as Mario
  // Kart steer with, and the Nunchuk's.
  static int stick[4];
  static float lean_x, lean_y;
  for (int i = 0; i < count; i++) {
    KeyControl control = controls[i];
    if (control_buttons[control] && player >= 0) input_hold(player, control_buttons[control], down);
    if (control >= KEY_STICK_UP && control <= KEY_STICK_RIGHT && player >= 0) {
      stick[control - KEY_STICK_UP] = down;
      float x = (float)(stick[KEY_STICK_RIGHT - KEY_STICK_UP] - stick[KEY_STICK_LEFT - KEY_STICK_UP]);
      float y = (float)(stick[0] - stick[KEY_STICK_DOWN - KEY_STICK_UP]);
      input_stick(player, x, y);
      input_nunchuk_stick(player, x, y);
    }
    if (control == KEY_SHAKE && down && player >= 0) input_shake(player);
    // The next attachment: none, a Nunchuk, a Classic Controller.
    if (control == KEY_NEXT_ATTACHMENT && down && player >= 0) {
      input_attach(player, (Attachment)((input_attachment(player) + 1) % ATTACHMENT_KINDS));
    }
    if (control == KEY_MOTIONPLUS && down && player >= 0) input_attach_motionplus(player, !input_motionplus(player));
    if (control == KEY_BOARD && down) input_board_toggle();
    if (control == KEY_LEAN_LEFT) lean_x = down ? -0.6f : 0;
    if (control == KEY_LEAN_RIGHT) lean_x = down ? 0.6f : 0;
    if (control == KEY_LEAN_FORWARD) lean_y = down ? 0.6f : 0;
    if (control == KEY_LEAN_BACK) lean_y = down ? -0.6f : 0;
    if (control >= KEY_LEAN_LEFT && control <= KEY_LEAN_BACK) input_board_nudge(lean_x, lean_y);
  }
}

// A control script drives the remote alone, so a stray mouse can't move or click it.
static int scripted(void) { return getenv("WII_RECOMP_CONTROL") != 0; }

static void on_mouse_move(GLFWwindow *from, double x, double y) {
  if (scripted()) return;
  int width, height;
  glfwGetWindowSize(from, &width, &height);
  int player = controllers_mouse_player();
  if (player >= 0 && controllers_player(player)->pointer & POINTER_MOUSE) {
    input_pointer(player, (float)(x / width * 2 - 1), (float)(y / height * 2 - 1));
  }
}

static void on_mouse_button(GLFWwindow *from, int button, int action, int mods) {
  (void)from; (void)mods;
  if (scripted()) return;
  int player = controllers_mouse_player();
  if (player >= 0 && button == GLFW_MOUSE_BUTTON_LEFT) input_hold(player, BUTTON_A, action == GLFW_PRESS);
  if (player >= 0 && button == GLFW_MOUSE_BUTTON_RIGHT) input_hold(player, BUTTON_B, action == GLFW_PRESS);
}

// A Mac slows down a program whose window is covered or out of sight, which stretches
// the game's waits from milliseconds to a tenth of a second and drops it to 10 fps.
// A game keeps its own time with sound playing, as a console does, so it says so.
static void stay_awake(void) {
#ifdef __APPLE__
  // NSActivityUserInitiatedAllowingIdleSystemSleep and NSActivityLatencyCritical.
  const unsigned long long ACTIVITY_USER_INITIATED = 0x00FFFFFFULL & ~(1ULL << 20), ACTIVITY_LATENCY_CRITICAL = 0xFF00000000ULL;
  id info = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
  id reason = ((id (*)(id, SEL, const char *))objc_msgSend)((id)objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "running a game");
  id activity = ((id (*)(id, SEL, unsigned long long, id))objc_msgSend)(info, sel_registerName("beginActivityWithOptions:reason:"),
                                                                       ACTIVITY_USER_INITIATED | ACTIVITY_LATENCY_CRITICAL, reason);
  ((id (*)(id, SEL))objc_msgSend)(activity, sel_registerName("retain"));  // Held for as long as the program runs.
#endif
}

// The laptop's own panel among GLFW's monitors, found through CoreGraphics without
// linking it: the monitor whose corner is that display's. 0 where there is none.
static GLFWmonitor *builtin_monitor(void) {
#ifdef __APPLE__
  typedef struct { double x, y, width, height; } Bounds;
  int32_t (*active)(uint32_t, uint32_t *, uint32_t *) = (int32_t (*)(uint32_t, uint32_t *, uint32_t *))dlsym(RTLD_DEFAULT, "CGGetActiveDisplayList");
  uint32_t (*is_builtin)(uint32_t) = (uint32_t (*)(uint32_t))dlsym(RTLD_DEFAULT, "CGDisplayIsBuiltin");
  Bounds (*bounds)(uint32_t) = (Bounds (*)(uint32_t))dlsym(RTLD_DEFAULT, "CGDisplayBounds");
  if (!active || !is_builtin || !bounds) return 0;
  uint32_t ids[16], count = 0;
  if (active(16, ids, &count)) return 0;
  int monitor_count = 0;
  GLFWmonitor **monitors = glfwGetMonitors(&monitor_count);
  for (uint32_t i = 0; i < count; i++) {
    if (!is_builtin(ids[i])) continue;
    Bounds b = bounds(ids[i]);
    for (int m = 0; m < monitor_count; m++) {
      int x, y;
      glfwGetMonitorPos(monitors[m], &x, &y);
      if (x == (int)b.x && y == (int)b.y) return monitors[m];
    }
  }
#endif
  return 0;
}

// WII_RECOMP_WINDOW_SCREEN and _PERCENT (window_place.h), for test runs.
static void place_window(int aspect_width, int aspect_height) {
  WindowPlace place;
  if (!window_place_parse(getenv("WII_RECOMP_WINDOW_SCREEN"), getenv("WII_RECOMP_WINDOW_PERCENT"), &place)) return;
  int count = 0;
  GLFWmonitor **monitors = glfwGetMonitors(&count), *monitor = 0;
  const char *kind = "main";
  if (!strcmp(place.screen, "builtin")) {
    monitor = builtin_monitor();
    kind = monitor ? "builtin" : "main (no builtin)";
  } else if (strcmp(place.screen, "main")) {
    char *end;
    long index = strtol(place.screen, &end, 10);
    if (end != place.screen && !*end && index >= 0 && index < count) monitor = monitors[index], kind = "index";
  }
  if (!monitor) monitor = glfwGetPrimaryMonitor();
  if (!monitor) return;
  WindowArea usable;
  glfwGetMonitorWorkarea(monitor, &usable.x, &usable.y, &usable.width, &usable.height);
  if (usable.width <= 0 || usable.height <= 0) return;
  WindowArea area = window_place_compute(usable, place.percent, place.corner, aspect_width, aspect_height, 28);
  glfwSetWindowSize(window, area.width, area.height);
  glfwSetWindowPos(window, area.x, area.y);
  int number = 0;
  for (int i = 0; i < count; i++) if (monitors[i] == monitor) number = i;
  fprintf(stderr, "[window] display %d (%s) at %d,%d size %dx%d\n", number, kind, area.x, area.y, area.width, area.height);
}

void window_create(void) {
#ifdef GX_WITH_VULKAN
  // GLFW looks for the Vulkan loader on its own, and on the Mac it doesn't find
  // Homebrew's, so it's handed the one the console is linked with. GLFW 3.3, which
  // Ubuntu 24.04 still ships, has no such call and finds the system's loader itself.
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
  glfwInitVulkanLoader(vkGetInstanceProcAddr);
#endif
#endif
  if (!glfwInit()) { fprintf(stderr, "stop: no window system\n"); exit(10); }
  nwii_set_dock_icon_from_env();
  stay_awake();
  gx_backend_choose();
  gx_backend->window_prepare();
  glfwWindowHint(GLFW_COCOA_RETINA_FRAMEBUFFER, GLFW_FALSE);  // The game draws 640x456; 4x the pixels adds cost, not detail.
  // The console's own setting says whether the TV is widescreen (IPL.AR), and games draw
  // for it, so the window has that shape and keeps it when resized.
  uint8_t widescreen = 0;
  files_system_setting("IPL.AR", &widescreen, 1);
  int aspect_width = widescreen ? 16 : 4, aspect_height = widescreen ? 9 : 3;
  char title[WII_TITLE_BYTES];
  wii_title(title, sizeof title);
  fprintf(stderr, "%s\n", title);
  window = glfwCreateWindow(WINDOW_HEIGHT * aspect_width / aspect_height, WINDOW_HEIGHT, title, 0, 0);
  if (!window) { fprintf(stderr, "stop: no window\n"); exit(10); }
  glfwSetWindowAspectRatio(window, aspect_width, aspect_height);
  place_window(aspect_width, aspect_height);
  glfwSetKeyCallback(window, on_key);
  glfwSetCursorPosCallback(window, on_mouse_move);
  glfwSetMouseButtonCallback(window, on_mouse_button);
  gx_backend->window_ready(window);
  // WII_RECOMP_FRONT=1 brings the window to the front as it opens, for a game started by
  // a tool rather than by hand: a Mac slows a program whose window isn't the one in use.
  const char *front = getenv("WII_RECOMP_FRONT");
  if (front && front[0] && front[0] != '0') glfwFocusWindow(window);
  const char *wanted = getenv("WII_RECOMP_FULLSCREEN");
  if (wanted && wanted[0] && wanted[0] != '0') set_fullscreen(1);
}

struct GLFWwindow *window_handle(void) { return window; }

void window_refresh_size(void) { glfwGetFramebufferSize(window, &frame_width, &frame_height); }

void window_size(int *width, int *height) {
  if (!frame_width) window_refresh_size();
  *width = frame_width;
  *height = frame_height;
}

// Closing the window is pressing the power button: the program turns the console off
// its own way, writing what it needs to. One that doesn't listen, or takes too long,
// has its power cut, with open files written out as IOS would.
//
// SIGTERM and SIGINT press it too, so a computer that is only the console (such as a
// Raspberry Pi started by recomp/tools/pi_setup.sh) turns off as the Wii does when the
// system stops it. The window wakes every 50 ms at most to see the flag; a second signal
// is the system's default, which ends the console at once.
static volatile sig_atomic_t stop_signal;

static void on_stop_signal(int number) {
  stop_signal = number;
  signal(number, SIG_DFL);
}

// The frame rate in the title bar, as the Wii U runtime shows it (WII_RECOMP_TITLE_FPS=0 leaves the name alone).
// Counted on the drawing side and set here, by the thread that owns the window.
static pthread_mutex_t title_lock = PTHREAD_MUTEX_INITIALIZER;
static char title_next[WII_TITLE_BYTES];

void window_title_frames(unsigned frames, double seconds) {
  static unsigned swap;
  static int shown = -1, logged;
  static double logged_at;
  if (shown < 0) {
    const char *word = getenv("WII_RECOMP_TITLE_FPS");
    shown = !word || word[0] != '0';
    logged = getenv("WII_RECOMP_FPS_LOG") != 0;
  }
  char base[WII_TITLE_BYTES], line[WII_TITLE_BYTES];
  wii_title(base, sizeof base);
  wii_title_line(base, frames, seconds, &swap, line, sizeof line);
  double now = glfwGetTime();
  if (logged && now - logged_at >= 5) {
    logged_at = now;
    fprintf(stderr, "FPS %s\n", line);
  }
  if (!shown) return;
  pthread_mutex_lock(&title_lock);
  memcpy(title_next, line, sizeof title_next);
  pthread_mutex_unlock(&title_lock);
}

static void title_apply(void) {
  char line[WII_TITLE_BYTES];
  pthread_mutex_lock(&title_lock);
  memcpy(line, title_next, sizeof line);
  title_next[0] = 0;
  pthread_mutex_unlock(&title_lock);
#ifndef __SWITCH__  // No title bar there, and its GLFW stand-in has no such call.
  if (line[0]) glfwSetWindowTitle(window, line);
#else
  (void)line;
#endif
}

void window_run(void) {
  signal(SIGTERM, on_stop_signal);
  signal(SIGINT, on_stop_signal);
  while (!glfwWindowShouldClose(window) && !stop_signal) {
    glfwWaitEventsTimeout(pads_wait_seconds());
    pads_poll();
    title_apply();
  }
  if (stop_signal) fprintf(stderr, "console: asked to stop (signal %d)\n", (int)stop_signal);
  else fprintf(stderr, "console: the window was asked to close\n");  // By the window system: its close button, or a program closing it.
  if (power_button_press()) {
    fprintf(stderr, "console: the power button is pressed\n");
    for (double until = glfwGetTime() + POWER_OFF_SECONDS; glfwGetTime() < until;) {
      glfwWaitEventsTimeout(0.05);
      pads_poll();
    }
    fprintf(stderr, "console: the program didn't turn off within %d seconds\n", POWER_OFF_SECONDS);
  }
  console_power_off("off");
}
