// Records timeline marks (timeline.h) into a fixed ring, from any thread. A worker
// writes a frozen capture: formatting a large trace must never stop presentation.
// WII_RECOMP_TIMELINE asks at start; the control pipe asks from the next frame.
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "timeline.h"

enum { MOST_MARKS = 1 << 20 };
typedef struct { uint64_t nanoseconds; const char *what; int thread; char phase; uint32_t calls[TIMELINE_CALLS]; } Mark;

_Atomic int timeline_on;
static Mark *marks;
static atomic_uint used, writers;
static atomic_int threads, busy, writing;
static _Thread_local int thread_number;
static uint64_t frame, first_frame, last_frame;
static char path[4096];
static _Atomic unsigned requested;
static char requested_path[4096];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static int worker_ready, pending;

void timeline_mark_calls(const char *what, char phase, const uint32_t *calls) {
  // Enter before reading the gate. After closing it, the worker waits for those
  // already writing to finish. Late entrants see the closed gate, never the buffer.
  atomic_fetch_add(&writers, 1);
  if (!atomic_load(&timeline_on)) { atomic_fetch_sub(&writers, 1); return; }
  if (!thread_number) thread_number = atomic_fetch_add(&threads, 1) + 1;
  unsigned at = atomic_fetch_add_explicit(&used, 1, memory_order_relaxed);
  if (at < MOST_MARKS) {
    marks[at] = (Mark){host_nanoseconds(), what, thread_number, phase, {0}};
    for (int i = 0; calls && i < TIMELINE_CALLS; i++) marks[at].calls[i] = calls[i];
  }
  atomic_fetch_sub(&writers, 1);
}

void timeline_mark(const char *what, char phase) { timeline_mark_calls(what, phase, 0); }

static void write_out(void) {
  FILE *to = fopen(path, "w");
  if (!to) { fprintf(stderr, "timeline: can't write %s\n", path); return; }
  unsigned count = atomic_load(&used);
  if (count > MOST_MARKS) count = MOST_MARKS;
  uint64_t start = count ? marks[0].nanoseconds : 0;
  // Producers reserve slots before reading the clock; a preempted producer may
  // timestamp slot zero after another slot. Keep relative times nonnegative.
  for (unsigned i = 1; i < count; i++) if (marks[i].nanoseconds < start) start = marks[i].nanoseconds;
  fprintf(to, "{\"traceEvents\":[\n");
  for (unsigned i = 0; i < count; i++) {
    const Mark *m = &marks[i];
    fprintf(to, "%s{\"name\":\"%s\",\"ph\":\"%c\",\"ts\":%.3f,\"pid\":1,\"tid\":%d%s", i ? "," : "", m->what, m->phase,
            (double)(m->nanoseconds - start) / 1000.0, m->thread, m->phase == 'i' ? ",\"s\":\"t\"" : "");
    if (m->calls[0]) {
      fprintf(to, ",\"args\":{\"calls\":\"");
      for (int call = 0; call < TIMELINE_CALLS && m->calls[call]; call++) fprintf(to, "%s%08x", call ? " " : "", m->calls[call]);
      fprintf(to, "\"}");
    }
    fprintf(to, "}\n");
  }
  fprintf(to, "]}\n");
  int failed = ferror(to);
  if (fclose(to)) failed = 1;
  if (failed) fprintf(stderr, "timeline: failed writing %s\n", path);
  else fprintf(stderr, "timeline: wrote %u marks to %s\n", count, path);
}

static void *write_captures(void *unused) {
  (void)unused;
  pthread_mutex_lock(&lock);
  for (;;) {
    while (!pending) pthread_cond_wait(&changed, &lock);
    pending = 0;
    pthread_mutex_unlock(&lock);
    // A producer may have passed the gate just before the final frame closed it.
    // Neither waiting for that producer nor any file I/O runs on the frame thread.
    while (atomic_load(&writers)) sched_yield();
    write_out();
    pthread_mutex_lock(&lock);
    atomic_store(&writing, 0);
    atomic_store(&busy, 0);
    pthread_cond_broadcast(&changed);
  }
  return 0;
}

static void finish_capture(void) {
  pthread_mutex_lock(&lock);
  while (atomic_load(&writing)) pthread_cond_wait(&changed, &lock);
  pthread_mutex_unlock(&lock);
}

static void start_worker(void) {
  pthread_t thread;
  if (pthread_create(&thread, 0, write_captures, 0)) return;
  pthread_detach(thread);
  worker_ready = 1;
  atexit(finish_capture);
}

// Called at startup or on the control thread, never the graphics thread: buffer
// allocation and worker creation are done before a capture is published.
static int prepare_capture(void) {
  pthread_once(&once, start_worker);
  if (!worker_ready) { fprintf(stderr, "timeline: can't start writer\n"); return 0; }
  if (!marks) marks = calloc(MOST_MARKS, sizeof *marks);
  if (!marks) { fprintf(stderr, "timeline: no capture memory\n"); return 0; }
  atomic_store(&busy, 1);
  return 1;
}

__attribute__((constructor)) static void timeline_start(void) {
  const char *asked = getenv("WII_RECOMP_TIMELINE");
  int consumed = 0;
  unsigned first = 0, count = 0;
  if (!asked || sscanf(asked, "%u:%u:%n", &first, &count, &consumed) != 2 || !consumed || !count) return;
  if (!prepare_capture()) return;
  first_frame = first;
  last_frame = first_frame + count;
  snprintf(path, sizeof path, "%s", asked + consumed);
}

void timeline_request(unsigned frames, const char *file) {
  if (!frames || !file) return;
  pthread_mutex_lock(&lock);
  if (!atomic_load(&busy) && prepare_capture()) {
    snprintf(requested_path, sizeof requested_path, "%s", file);
    atomic_store(&requested, frames);
  }
  pthread_mutex_unlock(&lock);
}

void timeline_frame_shown(void) {
  // A control request must not make presentation wait for allocation or setup.
  if (atomic_load(&requested) && !pthread_mutex_trylock(&lock)) {
    unsigned frames = atomic_exchange(&requested, 0);
    if (frames) {
      atomic_store(&used, 0);
      snprintf(path, sizeof path, "%s", requested_path);
      first_frame = frame + 1;
      last_frame = first_frame + frames;
    }
    pthread_mutex_unlock(&lock);
  }
  frame++;
  if (!atomic_load(&busy)) return;
  if (frame == first_frame) atomic_store(&timeline_on, 1);
  if (atomic_load(&timeline_on)) timeline_mark("frame shown", 'i');
  if (frame == last_frame) {
    atomic_store(&timeline_on, 0);
    atomic_store(&writing, 1);
    pthread_mutex_lock(&lock);
    pending = 1;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&lock);
  }
}
