// Switch: the Horizon platform's parts that need nothing of libnx, so the host's unit
// tests (backends/wii/platform/switch/tests) run them as they are.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nx_wii.h"

// 32 kHz to 48 kHz, one input frame late: out[i] sits at input frame i * 2 / 3 - 1, between
// two read frames, with `last` the frame before in[0]. So it never reads ahead of in[].
void nx_resample_32_to_48(const int16_t *in, int in_frames, int16_t last[2], int16_t *out) {
  for (int i = 0; i < in_frames * 3 / 2; i++) {
    int position = i * 2;  // In thirds of an input frame.
    int whole = position / 3, part = position % 3;
    for (int c = 0; c < 2; c++) {
      int a = whole == 0 ? last[c] : in[(whole - 1) * 2 + c];
      int b = in[whole * 2 + c];
      out[i * 2 + c] = (int16_t)((a * (3 - part) + b * part) / 3);
    }
  }
  last[0] = in[(in_frames - 1) * 2], last[1] = in[(in_frames - 1) * 2 + 1];
}

// One KEY=VALUE a line; an existing variable keeps its value. Returns how many were read.
int nx_wii_load_env(const char *path) {
  FILE *file = fopen(path, "r");
  if (!file) return 0;
  char line[512];
  int count = 0;
  while (fgets(line, sizeof line, file)) {
    line[strcspn(line, "\r\n")] = 0;
    char *start = line;
    while (*start == ' ' || *start == '\t') start++;
    if (!*start || *start == '#') continue;
    char *equals = strchr(start, '=');
    if (!equals || equals == start) continue;
    *equals = 0;
    setenv(start, equals + 1, 0);
    count++;
  }
  fclose(file);
  return count;
}

uint64_t nx_glsl_key(int kind, const char *text) {
  uint64_t value = 0xcbf29ce484222325ull ^ (uint64_t)(kind + 1);
  for (const unsigned char *at = (const unsigned char *)text; *at; at++) value = (value ^ *at) * 0x100000001b3ull;
  return value;
}

// POSIX dirname: the folder part of a path, changing the path in place.
char *nx_dirname(char *path) {
  static char dot[] = ".";
  if (!path || !*path) return dot;
  char *end = path + strlen(path) - 1;
  while (end > path && *end == '/') *end-- = 0;
  char *slash = strrchr(path, '/');
  if (!slash) return dot;
  if (slash == path) { path[1] = 0; return path; }
  while (slash > path && slash[-1] == '/') slash--;
  *slash = 0;
  return path;
}
