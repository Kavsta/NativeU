// SPDX-License-Identifier: MPL-2.0
// nxfps.h (boomblox-switch-1231): the Switch's on-screen frame-rate meter: rate windows, text, colour, digit rectangles.
#include <stdio.h>
#include <string.h>

#include "../../platform/switch/src/nxfps.h"

static int failed, passed;
#define CHECK(cond)                                                       \
  do {                                                                    \
    if (cond) passed++;                                                   \
    else failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
  } while (0)

static const uint64_t MS = 1000000ull, HALF = 500 * MS;

static int rate_near(float a, float b) { return a > b - 0.05f && a < b + 0.05f; }

static void test_meter(void) {
  NxFpsMeter m;
  nxfps_reset(&m);
  CHECK(m.shown < 0);
  // 60 a second: a frame every 16.667 ms; the first frame starts the window
  uint64_t t = 1000 * MS;
  int changes = 0;
  CHECK(nxfps_frame(&m, t, HALF) == 0);
  for (int i = 1; i <= 30; i++) changes += nxfps_frame(&m, t + (uint64_t)i * 16666667ull, HALF);
  CHECK(changes == 1 && rate_near(m.shown, 60.0f));
  // 30 a second next window
  uint64_t base = t + 30 * 16666667ull;
  changes = 0;
  for (int i = 1; i <= 16; i++) changes += nxfps_frame(&m, base + (uint64_t)i * 33333334ull, HALF);  // the 16th ends it
  CHECK(changes == 1 && rate_near(m.shown, 30.0f));
  // nothing shown before the window is over
  NxFpsMeter n;
  nxfps_reset(&n);
  nxfps_frame(&n, 5 * MS, HALF);
  for (int i = 1; i < 29; i++) CHECK(nxfps_frame(&n, 5 * MS + (uint64_t)i * 16666667ull, HALF) == 0);
  CHECK(n.shown < 0);
  // a clock that goes back starts again (no huge / negative rate)
  nxfps_frame(&n, 1 * MS, HALF);
  CHECK(n.since_ns == 1 * MS && n.frames == 0 && n.shown < 0);
  // a long stall: the rate over the whole gap (one frame in 2 s = 0.5)
  NxFpsMeter s;
  nxfps_reset(&s);
  nxfps_frame(&s, 10 * MS, HALF);
  CHECK(nxfps_frame(&s, 2010 * MS, HALF) == 1 && rate_near(s.shown, 0.5f));
}

static void test_text(void) {
  char t[8];
  nxfps_text(-1, t);
  CHECK(!strcmp(t, "--"));
  nxfps_text(59.94f, t);
  CHECK(!strcmp(t, "59.9"));
  nxfps_text(60.0f, t);
  CHECK(!strcmp(t, "60.0"));
  nxfps_text(7.25f, t);
  CHECK(!strcmp(t, "7.2") || !strcmp(t, "7.3"));
  nxfps_text(0, t);
  CHECK(!strcmp(t, "0.0"));
  nxfps_text(99.97f, t);
  CHECK(!strcmp(t, "100"));
  nxfps_text(120.4f, t);
  CHECK(!strcmp(t, "120"));
  nxfps_text(5000, t);
  CHECK(!strcmp(t, "999"));
  nxfps_text(0.0f / 0.0f, t);
  CHECK(!strcmp(t, "--"));
}

static void test_colour(void) {
  float c[3];
  nxfps_colour(60, c);
  CHECK(c[1] == 1.0f && c[0] < 0.5f);  // green
  nxfps_colour(55, c);
  CHECK(c[1] == 1.0f && c[0] < 0.5f);
  nxfps_colour(54.9f, c);
  CHECK(c[0] == 1.0f && c[1] > 0.5f);  // yellow
  nxfps_colour(30, c);
  CHECK(c[0] == 1.0f && c[1] > 0.5f);
  nxfps_colour(29.9f, c);
  CHECK(c[0] == 1.0f && c[1] < 0.5f);  // red
  nxfps_colour(-1, c);
  CHECK(c[0] == 1.0f && c[1] < 0.5f);
}

// Paints the rectangles (box excluded) into a small grid of units and reads a digit's 4 x 7 cells back.
static int lit(const NxFpsRect *r, int n, int px, int py) {
  for (int i = 1; i < n; i++)
    if (px >= r[i].x && px < r[i].x + r[i].w && py >= r[i].y && py < r[i].y + r[i].h) return 1;
  return 0;
}

static void test_rects(void) {
  NxFpsRect r[64];
  int unit = 4, x = 16, y = 16;
  // "8": all seven segments + the box
  int n = nxfps_rects("8", x, y, unit, r, 64);
  CHECK(n == 8);
  CHECK(r[0].x == x - unit && r[0].y == y - unit && r[0].w == 6 * unit && r[0].h == 9 * unit);
  // every rectangle of "8" inside the box
  int inside = 1;
  for (int i = 1; i < n; i++)
    inside &= r[i].x >= r[0].x && r[i].y >= r[0].y && r[i].x + r[i].w <= r[0].x + r[0].w && r[i].y + r[i].h <= r[0].y + r[0].h;
  CHECK(inside);
  // "1": segments b and c only: the right column lit, the left one dark, top row middle dark
  n = nxfps_rects("1", x, y, unit, r, 64);
  CHECK(n == 3);
  CHECK(lit(r, n, x + 3 * unit, y + unit) && lit(r, n, x + 3 * unit, y + 5 * unit));
  CHECK(!lit(r, n, x, y + unit) && !lit(r, n, x + unit, y) && !lit(r, n, x + unit, y + 3 * unit));
  // "7" = a b c; "0" has no middle; "-" only the middle
  n = nxfps_rects("7", x, y, unit, r, 64);
  CHECK(n == 4 && lit(r, n, x + unit, y) && !lit(r, n, x + unit, y + 3 * unit) && !lit(r, n, x + unit, y + 6 * unit));
  n = nxfps_rects("0", x, y, unit, r, 64);
  CHECK(n == 7 && !lit(r, n, x + unit + 1, y + 3 * unit + 1) && lit(r, n, x, y + 5 * unit));
  n = nxfps_rects("-", x, y, unit, r, 64);
  CHECK(n == 2 && lit(r, n, x + unit, y + 3 * unit) && !lit(r, n, x + unit, y));
  // the digit table: segment counts 6 2 5 5 4 5 6 3 7 6
  static const int counts[10] = {6, 2, 5, 5, 4, 5, 6, 3, 7, 6};
  int all = 1;
  for (int d = 0; d < 10; d++) {
    char t[2] = {(char)('0' + d), 0};
    all &= nxfps_rects(t, x, y, unit, r, 64) == 1 + counts[d];
  }
  CHECK(all);
  // "2" vs "5": mirror images (2 has b and e, 5 has f and c)
  n = nxfps_rects("2", x, y, unit, r, 64);
  CHECK(lit(r, n, x + 3 * unit, y + unit) && lit(r, n, x, y + 5 * unit) && !lit(r, n, x, y + unit) && !lit(r, n, x + 3 * unit, y + 5 * unit));
  n = nxfps_rects("5", x, y, unit, r, 64);
  CHECK(!lit(r, n, x + 3 * unit, y + unit) && !lit(r, n, x, y + 5 * unit) && lit(r, n, x, y + unit) && lit(r, n, x + 3 * unit, y + 5 * unit));
  // "59.9": digits advance 5 units, the point 2; the point sits on the bottom row
  n = nxfps_rects("59.9", x, y, unit, r, 64);
  CHECK(n == 1 + 5 + 6 + 1 + 6);
  CHECK(r[0].w == (5 + 5 + 2 + 5) * unit + unit);
  int dot = 0;
  for (int i = 1; i < n; i++)
    if (r[i].x == x + 10 * unit && r[i].y == y + 6 * unit && r[i].w == unit && r[i].h == unit) dot = 1;
  CHECK(dot);
  CHECK(lit(r, n, x + 12 * unit, y));  // the last 9's top bar after the point
  // max respected: never more than asked, the box first
  CHECK(nxfps_rects("888", x, y, unit, r, 5) == 5 && r[0].w == 16 * unit);
  CHECK(nxfps_rects("8", x, y, unit, r, 0) == 0);
  // unknown characters are spaces
  CHECK(nxfps_rects("a b", x, y, unit, r, 64) == 1);
}

int main(void) {
  test_meter();
  test_text();
  test_colour();
  test_rects();
  printf("nxfps: %d passed, %d failed\n", passed, failed);
  if (!failed) printf("ok\n");
  return failed != 0;
}
