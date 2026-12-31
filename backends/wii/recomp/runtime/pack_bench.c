// Disc pack read bench (pack_bench.h): what reading and decoding a pack costs on this machine's
// core, for choosing a codec per title (cpak-zstd-1231). Every file of each pack is read whole, in
// 1 MiB pieces, on a worker on the given core (the disc worker's), as the game's reads would be.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "disc_pack.h"
#include "pack_bench.h"
#include "worker.h"

enum { PIECE = 1 << 20 };

static uint64_t now_ns(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

int pack_bench_one(const char *index, char *line, size_t line_bytes) {
  char why[400];
  DiscPack *pack = disc_pack_open(index, why, sizeof why);
  if (!pack) {
    snprintf(line, line_bytes, "cpakbench: %s not opened: %s", index, why);
    return 0;
  }
  uint8_t *piece = malloc(PIECE);
  int ok = piece != 0;
  uint64_t began = now_ns();
  for (uint32_t file = 0; ok && file < disc_pack_file_count(pack); file++) {
    uint64_t size = disc_pack_size(pack, (int)file);
    for (uint64_t at = 0; ok && at < size; at += PIECE) {
      size_t want = size - at < PIECE ? (size_t)(size - at) : PIECE;
      ok = disc_pack_read(pack, (int)file, at, piece, want) == want;
    }
  }
  double total_ms = (now_ns() - began) / 1e6;
  DiscPackStats s;
  disc_pack_stats(pack, &s);
  double out_mb = s.out_bytes / 1e6, stored_mb = s.stored_bytes / 1e6, card_ms = s.card_ns / 1e6, decode_ms = s.decode_ns / 1e6;
  const char *kind = s.methods & 4 ? (s.methods & 2 ? "zstd+lz4" : "lz4") : s.methods & 2 ? "zstd" : "raw";
  snprintf(line, line_bytes,
           "cpakbench: %s %s%s: out %.1f MB in %.0f ms (%.1f MB/s); card %.1f MB in %.0f ms (%.1f MB/s); %llu chunks decoded in %.0f ms "
           "(%.1f MB/s out, %.0f us/chunk), %llu raw; chunk us p50 %llu p99 %llu max %llu",
           index, kind, ok ? "" : " READ FAILED", out_mb, total_ms, total_ms > 0 ? out_mb / (total_ms / 1e3) : 0, stored_mb, card_ms,
           card_ms > 0 ? stored_mb / (card_ms / 1e3) : 0, (unsigned long long)s.chunks, decode_ms,
           decode_ms > 0 ? s.decoded_bytes / 1e6 / (decode_ms / 1e3) : 0,
           s.chunks ? decode_ms * 1e3 / (double)s.chunks : 0, (unsigned long long)s.raw_chunks,
           (unsigned long long)disc_pack_stats_percentile_us(&s, 50), (unsigned long long)disc_pack_stats_percentile_us(&s, 99),
           (unsigned long long)(s.decode_max_ns / 1000));
  free(piece);
  disc_pack_close(pack);
  return ok;
}

typedef struct {
  const char *list;
  void (*say)(const char *line);
  int failed;
} Job;

static void run(void *given) {
  Job *job = given;
  const char *at = job->list;
  char index[512], line[900];
  while (*at) {
    const char *comma = strchr(at, ',');
    size_t length = comma ? (size_t)(comma - at) : strlen(at);
    if (length && length < sizeof index) {
      memcpy(index, at, length);
      index[length] = 0;
      if (!pack_bench_one(index, line, sizeof line)) job->failed++;
      job->say(line);
    }
    at += length + (comma != 0);
  }
}

int pack_bench_run(const char *list, int core, void (*say)(const char *line)) {
  Job job = {list, say, 0};
  Worker *worker = worker_start("pack bench", core, WORKER_PRIO_LOW, run, &job);
  if (worker) worker_join(worker);
  else run(&job);  // No such core: here, and the line says nothing of where.
  return job.failed;
}
