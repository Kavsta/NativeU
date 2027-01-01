// Disc reads on a thread of their own (NX_WII_ASYNC_IO=1; off by default). A read the game asks
// the drive for is handed to a worker, which fills the game's memory as the drive's DMA does,
// then marks it done. The game's thread turns the mark into the reply or the interrupt at its
// next poll, never the worker, so what the program sees depends on where it polls and not on
// the host's timing: a run is one on a machine whose drive takes some time.
//
// The drive does one thing at a time: requests that come while a read is out wait their turn,
// whatever they are, and are answered in the order they came.
//
// While nothing is asked, the worker reads on in a file that is being read in order, into
// blocks of its own, and copies from them when the read comes: as far again as the file has been
// read in order so far, at most NX_WII_IO_AHEAD_KB (1024; 0 for none), as many files are only
// looked into. A disc's bytes never change, so a block is right until the disc goes.
//
// NX_WII_IO_CORE (0): the Switch core it runs on.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cpu.h"
#include "drive.h"
#include "io_worker.h"
#include "ios.h"
#include "worker.h"

enum {
  QUEUE = 4,
  STEP_BYTES = 1 << 20,     // Between looks at whether to stop.
  BLOCK_BYTES = 128 << 10,  // Read ahead at a time, so the longest a new read waits behind it.
  MOST_AHEAD_KB = 4096, DEFAULT_AHEAD_KB = 1024, MOST_BLOCKS = (MOST_AHEAD_KB << 10) / BLOCK_BYTES,
  RECENT = 8,
};
enum { JOB_READ, JOB_FLUSH };

typedef struct {
  uint64_t offset;
  uint8_t *out;
  uint32_t bytes, id;
  int kind;
} Job;
typedef struct {
  uint32_t id;
  int ok;
} Done;

static Job jobs[QUEUE];
static Done dones[QUEUE];
static WorkerQueue job_queue = {.size = QUEUE}, done_queue = {.size = QUEUE};
static WorkerWake worker_awake, game_awake;
static _Atomic int stopping, gone;
static Worker *_Atomic worker;

// ---- the worker's thread ----

typedef struct {
  uint64_t offset;
  uint32_t bytes;  // 0: empty.
  uint8_t *data;
} Block;
static Block blocks[MOST_BLOCKS];
static int block_count, next_block;
static uint64_t ahead_at, ahead_end;                // What to read on, or nothing when they meet.
static struct { uint64_t end, run; } recent[RECENT];  // Where the last reads ended, and how much was read in order up to there.
static int next_recent;
static _Atomic uint64_t stat_reads, stat_bytes, stat_ahead_bytes, stat_ahead_hits;
// The game's side, written on its thread and read by the log line on another (relaxed: counters):
// how long reads were out, and how long the game's thread itself waited for one (a settle: the
// device closing, a synchronous DI read).
static _Atomic uint64_t stat_out_ns, stat_out_max_ns, stat_blocked_ns, stat_blocked_max_ns, stat_finished;
static void count(_Atomic uint64_t *total, _Atomic uint64_t *most, uint64_t amount) {
  atomic_fetch_add_explicit(total, amount, memory_order_relaxed);
  if (amount > atomic_load_explicit(most, memory_order_relaxed)) atomic_store_explicit(most, amount, memory_order_relaxed);
}

static uint64_t now_ns(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static void forget_ahead(void) {
  for (int i = 0; i < block_count; i++) blocks[i].bytes = 0;
  ahead_at = ahead_end = 0;
  memset(recent, 0, sizeof recent);
}

static const Block *block_holding(uint64_t offset) {
  for (int i = 0; i < block_count; i++)
    if (offset >= blocks[i].offset && offset - blocks[i].offset < blocks[i].bytes) return &blocks[i];
  return 0;
}

// 1 or 0 as drive_read, or -1 when told to stop midway.
static int fill(const Job *job) {
  uint32_t done = 0;
  while (done < job->bytes) {
    if (atomic_load_explicit(&stopping, memory_order_acquire)) return -1;
    uint64_t at = job->offset + done;
    uint32_t step = job->bytes - done < STEP_BYTES ? job->bytes - done : STEP_BYTES;
    const Block *block = block_holding(at);
    if (block) {
      uint32_t inside = (uint32_t)(at - block->offset), left = block->bytes - inside;
      if (step > left) step = left;
      memcpy(job->out + done, block->data + inside, step);
      atomic_fetch_add_explicit(&stat_ahead_hits, step, memory_order_relaxed);
    } else if (!drive_read_quietly(at, step, job->out + done)) {
      return 0;
    }
    done += step;
  }
  return 1;
}

// A read that goes on from an earlier one, or starts a file, is taken for one read in order.
static void plan_ahead(const Job *job) {
  uint64_t end = job->offset + job->bytes, start = 0, file_end = drive_file_end(job->offset, &start);
  uint64_t run = 0;
  for (int i = 0; i < RECENT; i++)
    if (recent[i].run && recent[i].end == job->offset && recent[i].run > run) run = recent[i].run;
  int in_order = run || (file_end && job->offset == start);
  run += job->bytes;
  recent[next_recent].end = end, recent[next_recent].run = run;
  next_recent = (next_recent + 1) % RECENT;
  if (!block_count || !in_order || end >= file_end) return;
  uint64_t most = (uint64_t)block_count * BLOCK_BYTES;
  if (most > run) most = run;
  ahead_at = end;
  ahead_end = file_end - end < most ? file_end : end + most;
}

// One block more, or 0 when there's nothing to read on.
static int read_ahead(void) {
  const Block *held;
  while (ahead_at < ahead_end && (held = block_holding(ahead_at))) ahead_at = held->offset + held->bytes;
  if (ahead_at >= ahead_end) return 0;
  Block *block = &blocks[next_block++ % block_count];
  uint32_t bytes = ahead_end - ahead_at < BLOCK_BYTES ? (uint32_t)(ahead_end - ahead_at) : BLOCK_BYTES;
  block->bytes = 0;
  if (!drive_read_quietly(ahead_at, bytes, block->data)) {  // The read that wants it will say so.
    ahead_at = ahead_end = 0;
    return 0;
  }
  block->offset = ahead_at, block->bytes = bytes;
  ahead_at += bytes;
  atomic_fetch_add_explicit(&stat_ahead_bytes, bytes, memory_order_relaxed);
  return 1;
}

static int something_to_do(void *unused) {
  (void)unused;
  return !worker_queue_empty(&job_queue) || atomic_load_explicit(&stopping, memory_order_acquire);
}

static void work(void *unused) {
  (void)unused;
  while (!atomic_load_explicit(&stopping, memory_order_acquire)) {
    int next = worker_queue_next(&job_queue);
    if (next < 0) {
      if (!read_ahead()) worker_sleep(&worker_awake, something_to_do, 0);
      continue;
    }
    Job job = jobs[next];
    int ok = 1;
    if (job.kind == JOB_FLUSH) {
      forget_ahead();
    } else {
      ok = fill(&job);
      if (ok < 0) break;  // Not done, and never marked so: the game's thread reads it.
      if (ok) plan_ahead(&job);
      atomic_fetch_add_explicit(&stat_reads, 1, memory_order_relaxed);
      atomic_fetch_add_explicit(&stat_bytes, job.bytes, memory_order_relaxed);
    }
    worker_queue_took(&job_queue);
    dones[worker_queue_room(&done_queue)] = (Done){job.id, ok};  // Never full: one read and one flush at most are out.
    worker_queue_put(&done_queue);
    worker_wake(&game_awake);
  }
  atomic_store_explicit(&gone, 1, memory_order_release);
  worker_wake(&game_awake);
}

// ---- the game's thread ----

typedef struct {
  uint32_t command, request;
} Held;
static Held *held;  // Requests waiting behind a read, oldest first.
static size_t held_count, held_room;
static int polled, chosen;
static _Atomic int on;  // Read by the log line too.
static struct {
  int out, finished, ok, is_di;
  Job job;
  uint32_t request;
  uint64_t began_ns;
} reading;
static uint32_t next_id;

static int whole_number(const char *name, int otherwise, int most) {
  const char *text = getenv(name);
  if (!text || !*text) return otherwise;
  int value = atoi(text);
  return value < 0 ? 0 : value > most ? most : value;
}

static void start(void) {
  chosen = 1;
  const char *asked = getenv("NX_WII_ASYNC_IO");
  if (!asked || strcmp(asked, "1") || atomic_load(&stopping)) return;
  int core = whole_number("NX_WII_IO_CORE", 0, 3), ahead = whole_number("NX_WII_IO_AHEAD_KB", DEFAULT_AHEAD_KB, MOST_AHEAD_KB);
  worker_awake.event = worker_event_make(), game_awake.event = worker_event_make();
  if (!worker_awake.event || !game_awake.event) return;
  int wanted = (ahead << 10) / BLOCK_BYTES;
  while (block_count < wanted && (blocks[block_count].data = malloc(BLOCK_BYTES))) block_count++;
  drive_share();
  Worker *made = worker_start("disc reads", core, WORKER_PRIO_LOW, work, 0);
  if (!made) {
    fprintf(stderr, "disc: NX_WII_ASYNC_IO=1, but no worker: reads stay on the game's thread\n");
    return;
  }
  atomic_store(&worker, made);
  on = 1;
  if (atomic_load(&stopping)) io_worker_stop();  // Asked to stop meanwhile, before there was a thread to join.
  fprintf(stderr, "disc: reads on a worker (NX_WII_ASYNC_IO=1), core %d, %d KiB read ahead\n", core, block_count * (BLOCK_BYTES >> 10));
}

static int available(void) {
  if (!polled) return 0;
  if (!chosen) start();
  return on && !atomic_load_explicit(&stopping, memory_order_acquire);
}

static void hand_over(Job job) {
  int room = worker_queue_room(&job_queue);  // Never full, as `dones` isn't.
  jobs[room] = job;
  worker_queue_put(&job_queue);
  worker_wake(&worker_awake);
}

static void read_later(uint64_t offset, uint32_t bytes, uint8_t *out, int is_di, uint32_t request) {
  drive_read_started(offset, bytes, out);
  reading.out = 1, reading.finished = 0, reading.is_di = is_di, reading.request = request, reading.began_ns = now_ns();
  reading.job = (Job){offset, out, bytes, ++next_id, JOB_READ};
  hand_over(reading.job);
}

// Takes the worker's marks. If `flush` isn't 0, returns whether that one has come.
static int take_marks(uint32_t flush) {
  int came = 0, next;
  while ((next = worker_queue_next(&done_queue)) >= 0) {
    Done done = dones[next];
    worker_queue_took(&done_queue);
    if (reading.out && done.id == reading.job.id) reading.finished = 1, reading.ok = done.ok;
    else if (done.id == flush) came = 1;
  }
  return came;
}

static int worker_has_news(void *unused) {
  (void)unused;
  return !worker_queue_empty(&done_queue) || atomic_load_explicit(&gone, memory_order_acquire);
}

// Whether the read that's out is over; one the worker left when it was stopped is done here.
static int read_is_over(void) {
  int left = atomic_load_explicit(&gone, memory_order_acquire);  // Before the marks: its last came before this.
  take_marks(0);
  if (!reading.finished && left) {
    reading.ok = drive_read_quietly(reading.job.offset, reading.job.bytes, reading.job.out);
    reading.finished = 1;
  }
  return reading.finished;
}

// A request at the head of the line: IOS_NO_REPLY if it became a read that's out.
static int answer(uint32_t command, uint32_t request) {
  uint64_t offset;
  uint32_t bytes;
  uint8_t *out;
  if (available() && dvd_is_read(command, request, &offset, &bytes, &out)) {
    read_later(offset, bytes, out, 0, request);
    return IOS_NO_REPLY;
  }
  return dvd_answer(command, request);
}

static int dvd_request_later(uint32_t command, uint32_t request) {
  if (!reading.out) return available() ? answer(command, request) : IOS_UNHANDLED;
  if (held_count == held_room) {
    held_room = held_room ? held_room * 2 : 8;
    held = realloc(held, held_room * sizeof *held);
    if (!held) { fprintf(stderr, "stop: no memory for disc requests\n"); exit(9); }
  }
  held[held_count++] = (Held){command, request};
  return IOS_NO_REPLY;
}

static void finish_read(void) {
  reading.out = 0;
  count(&stat_out_ns, &stat_out_max_ns, now_ns() - reading.began_ns);
  atomic_fetch_add_explicit(&stat_finished, 1, memory_order_relaxed);
  if (reading.is_di) di_read_done(reading.ok);
  else ios_complete(reading.request, dvd_read_result(reading.ok));
}

void io_worker_poll(void) {
  polled = 1;
  while (reading.out) {
    if (!read_is_over()) return;
    finish_read();
    while (held_count && !reading.out) {
      Held next = held[0];
      memmove(held, held + 1, --held_count * sizeof *held);
      int result = answer(next.command, next.request);
      if (result == IOS_NO_REPLY) break;
      ios_trace("/dev/di", next.command, next.request, result);
      ios_complete(next.request, result == IOS_UNHANDLED ? IOS_EINVAL : result);  // As ios.c answers.
    }
  }
}

int io_worker_busy(void) { return reading.out; }

static void wait_for_read(void) {
  if (read_is_over()) return;
  uint64_t began = now_ns();
  while (!read_is_over()) worker_sleep(&game_awake, worker_has_news, 0);
  count(&stat_blocked_ns, &stat_blocked_max_ns, now_ns() - began);
}

// With WII_RECOMP_FPS_LOG, from the once-a-second line (gx_present's thread: the commands thread
// where there is one, so it only reads counters; its statics are its own): when the disc is a
// pack and it read anything since the last line (at most one every 2 s), one line of its counters,
// so a log shows what reading and decoding cost and whether the game's thread ever waited.
void io_worker_log_second(void) {
  static uint64_t last_out, last_ns;
  DiscPackStats s;
  if (!drive_pack_stats(&s) || s.out_bytes == last_out) return;
  uint64_t now = now_ns();
  if (last_ns && now - last_ns < 2000000000u) return;
  last_out = s.out_bytes, last_ns = now;
  double card_ms = s.card_ns / 1e6, decode_ms = s.decode_ns / 1e6, stored_mb = s.stored_bytes / 1e6, out_mb = s.out_bytes / 1e6;
  fprintf(stderr,
          "disc pack: out %.1f MB from %.1f MB read (card %.0f ms, %.1f MB/s); chunks %llu decoded in %.0f ms (%.0f MB/s out), "
          "%llu direct, %llu raw, %llu cached; chunk decode us p50 %llu p99 %llu max %llu; reads %s %llu, out %.0f ms (max %.1f), "
          "game waited %.1f ms (max %.1f)\n",
          out_mb, stored_mb, card_ms, card_ms > 0 ? stored_mb / (card_ms / 1e3) : 0, (unsigned long long)s.chunks, decode_ms,
          decode_ms > 0 ? s.decoded_bytes / 1e6 / (decode_ms / 1e3) : 0, (unsigned long long)s.direct,
          (unsigned long long)s.raw_chunks, (unsigned long long)s.hits, (unsigned long long)disc_pack_stats_percentile_us(&s, 50),
          (unsigned long long)disc_pack_stats_percentile_us(&s, 99), (unsigned long long)(s.decode_max_ns / 1000),
          atomic_load_explicit(&on, memory_order_relaxed) ? "worker" : "inline", (unsigned long long)atomic_load(&stat_finished),
          atomic_load(&stat_out_ns) / 1e6, atomic_load(&stat_out_max_ns) / 1e6, atomic_load(&stat_blocked_ns) / 1e6,
          atomic_load(&stat_blocked_max_ns) / 1e6);
}

void io_worker_settle(void) {
  while (reading.out) {
    wait_for_read();
    io_worker_poll();
  }
}

static int di_later(uint64_t offset, uint32_t bytes, uint8_t *out) {
  if (reading.out || !available()) return 0;
  read_later(offset, bytes, out, 1, 0);
  return 1;
}

static void di_settle(void) {
  wait_for_read();
  finish_read();
}

// The disc is going: the read that's out and all that waited behind it are answered from it, as
// they would have been before it went; then the worker drops what it read ahead. (An eject that
// is itself a request being answered finds no read out, and those behind it see the empty drive.)
static void before_eject(void) {
  if (!on) return;
  io_worker_settle();
  if (atomic_load_explicit(&gone, memory_order_acquire)) return;
  uint32_t id = ++next_id;
  hand_over((Job){.id = id, .kind = JOB_FLUSH});
  while (!take_marks(id) && !atomic_load_explicit(&gone, memory_order_acquire)) worker_sleep(&game_awake, worker_has_news, 0);
}

void io_worker_stop(void) {
  atomic_store_explicit(&stopping, 1, memory_order_release);
  // One at a time, so that whoever returns from here knows the thread is gone.
  static atomic_flag held_by_one = ATOMIC_FLAG_INIT;
  while (atomic_flag_test_and_set_explicit(&held_by_one, memory_order_acquire)) nanosleep(&(struct timespec){0, 1000000}, 0);
  Worker *mine = atomic_exchange(&worker, 0);
  if (mine) {
    worker_wake(&worker_awake);
    worker_join(mine);
    fprintf(stderr, "disc: worker done: %llu reads, %llu KiB, %llu KiB read ahead, %llu KiB of it used\n",
            (unsigned long long)atomic_load(&stat_reads), (unsigned long long)atomic_load(&stat_bytes) >> 10,
            (unsigned long long)atomic_load(&stat_ahead_bytes) >> 10, (unsigned long long)atomic_load(&stat_ahead_hits) >> 10);
  }
  atomic_flag_clear_explicit(&held_by_one, memory_order_release);
}

extern void (*interrupts_io_poll)(void);  // interrupts.c
extern int (*interrupts_io_busy)(void);
extern void (*dvd_settle)(void);          // devices.c
extern void (*gx_second_hook)(void);      // gx_draw.c

// The hooks are in place from the start; the words are read at the first request after a poll,
// when the platform has set them.
__attribute__((constructor)) static void place_hooks(void) {
  dvd_later = dvd_request_later;
  di_read_later = di_later;
  di_read_settle = di_settle;
  drive_eject_hook = before_eject;
  interrupts_io_poll = io_worker_poll;
  interrupts_io_busy = io_worker_busy;
  dvd_settle = io_worker_settle;
  gx_second_hook = io_worker_log_second;
}
