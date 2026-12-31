// One line of an env.txt (KEY=VALUE) of any length up to NX_ENV_LINE_MAX - 1 characters (12-30).
// Header-only so nx_portable.c and nx_remote_logic.c (host-tested on their own) share it. The old readers used fixed
// 512 / 1024-byte buffers with fgets: a longer line was silently cut and its tail read as a line of its own, so a
// long inline NX_WII_INPUT route lost its later entries (12-30: a rig route lost every level-mark entry).
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Both env readers operate on mutable lines. Reuse the space freed by
// shortening the prefix so the value and the end of the line stay put.
static inline char *nx_env_runtime_name(char *start) {
  // Engine options are separate from the platform options, even when
  // both have the same suffix. Both readers pass a writable key or line.
  static const char engine[] = "NATIVEU_WII_ENGINE_";
  static const char legacy[] = "WII_RECOMP_";
  if (!strncmp(start, engine, sizeof engine - 1)) {
    start += sizeof engine - sizeof legacy;
    memcpy(start, legacy, sizeof legacy - 1);
    return start;
  }
  if (strncmp(start, "NATIVEU_WII_", 12) == 0) {
    start += 5;
    memcpy(start, "NX", 2);
  }
  return start;
}

#define NX_ENV_LINE_MAX (64 << 10)  // the same as a route file (NX_WII_INPUT_FILE, nx_pads.c)

// Reads one line into *buffer (grown with realloc; free it when done) without its "\n" / "\r\n". Returns the
// length, -1 at the end of the file, -2 when memory runs out (the rest of the file is not read). A line of NX_ENV_LINE_MAX characters or more
// keeps its first NX_ENV_LINE_MAX - 1, the rest is read and dropped, and *cut is set to 1 (else 0).
static inline long nx_env_read_line(FILE *file, char **buffer, size_t *capacity, int *cut) {
  long length = 0;
  int c = EOF, any = 0;
  *cut = 0;
  while ((c = fgetc(file)) != EOF) {
    any = 1;
    if (c == '\n') break;
    if (c == '\r') {  // "\r\n" ends the line (never counted, so a CRLF line at the limit is not cut); a lone '\r' is kept
      int next = fgetc(file);
      if (next == '\n' || next == EOF) break;
      ungetc(next, file);
    }
    if (length >= NX_ENV_LINE_MAX - 1) {
      *cut = 1;
      continue;
    }
    if ((size_t)length + 2 > *capacity) {
      size_t grown = *capacity ? *capacity * 2 : 256;
      if (grown > NX_ENV_LINE_MAX) grown = NX_ENV_LINE_MAX;
      char *more = realloc(*buffer, grown);
      if (!more) return -2;
      *buffer = more, *capacity = grown;
    }
    (*buffer)[length++] = (char)c;
  }
  if (!any) return -1;
  if (!*buffer) {  // an empty last line: still a line
    *buffer = malloc(1);
    if (!*buffer) return -2;
    *capacity = 1;
  }
  (*buffer)[length] = 0;
  return length;
}
