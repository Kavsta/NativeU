#include <stdarg.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>
// The Switch platform's libnx-free parts (platform/switch/src/nx_portable.c) and the guest
// window's Horizon branch (guest_memory.h with __SWITCH__), on synthetic data.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../../platform/switch/src/nx_wii.h"
#include "../../platform/switch/src/nx_census.h"
#include "../../platform/switch/src/nx_env_line.h"
#ifdef SWITCH_WINDOW
#include "guest_memory.h"
uint8_t *guest_window;
uint8_t *mem1;
uint8_t *mem2;
#endif

static int failures;
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

void nx_wii_log(const char *format, ...) { (void)format; }

static void resampling(void) {
  enum { IN = 960, OUT = IN * 3 / 2 };
  static int16_t in[IN * 2], out[OUT * 2];
  int16_t last[2] = {1000, -1000};
  for (int i = 0; i < IN; i++) in[i * 2] = 1000, in[i * 2 + 1] = -1000;
  nx_resample_32_to_48(in, IN, last, out);
  int flat = 1;
  for (int i = 0; i < OUT * 2; i++) flat &= out[i] == (i & 1 ? -1000 : 1000);
  CHECK(flat);  // A constant stays constant, both channels.
  // A ramp of 3 a frame: every output sits on it, one input frame late, 2 apart.
  last[0] = last[1] = -3;
  for (int i = 0; i < IN; i++) in[i * 2] = in[i * 2 + 1] = (int16_t)(i * 3);
  memset(out, 0x55, sizeof out);
  nx_resample_32_to_48(in, IN, last, out);
  int ramp = 1;
  for (int i = 0; i < OUT; i++) ramp &= out[i * 2] == i * 2 - 3 && out[i * 2 + 1] == i * 2 - 3;
  CHECK(ramp);
  CHECK(last[0] == (IN - 1) * 3 && last[1] == (IN - 1) * 3);  // Carried to the next block.
  // Two blocks in a row join without a step.
  int16_t next[4] = {(int16_t)(IN * 3), (int16_t)(IN * 3), (int16_t)(IN * 3 + 3), (int16_t)(IN * 3 + 3)}, joined[6];
  nx_resample_32_to_48(next, 2, last, joined);
  CHECK(joined[0] == (IN - 1) * 3 && joined[2] == (IN - 1) * 3 + 2 && joined[4] == (IN - 1) * 3 + 4);
}

static void environment(const char *folder) {
  char path[512];
  snprintf(path, sizeof path, "%s/env.txt", folder);
  FILE *file = fopen(path, "w");
  fputs("# a comment\n\n  NXT_ONE=1\r\nNXT_TWO=a=b\nNXT_KEPT=new\n=nothing\nno equals\n", file);
  fclose(file);
  setenv("NXT_KEPT", "old", 1);
  unsetenv("NXT_ONE"), unsetenv("NXT_TWO");
  CHECK(nx_wii_load_env(path) == 3);
  CHECK(getenv("NXT_ONE") && !strcmp(getenv("NXT_ONE"), "1"));
  CHECK(getenv("NXT_TWO") && !strcmp(getenv("NXT_TWO"), "a=b"));
  CHECK(!strcmp(getenv("NXT_KEPT"), "old"));
  snprintf(path, sizeof path, "%s/missing.txt", folder);
  CHECK(nx_wii_load_env(path) == 0);
  // The title's built-in settings (NX_WII_ENV_PRESET): the same lines from a text, read after env.txt.
  unsetenv("WII_RECOMP_TEST_ALIAS");
  CHECK(nx_wii_load_env_text("NATIVEU_WII_ENGINE_TEST_ALIAS=first=kept\nWII_RECOMP_TEST_ALIAS=second") == 2);
  CHECK(getenv("WII_RECOMP_TEST_ALIAS") && !strcmp(getenv("WII_RECOMP_TEST_ALIAS"), "first=kept"));
  unsetenv("WII_RECOMP_TEST_ALIAS");
  CHECK(nx_wii_load_env_text("WII_RECOMP_TEST_ALIAS=old\nNATIVEU_WII_ENGINE_TEST_ALIAS=other") == 2);
  CHECK(!strcmp(getenv("WII_RECOMP_TEST_ALIAS"), "old"));
  unsetenv("WII_RECOMP_TEST_ALIAS");
  unsetenv("NX_WII_TEST_ALIAS");
  CHECK(nx_wii_load_env_text("NATIVEU_WII_TEST_ALIAS=x=y\nNX_WII_TEST_ALIAS=old") == 2);
  CHECK(getenv("NX_WII_TEST_ALIAS") && !strcmp(getenv("NX_WII_TEST_ALIAS"), "x=y"));
  unsetenv("NX_WII_TEST_ALIAS");
  CHECK(nx_wii_load_env_text(0) == 0 && nx_wii_load_env_text("") == 0);
  unsetenv("NXT_P1"), unsetenv("NXT_P2"), unsetenv("NXT_P3");
  CHECK(nx_wii_load_env_text("# preset\r\n\n NXT_P1=1\r\nNXT_P2=x=y\nNXT_KEPT=preset\n=no\nnone\nNXT_P3=last") == 4);
  CHECK(getenv("NXT_P1") && !strcmp(getenv("NXT_P1"), "1"));
  CHECK(getenv("NXT_P2") && !strcmp(getenv("NXT_P2"), "x=y"));
  CHECK(getenv("NXT_P3") && !strcmp(getenv("NXT_P3"), "last"));  // No end of line after the last one.
  CHECK(!strcmp(getenv("NXT_KEPT"), "old"));
  // The off switch: "WORD=0" in env.txt (read first) wins over the preset's WORD=1.
  snprintf(path, sizeof path, "%s/off.txt", folder);
  file = fopen(path, "w");
  fputs("NXT_ENGINE=0\n", file);
  fclose(file);
  unsetenv("NXT_ENGINE"), unsetenv("NXT_ENGINE2");
  CHECK(nx_wii_load_env(path) == 1);
  CHECK(nx_wii_load_env_text("NXT_ENGINE=1\nNXT_ENGINE2=1\n") == 2);
  CHECK(!nx_wii_word_on(getenv("NXT_ENGINE")) && nx_wii_word_on(getenv("NXT_ENGINE2")));
  // A UTF-8 byte order mark before the first line is not part of its name.
  unsetenv("NXT_BOM");
  CHECK(nx_wii_load_env_text("\xef\xbb\xbfNXT_BOM=0\n") == 1 && getenv("NXT_BOM") && !strcmp(getenv("NXT_BOM"), "0"));
  // A line too long for the reader is skipped whole, not cut into a setting.
  static char longer[700];
  memset(longer, 'A', sizeof longer - 1);
  memcpy(longer, "NXT_LONG=", 9);
  unsetenv("NXT_LONG");
  CHECK(nx_wii_load_env_text(longer) == 0 && !getenv("NXT_LONG"));
  // Long lines (12-30: an inline route over 511 characters lost its tail, and the tail was read as a line of its own).
  enum { LONG = 5000 };
  static char route[LONG + 1];
  for (int i = 0; i < LONG; i++) route[i] = "0123456789;m:press two "[i % 23];
  route[LONG - 1] = 'Z';
  snprintf(path, sizeof path, "%s/long.txt", folder);
  file = fopen(path, "w");
  // The old 512-byte fgets cut "NXT_CUT=" + 503 characters and read the tail "NXT_BOGUS=1" as a line of its own.
  fprintf(file, "NXT_LONG=%s\r\nNXT_CUT=%.503sNXT_BOGUS=1\nNXT_AFTER=x=1\nNXT_LAST=end", route, route);  // no end of line on the last
  fclose(file);
  unsetenv("NXT_LONG"), unsetenv("NXT_AFTER"), unsetenv("NXT_LAST"), unsetenv("NXT_CUT"), unsetenv("NXT_BOGUS");
  CHECK(nx_wii_load_env(path) == 4);
  CHECK(!getenv("NXT_BOGUS") && getenv("NXT_CUT") && strlen(getenv("NXT_CUT")) == 503 + strlen("NXT_BOGUS=1"));
  CHECK(getenv("NXT_LONG") && strlen(getenv("NXT_LONG")) == LONG && !strcmp(getenv("NXT_LONG"), route));
  CHECK(getenv("NXT_AFTER") && !strcmp(getenv("NXT_AFTER"), "x=1"));
  CHECK(getenv("NXT_LAST") && !strcmp(getenv("NXT_LAST"), "end"));
  // '\r': "\r\n" and a last "\r" end a line; a lone '\r' inside a value is kept. A CRLF line of exactly
  // NX_ENV_LINE_MAX - 1 characters is not cut (review 12-30).
  file = fopen(path, "w");
  fprintf(file, "NXT_CR=a\rb\r\nNXT_CREND=z\r");
  fclose(file);
  unsetenv("NXT_CR"), unsetenv("NXT_CREND");
  CHECK(nx_wii_load_env(path) == 2 && !strcmp(getenv("NXT_CR"), "a\rb") && !strcmp(getenv("NXT_CREND"), "z"));
  {
    static char crlf[NX_ENV_LINE_MAX + 8];
    size_t n = NX_ENV_LINE_MAX - 1 - strlen("NXT_CRLF=");
    memset(crlf, 'c', n), crlf[n] = 0;
    file = fopen(path, "w");
    fprintf(file, "NXT_CRLF=%s\r\nNXT_NEXT2=3\r\n", crlf);
    fclose(file);
    unsetenv("NXT_CRLF"), unsetenv("NXT_NEXT2");
    int before = nx_wii_env_cut(0);
    CHECK(nx_wii_load_env(path) == 2 && nx_wii_env_cut(0) == before);
    CHECK(getenv("NXT_CRLF") && strlen(getenv("NXT_CRLF")) == n && !strcmp(getenv("NXT_NEXT2"), "3"));
  }
  // At the limit: NX_ENV_LINE_MAX - 1 characters in the line is fine; one more is cut, logged, and not set.
  static char huge[NX_ENV_LINE_MAX + 64];
  for (int round = 0; round < 3; round++) {  // exactly at the limit, one over, far over with a tail
    int extra = round > 0, tail = round == 2;
    size_t value_length = NX_ENV_LINE_MAX - 1 - strlen("NXT_HUGE=") + extra;
    memset(huge, 'v', value_length), huge[value_length] = 0;
    file = fopen(path, "w");
    // Past the limit, the rest of the line is dropped, never read as a line of its own (here "NXT_TAIL=1").
    fprintf(file, "NXT_HUGE=%s%s\nNXT_NEXT=2\n", huge, tail ? "NXT_TAIL=1" : "");
    fclose(file);
    unsetenv("NXT_HUGE"), unsetenv("NXT_NEXT"), unsetenv("NXT_TAIL");
    int before = nx_wii_env_cut(0);
    int read = nx_wii_load_env(path);
    const char *first = 0;
    CHECK(getenv("NXT_NEXT") && !strcmp(getenv("NXT_NEXT"), "2") && !getenv("NXT_TAIL"));  // the next line, never the tail
    if (!extra) {
      CHECK(read == 2 && getenv("NXT_HUGE") && strlen(getenv("NXT_HUGE")) == value_length && nx_wii_env_cut(0) == before);
    } else {
      CHECK(read == 1 && !getenv("NXT_HUGE") && nx_wii_env_cut(&first) == before + 1);
      CHECK(first && !strncmp(first, "NXT_HUGE (line 1 of ", 20));  // the first cut ever is the one named
    }
  }
  // The file reader keeps the byte-order-mark rule, and a 1-character line is no setting.
  snprintf(path, sizeof path, "%s/bom.txt", folder);
  file = fopen(path, "w");
  fputs("\xef\xbb\xbfNXT_BOMF=1\nx\n\n", file);
  fclose(file);
  unsetenv("NXT_BOMF");
  CHECK(nx_wii_load_env(path) == 1 && getenv("NXT_BOMF") && !strcmp(getenv("NXT_BOMF"), "1"));
}

static void shader_keys(void) {
  const char *text = "void main() { gl_Position = vec4(0); }\n";
  CHECK(nx_glsl_key(0, text) == nx_glsl_key(0, text));
  CHECK(nx_glsl_key(0, text) != nx_glsl_key(1, text));
  CHECK(nx_glsl_key(0, text) != nx_glsl_key(0, "void main() { gl_Position = vec4(1); }\n"));
}

static void dirnames(void) {
  const char *cases[][2] = {{"sdmc:/wii_recomp/wii_recomp_nx.nro", "sdmc:/wii_recomp"}, {"/a/b/", "/a"}, {"/a", "/"},
                            {"name", "."}, {"", "."}, {"/", "/"}, {"a//b", "a"}};
  for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
    char path[64];
    strcpy(path, cases[i][0]);
    const char *got = nx_dirname(path);
    if (strcmp(got, cases[i][1])) fprintf(stderr, "dirname(%s) = %s, not %s\n", cases[i][0], got, cases[i][1]);
    CHECK(!strcmp(got, cases[i][1]));
  }
}

static void window(void) {
#ifdef SWITCH_WINDOW
  static uint8_t somewhere[16];
  guest_window = somewhere;
  CHECK(GUEST_BASE == somewhere);  // The Horizon window is found at run time, through the pointer.
  CHECK(GUEST_BASE_ADDRESS == (unsigned long long)(uintptr_t)somewhere);
  CHECK(GUEST_WINDOW == 1ull << 30 && MEM2_START == 0x10000000u);
#endif
}

// The commands thread's core: only allowed cores, never the game's, 2 unless asked.
static void gx_cores(void) {
  int ok = -1;
  CHECK(nx_wii_gx_core(0, 0x7, 0, &ok) == 2 && ok == 0);
  CHECK(nx_wii_gx_core("", 0x7, 0, &ok) == 2 && ok == 0);
  CHECK(nx_wii_gx_core("1", 0x7, 0, &ok) == 1 && ok == 1);
  CHECK(nx_wii_gx_core("2", 0xf, 0, &ok) == 2 && ok == 1);
  CHECK(nx_wii_gx_core("3", 0x7, 0, &ok) == 2 && ok == 0);   // Not in the mask: the default.
  CHECK(nx_wii_gx_core("0", 0x7, 0, &ok) == 2 && ok == 0);   // The game's own core: the default.
  CHECK(nx_wii_gx_core("4", 0xff, 0, &ok) == 2 && ok == 0);  // Only cores 0-3.
  CHECK(nx_wii_gx_core("-1", 0x7, 0, &ok) == 2 && ok == 0);
  CHECK(nx_wii_gx_core("2x", 0x7, 0, &ok) == 2 && ok == 0);
  CHECK(nx_wii_gx_core(0, 0x3, 0, &ok) == 1);                // No core 2: the lowest other allowed one.
  CHECK(nx_wii_gx_core(0, 0x7, 2, &ok) == 0);                // The game on 2.
  CHECK(nx_wii_gx_core("2", 0x7, 2, &ok) == 0 && ok == 0);
  CHECK(nx_wii_gx_core(0, 0x1, 0, &ok) == -1);               // Only the game's core: none.
  CHECK(nx_wii_gx_core("1", 0x8, 0, &ok) == 3 && ok == 0);
  CHECK(nx_wii_gx_core(0, 0x7, -1, &ok) == 2);               // The game's core unknown.
}

static void pipe_fast_words(void) {
  CHECK(nx_wii_word_on("1") && !nx_wii_word_on("0") && !nx_wii_word_on("") && !nx_wii_word_on(0) && !nx_wii_word_on("1 ") && !nx_wii_word_on("yes"));
  CHECK(nx_wii_mix_core(0, 0xf, 1) == 0 && nx_wii_mix_core("", 0xf, 1) == 0 && nx_wii_mix_core(0, 0xe, 1) == 3);
  CHECK(nx_wii_mix_core(0, 0x6, 1) == -1 && nx_wii_mix_core("3", 0xf, 1) == 3 && nx_wii_mix_core("1", 0xf, 1) == -1);
  CHECK(nx_wii_mix_core("4", 0xf, 1) == -1 && nx_wii_mix_core("2x", 0xf, 1) == -1 && nx_wii_mix_core("2", 0xb, 1) == -1);
  CHECK(nx_wii_mix_core(0, 0xf, 0) == 3);
  CHECK(nx_wii_pipe_fast_word(0, 0) == 0);
  CHECK(nx_wii_pipe_fast_word("0", 0) == 0);
  CHECK(nx_wii_pipe_fast_word("1", 0) && !strcmp(nx_wii_pipe_fast_word("1", 0), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word("1", "0"), "0"));
  CHECK(!strcmp(nx_wii_pipe_fast_word(0, "1"), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word("0", "1"), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word(0, "yes"), "0"));
  CHECK(nx_wii_pipe_fast_word("1", "") && !strcmp(nx_wii_pipe_fast_word("1", ""), "1"));
}

static void clock_words(void) {
  CHECK(nx_wii_gpu_step_khz("384") == 384000);
  CHECK(nx_wii_gpu_step_khz("384.0") == 384000);
  CHECK(nx_wii_gpu_step_khz("460.8") == 460800);
  CHECK(nx_wii_gpu_step_khz("307.2") == 307200);
  CHECK(nx_wii_gpu_step_khz("76.8") == 76800);
  CHECK(nx_wii_gpu_step_khz("460") == 0);     // Not a step: 460.8 is.
  CHECK(nx_wii_gpu_step_khz("537.6") == 0);   // A step, above the handheld test top.
  CHECK(nx_wii_gpu_step_khz("768") == 0);
  CHECK(nx_wii_gpu_step_khz("384MHz") == 0);
  CHECK(nx_wii_gpu_step_khz("") == 0 && nx_wii_gpu_step_khz(0) == 0 && nx_wii_gpu_step_khz("-384") == 0);
  CHECK(nx_wii_cpu_step_mhz("1020") == 1020);
  CHECK(nx_wii_cpu_step_mhz("1224") == 1224);
  CHECK(nx_wii_cpu_step_mhz("1581") == 1581);
  CHECK(nx_wii_cpu_step_mhz("1785") == 0);    // The load boost's only.
  CHECK(nx_wii_cpu_step_mhz("1428") == 0);
  CHECK(nx_wii_cpu_step_mhz("1581.0") == 0 && nx_wii_cpu_step_mhz("") == 0 && nx_wii_cpu_step_mhz(0) == 0);
}

static void kick_words(void) {
  CHECK(nx_wii_gpu_kick_word(0) == 0 && nx_wii_gpu_kick_word("") == 0 && nx_wii_gpu_kick_word("0") == 0);
  CHECK(nx_wii_gpu_kick_word("100") == 100 && nx_wii_gpu_kick_word("8") == 8 && nx_wii_gpu_kick_word("100000") == 100000);
  CHECK(nx_wii_gpu_kick_word("7") == 0 && nx_wii_gpu_kick_word("100001") == 0);
  CHECK(nx_wii_gpu_kick_word("-100") == 0 && nx_wii_gpu_kick_word("100x") == 0 && nx_wii_gpu_kick_word("1e3") == 0);
}

static void census_line(void) {
  NxCensusTotals totals;
  memset(&totals, 0, sizeof totals);
  totals.ticks[NX_CENSUS_KICK] = 19200, totals.count[NX_CENSUS_KICK] = 20;  // 1 ms in all, 20 kicks, over 2 pictures.
  char line[640];
  nx_census_format(&totals, 2, 1.0, 19200000.0, line, sizeof line);
  CHECK(strstr(line, ", kicks 0.50 ms 10.0x") != 0);
}

static void load_boost(void) {
  NxBoost b;
  nx_wii_boost_init(&b, 0, 0);
  CHECK(b.mode == 0 && nx_wii_boost_step(&b, 0.1, 0) == 0);
  nx_wii_boost_init(&b, "3", 0);
  CHECK(b.mode == 0);
  // Mode 1: on at the start, off at the 300th picture, never again.
  nx_wii_boost_init(&b, "1", 0);
  CHECK(nx_wii_boost_step(&b, 0.1, 0) == 1 && b.on);
  CHECK(nx_wii_boost_step(&b, 0.2, 10) == 0 && b.on);
  CHECK(nx_wii_boost_step(&b, 5.0, 299) == 0 && b.on);
  CHECK(nx_wii_boost_step(&b, 5.1, 300) == -1 && !b.on);
  CHECK(nx_wii_boost_step(&b, 50.0, 300) == 0 && !b.on);  // A stall: mode 1 stays off.
  // ...or after 90 s booting, whatever the pictures.
  nx_wii_boost_init(&b, "1", 10);
  CHECK(nx_wii_boost_step(&b, 10.1, 0) == 1);
  CHECK(nx_wii_boost_step(&b, 99.9, 5) == 0 && b.on);
  CHECK(nx_wii_boost_step(&b, 100.0, 6) == -1 && !b.on && !b.booting);
  // Mode 2: also while no picture comes for 1 s, off at the next one, at most 30 s, 10 s rest.
  nx_wii_boost_init(&b, "2", 0);
  CHECK(nx_wii_boost_step(&b, 0.1, 0) == 1);
  CHECK(nx_wii_boost_step(&b, 1.0, 300) == -1);
  CHECK(nx_wii_boost_step(&b, 5.0, 500) == 0);
  CHECK(nx_wii_boost_step(&b, 5.9, 500) == 0);     // 0.9 s without a picture.
  CHECK(nx_wii_boost_step(&b, 11.0, 500) == 1);     // 6 s without one, 10 s after the last boost.
  CHECK(nx_wii_boost_step(&b, 11.5, 500) == 0 && b.on);
  CHECK(nx_wii_boost_step(&b, 12.0, 501) == -1);    // A picture: the load is over.
  CHECK(nx_wii_boost_step(&b, 14.0, 501) == 0);     // 2 s without one, but only 2 s of rest.
  CHECK(nx_wii_boost_step(&b, 22.0, 501) == 1);     // Rested.
  CHECK(nx_wii_boost_step(&b, 51.9, 501) == 0 && b.on);
  CHECK(nx_wii_boost_step(&b, 52.0, 501) == -1);    // 30 s on: off, though nothing came.
  CHECK(nx_wii_boost_step(&b, 61.9, 501) == 0);
  CHECK(nx_wii_boost_step(&b, 62.0, 501) == 1 && b.transitions == 7);
}

static void side_cores(void) {
  CHECK(nx_wii_side_core(0, 0xf, 1, 2) == -1);
  CHECK(nx_wii_side_core("", 0xf, 1, 2) == -1);
  CHECK(nx_wii_side_core("auto", 0xf, 1, 2) == 0);
  CHECK(nx_wii_side_core("auto", 0xf, 1, 0) == 3);   // The graphics thread on 0.
  CHECK(nx_wii_side_core("auto", 0xe, 1, 2) == 3);   // No core 0.
  CHECK(nx_wii_side_core("auto", 0x7, 1, 0) == -1);  // Neither 0 nor 3 free.
  CHECK(nx_wii_side_core("auto", 0xf, 0, -1) == 3);
  CHECK(nx_wii_side_core("2", 0xf, 1, 2) == 2);      // A number is taken as given.
  CHECK(nx_wii_side_core("3", 0x7, 1, 2) == -1);     // Not in the mask.
  CHECK(nx_wii_side_core("4", 0xff, 1, 2) == -1 && nx_wii_side_core("1x", 0xf, 1, 2) == -1 && nx_wii_side_core("-1", 0xf, 1, 2) == -1);
}

static uint8_t guest_ram[0x200];
static int guest_word(uint32_t address, uint32_t *value) {
  if (address < 0x1000 || address + 4 > 0x1000 + sizeof guest_ram) return 0;
  const uint8_t *b = guest_ram + (address - 0x1000);
  *value = (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
  return 1;
}
static void put_word(uint32_t address, uint32_t value) {
  uint8_t *b = guest_ram + (address - 0x1000);
  b[0] = value >> 24, b[1] = value >> 16, b[2] = value >> 8, b[3] = value;
}

static void sampler_parts(void) {
  char text[256];
  uint64_t base = 0x7100000000ull;
  CHECK(nx_prof_frame_text(text, sizeof text, base + 0x1234, base) == 4 && !strcmp(text, "1234"));
  CHECK(nx_prof_frame_text(text, sizeof text, NX_PROF_GUEST | 0x80012345u, base) > 0 && !strcmp(text, "g80012345"));
  CHECK(nx_prof_frame_text(text, sizeof text, 0x10, base) > 0 && !strcmp(text, "x10"));                 // Below the program.
  CHECK(nx_prof_frame_text(text, sizeof text, base + (1ull << 32), base) > 0 && !strcmp(text, "x7200000000"));  // Past it.
  uint64_t frames[3] = {base + 0x40, base + 0x80, NX_PROF_GUEST | 0x80000010u};
  CHECK(nx_prof_record_text(text, sizeof text, 2, frames, 3, base) == 18 && !strcmp(text, "2 40 80 g80000010\n"));
  CHECK(nx_prof_record_text(text, sizeof text, 0, frames, 0, base) == 2 && !strcmp(text, "0\n"));
  CHECK(nx_prof_record_text(text, 8, 2, frames, 3, base) == -1);  // Too small: refused, not cut.
  // Host chain: pc, lr, then the records while they climb inside the stack.
  uint64_t stack[16] = {0};
  uint64_t low = (uint64_t)(uintptr_t)stack, high = low + sizeof stack;
  stack[0] = low + 4 * 8, stack[1] = 0xa1;   // Record at stack[0]: next at stack[4].
  stack[4] = low + 8 * 8, stack[5] = 0xa2;
  stack[8] = low + 2 * 8, stack[9] = 0xa3;   // Goes down: kept, then stops.
  uint64_t out[8];
  uint32_t n = nx_prof_host_chain(0x10, 0x20, low, low, high, out, 8);
  CHECK(n == 5 && out[0] == 0x10 && out[1] == 0x20 && out[2] == 0xa1 && out[3] == 0xa2 && out[4] == 0xa3);
  CHECK(nx_prof_host_chain(0x10, 0x20, low, low, high, out, 3) == 3);
  CHECK(nx_prof_host_chain(0x10, 0, low, low, high, out, 8) == 4 && out[1] == 0xa1);  // No lr.
  CHECK(nx_prof_host_chain(0x10, 0x20, high, low, high, out, 8) == 2);                 // fp outside the stack.
  CHECK(nx_prof_host_chain(0x10, 0x20, low + 4, low, high, out, 8) == 2);              // fp not aligned.
  CHECK(nx_prof_host_chain(0x10, 0x20, UINT64_MAX - 7, 0, UINT64_MAX, out, 8) == 2);   // Garbage at the top: no wrap.
  CHECK(nx_prof_host_chain(0x10, 0x20, 8, 0, 8, out, 8) == 2);                         // A stack too small for a record.
  stack[2] = low, stack[3] = 0xa4;  // Below the record that goes down: a loop, were it followed.
  CHECK(nx_prof_host_chain(0x10, 0x20, low, low, high, out, 8) == 5);
  stack[5] = 0;
  CHECK(nx_prof_host_chain(0x10, 0x20, low, low, high, out, 8) == 3);                  // A null return ends it.
  uint64_t odd[16];
  memset(odd, 0xff, sizeof odd);
  uint64_t odd_low = (uint64_t)(uintptr_t)odd;
  odd[0] = odd_low + 4 * 8 + 4, odd[1] = 0xb1;  // The next record isn't aligned: the chain ends.
  CHECK(nx_prof_host_chain(0x10, 0x20, odd_low, odd_low, odd_low + sizeof odd, out, 8) == 3 && out[2] == 0xb1);
  // Guest chain: sp -> back chain, the caller's LR save word one word after it.
  memset(guest_ram, 0, sizeof guest_ram);
  put_word(0x1000, 0x1040), put_word(0x1044, 0x80001000u);
  put_word(0x1040, 0x1080), put_word(0x1084, 0x00000500u);  // Outside the code: skipped, the chain goes on.
  put_word(0x1080, 0x10c0), put_word(0x10c4, 0x80002000u);
  put_word(0x10c0, 0x1000);                                  // Goes down: stops.
  uint64_t guest[8] = {7};
  n = nx_prof_guest_chain(0x1000, guest_word, 0x80000000u, 0x81800000u, guest, 1, 8);
  CHECK(n == 3 && guest[0] == 7 && guest[1] == (NX_PROF_GUEST | 0x80001000u) && guest[2] == (NX_PROF_GUEST | 0x80002000u));
  CHECK(nx_prof_guest_chain(0x1000, guest_word, 0x80000000u, 0x81800000u, guest, 1, 2) == 2);
  CHECK(nx_prof_guest_chain(0x1002, guest_word, 0x80000000u, 0x81800000u, guest, 0, 8) == 0);  // Not aligned.
  CHECK(nx_prof_guest_chain(0x5000, guest_word, 0x80000000u, 0x81800000u, guest, 0, 8) == 0);  // Not memory.
  double seconds;
  unsigned after;
  CHECK(nx_prof_words("20", "600", &seconds, &after) && seconds == 20 && after == 600);
  CHECK(nx_prof_words("20", 0, &seconds, &after) && after == 0);
  CHECK(nx_prof_words("120", "x", &seconds, &after) && seconds == 120 && after == 0);
  CHECK(!nx_prof_words("0", "1", &seconds, &after) && seconds == 0);
  CHECK(!nx_prof_words("121", 0, &seconds, &after) && !nx_prof_words("", 0, &seconds, &after) && !nx_prof_words(0, 0, &seconds, &after));
  CHECK(!nx_prof_words("10s", 0, &seconds, &after));
  CHECK(nx_prof_words("20", "slow", &seconds, &after) && after == NX_PROF_AFTER_SLOW);
  unsigned level[5] = {13, 12, 14, 13, 12}, menu[5] = {60, 60, 60, 60, 60}, load[5] = {0, 0, 0, 0, 0}, edge[5] = {30, 30, 30, 30, 29};
  unsigned trickle[5] = {1, 1, 1, 1, 1}, less[5] = {1, 1, 1, 1, 0};
  CHECK(nx_prof_slow(5000, level) && !nx_prof_slow(599, level) && nx_prof_slow(600, level));
  CHECK(!nx_prof_slow(5000, menu) && !nx_prof_slow(5000, load));
  CHECK(nx_prof_slow(5000, edge) && nx_prof_slow(5000, trickle) && !nx_prof_slow(5000, less));
  edge[4] = 30;
  CHECK(!nx_prof_slow(5000, edge));  // 30 a second is not slow.
}

// kirbyhw8slow: each sampled thread's ms line, and the run-folder name of a shader text.
static void thread_lines(void) {
  char text[96];
  // 19.2 MHz ticks: 0.5 s of running over 25 pictures = 20 ms a picture.
  CHECK(nx_prof_thread_ms_text(text, sizeof text, "gx", 9600000, 19200000.0, 25) > 0 && !strcmp(text, "prof: thread gx 20.0 ms of processor a picture"));
  CHECK(nx_prof_thread_ms_text(text, sizeof text, "sound output", 192000, 19200000.0, 10) > 0
        && !strcmp(text, "prof: thread sound output 1.0 ms of processor a picture"));
  CHECK(nx_prof_thread_ms_text(text, sizeof text, "game", 5, 19200000.0, 0) > 0 && !strcmp(text, "prof: thread game 0.0 ms of processor a picture"));
  CHECK(nx_prof_thread_ms_text(text, 10, "gx", 1, 19200000.0, 1) == -1);  // Too small: refused, not cut.
  CHECK(nx_prof_thread_ms_text(text, sizeof text, "", 1, 19200000.0, 1) == -1 && nx_prof_thread_ms_text(text, sizeof text, "gx", 1, 0, 1) == -1);
  CHECK(nx_wii_run_glsl_path(text, sizeof text, "sdmc:/nxport/runs/kirby-1", 0x2e6ae62b1c0ddca5ull, 0) > 0
        && !strcmp(text, "sdmc:/nxport/runs/kirby-1/glsl_2e6ae62b1c0ddca5.f.glsl"));
  CHECK(nx_wii_run_glsl_path(text, sizeof text, "r", 0xf20ae23e320ebd3eull, 1) > 0 && !strcmp(text, "r/glsl_f20ae23e320ebd3e.v.glsl"));
  CHECK(nx_wii_run_glsl_path(text, 20, "r", 1, 1) == -1 && nx_wii_run_glsl_path(text, sizeof text, "", 1, 1) == -1);
}


// kirbyplay1230: the picture chord and the recipe harvest files.
// kirbyhitch-1231: nx_wii_log_put leaves a line in the stream's buffer unless asked to flush (nx_wii_log_soon
// vs nx_wii_log): the file holds nothing until the flushing line, then both, in order, each with its line end.
static int put(FILE *stream, int flush, const char *format, ...) {
  va_list list;
  va_start(list, format);
  int result = nx_wii_log_put(stream, flush, format, list);
  va_end(list);
  return result;
}

static long on_disk(FILE *stream) {
  struct stat info;
  return fstat(fileno(stream), &info) ? -1 : (long)info.st_size;
}

static void log_soon(const char *folder) {
  char path[1024], text[64];
  snprintf(path, sizeof path, "%s/log_soon.txt", folder);
  FILE *stream = fopen(path, "w+");
  CHECK(stream != 0);
  if (!stream) return;
  static char buffer[4096];
  setvbuf(stream, buffer, _IOFBF, sizeof buffer);
  CHECK(put(stream, 0, "present %d: %s", 5, "stats") == 0);
  CHECK(on_disk(stream) == 0);  // Buffered only: no write on this thread.
  CHECK(put(stream, 0, "[prof] %.1f", 2.5) == 0);
  CHECK(on_disk(stream) == 0);
  CHECK(put(stream, 1, "slow %u", 7u) == 0);
  CHECK(on_disk(stream) == (long)strlen("present 5: stats\n[prof] 2.5\nslow 7\n"));
  rewind(stream);
  size_t n = fread(text, 1, sizeof text - 1, stream);
  text[n] = 0;
  CHECK(!strcmp(text, "present 5: stats\n[prof] 2.5\nslow 7\n"));
  fclose(stream);
  FILE *read_only = fopen(path, "r");  // A stream that can't be written: the error comes back.
  CHECK(read_only != 0);
  if (read_only) {
    CHECK(put(read_only, 1, "x %d", 1) == -1);
    fclose(read_only);
  }
}

// HW 711 (kirbyhitch-1231): the exit's direct line went out while the log writer's push held stdio's lock, and on the
// Switch the two writes took the same offset. A pusher thread holds the lock as the writer does; a direct write made
// while it holds it is an overlap. wait 0 (the old say) overlaps; with a wait it never does, and the order is kept.
static atomic_int pushing, overlaps;
static FILE *direct_stream;
static void pause_ms(unsigned ms) {
  struct timespec t = {0, (long)ms * 1000000L};
  nanosleep(&t, 0);
}
static atomic_int unlocked_writes;
static FILE *probe_stream;
static void *probe_lock(void *result) {  // Another thread: can it take the stream's lock now?
  *(int *)result = !ftrylockfile(probe_stream);
  if (*(int *)result) funlockfile(probe_stream);
  return 0;
}
static long counted_write(int fd, const void *data, size_t n) {
  if (atomic_load(&pushing)) atomic_fetch_add(&overlaps, 1);
  if (probe_stream) {  // The line goes out while the caller holds the lock (else a push could start beside it).
    int free_now = 0;
    pthread_t probe;
    pthread_create(&probe, 0, probe_lock, &free_now);
    pthread_join(probe, 0);
    if (free_now) atomic_fetch_add(&unlocked_writes, 1);
  }
  return (long)write(fd, data, n);
}
static void *pusher(void *unused) {
  (void)unused;
  flockfile(direct_stream);
  atomic_store(&pushing, 1);
  fputs("pushed\n", direct_stream);
  pause_ms(60);
  fflush(direct_stream);
  atomic_store(&pushing, 0);
  funlockfile(direct_stream);
  return 0;
}

static int direct_round(const char *folder, unsigned wait_ms, char *text, size_t size) {
  char path[1024];
  snprintf(path, sizeof path, "%s/direct_%u.txt", folder, wait_ms);
  direct_stream = fopen(path, "w+");
  if (!direct_stream) return -9;
  static char buffer[4096];
  setvbuf(direct_stream, buffer, _IOFBF, sizeof buffer);
  fputs("buffered\n", direct_stream);  // Held by stdio: written before the direct line once the lock is had.
  atomic_store(&overlaps, 0);
  int fd = fileno(direct_stream);  // Before the pusher: fileno waits for the lock.
  probe_stream = wait_ms ? direct_stream : 0;
  pthread_t thread;
  pthread_create(&thread, 0, pusher, 0);
  while (!atomic_load(&pushing)) pause_ms(1);
  int result = nx_wii_log_direct(direct_stream, fd, "said\n", 5, wait_ms, counted_write, pause_ms);
  pthread_join(thread, 0);
  fflush(direct_stream);
  rewind(direct_stream);
  size_t n = fread(text, 1, size - 1, direct_stream);
  text[n] = 0;
  fclose(direct_stream);
  return result;
}

static void direct_lines(const char *folder) {
  char text[128];
  CHECK(direct_round(folder, 0, text, sizeof text) == 1);  // The old way: straight out while the push holds the lock.
  CHECK(atomic_load(&overlaps) == 1);
  atomic_store(&unlocked_writes, 0);
  CHECK(direct_round(folder, 500, text, sizeof text) == 0);
  CHECK(atomic_load(&overlaps) == 0);
  CHECK(atomic_load(&unlocked_writes) == 0);
  CHECK(!strcmp(text, "buffered\npushed\nsaid\n"));
  FILE *closed = tmpfile();
  CHECK(closed != 0);
  if (closed) {  // Free lock: stdio's text first, then the line, at once.
    fputs("kept\n", closed);
    CHECK(nx_wii_log_direct(closed, fileno(closed), "now\n", 4, 0, counted_write, pause_ms) == 0);
    rewind(closed);
    size_t n = fread(text, 1, sizeof text - 1, closed);
    text[n] = 0;
    CHECK(!strcmp(text, "kept\nnow\n"));
    fclose(closed);
  }
  CHECK(nx_wii_log_direct(stdout, -1, "x", 1, 0, counted_write, pause_ms) == -1);
}

static void shot_chord_and_harvest(const char *folder) {
  enum { MINUS = 1 << 9, DOWN = 1 << 15, A = 1 };
  int held = 0;
  CHECK(nx_wii_shot_chord(0, MINUS | DOWN, &held) == 0 && !held);  // Word off: never.
  CHECK(nx_wii_shot_chord(1, MINUS, &held) == 0);
  CHECK(nx_wii_shot_chord(1, DOWN | A, &held) == 0);
  CHECK(nx_wii_shot_chord(1, MINUS | DOWN | A, &held) == 1 && held);  // The moment both are down.
  CHECK(nx_wii_shot_chord(1, MINUS | DOWN, &held) == 0);              // Held: one shot.
  CHECK(nx_wii_shot_chord(1, MINUS, &held) == 0 && !held);
  CHECK(nx_wii_shot_chord(1, MINUS | DOWN, &held) == 1);              // Again after letting go.
  char run[300], path[400], text[600];
  snprintf(run, sizeof run, "%s/harvest-run", folder);
  mkdir(run, 0777);
  const uint8_t header[3] = {0x57, 0x00, 0xff}, record[2] = {0x0a, 0xb1};
  CHECK(nx_wii_recipe_harvest(0, "root", header, 3, record, 2) == -1);
  CHECK(nx_wii_recipe_harvest("", "root", header, 3, record, 2) == -1);
  CHECK(nx_wii_recipe_harvest(run, run, header, 3, record, 2) == -1);  // Not an nxremote run.
  CHECK(nx_wii_recipe_harvest(run, "root", header, 3, record, 0) == -1);
  CHECK(nx_wii_recipe_harvest(run, "root", header, 3, record, 2) == 0);
  CHECK(nx_wii_recipe_harvest(run, "root", header, 3, record + 1, 1) == 0);
  snprintf(path, sizeof path, "%s/recipes-harvest-00.txt", run);
  FILE *file = fopen(path, "rb");
  CHECK(file != 0);
  if (file) {
    size_t n = fread(text, 1, sizeof text - 1, file);
    text[n] = 0;
    fclose(file);
    CHECK(!strcmp(text, "H 5700ff\nR 0ab1\nR b1\n"));
  }
  // An empty chunk (a crash after fopen) still gets its header line.
  {
    char empty_run[320], empty[400];
    snprintf(empty_run, sizeof empty_run, "%s/harvest-empty", folder);
    mkdir(empty_run, 0777);
    snprintf(empty, sizeof empty, "%s/recipes-harvest-00.txt", empty_run);
    FILE *made = fopen(empty, "wb");
    if (made) fclose(made);
    CHECK(nx_wii_recipe_harvest(empty_run, "root", header, 3, record, 2) == 0);
    made = fopen(empty, "rb");
    if (made) {
      size_t n = fread(text, 1, sizeof text - 1, made);
      text[n] = 0;
      fclose(made);
      CHECK(!strcmp(text, "H 5700ff\nR 0ab1\n"));
    }
  }
  // A full chunk: the next record starts file 01 with its own header line.
  file = fopen(path, "ab");
  static char filler[NX_WII_HARVEST_CHUNK];
  memset(filler, 'x', sizeof filler);
  if (file) fwrite(filler, 1, sizeof filler, file), fclose(file);
  CHECK(nx_wii_recipe_harvest(run, "root", header, 3, record, 2) == 0);
  snprintf(path, sizeof path, "%s/recipes-harvest-01.txt", run);
  file = fopen(path, "rb");
  CHECK(file != 0);
  if (file) {
    size_t n = fread(text, 1, sizeof text - 1, file);
    text[n] = 0;
    fclose(file);
    CHECK(!strcmp(text, "H 5700ff\nR 0ab1\n"));
  }
}

int main(int count, char **arguments) {
  thread_lines();
  clock_words();
  kick_words();
  census_line();
  load_boost();
  side_cores();
  sampler_parts();
  gx_cores();
  pipe_fast_words();
  resampling();
  environment(count > 1 ? arguments[1] : ".");
  shader_keys();
  dirnames();
  window();
  shot_chord_and_harvest(count > 1 ? arguments[1] : ".");
  log_soon(count > 1 ? arguments[1] : ".");
  direct_lines(count > 1 ? arguments[1] : ".");
  if (!failures) printf("switch platform: all passed\n");
  return failures != 0;
}
