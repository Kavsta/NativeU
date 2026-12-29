// Dev-only words (platform/switch/src/nx_dev.h): built with and without -DNX_WII_DEV=1.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform/switch/src/nx_dev.h"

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
  puts("all passed");
  return 0;
}
