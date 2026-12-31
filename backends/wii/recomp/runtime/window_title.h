// The NativeU branding, as the Wii U runtime's window_title.h: titles read "NativeU - <Game>". The launcher sets
// WII_RECOMP_WINDOW_TITLE to the game's name (with or without the brand); unset, the title is just "NativeU".
#pragma once

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WII_BRAND "NativeU"
#define WII_TITLE_BYTES 192

static inline void wii_title_base(const char *name, char *out, size_t size) {
  size_t brand = strlen(WII_BRAND);
  if (!name || !name[0]) snprintf(out, size, "%s", WII_BRAND);
  else if (!strcmp(name, WII_BRAND) || (!strncmp(name, WII_BRAND, brand) && !strncmp(name + brand, " - ", 3)))
    snprintf(out, size, "%s", name);
  else snprintf(out, size, "%s - %s", WII_BRAND, name);
}

// This run's title: the window's, the start-up card's and the log's first line.
static inline void wii_title(char *out, size_t size) { wii_title_base(getenv("WII_RECOMP_WINDOW_TITLE"), out, size); }

// "NativeU - Game | 60.0 fps | 16.7 ms | swap N", the Wii U runtime's title and FPS line.
static inline void wii_title_with_fps(const char *base, double fps, unsigned swap, char *out, size_t size) {
  snprintf(out, size, "%s | %.1f fps | %.1f ms | swap %u", base, fps, fps > 0 ? 1000.0 / fps : 0.0, swap);
}
