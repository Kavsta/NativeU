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
  // A cut-off name must stay UTF-8: the Mac takes no window title with half a character in it.
  size_t at = strlen(out), lead = at;
  while (lead && ((unsigned char)out[lead - 1] & 0xC0) == 0x80) lead--;
  if (lead) {
    unsigned char first = (unsigned char)out[lead - 1];
    size_t wanted = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
    if (at - (lead - 1) < wanted) out[lead - 1] = 0;
  }
}

// This run's title: the window's, the start-up card's and the log's first line.
static inline void wii_title(char *out, size_t size) { wii_title_base(getenv("WII_RECOMP_WINDOW_TITLE"), out, size); }

// "NativeU - Game | 60.0 fps | 16.7 ms | swap N", the Wii U runtime's title and FPS line.
static inline void wii_title_with_fps(const char *base, double fps, unsigned swap, char *out, size_t size) {
  snprintf(out, size, "%s | %.1f fps | %.1f ms | swap %u", base, fps, fps > 0 ? 1000.0 / fps : 0.0, swap);
}

// The line for one stretch of play: frames shown over its seconds, and in *swap all of them since the start.
static inline void wii_title_line(const char *base, unsigned frames, double seconds, unsigned *swap, char *out, size_t size) {
  *swap += frames;
  wii_title_with_fps(base, seconds > 0 ? frames / seconds : 0, *swap, out, size);
}
