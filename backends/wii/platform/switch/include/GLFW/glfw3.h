// SPDX-License-Identifier: MPL-2.0
// Switch: the part of GLFW 3.4 the Wii runtime uses (window.c, controllers.c, gx_shader.c),
// for Horizon. There is one screen and no keyboard or mouse: the "window" is the console's
// display, closing it is the HOME menu's close, and time is the system tick. Implemented in
// src/nx_glfw.c. Key codes keep GLFW's values so controllers.c's tables stay as they are.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#define GLFW_VERSION_MAJOR 3
#define GLFW_VERSION_MINOR 4
#define GLFW_TRUE 1
#define GLFW_FALSE 0
#define GLFW_RELEASE 0
#define GLFW_PRESS 1
#define GLFW_REPEAT 2
#define GLFW_DONT_CARE (-1)
#define GLFW_MOD_ALT 0x0004
#define GLFW_MOUSE_BUTTON_LEFT 0
#define GLFW_MOUSE_BUTTON_RIGHT 1
#define GLFW_CURSOR 0x00033001
#define GLFW_CURSOR_NORMAL 0x00034001
#define GLFW_CURSOR_HIDDEN 0x00034002
#define GLFW_COCOA_RETINA_FRAMEBUFFER 0x00023001
#define GLFW_CONTEXT_VERSION_MAJOR 0x00022002
#define GLFW_CONTEXT_VERSION_MINOR 0x00022003
#define GLFW_OPENGL_PROFILE 0x00022008
#define GLFW_OPENGL_CORE_PROFILE 0x00032001
#define GLFW_OPENGL_FORWARD_COMPAT 0x00022006
#define GLFW_CLIENT_API 0x00022001
#define GLFW_NO_API 0

#define GLFW_KEY_SPACE 32
#define GLFW_KEY_APOSTROPHE 39
#define GLFW_KEY_COMMA 44
#define GLFW_KEY_MINUS 45
#define GLFW_KEY_PERIOD 46
#define GLFW_KEY_SLASH 47
#define GLFW_KEY_0 48
#define GLFW_KEY_SEMICOLON 59
#define GLFW_KEY_EQUAL 61
#define GLFW_KEY_A 65
#define GLFW_KEY_LEFT_BRACKET 91
#define GLFW_KEY_BACKSLASH 92
#define GLFW_KEY_RIGHT_BRACKET 93
#define GLFW_KEY_GRAVE_ACCENT 96
#define GLFW_KEY_ESCAPE 256
#define GLFW_KEY_ENTER 257
#define GLFW_KEY_TAB 258
#define GLFW_KEY_BACKSPACE 259
#define GLFW_KEY_INSERT 260
#define GLFW_KEY_DELETE 261
#define GLFW_KEY_RIGHT 262
#define GLFW_KEY_LEFT 263
#define GLFW_KEY_DOWN 264
#define GLFW_KEY_UP 265
#define GLFW_KEY_PAGE_UP 266
#define GLFW_KEY_PAGE_DOWN 267
#define GLFW_KEY_HOME 268
#define GLFW_KEY_END 269
#define GLFW_KEY_F1 290
#define GLFW_KEY_F11 300
#define GLFW_KEY_LEFT_SHIFT 340
#define GLFW_KEY_LEFT_CONTROL 341
#define GLFW_KEY_LEFT_ALT 342
#define GLFW_KEY_RIGHT_SHIFT 344
#define GLFW_KEY_RIGHT_CONTROL 345
#define GLFW_KEY_RIGHT_ALT 346

typedef struct GLFWwindow GLFWwindow;
typedef struct GLFWmonitor GLFWmonitor;
typedef struct GLFWvidmode {
  int width, height, redBits, greenBits, blueBits, refreshRate;
} GLFWvidmode;
typedef void (*GLFWkeyfun)(GLFWwindow *, int, int, int, int);
typedef void (*GLFWcursorposfun)(GLFWwindow *, double, double);
typedef void (*GLFWmousebuttonfun)(GLFWwindow *, int, int, int);

int glfwInit(void);
double glfwGetTime(void);
void glfwWindowHint(int hint, int value);
GLFWwindow *glfwCreateWindow(int width, int height, const char *title, GLFWmonitor *monitor, GLFWwindow *share);
int glfwWindowShouldClose(GLFWwindow *window);
void glfwWaitEventsTimeout(double seconds);
void glfwGetFramebufferSize(GLFWwindow *window, int *width, int *height);
void glfwGetWindowSize(GLFWwindow *window, int *width, int *height);
void glfwGetWindowPos(GLFWwindow *window, int *x, int *y);
void glfwSetWindowPos(GLFWwindow *window, int x, int y);
void glfwSetWindowSize(GLFWwindow *window, int width, int height);
void glfwSetWindowAspectRatio(GLFWwindow *window, int numerator, int denominator);
void glfwSetWindowMonitor(GLFWwindow *window, GLFWmonitor *monitor, int x, int y, int width, int height, int refresh);
void glfwSetInputMode(GLFWwindow *window, int mode, int value);
void glfwFocusWindow(GLFWwindow *window);
GLFWmonitor **glfwGetMonitors(int *count);
GLFWmonitor *glfwGetPrimaryMonitor(void);
const GLFWvidmode *glfwGetVideoMode(GLFWmonitor *monitor);
void glfwGetMonitorPos(GLFWmonitor *monitor, int *x, int *y);
void glfwGetMonitorWorkarea(GLFWmonitor *monitor, int *x, int *y, int *width, int *height);
GLFWkeyfun glfwSetKeyCallback(GLFWwindow *window, GLFWkeyfun callback);
GLFWcursorposfun glfwSetCursorPosCallback(GLFWwindow *window, GLFWcursorposfun callback);
GLFWmousebuttonfun glfwSetMouseButtonCallback(GLFWwindow *window, GLFWmousebuttonfun callback);

#ifdef __cplusplus
}
#endif
