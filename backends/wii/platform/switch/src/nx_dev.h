// Kirby's dev-only words. A release / player build (CMake NX_WII_DEV=OFF, the default) never reads
// them: each acts as unset, and the boot line "switch: debug=off ..." names any that env.txt set.
// -DNX_WII_DEV=ON (our own test builds only) reads them. A new dev-only word is one more row here,
// read with nx_wii_dev_word() and nowhere with getenv().
//
// Dev-like words NOT on the list (still read in every build): NX_WII_FRESH_DRYRUN, NX_WII_RIG_ARGV,
// NX_WII_GPU_MHZ, NX_WII_CPU_MHZ, NX_WII_LOAD_BOOST, NX_WII_INPUT, NX_WII_INPUT_FILE,
// NX_WII_EXIT_AFTER_S / _FRAMES / _MARK_S (and YEXP_EXIT_AFTER_S), NX_WII_MEASURE_S, NX_WII_PREFLIGHT,
// NX_WII_PROF_S / _AFTER / _CORE, NX_WII_FILE_LOG, NX_WII_LOG_LINES, NX_WII_CENSUS, NX_WII_SHOTS,
// NX_WII_DUMP_GLSL, NX_WII_DEKO_TRACE / _DRAW_LOG / _UPLOAD / _TILES / _ONE_STAGE, NX_WII_GPU_KICK,
// NX_WII_ZCULL, NX_WII_FRONT.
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
  X("NX_WII_SHADER_REPORT")    /* gx_nx.c: texts the pack lacks into <run>/missing-shaders.txt */

// getenv(name) in a dev build, else 0. (nx_portable.c, tested on the host.)
const char *nx_wii_dev_word(const char *name);
// The swapchain's swap interval: 1 (60 fps cap) unless a dev build is told otherwise.
uint32_t nx_wii_swap_interval(void);
// NX_WII_SHADER_REPORT=1 (dev builds): one text the pack lacks, appended to <run>/missing-shaders.txt, a
// plain text file that the nxremote pull takes (it takes no .glsl). A record is "== <key> <v|f> <bytes>\n",
// the text, "\n"; wii_dksh_pack.py reads it. 0 = written, -1 = not (word unset, no run folder, I/O).
int nx_wii_shader_report(const char *run_folder, const char *root, uint64_t key, int vertex, const char *text);
// The boot line's text: "debug=on ..." or "debug=off ...", with the dev words that are set.
void nx_wii_dev_summary(char *out, size_t size);
