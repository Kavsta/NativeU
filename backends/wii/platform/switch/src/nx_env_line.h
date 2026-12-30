// One line of an env.txt (KEY=VALUE) of any length up to NX_ENV_LINE_MAX - 1 characters (kirbyplay1230, 12-30).
// Header-only so nx_portable.c and nx_remote_logic.c (host-tested on their own) share it. The old readers used fixed
// 512 / 1024-byte buffers with fgets: a longer line was silently cut and its tail read as a line of its own, so a
// long inline NX_WII_INPUT route lost its later entries (12-30: b1's goto route lost every level-mark entry).
#pragma once
#include <stdio.h>
#include <stdlib.h>

#define NX_ENV_LINE_MAX (64 << 10)  // the same as a route file (NX_WII_INPUT_FILE, nx_pads.c)

// Reads one line into *buffer (grown with realloc; free it when done) without its "\n" / "\r\n". Returns the
// length, or -1 at the end of the file (or when memory runs out). A line of NX_ENV_LINE_MAX characters or more
// keeps its first NX_ENV_LINE_MAX - 1, the rest is read and dropped, and *cut is set to 1 (else 0).
static inline long nx_env_read_line(FILE *file, char **buffer, size_t *capacity, int *cut) {
  long length = 0;
  int c = EOF, any = 0;
  *cut = 0;
  while ((c = fgetc(file)) != EOF) {
    any = 1;
    if (c == '\n') break;
    if (length >= NX_ENV_LINE_MAX - 1) {
      *cut = 1;
      continue;
    }
    if ((size_t)length + 2 > *capacity) {
      size_t grown = *capacity ? *capacity * 2 : 256;
      if (grown > NX_ENV_LINE_MAX) grown = NX_ENV_LINE_MAX;
      char *more = realloc(*buffer, grown);
      if (!more) return -1;
      *buffer = more, *capacity = grown;
    }
    (*buffer)[length++] = (char)c;
  }
  if (!any) return -1;
  if (!*buffer) {  // an empty last line: still a line
    *buffer = malloc(1);
    if (!*buffer) return -1;
    *capacity = 1;
  }
  if (length > 0 && (*buffer)[length - 1] == '\r' && !*cut) length--;
  (*buffer)[length] = 0;
  return length;
}
