// SPDX-License-Identifier: MPL-2.0
// Switch: GLFW's window calls on Horizon (include/GLFW/glfw3.h). One screen, no keyboard
// or mouse; the size follows docked (1920x1080) or handheld (1280x720) play.
#include <GLFW/glfw3.h>
#include <switch.h>

#include "nx_wii.h"

static struct GLFWwindow { int unused; } the_window;
static GLFWvidmode mode = {1280, 720, 8, 8, 8, 60};
static volatile int close_asked;

void nx_wii_request_close(void) { close_asked = 1; }
int nx_wii_should_close(void) { return close_asked; }

int glfwInit(void) { return 1; }
double glfwGetTime(void) { return (double)armTicksToNs(armGetSystemTick()) * 1e-9; }
void glfwWindowHint(int hint, int value) { (void)hint; (void)value; }
GLFWwindow *glfwCreateWindow(int width, int height, const char *title, GLFWmonitor *monitor, GLFWwindow *share) {
  (void)width, (void)height, (void)title, (void)monitor, (void)share;
  return &the_window;
}
int glfwWindowShouldClose(GLFWwindow *window) {
  (void)window;
  return close_asked || !appletMainLoop();
}
void glfwWaitEventsTimeout(double seconds) {
  if (seconds > 0.1) seconds = 0.1;
  svcSleepThread((int64_t)(seconds * 1e9));
}
static void screen_size(int *width, int *height) {
  int docked = appletGetOperationMode() == AppletOperationMode_Console;
  *width = docked ? 1920 : 1280;
  *height = docked ? 1080 : 720;
}
void glfwGetFramebufferSize(GLFWwindow *window, int *width, int *height) { (void)window; screen_size(width, height); }
void glfwGetWindowSize(GLFWwindow *window, int *width, int *height) { (void)window; screen_size(width, height); }
void glfwGetWindowPos(GLFWwindow *window, int *x, int *y) { (void)window; *x = 0, *y = 0; }
void glfwSetWindowPos(GLFWwindow *window, int x, int y) { (void)window, (void)x, (void)y; }
void glfwSetWindowSize(GLFWwindow *window, int width, int height) { (void)window, (void)width, (void)height; }
void glfwSetWindowAspectRatio(GLFWwindow *window, int numerator, int denominator) { (void)window, (void)numerator, (void)denominator; }
void glfwSetWindowMonitor(GLFWwindow *window, GLFWmonitor *monitor, int x, int y, int width, int height, int refresh) {
  (void)window, (void)monitor, (void)x, (void)y, (void)width, (void)height, (void)refresh;
}
void glfwSetInputMode(GLFWwindow *window, int which, int value) { (void)window, (void)which, (void)value; }
void glfwFocusWindow(GLFWwindow *window) { (void)window; }
GLFWmonitor **glfwGetMonitors(int *count) { *count = 0; return 0; }
GLFWmonitor *glfwGetPrimaryMonitor(void) { return 0; }
const GLFWvidmode *glfwGetVideoMode(GLFWmonitor *monitor) {
  (void)monitor;
  screen_size(&mode.width, &mode.height);
  return &mode;
}
void glfwGetMonitorPos(GLFWmonitor *monitor, int *x, int *y) { (void)monitor; *x = 0, *y = 0; }
void glfwGetMonitorWorkarea(GLFWmonitor *monitor, int *x, int *y, int *width, int *height) {
  (void)monitor;
  *x = 0, *y = 0;
  screen_size(width, height);
}
GLFWkeyfun glfwSetKeyCallback(GLFWwindow *window, GLFWkeyfun callback) { (void)window, (void)callback; return 0; }
GLFWcursorposfun glfwSetCursorPosCallback(GLFWwindow *window, GLFWcursorposfun callback) { (void)window, (void)callback; return 0; }
GLFWmousebuttonfun glfwSetMouseButtonCallback(GLFWwindow *window, GLFWmousebuttonfun callback) { (void)window, (void)callback; return 0; }
