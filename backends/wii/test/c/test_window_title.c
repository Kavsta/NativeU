// window_title.h: "NativeU - <Game>" and the frame-rate line.
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "../../recomp/runtime/window_title.h"

static void is(const char *name, const char *wanted) {
  char title[WII_TITLE_BYTES];
  wii_title_base(name, title, sizeof title);
  assert(!strcmp(title, wanted));
}

int main(void) {
  is(0, "NativeU");
  is("", "NativeU");
  is("NativeU", "NativeU");
  is("Kirby's Epic Yarn", "NativeU - Kirby's Epic Yarn");
  is("NativeU - Boom Blox", "NativeU - Boom Blox");
  is("NativeUnit", "NativeU - NativeUnit");

  char title[WII_TITLE_BYTES], line[WII_TITLE_BYTES];
  setenv("WII_RECOMP_WINDOW_TITLE", "Boom Blox", 1);
  wii_title(title, sizeof title);
  assert(!strcmp(title, "NativeU - Boom Blox"));
  wii_title_with_fps(title, 50, 7, line, sizeof line);
  assert(!strcmp(line, "NativeU - Boom Blox | 50.0 fps | 20.0 ms | swap 7"));
  wii_title_with_fps(title, 0, 1, line, sizeof line);
  assert(!strcmp(line, "NativeU - Boom Blox | 0.0 fps | 0.0 ms | swap 1"));

  char small[8];
  wii_title_base("Kirby", small, sizeof small);
  assert(!strcmp(small, "NativeU"));
  puts("ok");
  return 0;
}
