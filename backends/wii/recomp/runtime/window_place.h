// Where the window opens, for test runs: a small window in a corner of a chosen screen,
// as NativeU's Wii U runtime does with NWIIU_WINDOW_*.
//
//   WII_RECOMP_WINDOW_SCREEN=<builtin|main|N>[:tl|:tr|:bl|:br|:center]
//       The screen (builtin is a laptop's own panel) and the corner; with no corner, the
//       middle. Unset, the window opens as before, unless a percent is set (then main:tl).
//   WII_RECOMP_WINDOW_PERCENT=1..100
//       The window's size as a share of the screen's usable area, 33 unless set; the
//       picture's shape is kept.
#pragma once

enum { WINDOW_CORNER_TOP_LEFT, WINDOW_CORNER_TOP_RIGHT, WINDOW_CORNER_BOTTOM_LEFT, WINDOW_CORNER_BOTTOM_RIGHT, WINDOW_CORNER_CENTER };

typedef struct {
  char screen[16];  // "builtin", "main" or a number.
  int corner, percent;
} WindowPlace;

typedef struct { int x, y, width, height; } WindowArea;

// 0 when neither setting is given, so the window stays as it was.
int window_place_parse(const char *screen, const char *percent, WindowPlace *place);
// The window inside `usable`, for a picture `source_width` by `source_height`. Top corners
// leave `title_bar` for the window's title.
WindowArea window_place_compute(WindowArea usable, int percent, int corner, int source_width, int source_height, int title_bar);
