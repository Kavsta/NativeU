// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The run-time side of the Wii native-function library (translate/wii_nativelib.py, swhd/wii_nativelib.h): which
// rows are on, and per-row counters. Each replaced function starts with
//     if (wii_nl_state[row] != 1 && !wii_nl_on(row)) { s_X_game(c); return; }
// (0 = not decided yet, 1 = on, 2 = off). The first call of any row reads the words once (after the env file):
//   WII_NATIVE=0             every row off (the game's own code, kept in the build as s_X_game)
//   WII_NATIVE_OFF=a,b       these rows off (names as in wii_nativelib.py; an unknown name is reported); a batch's
//                            name (gx1 .. gx5, mem1) stands for its rows
//   WII_NATIVE_<ROW>=0|1     one row (name upper-cased, e.g. WII_NATIVE_PS_MTX_CONCAT=0); wins over the two above
//   WII_NATIVE_COUNT=1       calls and guard fallbacks per row, "[native] rows: ..." at the exit (and every 262144 calls of a row)
//   WII_RECOMP_AX_FX_FAST=1  (kirbyaxframe; Switch NX_WII_AX_FX_FAST=1) the reverb row's samples in single precision,
//                            the three channels side by side (swhd/wii_nativelib.h nl_reverb_frame_f32: the same bytes)
// Titles without rows never call in here.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii_nativelib_rows.h"

volatile unsigned char wii_nl_state[WII_NL_MAX_ROWS];
volatile unsigned char wii_nl_count;
volatile unsigned char wii_nl_ax_fx_fast;
static unsigned long long calls[WII_NL_MAX_ROWS], fallbacks[WII_NL_MAX_ROWS];

int wii_nl_row_id(const char *name, size_t n) {
  for (int i = 0; i < WII_NL_NUM_ROWS; i++)
    if (strlen(wii_nl_rows[i]) == n && !strncmp(wii_nl_rows[i], name, n)) return i;
  return -1;
}

// The decision, from the words' values (each may be null). Returns the count of unknown names in off_word.
int wii_nl_decide(unsigned char *state, const char *all_word, const char *off_word, const char *(*row_word)(int row)) {
  int unknown = 0;
  const int all_off = all_word && !strcmp(all_word, "0");
  for (int i = 0; i < WII_NL_MAX_ROWS; i++) state[i] = (all_off || i >= WII_NL_NUM_ROWS) ? 2 : 1;
  for (const char *p = off_word; p && *p;) {
    const char *e = p;
    while (*e && *e != ',') e++;
    const char *a = p, *b = e;
    while (a < b && *a == ' ') a++;
    while (b > a && b[-1] == ' ') b--;
    if (b > a) {
      int id = wii_nl_row_id(a, (size_t)(b - a));
      int known = id >= 0;
      if (known) state[id] = 2;
      for (int i = 0; !known && i < WII_NL_NUM_BATCHES; i++) {
        if (strlen(wii_nl_batches[i].name) != (size_t)(b - a) || strncmp(wii_nl_batches[i].name, a, (size_t)(b - a))) continue;
        for (int k = 0; k < wii_nl_batches[i].count; k++) state[wii_nl_batches[i].first + k] = 2;
        known = 1;
      }
      unknown += !known;
    }
    p = *e ? e + 1 : e;
  }
  for (int i = 0; row_word && i < WII_NL_NUM_ROWS; i++) {
    const char *v = row_word(i);
    if (v && !strcmp(v, "0")) state[i] = 2;
    else if (v && !strcmp(v, "1")) state[i] = 1;
  }
  return unknown;
}

static const char *env_row_word(int row) {
  char name[96] = "WII_NATIVE_";
  size_t n = strlen(name);
  for (const char *s = wii_nl_rows[row]; *s && n + 1 < sizeof name; s++) name[n++] = (char)toupper((unsigned char)*s);
  name[n] = 0;
  return getenv(name);
}

void wii_nl_report(void) {
  if (!wii_nl_count) return;
  char line[4096];
  int at = snprintf(line, sizeof line, "[native] rows:");
  for (int i = 0; i < WII_NL_NUM_ROWS && at < (int)sizeof line; i++)
    if (calls[i] || fallbacks[i]) at += snprintf(line + at, sizeof line - (size_t)at, " %s %llu/%llu", wii_nl_rows[i], calls[i], fallbacks[i]);
  fprintf(stderr, "%s (calls/fallbacks)\n", line);
}

static void decide_now(void) {
  unsigned char state[WII_NL_MAX_ROWS];
  int unknown = wii_nl_decide(state, getenv("WII_NATIVE"), getenv("WII_NATIVE_OFF"), env_row_word);
  const char *count = getenv("WII_NATIVE_COUNT");
  char on[2048] = "", off[2048] = "";  // the whole table fits (test_recomp_wii_nativelib.py)
  for (int i = 0; i < WII_NL_NUM_ROWS; i++) {
    char *to = state[i] == 1 ? on : off;
    size_t n = strlen(to);
    snprintf(to + n, sizeof on - n, "%s%s", n ? " " : "", wii_nl_rows[i]);
  }
  // "on" is the run-time word's side: a row runs only where the translation placed it (its log lists them; the
  // batches are placed only with their translation word).
  fprintf(stderr, "[native] rows on: %s; off: %s%s\n", on[0] ? on : "-", off[0] ? off : "-",
          unknown ? " (WII_NATIVE_OFF names a row that does not exist)" : "");
  const char *fx = getenv("WII_RECOMP_AX_FX_FAST");
  if (fx && !strcmp(fx, "1")) {
    wii_nl_ax_fx_fast = 1;
    fprintf(stderr, "[native] WII_RECOMP_AX_FX_FAST=1: the reverb's samples in single precision\n");
  }
  if (count && !strcmp(count, "1") && !wii_nl_count) {
    wii_nl_count = 1;
    atexit(wii_nl_report);
  }
  for (int i = 0; i < WII_NL_MAX_ROWS; i++) wii_nl_state[i] = state[i];
}

int wii_nl_on(int row) {
  // Rows run on the game's thread and in its interrupts (one guest processor): the first call decides for all.
  static int decided;
  if (!decided) {
    decided = 1;
    decide_now();
  }
  return wii_nl_state[row] == 1;
}

// Counting only: a line now and then too (a run killed from outside never reaches atexit).
void wii_nl_hit(int row) {
  if ((++calls[row] & 0x3FFFFu) == 0) wii_nl_report();
}
void wii_nl_fallback(int row) { fallbacks[row]++; }
