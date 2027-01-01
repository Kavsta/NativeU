// SPDX-License-Identifier: MPL-2.0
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
//   WII_RECOMP_AX_FX_FAST=2  a check for dev runs: both loops on every frame of the real game, the double loop's
//                            result kept, the two compared ("[native] ax fx check: ..." every 1000 frames and at exit)
//   WII_NATIVE_BSPLINE_CHECK=1  (kirbyyarnnative) a check for dev runs: calls of the row bspline2_eval both ways (not those
//                            with an interrupt pending or polled, or an unfilled weights word),
//                            the game's code and the body, compared and timed ("[native] bspline check: ..." lines)
//   WII_NATIVE_SUBDIV_CHECK=1   (kirbyyarnfull) the same for the row yarn_subdiv: every outermost call both ways
//                            ("[native] subdiv check: ..." lines)
// Titles without rows never call in here.
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wii_nativelib_rows.h"

volatile unsigned char wii_nl_state[WII_NL_MAX_ROWS];
volatile unsigned char wii_nl_count;
volatile unsigned char wii_nl_ax_fx_fast;
volatile unsigned char wii_nl_bs_check;
volatile unsigned char wii_nl_sd_check;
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
  for (int i = 0; i < WII_NL_NUM_OVER; i++)
    if (state[wii_nl_over[i].base] == 2) state[wii_nl_over[i].row] = 2;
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
  if (fx && (!strcmp(fx, "1") || !strcmp(fx, "2"))) {
    wii_nl_ax_fx_fast = (unsigned char)(fx[0] - '0');
    fprintf(stderr, "[native] WII_RECOMP_AX_FX_FAST=%s: %s\n", fx, fx[0] == '1' ? "the reverb's samples in single precision" :
            "check: the reverb's samples both ways on every frame, compared ([native] ax fx check lines)");
  }
  const char *bs = getenv("WII_NATIVE_BSPLINE_CHECK");
  if (bs && !strcmp(bs, "1")) {
    wii_nl_bs_check = 1;
    fprintf(stderr, "[native] WII_NATIVE_BSPLINE_CHECK=1: bspline2_eval both ways on every call, compared and timed\n");
  }
  const char *sd = getenv("WII_NATIVE_SUBDIV_CHECK");
  if (sd && !strcmp(sd, "1")) {
    wii_nl_sd_check = 1;
    fprintf(stderr, "[native] WII_NATIVE_SUBDIV_CHECK=1: yarn_subdiv both ways on every outermost call, compared and timed\n");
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

// WII_NATIVE_BSPLINE_CHECK=1 (swhd/wii_nativelib.h nl_bspline2_checked): the counts and the two ways' times. Times
// over 4096 ticks (an interrupt or another thread ran inside the call) are counted apart, not summed.
unsigned long swhd_polls __attribute__((weak));  // the glue's count of polls answered, where there is a glue
static unsigned long long bs_n[5], bs_timed, bs_long, bs_game_ticks, bs_row_ticks, bs_interrupted;
void wii_nl_bs_counts(unsigned long long out[8]) {
  for (int i = 0; i < 5; i++) out[i] = bs_n[i];
  out[5] = bs_timed; out[6] = bs_game_ticks; out[7] = bs_row_ticks;
}
void wii_nl_bs_report(void) {
  if (!(bs_n[0] || bs_n[1] || bs_n[2] || bs_n[3] || bs_n[4] || bs_interrupted)) return;
  double hz = 0;
#if defined(__aarch64__)
  uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); hz = (double)f;
#endif
  const double k = hz > 0 && bs_timed ? 1e9 / hz / (double)bs_timed : 0;
  fprintf(stderr, "[native] bspline check: alike %llu, registers differ %llu, memory differs %llu, handed back %llu, not checked %llu (interrupted %llu); "
          "timed %llu (long %llu): game's code %.1f ns/call, body %.1f ns/call\n",
          bs_n[0], bs_n[1], bs_n[2], bs_n[3], bs_n[4], bs_interrupted, bs_timed, bs_long, (double)bs_game_ticks * k, (double)bs_row_ticks * k);
}
void wii_nl_bs_detail(int where, uint32_t game, uint32_t body, uint32_t word) {
  static int shown;
  if (shown++ < 12) fprintf(stderr, "[native] bspline check: differs at %s %d: game's code %08X, body %08X (weights word %08X)\n",
                            where < 0x1000 ? "compared word" : "byte", where < 0x1000 ? where : where - 0x1000, game, body, word);
}
void wii_nl_bs_note(int what, uint64_t game_ticks, uint64_t row_ticks, uint32_t span, double t) {
  static int first = 1;
  if (first) { first = 0; atexit(wii_nl_bs_report); }
  if (what < 0 || what > 5) return;
  if (what == 5) bs_interrupted++, what = 4;  // an interrupt inside the game's code's run: not compared
  bs_n[what]++;
  if (what == 1 || what == 2) {
    if (bs_n[1] + bs_n[2] <= 5) fprintf(stderr, "[native] bspline check: %s (span %u, t %a)\n", what == 1 ? "registers differ" : "memory differs", span, t);
  }
  if (what <= 2) {
    if (game_ticks > 4096 || row_ticks > 4096) bs_long++;
    else { bs_timed++; bs_game_ticks += game_ticks; bs_row_ticks += row_ticks; }
  }
  if (what != 4 && ((bs_n[0] + bs_n[1] + bs_n[2] + bs_n[3]) & 0xFFFFu) == 0) wii_nl_bs_report();
}

// WII_NATIVE_SUBDIV_CHECK=1 (swhd/wii_nativelib.h nl_yarn_subdiv_checked): as the spline's, whole subtrees timed (a
// time over 2^22 ticks, a thread switch inside, is counted apart).
static unsigned long long sd_n[5], sd_timed, sd_long, sd_game_ticks, sd_row_ticks, sd_interrupted;
void wii_nl_sd_counts(unsigned long long out[8]) {
  for (int i = 0; i < 5; i++) out[i] = sd_n[i];
  out[5] = sd_timed; out[6] = sd_game_ticks; out[7] = sd_row_ticks;
}
static void sd_report(void) {
  double hz = 0;
#if defined(__aarch64__)
  uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); hz = (double)f;
#endif
  const double k = hz > 0 && sd_timed ? 1e9 / hz / (double)sd_timed : 0;
  fprintf(stderr, "[native] subdiv check: alike %llu, registers differ %llu, memory differs %llu, handed back %llu, not checked %llu (interrupted %llu); "
          "timed %llu (long %llu): game's code %.1f ns/call, body %.1f ns/call\n",
          sd_n[0], sd_n[1], sd_n[2], sd_n[3], sd_n[4], sd_interrupted, sd_timed, sd_long, (double)sd_game_ticks * k, (double)sd_row_ticks * k);
}
void wii_nl_sd_detail(int where, uint32_t game, uint32_t body) {
  static int shown;
  if (shown++ < 12) fprintf(stderr, "[native] subdiv check: differs at %s %d: game's code %08X, body %08X\n",
                            where < 0x1000 ? "compared word" : "byte", where < 0x1000 ? where : where - 0x1000, game, body);
}
void wii_nl_sd_note(int what, uint64_t game_ticks, uint64_t row_ticks) {
  static int first = 1;
  if (first) { first = 0; atexit(sd_report); }
  if (what < 0 || what > 5) return;
  if (what == 5) sd_interrupted++, what = 4;
  sd_n[what]++;
  if ((what == 1 || what == 2) && sd_n[1] + sd_n[2] <= 5) fprintf(stderr, "[native] subdiv check: %s\n", what == 1 ? "registers differ" : "memory differs");
  if (what <= 2) {
    if (game_ticks > (1u << 22) || row_ticks > (1u << 22)) sd_long++;
    else { sd_timed++; sd_game_ticks += game_ticks; sd_row_ticks += row_ticks; }
  }
  if (what != 4 && ((sd_n[0] + sd_n[1] + sd_n[2] + sd_n[3]) & 0x3FFFu) == 0) sd_report();
}

// WII_RECOMP_AX_FX_FAST=2: the reverb frame both ways (swhd/wii_nativelib.h). Interrupts run on the game's thread
// only, so one frame at a time: plain statics.
#define FX_SPANS 34
#define FX_BYTES (4u << 20)
static uint8_t *fx_before, *fx_fast;
static uint64_t fx_lo[FX_SPANS], fx_hi[FX_SPANS];
static uint8_t fx_ints[FX_SPANS];
static int fx_n, fx_ok;
static uint32_t fx_state[20];
static unsigned long long fx_frames, fx_alike, fx_nan_words, fx_differ, fx_skipped;
void wii_nl_fx_counts(unsigned long long out[4]) { out[0] = fx_frames; out[1] = fx_alike; out[2] = fx_differ; out[3] = fx_nan_words; }
void wii_nl_fx_report(void) {
  if (!fx_before) return;  // The check (WII_RECOMP_AX_FX_FAST=2) never ran.
  fprintf(stderr, "[native] ax fx check: frames %llu, alike %llu, differ %llu, NaN-against-NaN words %llu, too large %llu\n",
          fx_frames, fx_alike, fx_differ, fx_nan_words, fx_skipped);
}
void wii_nl_fx_save(const uint8_t* B, const uint64_t* lo, const uint64_t* hi, const uint8_t* ints, int n) {
  uint64_t bytes = 0;
  for (int i = 0; i < n; i++) bytes += hi[i] - lo[i];
  if (!fx_before) {
    fx_before = malloc(FX_BYTES); fx_fast = malloc(FX_BYTES);
    atexit(wii_nl_fx_report);
  }
  fx_ok = fx_before && fx_fast && n <= FX_SPANS && bytes <= FX_BYTES;
  if (!fx_ok) { fx_skipped++; return; }
  fx_n = n;
  uint64_t at = 0;
  for (int i = 0; i < n; i++) {
    fx_lo[i] = lo[i]; fx_hi[i] = hi[i]; fx_ints[i] = ints[i];
    memcpy(fx_before + at, B + lo[i], hi[i] - lo[i]);
    at += hi[i] - lo[i];
  }
}
// after the single-precision loop: keep its bytes and state, put the bytes back as they were
void wii_nl_fx_swap(uint8_t* B, const uint32_t* state, int words) {
  if (!fx_ok) return;
  uint64_t at = 0;
  for (int i = 0; i < fx_n; i++) {
    const uint64_t n = fx_hi[i] - fx_lo[i];
    memcpy(fx_fast + at, B + fx_lo[i], n);
    memcpy(B + fx_lo[i], fx_before + at, n);
    at += n;
  }
  memcpy(fx_state, state, sizeof(uint32_t) * (size_t)words);
}
static int fx_nan32(uint32_t w) { return (w & 0x7f800000u) == 0x7f800000u && (w & 0x7fffffu); }
static int fx_nan64(const uint32_t* w) {
  uint64_t v; memcpy(&v, w, 8);
  return (v & 0x7ff0000000000000ull) == 0x7ff0000000000000ull && (v & 0xfffffffffffffull);
}
// after the double loop: its bytes and state against the single-precision loop's
void wii_nl_fx_compare(const uint8_t* B, const uint32_t* state, int words) {
  if (!fx_ok) return;
  fx_ok = 0;
  int differ = 0;
  uint64_t at = 0;
  for (int i = 0; i < fx_n; i++) {
    const uint64_t n = fx_hi[i] - fx_lo[i];
    if (memcmp(fx_fast + at, B + fx_lo[i], n))
      for (uint64_t w = 0; w + 4 <= n; w += 4) {
        uint32_t a, b;
        memcpy(&a, fx_fast + at + w, 4); memcpy(&b, B + fx_lo[i] + w, 4);
        if (a == b) continue;
        a = __builtin_bswap32(a); b = __builtin_bswap32(b);
        if (!fx_ints[i] && fx_nan32(a) && fx_nan32(b)) fx_nan_words++;  // samples (ints) exactly
        else differ++;
      }
    at += n;
  }
  for (int i = 0; i < words && i < 16; i++)  // r3, indices; 13-15 the lowpass values (floats)
    differ += state[i] != fx_state[i] && !(i >= 13 && fx_nan32(state[i]) && fx_nan32(fx_state[i]));
  // 16-17: f2's first half, fctiwz's bits (exactly); 18-19: its second half, a float (NaN against NaN alike)
  if (words >= 18 && memcmp(&state[16], &fx_state[16], 8)) differ++;
  if (words >= 20 && memcmp(&state[18], &fx_state[18], 8) && !(fx_nan64(&state[18]) && fx_nan64(&fx_state[18]))) differ++;
  fx_frames++;
  if (differ) {
    if (fx_differ < 5) fprintf(stderr, "[native] ax fx check: frame %llu differs (%d words)\n", fx_frames, differ);
    fx_differ++;
  } else {
    fx_alike++;
  }
  if (fx_frames % 1000 == 0) wii_nl_fx_report();
}
