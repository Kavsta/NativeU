// The overlay hud.h describes.
#include <math.h>

#include "hud.h"

enum { SEGMENTS = 16, BAR_ROWS = 6, MARKER_ROWS = 12, MARKER_WIDTH = 4, BORDER = 1 };
// Light at the ends, medium either side, strong in the middle, as the meter's strength.
static const uint32_t LIGHT = 0xff50c050u, MEDIUM = 0xff30c0e0u, STRONG = 0xff3040e0u, EDGE = 0xff202020u,
                      MARKER = 0xffffffffu, MARKER_LET_GO = 0xffa0a0a0u;

static int put(HudRun *runs, int count, int most, int x, int y, int width, uint32_t rgba, const GxRectangle *from) {
  // Kept within the picture being shown, and the picture buffer.
  int left = from->x > 0 ? from->x : 0, top = from->y > 0 ? from->y : 0;
  int right = from->x + from->width < EFB_WIDTH ? from->x + from->width : EFB_WIDTH;
  int bottom = from->y + from->height < EFB_HEIGHT ? from->y + from->height : EFB_HEIGHT;
  if (y < top || y >= bottom) return count;
  if (x < left) width -= left - x, x = left;
  if (x + width > right) width = right - x;
  if (width <= 0 || count >= most) return count;
  runs[count++] = (HudRun){x, y, width, rgba};
  return count;
}

int hud_meter_runs(const ThrowMeterView *view, const GxRectangle *from, HudRun *runs, int most) {
  if (!view->visible || from->width <= 0 || from->height <= 0) return 0;
  int width = from->width * 3 / 5, left = from->x + (from->width - width) / 2;
  int top = from->y + from->height * 7 / 8 - BAR_ROWS / 2, count = 0;
  uint32_t colors[SEGMENTS];
  for (int s = 0; s < SEGMENTS; s++) {
    // The segment's middle, from -1 to 1 across the bar, and how strong a swing there is.
    float strength = throw_meter_strength(((s + 0.5f) / SEGMENTS) * 2 - 1, view->curve);
    colors[s] = strength >= 2.0f / 3 ? STRONG : strength >= 1.0f / 3 ? MEDIUM : LIGHT;
  }
  for (int row = -BORDER; row < BAR_ROWS + BORDER; row++) {
    int y = top + row;
    if (row < 0 || row >= BAR_ROWS) {
      count = put(runs, count, most, left - BORDER, y, width + 2 * BORDER, EDGE, from);
      continue;
    }
    count = put(runs, count, most, left - BORDER, y, BORDER, EDGE, from);
    count = put(runs, count, most, left + width, y, BORDER, EDGE, from);
    // Segments of one color go as one run: a poke each is costly on some backends.
    int run_from = left;
    for (int s = 0; s < SEGMENTS; s++) {
      int x1 = left + width * (s + 1) / SEGMENTS;
      if (s + 1 < SEGMENTS && colors[s + 1] == colors[s]) continue;
      count = put(runs, count, most, run_from, y, x1 - run_from, colors[s], from);
      run_from = x1;
    }
  }
  float position = view->position < -1 ? -1 : view->position > 1 ? 1 : view->position;
  int marker = left + (int)((position + 1) / 2 * (width - MARKER_WIDTH));
  for (int row = 0; row < MARKER_ROWS; row++) {
    count = put(runs, count, most, marker, top + BAR_ROWS / 2 - MARKER_ROWS / 2 + row, MARKER_WIDTH,
                view->held ? MARKER : MARKER_LET_GO, from);
  }
  return count;
}

void hud_draw(const GxRectangle *from) {
  ThrowMeterView view = throw_meter_view();
  if (!view.visible || !gx_backend || !gx_backend->poke) return;
  HudRun runs[(BAR_ROWS + 2 * BORDER) * (SEGMENTS + 2) + MARKER_ROWS];  // Room for every segment apart.
  int count = hud_meter_runs(&view, from, runs, (int)(sizeof runs / sizeof *runs));
  for (int i = 0; i < count; i++) gx_backend->poke(0, runs[i].x, runs[i].y, runs[i].width, runs[i].rgba, 0);
}
