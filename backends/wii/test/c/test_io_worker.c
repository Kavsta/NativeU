// Disc reads on the I/O worker (io_worker.c) through the real /dev/di (ios.c, dvd.c), the
// GameCube's drive registers (di.c), drive.c and disc_pack.c. What the program sees is printed,
// so a run with NX_WII_ASYNC_IO=1 can be compared with one without; what must hold only while a
// read is out is checked here.
//   test_io_worker <seed> <disc> <second disc> <bytes in a disc>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include "harness.h"
#include "disc_pack.h"
#include "drive.h"
#include "hardware.h"
#include "io_worker.h"
#include "ios.h"

int gamecube_mode;
static pthread_t game;
static unsigned interrupts, crossings;
static int line_up;
static void on_game_thread(void) { if (!pthread_equal(pthread_self(), game)) crossings++; }
uint32_t hw_read(uint32_t a, int n) { return 0; }
void hw_write(uint32_t a, uint32_t v, int n) {}
void raise_irq(int bit) { on_game_thread(); if (!line_up) interrupts++; line_up = 1; }
void clear_irq(int bit) { on_game_thread(); line_up = 0; }
int irq_pending(void) { return line_up; }
int ios_find_device(const char *path) { return strcmp(path, "/dev/di") ? -1 : 0; }
const char *ios_device_name(int device) { return "/dev/di"; }
int ios_device_request(int device, uint32_t command, uint32_t request) { return dvd_request(command, request); }
// interrupts.c's and devices.c's, which this test stands in for: io_worker.c places its functions in them.
void (*interrupts_io_poll)(void);
int (*interrupts_io_busy)(void);
void (*dvd_settle)(void);
void (*gx_second_hook)(void);  // gx_draw.c's: the once-a-second line's hook (the disc pack's counters).
void ios_device_closed(int device) { io_worker_settle(); }
int files_open(const char *path, uint32_t mode) { return FS_ENOENT; }
void files_close(int id) {}
const char *files_name(int id) { return "?"; }
int files_request(int id, uint32_t command, uint32_t request) { return 0; }
void ios_trace(const char *device, uint32_t command, uint32_t request, int result) {}
int ios_trace_all(void) { return 0; }
int console_setting(const char *name, char *out, size_t limit) { return 0; }
void console_eject(void) { drive_eject(); }
void stage_add(int stage, uint64_t ticks) {}
uint64_t time_base(void) { return 0; }
int ipc_read(uint32_t address, uint32_t *value);
int ipc_write(uint32_t address, uint32_t value);
void ipc_update(void);
int di_read(uint32_t address, uint32_t *value);
int di_write(uint32_t address, uint32_t value);
void gap_hit(const char *id, uint32_t detail) {}
void gap_note(const char *id, uint32_t detail) {}

// A slow card whose bytes in [bad_from, bad_to) can't be read, and which counts who reads it.
static _Atomic uint64_t bad_from, bad_to;
static _Atomic unsigned slow_us, reads_by_game, reads_by_worker;
static size_t card(void *file, uint64_t at, void *into, size_t bytes) {
  atomic_fetch_add(pthread_equal(pthread_self(), game) ? &reads_by_game : &reads_by_worker, 1);
  unsigned wait = atomic_load(&slow_us);
  if (wait) nanosleep(&(struct timespec){0, (long)((at * 2654435761u >> 7) % wait) * 1000}, 0);
  if (at < atomic_load(&bad_to) && at + bytes > atomic_load(&bad_from)) return 0;
  if (fseeko(file, (off_t)at, SEEK_SET)) return 0;
  return fread(into, 1, bytes, file);
}

enum { READ = 0x71, REQUESTS_AT = 0x80001000u, INPUTS_AT = 0x80002000u, MEMORY_AT = 0x80100000u, ROOM = 0x200000, NAME_AT = 0x80000f00u };
enum { MESSAGE = 0xcd000000u, CONTROL = 0xcd000004u, REPLY = 0xcd000008u, SEND = 1, ACK = 2, TAKEN = 4, ENABLED = 0x30 };
static uint32_t seed;
static uint32_t any(uint32_t below) {
  seed = seed * 1664525u + 1013904223u;
  return (uint32_t)((uint64_t)(seed >> 4) * below >> 28);
}
static uint32_t sum(uint32_t address, uint32_t bytes) {
  uint32_t hash = 2166136261u;
  for (const uint8_t *at = host(address), *end = at + bytes; at < end; at++) hash = (hash ^ *at) * 16777619u;
  return hash;
}

static int drive_file;
static uint32_t request_at(int i) { return REQUESTS_AT + (uint32_t)i * 0x40; }
static void send(uint32_t request) {
  ipc_write(MESSAGE, request & 0x7fffffff);
  ipc_write(CONTROL, SEND | ENABLED);
  ipc_write(CONTROL, ACK | ENABLED);
}
static uint32_t next_reply(void) {  // The request answered, or 0 for none yet.
  uint32_t value = 0, request;
  io_worker_poll();
  ipc_update();
  ipc_read(CONTROL, &value);
  if (!(value & 4)) return 0;
  ipc_read(REPLY, &request);
  ipc_write(CONTROL, TAKEN | ENABLED);
  return request | 0x80000000u;
}
static uint32_t wait_reply(void) {
  uint32_t request;
  while (!(request = next_reply())) nanosleep(&(struct timespec){0, 20000}, 0);
  return request;
}
static void make(int i, uint32_t code, uint32_t bytes, uint64_t offset, uint32_t out, uint32_t out_bytes) {
  uint32_t request = request_at(i), input = INPUTS_AT + (uint32_t)i * 0x20;
  memset(host(request), 0, 0x40);
  wr32(input, code << 24), wr32(input + 4, bytes), wr32(input + 8, (uint32_t)(offset >> 2));
  wr32(request, IOS_IOCTL), wr32(request + 8, (uint32_t)drive_file), wr32(request + 12, code), wr32(request + 16, input & 0x7fffffff);
  wr32(request + 20, 0x20), wr32(request + 24, out & 0x7fffffff), wr32(request + 28, out_bytes);
}

// Bursts of requests, most of them reads: in order through a stretch, anywhere, off the end of
// memory, over gaps between files, over each other, and small commands between them.
static void bursts(int rounds, uint64_t disc_bytes) {
  static uint64_t stream;
  for (int round = 0; round < rounds; round++) {
    enum { MOST = 4 };
    int count = 1 + (int)any(MOST), apart = any(2);  // Each to memory of its own, or anywhere, over each other.
    uint32_t at[MOST], size[MOST];
    for (int i = 0; i < count; i++) {
      uint32_t kind = any(10), bytes = (1 + any(any(4) ? 0x40 : 0x4000)) * 32, out = MEMORY_AT + any((ROOM - 0x80000) / 32) * 32;
      if (bytes > 0x80000) bytes = 0x80000;
      if (stream + bytes > disc_bytes) stream = any((uint32_t)(disc_bytes / 2)) & ~3ull;
      if (apart) out = MEMORY_AT + (uint32_t)i * 0x80000;
      uint64_t offset = kind < 6 ? stream : any((uint32_t)disc_bytes) & ~3u;
      if (kind == 9) {
        static const uint32_t codes[] = {0x12, 0x70, 0x7a, 0x86, 0x88, 0x8a, 0x95, 0xab, 0xe0, 0xda};
        make(i, codes[any(10)], 0, 0, out, bytes = 0x40);
      } else if (kind == 8) {
        make(i, READ, any(2) ? 0 : 0x4000, offset, any(2) ? 0x817ff000u : 0x9ffff000u, 0);  // Nothing, or past the end.
        bytes = 0;
      } else {
        make(i, READ, bytes, offset, out, bytes);
        if (kind < 6) stream += bytes;
      }
      at[i] = out, size[i] = bytes;
    }
    for (int i = 0; i < count; i++) {
      send(request_at(i));
      if (any(3) == 0) nanosleep(&(struct timespec){0, any(200) * 1000}, 0);  // Time to read ahead, or not.
    }
    for (int answered = 0; answered < count; answered++) {
      uint32_t request = wait_reply();
      int i = (int)((request - REQUESTS_AT) / 0x40);
      printf("%d.%d %x %x %x %x\n", round, i, rd32(request), rd32(request + 4), rd32(request + 8), apart && size[i] ? sum(at[i], size[i]) : 0);
    }
    printf("%x\n", sum(MEMORY_AT, ROOM));  // All of it: the last to write a place is the last asked.
    CHECK(!io_worker_busy());
    CHECK(!next_reply());
  }
}

static uint32_t di(uint32_t at) { uint32_t value = 0; CHECK(di_read(0xcc006000u + at, &value)); return value; }
static void di_start_read(uint64_t offset, uint32_t bytes, uint32_t out) {
  di_write(0xcc006008u, 0xa8000000u), di_write(0xcc00600cu, (uint32_t)(offset >> 2)), di_write(0xcc006010u, bytes);
  di_write(0xcc006014u, out & 0x03ffffff), di_write(0xcc006018u, bytes);
  di_write(0xcc00601cu, 3);
}
static void registers(int rounds, uint64_t disc_bytes, int later) {
  enum { START = 1, DONE = 1 << 4, FAILED = 1 << 2 };
  gamecube_mode = 1;
  di_write(0xcc006000u, 1u << 3 | 1u << 1);
  for (int round = 0; round < rounds; round++) {
    uint32_t bytes = (1 + any(0x800)) * 32, out = round % 7 == 6 ? 0x817ffc00u : MEMORY_AT + any(0x8000) * 32;
    uint64_t offset = any((uint32_t)(disc_bytes / 2)) & ~3u;
    di_start_read(offset, bytes, out);
    if (io_worker_busy()) {  // As a drive that's reading: the bit set, nothing moved, no interrupt, however often it's read.
      CHECK(later);
      for (int i = 0; i < 50; i++) {
        CHECK_EQ(di(0x1c) & START, START);
        CHECK_EQ(di(0) & (DONE | FAILED), 0);
        CHECK_EQ(di(0x14), out & 0x03ffffff);
        CHECK_EQ(di(0x18), bytes);
        CHECK(!line_up);
      }
    }
    if (round % 5 == 4) di_write(0xcc006020u, 0);  // Touching the drive's registers waits for it.
    while (di(0x1c) & START) io_worker_poll();
    CHECK(line_up);
    printf("di %d: %x %x %x %x %x\n", round, di(0), di(0x14), di(0x18), di(0x1c), rd32(out));
    if (di(0) & DONE) printf("%x\n", sum(out, bytes));
    di_write(0xcc006000u, DONE | FAILED | 1u << 3 | 1u << 1);
    CHECK(!line_up);
    di_write(0xcc006008u, 0xe0000000u), di_write(0xcc00601cu, 1);  // The error, asked for.
    printf("error %x\n", di(0x20));
    di_write(0xcc006000u, DONE | FAILED | 1u << 3 | 1u << 1);
  }
  gamecube_mode = 0;
}

static void read_one(const char *what, int i, uint32_t bytes, uint64_t offset) {
  memset(host(MEMORY_AT), 0xee, bytes);
  make(i, READ, bytes, offset, MEMORY_AT, bytes);
  send(request_at(i));
  (void)what;
}
static void answer_one(const char *what, uint32_t bytes) {
  uint32_t request = wait_reply();
  printf("%s: %x %x\n", what, rd32(request + 4), sum(MEMORY_AT, bytes));
  CHECK(!next_reply());
}

static void *stop_too(void *unused) { io_worker_stop(); return 0; }

static _Atomic int stats_done;
static void *read_counters(void *unused) {  // As the log line does from the commands thread, while discs come and go.
  while (!atomic_load(&stats_done)) {
    if (gx_second_hook) gx_second_hook();
    DiscPackStats s;
    drive_pack_stats(&s);
    nanosleep(&(struct timespec){0, 200000}, 0);
  }
  return 0;
}

int main(int count, char **arguments) {
  memory_start();
  pthread_t counters;
  int counting = getenv("TEST_COUNTERS_THREAD") != 0;
  if (counting) pthread_create(&counters, 0, read_counters, 0);
  game = pthread_self();
  seed = (uint32_t)atoi(arguments[1]);
  uint64_t disc_bytes = strtoull(arguments[4], 0, 0);
  const char *word = getenv("NX_WII_ASYNC_IO");
  int later = word && !strcmp(word, "1");
  disc_pack_set_reader(card);
  CHECK(drive_insert(arguments[2]));
  strcpy((char *)host(NAME_AT), "/dev/di");
  memset(host(REQUESTS_AT), 0, 0x40);
  wr32(REQUESTS_AT, IOS_OPEN), wr32(REQUESTS_AT + 12, NAME_AT & 0x7fffffff);

  // Before anything has polled, a read is done at once: a program that never does is never left waiting.
  drive_file = 3;
  make(1, READ, 0x100, 0, MEMORY_AT, 0x100);
  CHECK_EQ(dvd_request(IOS_IOCTL, request_at(1)), 1);
  CHECK(!io_worker_busy());

  send(REQUESTS_AT);
  uint32_t opened = wait_reply();
  drive_file = (int)rd32(opened + 4);
  CHECK(drive_file >= 3);

  atomic_store(&slow_us, 300);
  bursts(120, disc_bytes);
  registers(40, disc_bytes, later);
  if (later) CHECK(atomic_load(&reads_by_worker) > 50);
  else CHECK_EQ(atomic_load(&reads_by_worker), 0);

  // A stretch of the card that can't be read: the same answers, whoever finds it.
  // (The disc put in again, so nothing of it was read ahead while it still could be.)
  CHECK(drive_insert(arguments[2]));
  atomic_store(&bad_from, disc_bytes / 3), atomic_store(&bad_to, disc_bytes / 3 + 0x100);
  for (int i = 0; i < 24; i++) {
    uint64_t offset = disc_bytes / 3 / 0x20000 * 0x20000 + (uint64_t)i * 0x4000;  // The pack has the files a little earlier than the disc.
    make(1, READ, 0x4000, offset, MEMORY_AT, 0x4000);
    send(request_at(1));
    uint32_t request = wait_reply(), result = rd32(request + 4);
    printf("bad %d: %x %x\n", i, result, result == 1 ? sum(MEMORY_AT, 0x4000) : 0);
  }
  atomic_store(&bad_to, 0);
  atomic_store(&slow_us, 3000);

  // The disc changed while a read is out: that read is of the old one. The next is of the new,
  // though the worker had read on in the old.
  for (int i = 0; i < 6; i++) {
    uint64_t stream = 0x20000 + (uint64_t)i * 0x8000;
    read_one("in order", 1, 0x8000, stream), answer_one("in order", 0x8000);
    read_one("in order", 1, 0x8000, stream + 0x8000), answer_one("in order", 0x8000);
    nanosleep(&(struct timespec){0, 5000000}, 0);
    read_one("ejected", 1, 0x40000, stream + 0x10000);
    if (i % 2) drive_eject();
    else CHECK(drive_insert(arguments[i % 4 ? 2 : 3]));
    answer_one("ejected", 0x40000);
    read_one("after", 1, 0x8000, stream + 0x10000), answer_one("after", 0x8000);
    CHECK(drive_insert(arguments[i % 4 ? 2 : 3]));
    read_one("changed", 1, 0x8000, stream + 0x18000), answer_one("changed", 0x8000);
  }

  // The same with a second read waiting behind it: it was asked of the old disc too.
  for (int i = 0; i < 4; i++) {
    read_one("ejected", 1, 0x40000, 0x20000);
    make(2, READ, 0x8000, 0x90000, MEMORY_AT + 0x40000, 0x8000);
    send(request_at(2));
    if (i % 2) drive_eject();
    else CHECK(drive_insert(arguments[i ? 2 : 3]));
    CHECK_EQ(wait_reply(), request_at(1));
    CHECK_EQ(wait_reply(), request_at(2));
    printf("both ejected: %x %x %x\n", rd32(request_at(1) + 4), rd32(request_at(2) + 4), sum(MEMORY_AT, 0x48000));
    CHECK(drive_insert(arguments[2]));
  }
  // And under the GameCube's registers.
  gamecube_mode = 1;
  di_write(0xcc006000u, 1u << 3 | 1u << 1);
  di_start_read(0x20000, 0x40000, MEMORY_AT);
  drive_eject();
  while (di(0x1c) & 1) io_worker_poll();
  printf("ejected, registers: %x %x %d\n", di(0) & 0x14, sum(MEMORY_AT, 0x40000), line_up);
  di_write(0xcc006000u, 1u << 4 | 1u << 2 | 1u << 3 | 1u << 1);
  gamecube_mode = 0;
  CHECK(drive_insert(arguments[2]));

  // Closing the drive's handle answers what it was asked first.
  read_one("closed", 1, 0x40000, 0x30000);
  memset(host(request_at(2)), 0, 0x40), wr32(request_at(2), IOS_CLOSE), wr32(request_at(2) + 8, (uint32_t)drive_file);
  send(request_at(2));
  CHECK_EQ(wait_reply(), request_at(1));
  printf("closed: %x\n", sum(MEMORY_AT, 0x40000));
  CHECK_EQ(wait_reply(), request_at(2));
  send((memset(host(REQUESTS_AT), 0, 0x40), wr32(REQUESTS_AT, IOS_OPEN), wr32(REQUESTS_AT + 12, NAME_AT & 0x7fffffff), REQUESTS_AT));
  wait_reply();

  // The worker stopped with a read out and one behind it: both are still answered, right, and so is all that follows.
  read_one("stopped", 1, 0x180000, 0x20000);
  make(2, READ, 0x8000, 0x40000, MEMORY_AT + 0x180000, 0x8000);
  send(request_at(2));
  pthread_t other;  // Two ways out at once, one of them while the game's thread waits for the read.
  pthread_create(&other, 0, stop_too, 0);
  io_worker_stop();
  CHECK(atomic_load(&reads_by_worker) == (nanosleep(&(struct timespec){0, 5000000}, 0), atomic_load(&reads_by_worker)));
  pthread_join(other, 0);
  unsigned before = atomic_load(&reads_by_worker);
  CHECK_EQ(wait_reply(), request_at(1));
  printf("stopped: %x %x\n", rd32(request_at(1) + 4), sum(MEMORY_AT, 0x180000));
  CHECK_EQ(wait_reply(), request_at(2));
  printf("behind it: %x %x\n", rd32(request_at(2) + 4), sum(MEMORY_AT + 0x180000, 0x8000));
  atomic_store(&slow_us, 0);
  bursts(20, disc_bytes);
  drive_eject();
  CHECK_EQ(atomic_load(&reads_by_worker), before);

  CHECK_EQ(crossings, 0);
  if (counting) atomic_store(&stats_done, 1), pthread_join(counters, 0);
  printf("interrupts %u\n", interrupts);
  return finish();
}
