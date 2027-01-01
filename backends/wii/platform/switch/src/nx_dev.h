// SPDX-License-Identifier: MPL-2.0
// Kirby's dev-only words. A release / player build (CMake NX_WII_DEV=OFF, the default) never reads
// them: each acts as unset, and the boot line "switch: debug=off ..." names any that env.txt set.
// -DNX_WII_DEV=ON (our own test builds only) reads them. A new dev-only word is one more row here,
// read with nx_wii_dev_word() and nowhere with getenv().
//
// A player build also ignores a test agent's launch words ("--overlay=", "--remote-home=", nx_wii_main.c):
// no run folders, end records, fresh way home or recipe harvest files; the env file is NX_WII_ROOT/env.txt.
//
// Dev-like words NOT on the list (still read in every build, all off unless set): NX_WII_GPU_MHZ, NX_WII_CPU_MHZ, NX_WII_LOAD_BOOST, NX_WII_INPUT, NX_WII_INPUT_FILE,
// NX_WII_EXIT_AFTER_S / _FRAMES / _MARK_S (and YEXP_EXIT_AFTER_S), NX_WII_MEASURE_S, NX_WII_PREFLIGHT,
// NX_WII_PROF_S / _AFTER / _CORE, NX_WII_FILE_LOG, NX_WII_LOG_LINES, NX_WII_CENSUS, NX_WII_SHOTS,
// NX_WII_DUMP_GLSL, NX_WII_DEKO_TRACE / _DRAW_LOG / _UPLOAD / _TILES / _ONE_STAGE, NX_WII_GPU_KICK,
// NX_WII_ZCULL, NX_WII_FRONT, NX_WII_WATCHDOG_S (and YEXP_WATCHDOG_S), NX_WII_GPU_HANG_S, NX_WII_MARK_FILE,
// WII_NATIVE_COUNT, WII_NATIVE_BSPLINE_CHECK, NX_WII_SMOOTH_LOG, WII_RECOMP_AX_FX_FAST=2
// (WII_RECOMP_SMOOTH_TEST_BURN, a host-only test load, is not compiled into the Switch build). None costs anything unless set;
// a player's env.txt simply leaves them out.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifndef NX_WII_DEV
#define NX_WII_DEV 0
#endif

#define NX_WII_DEV_WORDS(X)    \
  X("NX_WII_SWAP_INTERVAL")    /* gx_deko.c: 0 lifts the 60 fps cap */ \
  X("NX_WII_DEBUG_CRASH_S")    /* nx_remote_nx.c: crash on purpose */ \
  X("NX_WII_DEBUG_CRASH_KIND") \
  X("NX_WII_DEBUG_HANG_S")     /* nx_remote_nx.c: stop the game's thread */ \
  X("NX_WII_SHADER_REPORT")    /* gx_nx.c: texts the pack lacks into <run>/missing-shaders.txt */ \
  X("NX_WII_PROF_SPLIT")       /* nx_wii_main.c, gx_deko.c: the "[prof]" lines (GPU ms, game/gx split) */ \
  X("NX_WII_GOTO_STAGE")       /* nx_goto_nx.c: the first level started is this one (stage102, stage102/2, SN12) */ \
  X("NX_WII_GOTO_LIST")        /* nx_goto_nx.c: stage,stage,...: each run takes the next (counter NX_WII_GOTO_NEXT) */ \
  X("NX_WII_GOTO_SECONDS")     /* nx_goto_nx.c: leave the run this many s after the stage's first disc read */ \
  X("NX_WII_GOTO_NEXT")        /* nx_goto_nx.c: the list counter file (default NX_WII_ROOT/goto-next.txt) */ \
  X("NX_WII_SHOT_CHORD")       /* nx_pads.c: Minus + D-pad Down saves a picture */ \
  X("NX_WII_REMOTE_FRESH")     /* nx_remote_nx.c: a test agent's fresh way home */ \
  X("YEXP_REMOTE_FRESH")       \
  X("NWIIU_NX_REMOTE_FRESH")   \
  X("NX_WII_FRESH_DRYRUN")     /* nx_remote_nx.c: the fresh way home decided and logged, not taken */ \
  X("NX_WII_SAVES_FROM")       /* nx_remote_nx.c: a pristine home copied in at every start (test runs) */ \
  X("NX_WII_RIG_ARGV")         /* nx_wii_main.c: a test agent's launch words from the root env.txt */ \
  X("NX_WII_DISC_PACK_BENCH")  /* nx_wii_main.c: index,index,...: "cpakbench:" read + decode cost of each pack at boot */

// getenv(name) in a dev build, else 0. (nx_portable.c, tested on the host.)
const char *nx_wii_dev_word(const char *name);
// The swapchain's swap interval: 1 (60 fps cap) unless a dev build is told otherwise.
uint32_t nx_wii_swap_interval(void);
// NX_WII_SHADER_REPORT=1 (dev builds): one text the pack lacks, appended to <run>/missing-shaders.txt, a
// plain text file that the nxremote pull takes (it takes no .glsl). A record is "== <key> <v|f> <bytes>\n",
// the text, "\n"; wii_dksh_pack.py reads it. 0 = written, -1 = not (word unset, no run folder, I/O).
int nx_wii_shader_report(const char *run_folder, const char *root, uint64_t key, int vertex, const char *text);
// NX_WII_PROF_SPLIT=1 (dev builds; kirbyengine1 step 0): 1 turns on the zones (WII_RECOMP_GX_ZONES) and the GPU
// timestamps, and every 5 s the "[prof]" lines (nx_wii_prof_format). Exactly "1"; else (and in a release build) 0.
int nx_wii_prof_split(void);
// One picture's GPU span, from its first command reaching the GPU (top of pipe) to its last done (deko3d
// timestamps, already in ns): the totals for the next "[prof] gpu" line. A span of 0 or one that goes back
// (a report not written) counts as unread.
typedef struct {
  uint64_t pictures, unread;
  double sum_ms, most_ms;
} NxProfGpu;
void nx_wii_prof_gpu_add(NxProfGpu *gpu, uint64_t begin_ns, uint64_t end_ns);
// The "[prof]" lines, '\n' after each, from each zone's ms a picture over the window (gx_zones.h's order,
// count zones) and the GPU totals (0: no GPU line): the GPU ms a picture; the game thread's split (pipe,
// audio, interrupts, disc, waits; the graphics library's part comes from the sampler, wii_prof.py --ranges);
// the graphics thread's busy against its spin (yield) and sleep (idle); the mix worker's. Returns the length.
int nx_wii_prof_format(const double *zone_ms, int zones, const NxProfGpu *gpu, char *out, size_t size);

// The boot line's text: "debug=on ..." or "debug=off ...", with the dev words that are set.
void nx_wii_dev_summary(char *out, size_t size);
