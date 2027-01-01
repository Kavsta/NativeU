// SPDX-License-Identifier: MPL-2.0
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
#ifndef NX_WII_NRO_FILE
#define NX_WII_NRO_FILE "nativeu_wii.nro"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>
#include <stdatomic.h>

#include <switch.h>
#include <time.h>

#include "../../../recomp/runtime/disc_pack.h"
#include "../../../recomp/runtime/drive.h"
#include "../../../recomp/runtime/pack_bench.h"
#include "nx_census.h"
#include "nx_remote.h"
#include "../../../recomp/runtime/gx_backend.h"
#include "nx_wii.h"
#include "nx_env_line.h"
#include "nx_dev.h"

int wii_console_main(int count, char **arguments);

// libnx's heap: everything but what the system keeps. The guest's 88 MiB come from it too.
#ifndef NX_WII_RUN_NAME
#define NX_WII_RUN_NAME "wii"
#endif
static FILE *log_file;

void nx_wii_log(const char *format, ...) {
  va_list list;
  va_start(list, format);
  nx_wii_log_put(stderr, 1, format, list);
  va_end(list);
}

void nx_wii_log_soon(const char *format, ...) {
  va_list list;
  va_start(list, format);
  nx_wii_log_put(stderr, 0, format, list);
  va_end(list);
}


// Ryujinx (and a killed program on hardware) keeps file writes until the file is flushed, so
// the log is pushed out every second: a run stopped from outside still leaves its log.
// NX_WII_LOG_CORE=<n|auto>: off the game's core (libnx starts it on core 1, the game's), at its
// priority; auto as the sound's (nx_wii_side_core). The core comes from main, read once the env
// file is in (the writer starts with the log, before it): -1 leaves the thread where it is.
static _Atomic int log_core = -2;  // -2: not known yet.

static void *flush_log(void *unused) {
  (void)unused;
  int placed_once = 0;
  for (;;) {
    int core = atomic_load(&log_core);
    if (!placed_once && core != -2) {
      placed_once = 1;
      if (core >= 0) {
        Result placed = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
        nx_wii_log("log: writer %s core %d (rc %#x)", R_SUCCEEDED(placed) ? "on" : "not moved to", core, placed);
      }
    }
    svcSleepThread(1000000000ll);
    uint64_t start = nx_census_start();
    gx_recipes_write_waiting();  // WII_RECOMP_RECIPES_LATER=1: the new shader recipes, here instead of at the draw.
    fflush(stderr);
    if (log_file) fsync(fileno(log_file));
    nx_census_add(NX_CENSUS_LOG, start, 0);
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
    // A slow frame's line costs an SD write on the game's core: one in 60 (debug.c), unless set.
    {"WII_RECOMP_SLOW_FRAME_EVERY", "60"},
    {"WII_RECOMP_MEMORY_CARD_A", NX_WII_ROOT "/memory-card-a.raw"},
  };
  for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) setenv(pairs[i][0], pairs[i][1], 0);
  static const char *const folders[] = {NX_WII_ROOT "/saves", NX_WII_ROOT "/shader-cache", NX_WII_ROOT "/title-data",
                                        NX_WII_ROOT "/native-cache"};
  for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) mkdir(folders[i], 0777);
}

char nx_wii_out_dir[256] = NX_WII_ROOT;
static char next_load[512];

// The agent named as the next load, for a return from main. The program itself ends the process
// (nx_remote_nx.c's __wrap___libnx_exit); the way back to the agent is the fresh restart.
static void load_next(void) {
  if (next_load[0]) envSetNextLoad(next_load, next_load);
}

// The SWHD glue's (recomp/runtime/swhd/swhd_glue_title.h), in builds whose game code SWHD translated.
__attribute__((weak)) void wii_swhd_ticker_start(void);
// CMake's env_preset.c when NX_WII_ENV_PRESET is given (nx_wii.h).
__attribute__((weak)) const char *nx_wii_env_preset = 0;

static void harvest_recipe(const void *header, size_t header_bytes, const void *record, size_t record_bytes) {
  static int failed;
  if (nx_wii_recipe_harvest(nx_wii_out_dir, NX_WII_ROOT, header, header_bytes, record, record_bytes) && !failed++)
    nx_wii_log("shader recipes: can't write the harvest file in %s", nx_wii_out_dir);
}

static void bench_say(const char *line) { nx_wii_log("%s", line); }

int main(int count, char **arguments) {
  mkdir(NX_WII_ROOT, 0777);
  NxWiiLaunch launch;
  // A test agent's launch words (nx_remote.h) are read in dev builds only (nx_dev.h): a player build is
  // a plain launch, its settings from NX_WII_ROOT/env.txt, whatever words the loader passed.
  if (!NX_WII_DEV) count = count > 1 ? 1 : count;
  nx_wii_launch_words(count, arguments, &launch);
  // The rig (no agent, no launch words): NX_WII_RIG_ARGV in the root env.txt stands in for the agent's.
  static char rig_text[600];
  static char *rig_words[24];
  char rig_note[64] = "";
  int rig_found = !NX_WII_DEV || launch.overlay || launch.remote_home ? 0 : nx_remote_env_value(NX_WII_ROOT "/env.txt", "NX_WII_RIG_ARGV", rig_text, sizeof rig_text);
  if (rig_found > 0) {
    rig_words[0] = count > 0 && arguments[0] ? arguments[0] : (char *)NX_WII_NRO_FILE;
    int n = 1 + nx_remote_split_words(rig_text, rig_words + 1, 22);
    count = n, arguments = rig_words;
    nx_wii_launch_words(count, arguments, &launch);
    snprintf(rig_note, sizeof rig_note, " (rig: %d launch words from NX_WII_RIG_ARGV)", n - 1);
  }
  NxRemoteArgs remote_args;
  nx_remote_parse_args(count, arguments, &remote_args);
  long long started = (long long)time(0);
  if (launch.remote_home) {
    snprintf(next_load, sizeof next_load, "%s", launch.remote_home);
    atexit(load_next);
    mkdir("sdmc:/nxport", 0777);
    mkdir("sdmc:/nxport/runs", 0777);
    if (!nx_wii_run_folder(nx_wii_out_dir, sizeof nx_wii_out_dir, "sdmc:/nxport/runs", NX_WII_RUN_NAME, started))
      snprintf(nx_wii_out_dir, sizeof nx_wii_out_dir, "%s", NX_WII_ROOT);
    mkdir(nx_wii_out_dir, 0777);
  }
  char log_path[300];
  snprintf(log_path, sizeof log_path, "%s/%s", nx_wii_out_dir, launch.remote_home ? NX_WII_RUN_NAME ".log" : "log.txt");
  log_file = freopen(log_path, "w", stderr);
  // Kept in memory and written once a second by flush_log (and at once by nx_wii_log), not a
  // write per line on the game's core; NX_WII_LOG_LINES=1 in the environment writes each line.
  // The env file isn't read yet: this one comes from the process's own environment only.
  static char log_buffer[256 << 10];
  if (getenv("NX_WII_LOG_LINES")) setvbuf(stderr, 0, _IOLBF, 0);
  else setvbuf(stderr, log_buffer, _IOFBF, sizeof log_buffer);
  pthread_t flusher;
  pthread_create(&flusher, 0, flush_log, 0);
  // The agent names the arm's folder (sdmc:/switch/nxremote/arms/<arm>); its env.txt is in there.
  char overlay_file[300];
  const char *env_file = NX_WII_ROOT "/env.txt";
  if (launch.overlay) env_file = nx_wii_overlay_file(launch.overlay, overlay_file, sizeof overlay_file);
  int read = nx_wii_load_env(env_file);
  if (rig_found < 0)  // logged here, after the log file is open (review 12-30)
    nx_wii_log("env value truncated: NX_WII_RIG_ARGV is over %d characters: NOT used", (int)sizeof rig_text - 1);
  const char *cut_first;
  if (nx_wii_env_cut(&cut_first))
    nx_wii_log("env value truncated: %d line(s) over %d characters NOT set, first %s. Put long values in a file (routes: "
               "NX_WII_INPUT_FILE)", nx_wii_env_cut(0), NX_ENV_LINE_MAX - 1, cut_first);
  // The title's built-in settings (NX_WII_ENV_PRESET), under env.txt's: a word set there keeps its value.
  int preset = nx_wii_load_env_text(nx_wii_env_preset);
  char dev_line[900];
  nx_wii_dev_summary(dev_line, sizeof dev_line);
  nx_wii_log("switch: %s", dev_line);
  if (launch.remote_home) nx_wii_log("nxremote: run folder %s, settings from %s, next load %s%s", nx_wii_out_dir, env_file, next_load, rig_note);
  // Unattended runs (nx_remote.h): the start record, the exit thread (timed exits, watchdog, chord), the boot checks.
  nx_remote_start(&remote_args, launch.remote_home ? nx_wii_out_dir : 0, started);
  // Each new shader recipe also goes to the run folder as text the agent fetches (kirbyplay1230): a session's
  // recipes outlive the fresh home the next run clears.
  if (launch.remote_home) gx_recipe_harvest_hook = harvest_recipe;
  // kirbyhitch-1231: the log writer below writes them each second, and the exit before its records.
  gx_recipes_later_pump = 1;
  nx_remote_before_end = gx_recipes_write_last;  // (a player's quit: atexit / console_power_off)
  if (gx_recipes_later_on()) nx_wii_log("shader recipes: new ones written by the log writer, not at the draw (WII_RECOMP_RECIPES_LATER=1)");
  if (!nx_remote_fresh_home()) return 1;
  set_defaults();
  {
    const char *word = getenv("NX_WII_LOG_CORE");
    u64 mask = 0;
    svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    atomic_store(&log_core, word && *word ? nx_wii_side_core(word, mask, 1, nx_wii_planned_gx_core(mask)) : -1);
  }
  // NX_WII_READBACK_ASYNC=1: picture copies land a picture later instead of waiting for the GPU as
  // they're made (gx_copy.c, WII_RECOMP_READBACK_ASYNC), as memory can't be held here.
  const char *readback = getenv("NX_WII_READBACK_ASYNC");
  if (readback && !strcmp(readback, "1")) setenv("WII_RECOMP_READBACK_ASYNC", "1", 1);
  nx_sampler_start();  // NX_WII_PROF_S: before any thread names itself.
  nx_clocks_start();   // NX_WII_GPU_MHZ / NX_WII_CPU_MHZ / NX_WII_LOAD_BOOST: before the census reads the clocks.
  // NX_WII_GX_THREAD=1: the graphics commands on a core of their own (src/nx_gx_thread.c), with the
  // pipe's fast path unless NX_WII_PIPE_FAST=0; NX_WII_PIPE_FAST=1 alone takes the fast path only.
  const char *pipe_fast = nx_wii_pipe_fast_word(getenv("NX_WII_GX_THREAD"), getenv("NX_WII_PIPE_FAST"));
  if (pipe_fast) setenv("WII_RECOMP_PIPE_FAST", pipe_fast, 1);
  // Engine words (kirbyengine1), off unless exactly 1: NX_WII_LINEAR_PIPE (the pipe's stores straight into the
  // commands ring, gx_fifo.c; needs the fast path), NX_WII_LINEAR_PIPE_BLOCK (bytes between showings, 4096),
  // NX_WII_MIX_WORKER (the DSP's AX mix on a worker thread, ax.c; NX_WII_MIX_CORE, default 0).
  {
    int linear = nx_wii_word_on(getenv("NX_WII_LINEAR_PIPE")), mix = nx_wii_word_on(getenv("NX_WII_MIX_WORKER"));
    const char *block = getenv("NX_WII_LINEAR_PIPE_BLOCK");
    if (linear) setenv("WII_RECOMP_PIPE_LINEAR", "1", 1);
    if (block && *block) setenv("WII_RECOMP_PIPE_LINEAR_BLOCK", block, 1);
    if (mix) setenv("WII_RECOMP_MIX_WORKER", "1", 1);
    // NX_WII_AX_FX_FAST (kirbyaxframe): the AX reverb row's samples in single precision (swhd/wii_nativelib.h).
    int fx = nx_wii_word_on(getenv("NX_WII_AX_FX_FAST"));
    if (fx) setenv("WII_RECOMP_AX_FX_FAST", "1", 1);
    nx_wii_log("switch: engine words NX_WII_LINEAR_PIPE=%d%s NX_WII_MIX_WORKER=%d NX_WII_AX_FX_FAST=%d", linear,
               linear && !(pipe_fast && !strcmp(pipe_fast, "1")) ? " (ignored: the pipe's fast path is off)" : "", mix, fx);
  }
  // NX_WII_PROF_SPLIT=1 (dev builds): the zones for the "[prof]" split lines (gx_deko.c prints them).
  if (nx_wii_prof_split()) setenv("WII_RECOMP_GX_ZONES", "1", 0);
  nx_wii_log("switch: Wii runtime on Horizon, %d settings from env.txt, %d from the title's preset", read, preset);
  // Game code from SWHD's translator: its interrupt ticker, now that env.txt's words are set
  // (NX_WII_TICK_CORE, WII_SWHD_TICK_US). Emit-form builds have none: "code: emit form".
  if (wii_swhd_ticker_start) wii_swhd_ticker_start();
  else nx_wii_log("code: emit form (no SWHD ticker)");
  nx_census_begin();
  nx_census_thread("main");
  {
    const char *t = getenv("NX_WII_GX_THREAD"), *c = getenv("NX_WII_GX_CORE"), *f = getenv("WII_RECOMP_PIPE_FAST");
    {
    const char *a = getenv("NX_WII_AUDIO_CORE"), *g = getenv("NX_WII_GPU_MHZ"), *c = getenv("NX_WII_CPU_MHZ"), *r = getenv("WII_RECOMP_READBACK_ASYNC");
    nx_wii_log("switch: words NX_WII_AUDIO_CORE=%s NX_WII_GPU_MHZ=%s NX_WII_CPU_MHZ=%s, picture copies read back %s", a ? a : "",
               g ? g : "", c ? c : "", r && !strcmp(r, "1") ? "without waiting (a picture late)" : "as made, waiting");
  }
  nx_wii_log("switch: graphics commands %s (NX_WII_GX_THREAD=%s, NX_WII_GX_CORE=%s), pipe fast path %s",
               t && !strcmp(t, "1") ? "asked on their own thread (gx_fifo.c decides; \"threads:\" line when it starts)" : "on the game's thread", t ? t : "", c ? c : "",
               f && !strcmp(f, "1") ? "on" : "off");
  }
  if (!nx_remote_preflight_boot()) return 1;
  const char *disc = getenv("NX_WII_DISC");
  if (!disc) disc = NX_WII_ROOT "/disc/sys";  // The drive takes the sys folder; files/ sits beside it.
  // NX_WII_DISC_PACK: the disc as a pack (recomp/tools/pack_disc.py: <name>.cpak + .000, .001),
  // a few big files instead of thousands. A missing or damaged pack falls back to the folder.
  // NX_WII_DISC_PACK_BENCH (dev builds): each listed pack read whole on the disc worker's core first
  // (NX_WII_IO_CORE, default 0): card and decode time per codec on this console, one line each.
  const char *bench = nx_wii_dev_word("NX_WII_DISC_PACK_BENCH");
  if (bench && *bench) {
    const char *io_core = getenv("NX_WII_IO_CORE");
    int failed = pack_bench_run(bench, io_core && *io_core ? atoi(io_core) : 0, bench_say);
    nx_wii_log("cpakbench: done, %d failed", failed);
  }
  const char *packed = getenv("NX_WII_DISC_PACK");
  if (packed && *packed) {
    char why[400];
    DiscPack *pack = disc_pack_open(packed, why, sizeof why);
    if (pack && !(drive_insert(packed) && drive_has_disc())) {  // Opens, but isn't a whole disc (the drive logs why).
      snprintf(why, sizeof why, "the drive can't read it as a disc");
      disc_pack_close(pack);
      pack = 0;
    }
    drive_eject();
    if (pack) {
      nx_wii_log("switch: disc pack %s: %u files in %u part(s), version %u", packed, disc_pack_file_count(pack),
                 disc_pack_part_count(pack), disc_pack_version(pack));
      disc_pack_close(pack);
      disc = packed;
    } else {
      nx_wii_log("switch: disc pack not used (%s), reading the folder %s", why, disc);
      if (nx_remote_active()) {  // An unattended run uses the arm's pack or stops: a folder read would be another test.
        nx_remote_leave(NX_END_PREFLIGHT, 3, "disc pack not usable");
        return 1;
      }
    }
  }
  struct stat info;
  if (stat(disc, &info)) {
    nx_wii_log("stop: no disc at %s (extract your own disc there: see env.txt notes)", disc);
    nx_remote_leave(NX_END_PREFLIGHT, 3, "no disc");
    return 1;
  }
  char *program = count > 0 && arguments[0] ? arguments[0] : (char *)NX_WII_ROOT "/" NX_WII_NRO_FILE;
  char *console_arguments[] = {program, (char *)disc, 0};
  int result = wii_console_main(2, console_arguments);
  nx_wii_log("switch: the console returned %d", result);
  return result;
}
