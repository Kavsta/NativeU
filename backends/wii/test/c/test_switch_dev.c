// Dev-only words (platform/switch/src/nx_dev.h): built with and without -DNX_WII_DEV=1.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform/switch/src/nx_dev.h"
#include "gx_zones.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
#define UNSET(name) unsetenv(name);
  NX_WII_DEV_WORDS(UNSET)
  char line[300];
  CHECK(nx_wii_swap_interval() == 1);
  nx_wii_dev_summary(line, sizeof line);
  CHECK(!strcmp(line, NX_WII_DEV ? "debug=on (dev build)" : "debug=off (dev words not read)"));
  static const char *const values[] = {"0", "1", "2"};
  for (int i = 0; i < 3; i++) {
    setenv("NX_WII_SWAP_INTERVAL", values[i], 1);
    CHECK(nx_wii_swap_interval() == (NX_WII_DEV ? (uint32_t)i : 1u));
  }
  nx_wii_dev_summary(line, sizeof line);
  CHECK(!strcmp(line, NX_WII_DEV ? "debug=on (dev build), dev words set: NX_WII_SWAP_INTERVAL"
                                 : "debug=off (dev words not read), dev words set but ignored: NX_WII_SWAP_INTERVAL"));
#define SET(name) setenv(name, "5", 1); CHECK(NX_WII_DEV ? !strcmp(nx_wii_dev_word(name), "5") : !nx_wii_dev_word(name));
  NX_WII_DEV_WORDS(SET)
  nx_wii_dev_summary(line, sizeof line);
#define NAMED(name) CHECK(strstr(line, " " name));
  NX_WII_DEV_WORDS(NAMED)
  // The missing-shader report: a dev build with NX_WII_SHADER_REPORT=1 and a run folder, else no file.
  const char *folder = getenv("TEST_RUN_FOLDER");
  if (folder) {
    setenv("NX_WII_SHADER_REPORT", "0", 1);
    CHECK(nx_wii_shader_report(folder, "root", 1, 0, "a") == -1);
    unsetenv("NX_WII_SHADER_REPORT");
    CHECK(nx_wii_shader_report(folder, "root", 1, 0, "a") == -1);
    setenv("NX_WII_SHADER_REPORT", "1", 1);
    CHECK(nx_wii_shader_report(folder, folder, 1, 0, "a") == -1);  // Not an nxremote run.
    CHECK(nx_wii_shader_report("", "root", 1, 0, "a") == -1);
    CHECK(nx_wii_shader_report(folder, "root", 0x2e6ae62b1c0ddca5ull, 0, "one\n") == (NX_WII_DEV ? 0 : -1));
    CHECK(nx_wii_shader_report(folder, "root", 0xf2ull, 1, "two") == (NX_WII_DEV ? 0 : -1));
    char path[1024], got[200];
    snprintf(path, sizeof path, "%s/missing-shaders.txt", folder);
    FILE *file = fopen(path, "rb");
    CHECK((file != 0) == (NX_WII_DEV != 0));
    if (file) {
      size_t n = fread(got, 1, sizeof got - 1, file);
      got[n] = 0;
      fclose(file);
      CHECK(!strcmp(got, "== 2e6ae62b1c0ddca5 f 4\none\n\n== 00000000000000f2 v 3\ntwo\n"));
    }
  }
  // NX_WII_PROF_SPLIT (kirbyengine1 step 0): exactly "1", dev builds only.
  static const char *const split[][2] = {{"1", "1"}, {"0", "0"}, {"", "0"}, {"yes", "0"}, {"11", "0"}};
  for (int i = 0; i < 5; i++) {
    setenv("NX_WII_PROF_SPLIT", split[i][0], 1);
    CHECK(nx_wii_prof_split() == (NX_WII_DEV ? split[i][1][0] - '0' : 0));
  }
  unsetenv("NX_WII_PROF_SPLIT");
  CHECK(nx_wii_prof_split() == 0);
  // GPU spans: 2 read (4 ms and 6 ms), 2 unread (no begin; end not after begin).
  NxProfGpu gpu = {0};
  nx_wii_prof_gpu_add(&gpu, 1000000, 5000000);
  nx_wii_prof_gpu_add(&gpu, 0, 5000000);
  nx_wii_prof_gpu_add(&gpu, 9000000, 9000000);
  nx_wii_prof_gpu_add(&gpu, 10000000, 16000000);
  CHECK(gpu.pictures == 2 && gpu.unread == 2 && gpu.sum_ms == 10.0 && gpu.most_ms == 6.0);
  double ms[ZONE_COUNT];
  for (int zone = 0; zone < ZONE_COUNT; zone++) ms[zone] = zone + 1;  // game 1, ring-full 2, ..., mix wait ZONE_COUNT.
  char text[768];
  int length = nx_wii_prof_format(ms, ZONE_COUNT, &gpu, text, sizeof text);
  CHECK(length == (int)strlen(text));
  CHECK(!strcmp(text,
      "[prof] gpu ms/pic 5.00 max 6.00 (2 pictures, 2 unread)\n"
      "[prof] game split ms/pic: all 36.00 game 1.00 pipe 6.00 audio 5.00 irq 8.00 disc 7.00 ring-full 2.00 handed 3.00 idle 4.00 "
      "(gx library: sampler, wii_prof.py --ranges)\n"
      "[prof] gx busy 174.00 spin 25.00 sleep 26.00 gpu-wait 43.00 handed 23.00 held 24.00 ms/pic; mix run 27.00 wait 28.00\n"));
  length = nx_wii_prof_format(ms, ZONE_COUNT, 0, text, sizeof text);
  CHECK(!strncmp(text, "[prof] game split", 17));  // No GPU totals: no GPU line.
  CHECK(nx_wii_prof_format(ms, ZONE_COUNT - 1, &gpu, text, sizeof text) == 0 && !text[0]);  // Another zone list: nothing.
  char small[20];
  CHECK(nx_wii_prof_format(ms, ZONE_COUNT, &gpu, small, sizeof small) == 19 && strlen(small) == 19);  // Cut, never past.
  puts("all passed");
  return 0;
}
