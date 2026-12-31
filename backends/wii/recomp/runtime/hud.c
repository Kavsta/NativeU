// The overlay hud.h describes.
#include <math.h>

#include "hud.h"

enum { SEGMENTS = 16, BAR_ROWS = 8, MARKER_ROWS = 16, MARKER_WIDTH = 4, BORDER = 2 };
// Light at the ends, medium either side, strong in the middle, as the meter's strength.
static const uint32_t LIGHT = 0xff50c050u, MEDIUM = 0xff30c0e0u, STRONG = 0xff3040e0u, EDGE = 0xff202020u,
                      MARKER = 0xffffffffu, MARKER_LET_GO = 0xffa0a0a0u;

static int put(HudRun *runs, int count, int most, int x, int y, int width, uint32_t rgba, const GxRectangle *from) {
  // Kept within the picture being shown.
  if (y < from->y || y >= from->y + from->height) return count;
  if (x < from->x) width -= from->x - x, x = from->x;
  if (x + width > from->x + from->width) width = from->x + from->width - x;
  if (width <= 0 || count >= most) return count;
  runs[count++] = (HudRun){x, y, width, rgba};
  return count;
}

int hud_meter_runs(const ThrowMeterView *view, const GxRectangle *from, HudRun *runs, int most) {
  if (!view->visible || from->width <= 0 || from->height <= 0) return 0;
  int width = from->width * 3 / 5, left = from->x + (from->width - width) / 2;
  int top = from->y + from->height * 7 / 8 - BAR_ROWS / 2, count = 0;
  for (int row = -BORDER; row < BAR_ROWS + BORDER; row++) {
    int y = top + row;
    if (row < 0 || row >= BAR_ROWS) {
      count = put(runs, count, most, left - BORDER, y, width + 2 * BORDER, EDGE, from);
      continue;
    }
    count = put(runs, count, most, left - BORDER, y, BORDER, EDGE, from);
    count = put(runs, count, most, left + width, y, BORDER, EDGE, from);
    for (int s = 0; s < SEGMENTS; s++) {
      int x0 = left + width * s / SEGMENTS, x1 = left + width * (s + 1) / SEGMENTS;
      // The segment's middle, from -1 to 1 across the bar, and how strong a swing there is.
      float middle = ((s + 0.5f) / SEGMENTS) * 2 - 1;
      float strength = throw_meter_strength(middle, view->curve);
      uint32_t color = strength >= 2.0f / 3 ? STRONG : strength >= 1.0f / 3 ? MEDIUM : LIGHT;
      count = put(runs, count, most, x0, y, x1 - x0, color, from);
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
  HudRun runs[(BAR_ROWS + 2 * BORDER) * (SEGMENTS + 2) + MARKER_ROWS];
  int count = hud_meter_runs(&view, from, runs, (int)(sizeof runs / sizeof *runs));
  for (int i = 0; i < count; i++) gx_backend->poke(0, runs[i].x, runs[i].y, runs[i].width, runs[i].rgba, 0);
}
