// The window's place from WII_RECOMP_WINDOW_SCREEN and _PERCENT: see window_place.h.
#include "window_place.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int window_place_parse(const char *screen, const char *percent, WindowPlace *place) {
  int has_screen = screen && *screen, has_percent = percent && *percent;
  memset(place, 0, sizeof *place);
  strcpy(place->screen, "main");
  place->corner = WINDOW_CORNER_TOP_LEFT;
  place->percent = 33;
  if (!has_screen && !has_percent) return 0;
  if (has_screen) {
    const char *colon = strchr(screen, ':');
    size_t length = colon ? (size_t)(colon - screen) : strlen(screen);
    if (length && length < sizeof place->screen) {
      memcpy(place->screen, screen, length);
      place->screen[length] = 0;
    }
    place->corner = WINDOW_CORNER_CENTER;
    if (colon) {
      const char *where = colon + 1;
      place->corner = !strcmp(where, "tl") ? WINDOW_CORNER_TOP_LEFT : !strcmp(where, "tr") ? WINDOW_CORNER_TOP_RIGHT
                    : !strcmp(where, "bl") ? WINDOW_CORNER_BOTTOM_LEFT : !strcmp(where, "br") ? WINDOW_CORNER_BOTTOM_RIGHT
                    : WINDOW_CORNER_CENTER;
    }
  }
  if (has_percent) {
    char *end;
    long value = strtol(percent, &end, 10);
    if (end != percent && !*end && value >= 1 && value <= 100) place->percent = (int)value;
  }
  return 1;
}

WindowArea window_place_compute(WindowArea usable, int percent, int corner, int source_width, int source_height, int title_bar) {
  int bound_width = (int)((int64_t)usable.width * percent / 100), bound_height = (int)((int64_t)usable.height * percent / 100);
  if (bound_width < 320) bound_width = 320;
  if (bound_height < 180) bound_height = 180;
  WindowArea area = {0, 0, bound_width, (int)((int64_t)bound_width * source_height / source_width)};
  if (area.height > bound_height) {
    area.height = bound_height;
    area.width = (int)((int64_t)bound_height * source_width / source_height);
  }
  int left = corner == WINDOW_CORNER_TOP_LEFT || corner == WINDOW_CORNER_BOTTOM_LEFT;
  int top = corner == WINDOW_CORNER_TOP_LEFT || corner == WINDOW_CORNER_TOP_RIGHT;
  if (corner == WINDOW_CORNER_CENTER) {
    area.x = usable.x + (usable.width - area.width) / 2;
    area.y = usable.y + (usable.height - area.height) / 2;
  } else {
    area.x = left ? usable.x : usable.x + usable.width - area.width;
    area.y = top ? usable.y + title_bar : usable.y + usable.height - area.height;
  }
  return area;
}
