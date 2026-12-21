// WII_RECOMP_WINDOW_SCREEN and _PERCENT: reading the settings and placing the window.
#include <stdio.h>
#include <string.h>

#include "window_place.h"

static int failures;
#define CHECK(test) do { if (!(test)) { printf("FAILED line %d: %s\n", __LINE__, #test); failures++; } } while (0)

int main(void) {
  WindowPlace place;
  CHECK(!window_place_parse(0, 0, &place));
  CHECK(!window_place_parse("", "", &place));
  CHECK(window_place_parse("builtin:tl", 0, &place));
  CHECK(!strcmp(place.screen, "builtin") && place.corner == WINDOW_CORNER_TOP_LEFT && place.percent == 33);
  CHECK(window_place_parse("1:br", "50", &place));
  CHECK(!strcmp(place.screen, "1") && place.corner == WINDOW_CORNER_BOTTOM_RIGHT && place.percent == 50);
  CHECK(window_place_parse("main", "0", &place));  // No corner: the middle. Out of range: 33.
  CHECK(place.corner == WINDOW_CORNER_CENTER && place.percent == 33);
  CHECK(window_place_parse(0, "25", &place));  // A percent alone: main, top left.
  CHECK(!strcmp(place.screen, "main") && place.corner == WINDOW_CORNER_TOP_LEFT && place.percent == 25);
  CHECK(window_place_parse("main:tr", "12x", &place) && place.percent == 33);

  WindowArea usable = {0, 25, 1512, 920};
  WindowArea area = window_place_compute(usable, 33, WINDOW_CORNER_TOP_LEFT, 16, 9, 28);
  CHECK(area.x == 0 && area.y == 53 && area.width == 498 && area.height == 280);
  area = window_place_compute(usable, 33, WINDOW_CORNER_BOTTOM_RIGHT, 4, 3, 28);  // Height bound: 303 tall.
  CHECK(area.height == 303 && area.width == 404 && area.x == 1512 - 404 && area.y == 25 + 920 - 303);
  area = window_place_compute(usable, 1, WINDOW_CORNER_CENTER, 16, 9, 28);  // Never below 320 by 180.
  CHECK(area.width == 320 && area.height == 180 && area.x == (1512 - 320) / 2);
  if (!failures) printf("ok\n");
  return failures != 0;
}
