// The commands ring that isn't mapped twice (the Switch's, WII_RECOMP_GX_RING=copy elsewhere)
// and the pipe's fast path (WII_RECOMP_PIPE_FAST=1), through the real gx_fifo.c, on synthetic
// commands. `ring`: parse_wrapped on a small ring, a million random commands written in random
// pieces, read back the same as written. `pipe`: commands through the pipe's stores (cpu.h,
// inline with WII_RECOMP_PIPE_INLINE) and the game's register writes, in whichever mode the
// environment asks; prints what the chip read, the FIFO's memory and its registers as digests.
#define FIFO_STUBS_OWN_HW_WRITE
#define FIFO_STUBS_OWN_RECORD
#include "../../recomp/runtime/gx_fifo.c"
#include "../../recomp/runtime/gx_zones.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"
#include "fifo_stubs.h"
void raise_irq(int b) {}
void clear_irq(int b) {}
void gap_hit(const char *i, uint32_t d) {}
enum { VERTEX_BYTES = 7 };
uint32_t gx_vertices_size(int f, int c) { return (uint32_t)c * VERTEX_BYTES; }
int gx_read_vertices(const uint8_t *d, int f, int c, Vertex *o) { return c; }

// What the chip read: every command, in order, whole.
static uint8_t *seen;
static size_t seen_bytes, seen_room, seen_commands;
void gx_record_command(const uint8_t *b, uint32_t c) {
  if (seen_bytes + c > seen_room) {
    seen_room = (seen_bytes + c) * 2;
    seen = realloc(seen, seen_room);
  }
  memcpy(seen + seen_bytes, b, c);
  seen_bytes += c;
  seen_commands++;
}

static size_t pipe_calls, stores;  // Pipe stores that reached hw_write, and all of them.
void hw_write(uint32_t a, uint32_t v, int n) {  // As hardware.c's: the pipe, else a register.
  if (a - PIPE_FIRST <= PIPE_LAST - PIPE_FIRST) { pipe_calls++; graphics_pipe_write(v, n); return; }
  hw_registers_written++;
  if (!graphics_write(a, v, n)) hw_poke(a, v, n);
}

static uint64_t random_state = 0x9e3779b97f4a7c15ull;
static uint32_t next_random(void) {
  random_state ^= random_state << 13;
  random_state ^= random_state >> 7;
  random_state ^= random_state << 17;
  return (uint32_t)(random_state >> 11);
}

// One random command at `p`; returns its bytes. Kinds without side effects beyond gx's state.
static uint32_t make_command(uint8_t *p, uint32_t largest_draw) {
  switch (next_random() % 6) {
    case 0: p[0] = COMMAND_NOP; return 1;
    case 1: p[0] = COMMAND_BP; p[1] = 0xf3; for (int i = 2; i < 5; i++) p[i] = (uint8_t)next_random(); return 5;
    case 2: p[0] = COMMAND_CP; p[1] = 0x30 + next_random() % 8; for (int i = 2; i < 6; i++) p[i] = (uint8_t)next_random(); return 6;
    case 3: {
      uint32_t count = 1 + next_random() % 16;
      p[0] = COMMAND_XF; p[1] = 0; p[2] = (uint8_t)(count - 1); p[3] = 0; p[4] = (uint8_t)(next_random() % 0x40);
      for (uint32_t i = 0; i < count * 4; i++) p[5 + i] = (uint8_t)next_random();
      return 5 + count * 4;
    }
    default: {
      uint32_t count = next_random() % largest_draw;
      p[0] = (uint8_t)(COMMAND_DRAW | (next_random() % 8) << 3 | (next_random() % 8)); p[1] = (uint8_t)(count >> 8); p[2] = (uint8_t)count;
      for (uint32_t i = 0; i < count * VERTEX_BYTES; i++) p[3 + i] = (uint8_t)next_random();
      return 3 + count * VERTEX_BYTES;
    }
  }
}

// A small ring (not a power of two, so `%` and the end are both exercised), the writer adding
// random pieces, the reader taking whole commands: the same bytes, in the same commands.
static void ring_test(void) {
  enum { RING = 4093, COMMANDS = 1000000, LARGEST_DRAW = 300 };  // A draw up to 2,096 bytes: half the ring.
  static uint8_t small[RING];
  uint8_t *made = malloc((size_t)COMMANDS * 200 + 8192);
  size_t made_bytes = 0;
  uint32_t lengths_checked = 0;
  uint64_t written = 0, parsed = 0, crossed = 0, heads_crossed = 0;
  seen_bytes = seen_commands = 0;
  gx_recording = 1;
  size_t commands = 0;
  while (commands < COMMANDS || written < made_bytes || parsed < written) {
    // Write: a random piece of what's made, as room allows.
    if (commands < COMMANDS && made_bytes - written < 8192) {
      made_bytes += make_command(made + made_bytes, commands % 100 == 0 ? LARGEST_DRAW : 40);
      commands++;
    }
    uint64_t room = RING - (written - parsed), waiting = made_bytes - written;
    uint64_t piece = 1 + next_random() % 700;
    if (piece > room) piece = room;
    if (piece > waiting) piece = waiting;
    for (uint64_t i = 0; i < piece; i++) small[(written + i) % RING] = made[written + i];
    written += piece;
    // Read every whole command there.
    for (;;) {
      uint32_t at = (uint32_t)(parsed % RING), left = (uint32_t)(written - parsed);
      if (!left) break;
      uint32_t need = 0;
      if (left > RING - at) {
        uint8_t head[8];
        for (uint32_t i = 0; i < 8 && i < left; i++) head[i] = small[(at + i) % RING];
        need = command_bytes(head, left < 8 ? left : 8);
      }
      uint32_t used = parse_wrapped(small, RING, at, left);
      if (!used) break;
      if (at + used > RING) {
        crossed++;
        if (RING - at < 3) heads_crossed++;
        CHECK_EQ(used, need);
        lengths_checked++;
      }
      parsed += used;
    }
  }
  CHECK_EQ(seen_commands, COMMANDS);
  CHECK_EQ(seen_bytes, made_bytes);
  CHECK(seen_bytes == made_bytes && !memcmp(seen, made, made_bytes));
  CHECK(crossed > 1000);       // Commands did cross the end,
  CHECK(heads_crossed > 10);   // some with their first bytes split by it,
  CHECK(lengths_checked > 0);
  printf("ring: %zu commands, %llu bytes, %llu across the end (%llu split in the first three bytes)\n", seen_commands,
         (unsigned long long)made_bytes, (unsigned long long)crossed, (unsigned long long)heads_crossed);
  free(made);
}

// command_bytes agrees with parse_command for every kind, whole and short.
static void command_lengths(void) {
  uint8_t p[4096];
  for (int i = 0; i < 2000; i++) {
    uint32_t bytes = make_command(p, 300);
    CHECK_EQ(command_bytes(p, 8), bytes);
    CHECK_EQ(parse_command(p, bytes), bytes);
    CHECK_EQ(parse_command(p, bytes - 1), bytes == 1 ? 1 : 0);
  }
  const uint8_t list[] = {COMMAND_CALL_LIST}, indexed[] = {COMMAND_XF_INDEXED_A}, draw[] = {COMMAND_DRAW, 0}, xf[] = {COMMAND_XF, 0};
  CHECK_EQ(command_bytes(list, 1), 9);
  CHECK_EQ(command_bytes(indexed, 1), 5);
  CHECK_EQ(command_bytes(draw, 2), 0);  // The count isn't all there yet.
  CHECK_EQ(command_bytes(xf, 2), 0);
  CHECK_EQ(command_bytes(draw, 0), 0);
}

enum { BASE = 0x100000, END = BASE + 0x10000 - 4, OTHER = 0x140000, OTHER_END = OTHER + 0x8000 - 4 };
static size_t handed_saw;
static void count_parsed(void *argument) { (void)argument; handed_saw = seen_commands; }

static uint64_t fnv(const uint8_t *p, size_t n) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

// Stores of 1, 2 and 4 bytes, as the game's code makes them (wr8/16/32: cpu.h).
static void store(const uint8_t *p, int n) {
  stores++;
  uint32_t v = 0;
  for (int i = 0; i < n; i++) v = v << 8 | p[i];
  if (n == 4) wr32(PIPE_FIRST, v);
  else if (n == 2) wr16(PIPE_FIRST, v);
  else wr8(PIPE_FIRST, v);
}

static void write_register_pair(uint32_t low, uint32_t value) {
  hw_write(low, value & 0xffff, 2);
  hw_write(low + 2, value >> 16, 2);
}

// The game moves the FIFO (as GXSetGPFifo and GXSetCPUFifo do): reads off, both ends set, back on.
static void move_fifo(uint32_t base, uint32_t end) {
  hw_write(CP_CONTROL, CONTROL_LINK, 2);
  hw_write(PI_FIFO_BASE, base, 4);
  hw_write(PI_FIFO_END, end, 4);
  hw_write(PI_FIFO_WRITE, base, 4);
  write_register_pair(CP_FIFO_BASE, base);
  write_register_pair(CP_FIFO_END, end);
  write_register_pair(CP_FIFO_READ, base);
  write_register_pair(CP_FIFO_WRITE, base);
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
}

// The game points the pipe somewhere else for a while (GXRedirectWriteGatherPipe): the CPU's
// FIFO registers only, the chip's left alone. What it writes lands there, not in the chip.
enum { ASIDE = 0x180000 };
static void redirect_pipe(void) {
  uint32_t base = hw_peek(PI_FIFO_BASE, 4), end = hw_peek(PI_FIFO_END, 4), write = hw_peek(PI_FIFO_WRITE, 4);
  size_t before = seen_commands;
  hw_write(PI_FIFO_BASE, ASIDE, 4);
  hw_write(PI_FIFO_END, ASIDE + 0x1000 - 4, 4);
  hw_write(PI_FIFO_WRITE, ASIDE, 4);
  uint8_t *aside = host(0x80000000u | ASIDE);
  memset(aside, 0, 64);
  for (int i = 0; i < 16; i++, stores++) wr32(PIPE_FIRST, 0x61f30000u | (uint32_t)i);  // BP words, 64 bytes: two bursts.
  CHECK_EQ(hw_peek(PI_FIFO_WRITE, 4), ASIDE + 64);
  CHECK_EQ(aside[0], 0x61);
  CHECK_EQ(aside[63], 15);
  hw_write(PI_FIFO_BASE, base, 4);
  hw_write(PI_FIFO_END, end, 4);
  hw_write(PI_FIFO_WRITE, write, 4);
  gx_run_on_graphics(count_parsed, 0);
  CHECK_EQ(handed_saw, before);  // The chip read none of it.
}

// A breakpoint stops the chip on the game's thread exactly there, fast path or not.
static void breakpoint_test(void) {
  hw_write(PI_FIFO_BASE, BASE, 4);
  hw_write(PI_FIFO_END, END, 4);
  hw_write(PI_FIFO_WRITE, BASE + 0x200, 4);
  write_pair(CP_FIFO_BASE, BASE);
  write_pair(CP_FIFO_END, END);
  write_pair(CP_FIFO_READ, BASE + 0x200);
  write_pair(CP_FIFO_WRITE, BASE + 0x200);
  write_pair(CP_BREAKPOINT, BASE + 0x260);
  gx_recording = 1;
  seen_bytes = seen_commands = 0;
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);  // A first read with nothing there settles the mode.
  // Written while the chip doesn't read, then read in one go: the copy must stop at the breakpoint.
  hw_write(CP_CONTROL, CONTROL_LINK | CONTROL_BREAK_ENABLE, 2);
  for (int i = 0; i < 0x100; i++) wr8(PIPE_FIRST, COMMAND_NOP);
  CHECK_EQ(read_pair(CP_FIFO_READ), BASE + 0x200);
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK | CONTROL_BREAK_ENABLE, 2);
  CHECK_EQ(threaded, 0);
  CHECK_EQ(read_pair(CP_FIFO_READ), BASE + 0x260);
  CHECK(at_breakpoint);
  CHECK_EQ(seen_commands, 0x60);
  // A read position outside the FIFO (stale registers): one byte from there, then from the start, as the byte loop.
  uint8_t *memory = host(0x80000000u | BASE);
  memory[END + 4 + 0x20 - BASE] = 0xab;
  for (int i = 0; i < 0x40; i++) memory[i] = (uint8_t)i;
  stream_used = 0;
  uint32_t read = copy_fifo(END + 4 + 0x20, BASE + 0x40, BASE, END + 4, 0, 0);
  CHECK_EQ(read, BASE + 0x40);
  CHECK_EQ(stream_used, 0x41);
  CHECK_EQ(stream[0], 0xab);
  CHECK_EQ(stream[0x40], 0x3f);
  printf("breakpoint: fast %d, read %x\n", pipe_fast, read_pair(CP_FIFO_READ));
}

// The plain ring's writer splits a piece crossing the end (the pump hands whole bursts, so
// only an unaligned piece does).
static void ring_split_test(void) {
  ring_copies = 1;
  ring = calloc(RING_BYTES, 1);
  atomic_store(&ring_written, RING_BYTES - 5);
  atomic_store(&ring_parsed, RING_BYTES - 5);
  const uint8_t piece[13] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
  ring_add(piece, sizeof piece);
  CHECK(!memcmp(ring + RING_BYTES - 5, piece, 5));
  CHECK(!memcmp(ring, piece + 5, 8));
  CHECK_EQ(atomic_load(&ring_written), RING_BYTES + 8);
  free(ring);
  ring = 0;
  ring_copies = 0;
}

static void pipe_test(size_t total) {
  hw_write(PI_FIFO_BASE, BASE, 4);
  hw_write(PI_FIFO_END, END, 4);
  hw_write(PI_FIFO_WRITE, BASE, 4);
  write_pair(CP_FIFO_BASE, BASE);
  write_pair(CP_FIFO_END, END);
  write_pair(CP_FIFO_READ, BASE);
  write_pair(CP_FIFO_WRITE, BASE);
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
  gx_recording = 1;
  seen_bytes = seen_commands = 0;
  uint8_t *made = malloc(total + 65536);
  size_t made_bytes = 0, commands = 0, sent = 0;
  int handed_checks = 0;
  while (made_bytes < total) {
    made_bytes += make_command(made + made_bytes, commands % 500 == 0 ? 9000 : 60);  // Some 63 KB draws: whole FIFOs.
    commands++;
    // Send what's made, in random store sizes.
    while (sent < made_bytes) {
      int n = (int)(1u << (next_random() % 3));
      if (sent + (size_t)n > made_bytes) n = 1;
      store(made + sent, n);
      sent += (size_t)n;
    }
    // The game writes a register now and then (the same value: the FIFO stays as it is).
    if (commands % 3001 == 0) hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
    if (commands % 4999 == 0) hw_write(PI_FIFO_BASE, hw_peek(PI_FIFO_BASE, 4), 4);
    // A sync point: the bytes flushed with NOPs (as GXFlush), then work handed to the chip
    // runs after every command before it.
    if (commands % 7919 == 0) {
      while (gx_pipe.used) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; sent++; commands++; }
      gx_run_on_graphics(count_parsed, 0);
      CHECK_EQ(handed_saw, commands);
      handed_checks++;
      if (handed_checks % 4 == 1) redirect_pipe();
      if (handed_checks % 3 == 0) move_fifo(handed_checks % 2 ? OTHER : BASE, handed_checks % 2 ? OTHER_END : END);
    }
  }
  while (gx_pipe.used) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; commands++; }
  while (graphics_busy()) sched_yield();
  gx_run_on_graphics(count_parsed, 0);  // Also orders what the commands thread recorded before this thread reads it.
  CHECK_EQ(seen_commands, commands);
  CHECK(seen_bytes == made_bytes && !memcmp(seen, made, made_bytes));
  CHECK(handed_checks > (int)(total >> 23));
  printf("modes: threaded %d, plain ring %d, fast %d; bursts %zu fast %llu; stores %zu through hw_write %zu\n", threaded,
         ring_copies, pipe_fast, made_bytes / BURST_BYTES, (unsigned long long)fast_bursts, stores, pipe_calls);
  printf("pipe: %zu commands, %zu bytes, read %llx, fifo %llx, "
         "registers %x %x %x\n", seen_commands, made_bytes,
         (unsigned long long)fnv(seen, seen_bytes), (unsigned long long)fnv(host(0x80000000u | BASE), OTHER_END + 4 - BASE),
         hw_peek(PI_FIFO_WRITE, 4), read_pair(CP_FIFO_READ), read_pair(CP_FIFO_WRITE));
  free(made);
}

int main(int count, char **arguments) {
  memory_start();
  static const GxBackend none = {.name = "none"};
  gx_backend = &none;  // The commands thread asks it for held pictures.
  const char *what = count > 1 ? arguments[1] : "ring";
  if (!strcmp(what, "ring")) {
    command_lengths();
    ring_test();
    ring_split_test();
  } else if (!strcmp(what, "breakpoint")) {
    breakpoint_test();
  } else {
    pipe_test(count > 2 ? (size_t)atol(arguments[2]) : 40u << 20);
  }
  return finish();
}
