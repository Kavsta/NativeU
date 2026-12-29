// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Only in an instrumented build (-DNX_WII_PGO_GEN=ON): writes GCC's execution counts (.gcda) to <root>/pgo, for a build
// with -DNX_WII_PGO_USE=<that folder> (tools/wii_pgo_profile.py). NX_WII_PGO_DUMP_S seconds after the start (default
// 120; the run keeps going, so leave some for the writing before it ends), from a thread of its own: libgcov's files go
// through newlib's stdio, and it can't make folders here, so every file lands in the one folder made below. The game
// is still running while its counts are written, so a few are off by a little: the build that reads them passes
// -fprofile-correction. The log's "[pgo] counts written" line is the proof that they're complete.
#include <gcov.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <switch.h>
#include <sys/stat.h>

void nx_wii_log(const char *format, ...);

static void *write_counts(void *unused) {
  (void)unused;
  svcSleepThread(5000000000ll);  // env.txt is read by then.
  const char *word = getenv("NX_WII_PGO_DUMP_S");
  double seconds = word && *word ? atof(word) : 120;
  if (seconds > 5) svcSleepThread((s64)((seconds - 5) * 1e9));
  mkdir(NX_WII_ROOT "/pgo", 0777);
  setenv("GCOV_PREFIX", NX_WII_ROOT "/pgo", 1);
  setenv("GCOV_PREFIX_STRIP", "99", 1);  // Leaves the file's own name.
  FILE *stamp = fopen(NX_WII_ROOT "/pgo/stamp.txt", "w");  // What the counts are of, for the build that reads them.
  if (stamp) fprintf(stamp, "%s\n", NX_WII_PGO_STAMP), fclose(stamp);
  nx_wii_log("[pgo] writing counts to " NX_WII_ROOT "/pgo at %.0f s", seconds);
  __gcov_dump();
  nx_wii_log("[pgo] counts written");
  return 0;
}

__attribute__((constructor)) static void start(void) {
  pthread_t thread;
  if (!pthread_create(&thread, 0, write_counts, 0)) pthread_detach(thread);
}
