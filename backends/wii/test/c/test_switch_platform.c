// The Switch platform's libnx-free parts (platform/switch/src/nx_portable.c) and the guest
// window's Horizon branch (guest_memory.h with __SWITCH__), on synthetic data.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform/switch/src/nx_wii.h"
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
  CHECK(nx_wii_pipe_fast_word(0, 0) == 0);
  CHECK(nx_wii_pipe_fast_word("0", 0) == 0);
  CHECK(nx_wii_pipe_fast_word("1", 0) && !strcmp(nx_wii_pipe_fast_word("1", 0), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word("1", "0"), "0"));
  CHECK(!strcmp(nx_wii_pipe_fast_word(0, "1"), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word("0", "1"), "1"));
  CHECK(!strcmp(nx_wii_pipe_fast_word(0, "yes"), "0"));
  CHECK(nx_wii_pipe_fast_word("1", "") && !strcmp(nx_wii_pipe_fast_word("1", ""), "1"));
}

int main(int count, char **arguments) {
  gx_cores();
  pipe_fast_words();
  resampling();
  environment(count > 1 ? arguments[1] : ".");
  shader_keys();
  dirnames();
  window();
  if (!failures) printf("switch platform: all passed\n");
  return failures != 0;
}
