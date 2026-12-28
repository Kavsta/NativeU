// Switch: the program's start on Horizon. Sets up logging and the environment, then runs
// the console's own main (main.c, built with -Dmain=wii_console_main) on an extracted disc.
//
// Everything lives in NX_WII_ROOT on the SD card:
//   env.txt      KEY=VALUE lines, set before the console starts (# starts a comment)
//   disc/        the extracted disc: sys/ (main.dol, boot.bin, fst.bin, ...), files/ and disc/,
//                as recomp/tools/extract_disc.py writes it from the owner's own image
//   log.txt      everything the console prints
//   saves/, shader-cache/, title-data/, gaps.txt, controllers.ini   as beside the Mac program
//   glsl/        shader texts the game asked for (src/gx_nx.c)
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>

#include <switch.h>

#include "nx_wii.h"

int wii_console_main(int count, char **arguments);

// libnx's heap: everything but what the system keeps. The guest's 88 MiB come from it too.
static FILE *log_file;

void nx_wii_log(const char *format, ...) {
  va_list list;
  va_start(list, format);
  vfprintf(stderr, format, list);
  va_end(list);
  fputc('\n', stderr);
  fflush(stderr);
}


// Ryujinx (and a killed program on hardware) keeps file writes until the file is flushed, so
// the log is pushed out every second: a run stopped from outside still leaves its log.
static void *flush_log(void *unused) {
  (void)unused;
  for (;;) {
    svcSleepThread(1000000000ll);
    fflush(stderr);
    if (log_file) fsync(fileno(log_file));
  }
  return 0;
}

static void set_defaults(void) {
  static const char *const pairs[][2] = {
    {"WII_RECOMP_NATIVE", "linked-in"},  // title.c "opens" it (src/nx_title_link.c).
    {"WII_RECOMP_SHOP_SERVER", "off"},   // No network yet: net_win.c's stub.
    {"WII_RECOMP_RENDERER", "deko"},  // "nx": no drawing, shader texts only.
    {"WII_RECOMP_SAVES", NX_WII_ROOT "/saves"},
    {"WII_RECOMP_SHADER_CACHE", NX_WII_ROOT "/shader-cache"},
    {"WII_RECOMP_TITLE_DATA", NX_WII_ROOT "/title-data"},
    {"WII_RECOMP_CACHE", NX_WII_ROOT "/native-cache"},
    {"WII_RECOMP_GAPS", NX_WII_ROOT "/gaps.txt"},
    {"WII_RECOMP_REMOTE_SLOTS", NX_WII_ROOT "/remotes.txt"},
    {"WII_RECOMP_CONTROLLERS", NX_WII_ROOT "/controllers.ini"},
    {"WII_RECOMP_CERTIFICATES", NX_WII_ROOT "/certificates"},
    {"WII_RECOMP_MEMORY_CARD_A", NX_WII_ROOT "/memory-card-a.raw"},
  };
  for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) setenv(pairs[i][0], pairs[i][1], 0);
  static const char *const folders[] = {NX_WII_ROOT "/saves", NX_WII_ROOT "/shader-cache", NX_WII_ROOT "/title-data",
                                        NX_WII_ROOT "/native-cache"};
  for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) mkdir(folders[i], 0777);
}

int main(int count, char **arguments) {
  mkdir(NX_WII_ROOT, 0777);
  log_file = freopen(NX_WII_ROOT "/log.txt", "w", stderr);
  setvbuf(stderr, 0, _IOLBF, 0);
  pthread_t flusher;
  pthread_create(&flusher, 0, flush_log, 0);
  int read = nx_wii_load_env(NX_WII_ROOT "/env.txt");
  set_defaults();
  nx_wii_log("switch: Wii runtime on Horizon, %d settings from env.txt", read);
  const char *disc = getenv("NX_WII_DISC");
  if (!disc) disc = NX_WII_ROOT "/disc/sys";  // The drive takes the sys folder; files/ sits beside it.
  struct stat info;
  if (stat(disc, &info)) {
    nx_wii_log("stop: no disc at %s (extract your own disc there: see env.txt notes)", disc);
    return 1;
  }
  char *program = count > 0 && arguments[0] ? arguments[0] : (char *)NX_WII_ROOT "/wii_recomp_nx.nro";
  char *console_arguments[] = {program, (char *)disc, 0};
  int result = wii_console_main(2, console_arguments);
  nx_wii_log("switch: the console returned %d", result);
  return result;
}
