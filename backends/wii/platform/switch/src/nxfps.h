// SPDX-License-Identifier: MPL-2.0
// nxfps: the on-screen frame-rate meter (NX_WII_SHOW_FPS=1, boomblox-switch-1231). C99, no deko3d: the frames shown
// each half second, written as seven-segment digits made of plain rectangles, which gx_deko.c clears onto the
// picture just before it is presented (a scissored clear per segment: no shader, no texture, nothing in the game's
// own state touched). The colour says how close to 60 it is. Host-tested in test/c/test_nxfps.c.
#pragma once
#include <stdint.h>
#include <stdio.h>

typedef struct {
  int x, y, w, h;
} NxFpsRect;

typedef struct {
  uint64_t since_ns;  // when the current window began (0: not yet)
  unsigned frames;    // frames presented in it
  float shown;        // the rate on screen (frames a second), -1 before the first window ends
} NxFpsMeter;

static inline void nxfps_reset(NxFpsMeter *m) {
  m->since_ns = 0, m->frames = 0, m->shown = -1;
}

// One presented frame at now_ns. Every `every_ns` the rate of the window ending now is what is shown; returns 1 then.
static inline int nxfps_frame(NxFpsMeter *m, uint64_t now_ns, uint64_t every_ns) {
  if (!m->since_ns || now_ns < m->since_ns) {  // the first frame, or a clock that went back: start again
    m->since_ns = now_ns, m->frames = 0;
    return 0;
  }
  m->frames++;
  uint64_t gone = now_ns - m->since_ns;
  if (gone < every_ns) return 0;
  m->shown = (float)((double)m->frames * 1e9 / (double)gone);
  m->since_ns = now_ns, m->frames = 0;
  return 1;
}

// The text for a rate: "59.9", "120" (three digits and more: no tenths), "--" before the first.
static inline void nxfps_text(float fps, char out[8]) {
  if (!(fps >= 0)) {
    snprintf(out, 8, "--");
    return;
  }
  if (fps > 999) fps = 999;
  if (fps >= 99.95f) snprintf(out, 8, "%d", (int)(fps + 0.5f));
  else snprintf(out, 8, "%.1f", fps);
}

// Green at 55 and up, yellow from 30, red below (RGB 0..1).
static inline void nxfps_colour(float fps, float rgb[3]) {
  if (fps >= 55) rgb[0] = 0.2f, rgb[1] = 1.0f, rgb[2] = 0.2f;
  else if (fps >= 30) rgb[0] = 1.0f, rgb[1] = 0.85f, rgb[2] = 0.1f;
  else rgb[0] = 1.0f, rgb[1] = 0.25f, rgb[2] = 0.2f;
}

// The segments of each digit (bit 0 = a, the top, then b c d e f clockwise, g the middle).
static const uint8_t NXFPS_DIGITS[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};

// The rectangles for `text` (digits, '.', '-', anything else a space) from (x, y), top-left, at `unit` pixels per
// stroke: a digit is 4 x 7 units with 1 between digits. Returns the count (at most max; what does not fit is left out).
// out[0] is the backing box (one unit around the text), drawn first.
static inline int nxfps_rects(const char *text, int x, int y, int unit, NxFpsRect *out, int max) {
  static const struct { int x, y, w, h; } seg[7] = {
    {0, 0, 4, 1}, {3, 0, 1, 4}, {3, 3, 1, 4}, {0, 6, 4, 1}, {0, 3, 1, 4}, {0, 0, 1, 4}, {0, 3, 4, 1},
  };
  int n = 0, at = x, width = 0;
  for (const char *c = text; *c; c++) width += (*c == '.' ? 2 : 5) * unit;
  if (max <= 0) return 0;
  out[n++] = (NxFpsRect){x - unit, y - unit, width + unit, 9 * unit};  // + one unit right of the last gap is the box's edge
  for (const char *c = text; *c; c++) {
    if (*c == '.') {
      if (n < max) out[n++] = (NxFpsRect){at, y + 6 * unit, unit, unit};
      at += 2 * unit;
      continue;
    }
    uint8_t bits = *c >= '0' && *c <= '9' ? NXFPS_DIGITS[*c - '0'] : *c == '-' ? 0x40 : 0;
    for (int s = 0; s < 7; s++) {
      if (!(bits & (1u << s)) || n >= max) continue;
      out[n++] = (NxFpsRect){at + seg[s].x * unit, y + seg[s].y * unit, seg[s].w * unit, seg[s].h * unit};
    }
    at += 5 * unit;
  }
  return n;
}
