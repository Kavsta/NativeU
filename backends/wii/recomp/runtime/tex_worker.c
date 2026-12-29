// A second pair of hands for decoding textures (NX_WII_TEX_WORKER=1; off by default), on a core
// of its own (NX_WII_DECODE_CORE, 3 on the Switch). A game sets a texture up and draws with it
// in the next command, so there is no time to decode one ahead of its first draw. Instead the
// graphics thread cuts each large image into runs of tile rows, and the two take runs until
// none are left. The graphics thread never waits for a worker that hasn't come: it does all
// the runs itself then, and at most waits for one the worker has begun. It holds the draw
// until the image is whole, so the source is read when it always was, and the picture is the same.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "tex_worker.h"
#include "worker.h"

typedef void (*Run)(const void *job, uint32_t index);
extern int (*gx_texture_share)(Run run, const void *job, uint32_t count);

// What's left to take, in one word so taking a run and knowing whose it is are one step:
// which image (32 bits, so a worker that was away can't take from a later one unknowing),
// the next run, and how many there are.
static _Atomic uint64_t line;
static uint64_t line_of(uint32_t image, uint32_t next, uint32_t count) { return (uint64_t)image << 32 | next << 16 | count; }
static Run run;           // The image's, set before the line that offers it, and
static const void *job;   // left alone until every run taken from it is done.
static _Atomic uint32_t done;
static uint32_t image;
static _Atomic int stopping;
static WorkerWake awake;
static Worker *_Atomic worker;
static _Atomic uint64_t stat_images, stat_runs, stat_helped;

// Takes and does one run; 0 when there's none.
static int take_one(void) {
  uint64_t now = atomic_load_explicit(&line, memory_order_acquire);
  uint32_t next;
  do {
    next = (uint32_t)(now >> 16) & 0xffff;
    if (next >= (now & 0xffff)) return 0;
  } while (!atomic_compare_exchange_weak_explicit(&line, &now, now + (1u << 16), memory_order_acq_rel, memory_order_acquire));
  run(job, next);
  atomic_fetch_add_explicit(&done, 1, memory_order_release);
  return 1;
}

static int something_to_do(void *unused) {
  (void)unused;
  uint64_t now = atomic_load_explicit(&line, memory_order_acquire);
  return ((now >> 16) & 0xffff) < (now & 0xffff) || atomic_load_explicit(&stopping, memory_order_acquire);
}

static void work(void *unused) {
  (void)unused;
  while (!atomic_load_explicit(&stopping, memory_order_acquire)) {
    if (take_one()) atomic_fetch_add_explicit(&stat_helped, 1, memory_order_relaxed);
    else worker_sleep(&awake, something_to_do, 0);
  }
}

static int start(void) {
  const char *asked = getenv("NX_WII_TEX_WORKER"), *core_asked = getenv("NX_WII_DECODE_CORE");
  if (!asked || strcmp(asked, "1")) return 0;
  int core = core_asked && *core_asked ? atoi(core_asked) : 3;
  awake.event = worker_event_make();
  Worker *made = awake.event ? worker_start("texture decode", core, WORKER_PRIO_LOW, work, 0) : 0;
  if (!made) {
    fprintf(stderr, "graphics: textures: NX_WII_TEX_WORKER=1, but no worker: decoded on the graphics thread\n");
    return 0;
  }
  atomic_store(&worker, made);
  if (atomic_load(&stopping)) tex_worker_stop();
  fprintf(stderr, "graphics: textures: large ones decoded with a worker (NX_WII_TEX_WORKER=1), core %d\n", core);
  return 1;
}

static int share(Run wanted, const void *what, uint32_t count) {
  static int on = -1;
  if (on < 0) on = start();
  if (!on || count < 2 || count > 0xffff || atomic_load_explicit(&stopping, memory_order_acquire)) return 0;
  run = wanted, job = what;
  atomic_store_explicit(&done, 0, memory_order_relaxed);
  atomic_store_explicit(&line, line_of(++image, 0, count), memory_order_release);
  worker_wake(&awake);
  while (take_one()) {}
  while (atomic_load_explicit(&done, memory_order_acquire) != count) {  // A run the worker has begun.
#if defined(__aarch64__)
    __asm__ volatile("yield");
#endif
  }
  atomic_fetch_add_explicit(&stat_images, 1, memory_order_relaxed);
  atomic_fetch_add_explicit(&stat_runs, count, memory_order_relaxed);
  return 1;
}

void tex_worker_stop(void) {
  atomic_store_explicit(&stopping, 1, memory_order_release);
  // One at a time, so that whoever returns from here knows the thread is gone.
  static atomic_flag held_by_one = ATOMIC_FLAG_INIT;
  while (atomic_flag_test_and_set_explicit(&held_by_one, memory_order_acquire)) nanosleep(&(struct timespec){0, 1000000}, 0);
  Worker *mine = atomic_exchange(&worker, 0);
  if (mine) {
    worker_wake(&awake);
    worker_join(mine);
    fprintf(stderr, "graphics: textures: worker done: %llu images, %llu runs, %llu of them the worker's\n", (unsigned long long)atomic_load(&stat_images),
            (unsigned long long)atomic_load(&stat_runs), (unsigned long long)atomic_load(&stat_helped));
  }
  atomic_flag_clear_explicit(&held_by_one, memory_order_release);
}

__attribute__((constructor)) static void place_hook(void) { gx_texture_share = share; }
