// The commands ring that isn't mapped twice (the Switch's, WII_RECOMP_GX_RING=copy elsewhere)
// and the pipe's fast path (WII_RECOMP_PIPE_FAST=1), through the real gx_fifo.c, on synthetic
// commands. `ring`: parse_wrapped on a small ring, a million random commands written in random
// pieces, read back the same as written. `pipe`: commands through the pipe's stores (cpu.h,
// inline with WII_RECOMP_PIPE_INLINE) and the game's register writes, in whichever mode the
// environment asks; prints what the chip read, the FIFO's memory and its registers as digests.
// `handover`: work handed to the commands thread while it stands after each of its atomic loads in turn.
#define FIFO_STUBS_OWN_HW_WRITE
#define FIFO_STUBS_OWN_RECORD
#define FIFO_STUBS_OWN_POKES
// Every atomic load gx_fifo.c makes, seen just after it (`handover` stops the commands thread there).
#include <stdatomic.h>
static _Atomic int stop_after = -1;  // Loads of the commands thread's still to let by; -1: it never stops.
static void load_made(const volatile void *from);
#undef atomic_load_explicit
#undef atomic_load
#define atomic_load_explicit(from, order) ({ __typeof__(__c11_atomic_load(from, order)) value_loaded = __c11_atomic_load(from, order); \
  if (__c11_atomic_load(&stop_after, __ATOMIC_RELAXED) >= 0) load_made(from); value_loaded; })
#define atomic_load(from) atomic_load_explicit(from, __ATOMIC_SEQ_CST)
#include "../../recomp/runtime/gx_fifo.c"
#include "../../recomp/runtime/gx_zones.c"
#include "../../recomp/runtime/timeline.c"
#include "../../recomp/runtime/dff.c"
#include "../harness.h"
#include "fifo_stubs.h"
void raise_irq(int b) {}
void clear_irq(int b) {}
void gap_hit(const char *i, uint32_t d) {}
enum { VERTEX_BYTES = 7 };
// A recording's draws take their real sizes, from its vertex formats (gx_vertex.c's vertex_bytes, written out
// again here as that file can't be built beside these stubs); made-up commands take VERTEX_BYTES a vertex.
static int real_sizes;
static uint32_t field(uint32_t v, int low, int count) { return (v >> low) & ((1u << count) - 1); }
static uint32_t kind_bytes(uint32_t kind, uint32_t direct) { return kind == 1 ? direct : kind == 2 ? 1 : kind == 3 ? 2 : 0; }
static uint32_t component(uint32_t type) { return type == 4 ? 4 : type >= 2 ? 2 : 1; }
static uint32_t recorded_vertex_bytes(int v) {
  uint32_t low = gx.cp[0x50], high = gx.cp[0x60], a = gx.cp[0x70 + v], b = gx.cp[0x80 + v], c = gx.cp[0x90 + v];
  static const uint32_t color_sizes[] = {2, 3, 4, 2, 3, 4};
  static const struct { int word, count, type; } layout[8] = {{0, 21, 22}, {1, 0, 1}, {1, 9, 10}, {1, 18, 19}, {1, 27, 28}, {2, 5, 6}, {2, 14, 15}, {2, 23, 24}};
  const uint32_t words[3] = {a, b, c};
  uint32_t size = low & 1, normal = field(low, 11, 2), normal_components = field(a, 9, 1) ? 9 : 3;
  for (int i = 0; i < 8; i++) size += field(low, 1 + i, 1);
  size += kind_bytes(field(low, 9, 2), (field(a, 0, 1) ? 3 : 2) * component(field(a, 1, 3)));
  size += kind_bytes(normal, normal_components * component(field(a, 10, 3))) *
          (field(a, 31, 1) && normal_components == 9 && normal >= 2 ? 3 : 1);
  for (int i = 0; i < 2; i++) {
    uint32_t type = field(a, i ? 18 : 14, 3);
    size += kind_bytes(field(low, i ? 15 : 13, 2), color_sizes[type > 5 ? 0 : type]);
  }
  for (int i = 0; i < 8; i++) {
    uint32_t word = words[layout[i].word];
    size += kind_bytes(field(high, i * 2, 2), (field(word, layout[i].count, 1) ? 2 : 1) * component(field(word, layout[i].type, 3)));
  }
  return size;
}
uint32_t gx_vertices_size(int f, int c) { return (real_sizes ? recorded_vertex_bytes(f & 7) : VERTEX_BYTES) * (uint32_t)c; }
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
// EFB pokes (gx_efb.c): sent before the pipe's next byte. Each records how many stores came before it.
static size_t pokes_raised_at = (size_t)-1, poke_misses, pokes_sent;
void gx_efb_send_pokes(void) {
  if (!gx_efb_pokes_waiting) return;
  gx_efb_pokes_waiting = 0;
  pokes_sent++;
  if (stores - pokes_raised_at > 1) poke_misses++;  // By the next register write, or in the next store.
}
void hw_write(uint32_t a, uint32_t v, int n) {  // As hardware.c's: the pipe, else a register.
  if (a - PIPE_FIRST <= PIPE_LAST - PIPE_FIRST) { pipe_calls++; graphics_pipe_write(v, n); return; }
  if (gx_linear_active) gx_linear_settle(1);
  hw_registers_written++;
  if (gx_efb_pokes_waiting) gx_efb_send_pokes();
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

// FIFOs off any power of two in place and size, as the SDK's are (a mistake in the turn-over sums shows).
enum { BASE = 0x1003a0, END = BASE + 0xfe60 - 4, OTHER = 0x140ae0, OTHER_END = OTHER + 0x7f20 - 4 };
static size_t handed_saw;
static void count_parsed(void *argument) { (void)argument; handed_saw = seen_commands; }

static uint64_t fnv(const uint8_t *p, size_t n) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

// Stores of 1, 2 and 4 bytes, as the game's code makes them (wr8/16/32: cpu.h).
static void store(const uint8_t *p, int n) {
  // The linear pipe shows the chip at least every block (WII_RECOMP_PIPE_LINEAR_BLOCK).
  if (gx_linear_active && stores % 97 == 0) CHECK(gx_linear_unshown() <= lin.block + BURST_BYTES);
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
static uint32_t game_peek(uint32_t a, int n) {  // A register read as the game makes it (hardware.c's hw_read settles first).
  if (gx_linear_active) {
    gx_linear_settle(0);
    CHECK_EQ(gx_linear_unshown(), (uint64_t)gx_pipe_part_bytes());  // Every whole burst shown at a register read.
  }
  return hw_peek(a, n);
}
// The game raises EFB pokes (a write to the picture's memory: hardware.c leaves the linear pipe first).
static void raise_pokes(void) {
  if (gx_linear_active) gx_linear_settle(1);
  gx_efb_pokes_waiting = 1;
  pokes_raised_at = stores;
}
// A WPAR write with a part burst in the pipe: those bytes are dropped (GXBeginDisplayList's reset).
static void reset_with_part(void) {
  int junk = 1 + (int)(next_random() % 31);
  for (int i = 0; i < junk; i++) { uint8_t nop = COMMAND_NOP; store(&nop, 1); }  // Never reaches the chip.
  graphics_pipe_reset();
  CHECK_EQ(gx_pipe_part_bytes(), 0);
}
static void redirect_pipe(void) {
  if (gx_linear_active) gx_linear_settle(0);
  uint32_t base = hw_peek(PI_FIFO_BASE, 4), end = hw_peek(PI_FIFO_END, 4), write = hw_peek(PI_FIFO_WRITE, 4);
  size_t before = seen_commands;
  hw_write(PI_FIFO_BASE, ASIDE, 4);
  hw_write(PI_FIFO_END, ASIDE + 0x1000 - 4, 4);
  hw_write(PI_FIFO_WRITE, ASIDE, 4);
  uint8_t *aside = host(0x80000000u | ASIDE);
  memset(aside, 0, 64);
  for (int i = 0; i < 16; i++, stores++) wr32(PIPE_FIRST, 0x61f30000u | (uint32_t)i);  // BP words, 64 bytes: two bursts.
  CHECK_EQ(game_peek(PI_FIFO_WRITE, 4), ASIDE + 64);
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

// Work handed over at every point of the commands thread's turn: the thread stops after its Nth atomic load
// (counted from a turn's first, of ring_written), the game sends commands and hands work over, and the thread
// goes on only once the work waits. Whatever the thread had looked at by then, the work comes after every whole
// command sent before it (gx_run_on_graphics), without waiting for the rest of a part of one; and work that's
// soon doesn't wait for them all (gx_run_on_graphics_soon).
static _Atomic int stopped;
static void load_made(const volatile void *from) {
  static int counting;  // The commands thread's alone.
  if (!on_commands_thread || (!counting && from != &ring_written)) return;
  counting = 1;
  if (atomic_fetch_sub(&stop_after, 1) > 0) return;
  counting = 0;
  atomic_store(&stopped, 1);
  while (!__c11_atomic_load(&handed_waiting, __ATOMIC_ACQUIRE)) sched_yield();
}
static void stop_commands_thread(int loads) {
  while (graphics_busy()) sched_yield();
  atomic_store(&stopped, 0);
  atomic_store(&stop_after, loads);
  while (!__c11_atomic_load(&stopped, __ATOMIC_ACQUIRE)) sched_yield();
}
static void store_bytes(uint8_t value, int count) { for (int i = 0; i < count; i++) store(&value, 1); }
static void handover_test(void) {
  enum { ROUNDS = 20, LOADS = 16, BYTES = 2 * BURST_BYTES };  // 16 loads: several turns with nothing to read.
  move_fifo(BASE, END);
  gx_recording = 1;
  seen_bytes = seen_commands = 0;
  size_t commands = BYTES, early = 0, late = 0;
  store_bytes(COMMAND_NOP, BYTES);
  CHECK_EQ(threaded, 1);
  if (threaded != 1) return;  // No thread to stop.
  for (int round = 0; round < ROUNDS; round++) {
    for (int loads = 0; loads < LOADS; loads++) {
      stop_commands_thread(loads);
      store_bytes(COMMAND_NOP, BYTES);
      commands += BYTES;
      gx_run_on_graphics(count_parsed, 0);
      early += handed_saw != commands;
      // The last command's first byte alone: the work doesn't wait for the rest, which comes after it.
      stop_commands_thread(loads);
      store_bytes(COMMAND_NOP, BYTES - 1);
      store_bytes(COMMAND_BP, 1);
      commands += BYTES - 1;
      gx_run_on_graphics(count_parsed, 0);
      early += handed_saw != commands;
      store_bytes(0xf3, 1);
      store_bytes(0, 3);
      store_bytes(COMMAND_NOP, BYTES - 4);
      commands += 1 + BYTES - 4;
      stop_commands_thread(loads);
      store_bytes(COMMAND_NOP, BYTES);
      commands += BYTES;
      gx_run_on_graphics_soon(count_parsed, 0);
      late += handed_saw >= commands;
    }
  }
  gx_run_on_graphics(count_parsed, 0);
  CHECK_EQ(handed_saw, commands);
  CHECK_EQ(early, 0);
  CHECK_EQ(late, 0);
  printf("handover: %d stops, early %zu, late %zu\n", ROUNDS * LOADS * 3, early, late);
}

static uint64_t sync_digest;
static size_t syncs, poll_shows;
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
    if (commands % 3001 == 0) {
      hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
      // After a register write: the FIFO's memory and every position as the game would read them.
      sync_digest = sync_digest * 31 + fnv(host(0x80000000u | BASE), OTHER_END + 4 - BASE);
      sync_digest = sync_digest * 31 + game_peek(PI_FIFO_WRITE, 4) + read_pair(CP_FIFO_READ) * 7ull + read_pair(CP_FIFO_WRITE) * 13ull;
      syncs++;
    }
    if (commands % 577 == 0) {  // A register read (as the SDK's GXGetFifoPtrs), then the FIFO's memory as the game reads it.
      sync_digest = sync_digest * 31 + game_peek(PI_FIFO_WRITE, 4) + read_pair(CP_FIFO_READ) * 7ull + read_pair(CP_FIFO_WRITE) * 13ull;
      sync_digest = sync_digest * 31 + fnv(host(0x80000000u | BASE), OTHER_END + 4 - BASE);
      syncs++;
    }
    if (commands % 4999 == 0) hw_write(PI_FIFO_BASE, hw_peek(PI_FIFO_BASE, 4), 4);
    // A draw-done token flushed (padded to whole bursts, short of a block), then the game spins on a memory
    // flag: only interrupt checks (poll_interrupts -> graphics_update; on SWHD code the ticker's cpu.preempt
    // every 250 us), no register access, no idle. One check must show every whole burst, or the token never
    // reaches the chip (the old PIPE_BLOCK stall's shape).
    if (commands % 1013 == 0) {
      while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; sent++; commands++; }
      graphics_update();
      CHECK_EQ(gx_linear_unshown(), 0);
      CHECK_EQ(atomic_load(&ring_written), ring_head + (gx_linear_active && gx_pipe.lin_at ? (uint64_t)(gx_pipe.lin_at - lin.origin) : 0));
      poll_shows++;
    }
    // A sync point: the bytes flushed with NOPs (as GXFlush), then work handed to the chip
    // runs after every command before it.
    if (commands % 7919 == 0) {
      while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; sent++; commands++; }
      gx_run_on_graphics(count_parsed, 0);
      CHECK_EQ(handed_saw, commands);
      handed_checks++;
      if (handed_checks % 2 == 0) reset_with_part();
      if (handed_checks % 5 == 2) raise_pokes();
      if (handed_checks % 4 == 1) redirect_pipe();
      if (handed_checks % 3 == 0) move_fifo(handed_checks % 2 ? OTHER : BASE, handed_checks % 2 ? OTHER_END : END);
    }
  }
  while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; commands++; }
  if (gx_linear_active) gx_linear_settle(1);  // The game's next register access: memory and registers up to date.
  while (graphics_busy()) sched_yield();
  gx_run_on_graphics(count_parsed, 0);  // Also orders what the commands thread recorded before this thread reads it.
  CHECK_EQ(seen_commands, commands);
  CHECK(seen_bytes == made_bytes && !memcmp(seen, made, made_bytes));
  CHECK(handed_checks > (int)(total >> 23));
  CHECK_EQ(poke_misses, 0);
  printf("linear: entries %llu leaves %llu; %zu shown by an interrupt check alone\n", (unsigned long long)lin.entries,
         (unsigned long long)lin.leaves, poll_shows);
  printf("pokes: %zu sent\n", pokes_sent);
  printf("modes: threaded %d, plain ring %d, fast %d; bursts %zu fast %llu; stores %zu through hw_write %zu\n", threaded,
         ring_copies, pipe_fast, made_bytes / BURST_BYTES, (unsigned long long)fast_bursts, stores, pipe_calls);
  printf("pipe: %zu commands, %zu bytes, %zu syncs %llx, read %llx, fifo %llx, "
         "registers %x %x %x\n", seen_commands, made_bytes, syncs, (unsigned long long)sync_digest,
         (unsigned long long)fnv(seen, seen_bytes), (unsigned long long)fnv(host(0x80000000u | BASE), OTHER_END + 4 - BASE),
         hw_peek(PI_FIFO_WRITE, 4), read_pair(CP_FIFO_READ), read_pair(CP_FIFO_WRITE));
  free(made);
}

// A recorded stream (a Dolphin FIFO recording's frames, recomp/runtime/dff.c): its bytes through the pipe's
// stores in random sizes, with register reads and writes between, as pipe_test. The test's command lengths
// (VERTEX_BYTES) aren't the recording's, so the chip reads them as other commands, the same way in every mode:
// what counts is that every mode reads the same, leaves the same FIFO and shows the same registers.
static void recorded_test(const char *path, int frames) {
  Dff *recording = dff_load(path);
  real_sizes = 1;
  for (int i = 0; i < DFF_CP_WORDS; i++) gx.cp[i] = recording->cp[i];
  gx_cp_written++;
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
  size_t bytes = 0, reads = 0;
  if (frames <= 0 || (uint32_t)frames > recording->frame_count) frames = (int)recording->frame_count;
  for (int f = 0; f < frames; f++) {
    const DffFrame *frame = &recording->frames[f];
    for (uint32_t at = 0; at < frame->fifo_bytes;) {
      int n = (int)(1u << (next_random() % 3));
      if (at + (uint32_t)n > frame->fifo_bytes) n = 1;
      store(frame->fifo + at, n);
      at += (uint32_t)n;
      bytes += (size_t)n;
      if (next_random() % 4096 == 0) {
        sync_digest = sync_digest * 31 + game_peek(PI_FIFO_WRITE, 4) + read_pair(CP_FIFO_READ) * 7ull + read_pair(CP_FIFO_WRITE) * 13ull;
        reads++;
      }
    }
    // The frame's end: the SDK's flush pads the burst, then a register write (as GXSetDrawDone's chain does).
    while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); bytes++; }
    hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
    sync_digest = sync_digest * 31 + fnv(host(0x80000000u | BASE), END + 4 - BASE);
    sync_digest = sync_digest * 31 + game_peek(PI_FIFO_WRITE, 4) + read_pair(CP_FIFO_READ) * 7ull + read_pair(CP_FIFO_WRITE) * 13ull;
  }
  // The longest command (an XF block of 64 K words) cut off by the end is finished by NOPs.
  for (int i = 0; i < 262208; i++) { uint8_t nop = COMMAND_NOP; store(&nop, 1); bytes++; }
  while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); bytes++; }
  if (gx_linear_active) gx_linear_settle(1);
  while (graphics_busy()) sched_yield();
  gx_run_on_graphics(count_parsed, 0);
  printf("linear: entries %llu leaves %llu\n", (unsigned long long)lin.entries, (unsigned long long)lin.leaves);
  printf("recorded: %d frames, %zu bytes, %zu reads, chip read %zu bytes %zu commands %llx, syncs %llx, fifo %llx, registers %x %x %x\n",
         frames, bytes, reads, seen_bytes, seen_commands, (unsigned long long)fnv(seen, seen_bytes), (unsigned long long)sync_digest,
         (unsigned long long)fnv(host(0x80000000u | BASE), END + 4 - BASE), hw_peek(PI_FIFO_WRITE, 4), read_pair(CP_FIFO_READ),
         read_pair(CP_FIFO_WRITE));
}

// Bytes written while the chip's FIFO is unlinked never reach the chip, and the CPU's write position put back
// over them (as Boom Blox does) moves nothing either: the chip's own position moves only with bursts sent while
// linked, as Dolphin's GatherPipeBursted moves it (boomblox-fifo-0101). Before, the link took the CPU's position
// as the chip's, the chip read the unlinked bytes, and the position put back behind them then read as a whole
// turn of the FIFO of old memory. Prints what the chip read as a digest, the same in every mode.
static void relink_test(size_t total) {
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
  size_t made_bytes = 0, commands = 0, sent = 0, unlinked = 0, held = 0;
  while (made_bytes < total) {
    made_bytes += make_command(made + made_bytes, 60);
    commands++;
    while (sent < made_bytes) {
      int n = (int)(1u << (next_random() % 3));
      if (sent + (size_t)n > made_bytes) n = 1;
      store(made + sent, n);
      sent += (size_t)n;
    }
    if (next_random() % 97 == 0) {
      // A stretch linked with reads off (the chip held): the chip's position still moves, read at re-enable.
      hw_write(CP_CONTROL, CONTROL_LINK, 2);
      size_t until = made_bytes;
      for (int k = 0; k < 8; k++) until += make_command(made + until, 60), commands++;
      while (sent < until) { int n = (int)(1u << (next_random() % 3)); if (sent + (size_t)n > until) n = 1; store(made + sent, n); sent += (size_t)n; }
      made_bytes = until;
      hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
      held++;
    }
    if (next_random() % 64) continue;
    // Padded to a whole burst (as GXFlush), the CPU's position read, then unlinked (reads still on).
    while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; sent++; commands++; }
    uint32_t saved = game_peek(PI_FIFO_WRITE, 4);
    hw_write(CP_CONTROL, CONTROL_READ_ENABLE, 2);
    uint32_t junk = 32 * (1 + next_random() % 20);  // Whole bursts of stray commands, up to 640 bytes.
    for (uint32_t i = 0; i < junk; i++) { uint8_t b = (uint8_t)(0x39 + i); store(&b, 1); }
    hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);  // Linked again,
    hw_write(PI_FIFO_WRITE, saved, 4);                             // then the CPU's position put back.
    hw_write(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);  // Another register write: nothing more read.
    unlinked++;
  }
  while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); made[made_bytes++] = COMMAND_NOP; commands++; }
  if (gx_linear_active) gx_linear_settle(1);
  // Bounded: a chip that read old memory waits for the rest of a draw that never comes.
  for (int i = 0; i < 2000 && graphics_busy(); i++) { struct timespec pause = {0, 1000000}; nanosleep(&pause, 0); }
  CHECK(!graphics_busy());
  if (graphics_busy()) { printf("relink: the chip is stuck\n"); exit(finish()); }
  gx_run_on_graphics(count_parsed, 0);
  size_t same = 0;
  while (same < seen_bytes && same < made_bytes && seen[same] == made[same]) same++;
  printf("relink: %zu unlinked and %zu held stretches, made %zu, read %zu, same for %zu, read %llx\n", unlinked, held, made_bytes, seen_bytes, same,
         (unsigned long long)fnv(seen, seen_bytes));
  CHECK(unlinked > 10 && held > 2);
  CHECK_EQ(seen_bytes, made_bytes);
  CHECK(seen_bytes == made_bytes && !memcmp(seen, made, made_bytes));
  CHECK_EQ(read_pair(CP_FIFO_WRITE), hw_peek(PI_FIFO_WRITE, 4));
  free(made);
}

// boomblox-abortfix-0101: GXAbortFrame while the chip is held up (a first shader compile), as Boom Blox's
// frame watchdog does it, then the game's FIFO handed back (__GXCleanGPFifo: read = write = the GP FIFO's
// write position, the CPU's the same, linked), a burst of fresh commands, a present list in a second FIFO
// (GXSetCPUFifo unlinked, then GXSetGPFifo), and a second abort. The chip is held at the frame's first token
// (WII_RECOMP_GX_STALL_TEST=300@0t8000, set by the caller) for longer than both aborts take. Every token the
// game sent must come, once each, in order; a command the reset cut short is dropped at its own cut, never
// finished with fresh bytes; nothing reads as an unknown command. With the reset's wait on (the default), the
// frame's tokens have come before the reset returns, as they would from a chip that is never behind.
static uint32_t tokens_seen[64], tokens_count, unknown_seen;
static void scan_seen(size_t from) {
  size_t at = 0;
  tokens_count = unknown_seen = 0;
  // seen holds whole commands back to back, as parsed; walk them with the parser's own lengths.
  while (at < seen_bytes) {
    uint32_t n = command_bytes(seen + at, seen_bytes - at < 8 ? (uint32_t)(seen_bytes - at) : 8u);
    if (!n || at + n > seen_bytes) break;
    int c = seen[at];
    int known = c == COMMAND_NOP || c == COMMAND_BP || c == COMMAND_CP || c == COMMAND_XF || c == COMMAND_CALL_LIST ||
                c == COMMAND_INVALIDATE || c == COMMAND_METRICS || (c >= COMMAND_DRAW && c <= COMMAND_DRAW_LAST) ||
                (c >= COMMAND_XF_INDEXED_A && c <= COMMAND_XF_INDEXED_D && !(c & 7));
    if (!known && at >= from) unknown_seen++;
    if (c == COMMAND_BP && seen[at + 1] == BP_TOKEN && tokens_count < 64) tokens_seen[tokens_count++] = big16(seen + at + 3);
    at += n;
  }
}
static void store_all(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) store(p + i, 1); }
static void store_token(uint32_t token) {
  const uint8_t now[5] = {COMMAND_BP, BP_TOKEN_NOW, 0, (uint8_t)(token >> 8), (uint8_t)token};
  const uint8_t irq[5] = {COMMAND_BP, BP_TOKEN, 0, (uint8_t)(token >> 8), (uint8_t)token};
  store_all(now, 5);
  store_all(irq, 5);
}
static void store_flush(void) { while (gx_pipe_part_bytes()) { uint8_t nop = COMMAND_NOP; store(&nop, 1); } }  // GXFlush's padding.
static void store_draw_done(void) {
  const uint8_t done[5] = {COMMAND_BP, BP_DRAW_DONE, 0, 0, 2};
  store_all(done, 5);
}
static void store_frame(int draws) {
  uint8_t command[3 + 60 * VERTEX_BYTES + 64];
  for (int i = 0; i < draws; i++) store_all(command, make_command(command, 60));
}
// GXSetGPFifo: reads off, the chip's pointers, linked when the CPU's FIFO is the same, reads on.
static void set_gp_fifo(uint32_t base, uint32_t end, uint32_t read, uint32_t write, int linked) {
  hw_write(CP_CONTROL, 0, 2);
  write_register_pair(CP_FIFO_BASE, base);
  write_register_pair(CP_FIFO_END, end);
  write_register_pair(CP_FIFO_WRITE, write);
  write_register_pair(CP_FIFO_READ, read);
  hw_write(CP_CONTROL, linked ? CONTROL_LINK : 0, 2);
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | (linked ? CONTROL_LINK : 0), 2);
}
// GXSetCPUFifo: the CPU's pointers; linked only when the chip's FIFO is the same (as the SDK compares them).
static void set_cpu_fifo(uint32_t base, uint32_t end, uint32_t write) {
  int linked = read_pair(CP_FIFO_BASE) == base && read_pair(CP_FIFO_END) == end;
  uint32_t control = hw_peek(CP_CONTROL, 2) & ~(uint32_t)CONTROL_LINK;
  hw_write(CP_CONTROL, control, 2);
  hw_write(PI_FIFO_BASE, base, 4);
  hw_write(PI_FIFO_END, end, 4);
  hw_write(PI_FIFO_WRITE, write, 4);
  if (linked) hw_write(CP_CONTROL, control | CONTROL_LINK, 2);
}
// __GXCleanGPFifo after the reset: the chip's read and write at the GP FIFO's write position, the CPU's too when linked.
static void clean_gp_fifo(uint32_t write, int linked) {
  hw_write(CP_CONTROL, linked ? CONTROL_LINK : 0, 2);
  write_register_pair(CP_DISTANCE_LOW, 0);
  write_register_pair(CP_FIFO_WRITE, write);
  write_register_pair(CP_FIFO_READ, write);
  if (linked) hw_write(PI_FIFO_WRITE, write, 4);
  hw_write(CP_CONTROL, CONTROL_READ_ENABLE | (linked ? CONTROL_LINK : 0), 2);
}
static int chip_caught_up(void) {
  for (int i = 0; i < 3000 && graphics_busy(); i++) { struct timespec pause = {0, 1000000}; nanosleep(&pause, 0); }
  return !graphics_busy();
}
static void abort_test(void) {
  const char *wait = getenv("WII_RECOMP_ABORT_WAIT_MS");
  int waits = !wait || atoi(wait) > 0;
  gx_recording = 1;
  seen_bytes = seen_commands = 0;
  hw_write(PI_FIFO_BASE, BASE, 4);
  hw_write(PI_FIFO_END, END, 4);
  hw_write(PI_FIFO_WRITE, BASE, 4);
  set_gp_fifo(BASE, END, BASE, BASE, 1);
  // A frame, linked: its start token holds the chip up; the game writes on and ends it (0x8001 + draw done).
  store_token(0x8000);
  store_flush();
  store_frame(40);
  store_token(0x8001);
  store_draw_done();
  store_flush();
  // The start of an XF load in a whole burst, its values in a part burst the reset drops: cut short.
  while (gx_pipe_part_bytes() != 24) { uint8_t nop = COMMAND_NOP; store(&nop, 1); }
  const uint8_t xf[8] = {COMMAND_XF, 0, 3, 0, 0x10, 0xaa, 0xbb, 0xcc};  // Four values: 16 bytes, 3 here.
  store_all(xf, 8);
  uint8_t more = 0xdd;
  store(&more, 1);  // A part burst: dropped by the reset, as Dolphin's ResetGatherPipe.
  if (gx_linear_active) gx_linear_settle(1);
  size_t before_abort = seen_commands;
  hw_write(PI_FIFO_RESET, 1, 4);  // GXAbortFrame, the chip still held at 0x8000.
  hw_write(PI_FIFO_RESET, 0, 4);
  scan_seen(0);
  if (waits) {  // The frame's tokens came before the reset returned.
    CHECK(tokens_count >= 2 && tokens_seen[0] == 0x8000 && tokens_seen[1] == 0x8001);
    if (threaded > 0) CHECK(seen_commands > before_abort);  // Run while the reset waited (inline: all run before it).
  }
  uint32_t gp_write = game_peek(PI_FIFO_WRITE, 4);
  clean_gp_fifo(gp_write, 1);
  // Fresh commands, linked, right after the cut (GXAbortFrame's own GXFlush, then the game's next words).
  store_token(0x9000);
  store_flush();
  // The present list in the second FIFO: the CPU moves there (unlinked), writes it, and hands it to the chip.
  set_cpu_fifo(OTHER, OTHER_END, OTHER);
  store_token(0x8002);
  store_frame(6);
  store_token(0x8003);
  store_draw_done();
  store_flush();
  uint32_t list_end = game_peek(PI_FIFO_WRITE, 4);
  set_gp_fifo(OTHER, OTHER_END, OTHER, list_end, 0);
  // A second abort (the watchdog again, the chip maybe still held up), the chip's FIFO cleaned unlinked.
  if (gx_linear_active) gx_linear_settle(1);
  hw_write(PI_FIFO_RESET, 1, 4);
  hw_write(PI_FIFO_RESET, 0, 4);
  clean_gp_fifo(list_end, 0);
  // The next frame: back in the first FIFO, handed to the chip linked.
  set_cpu_fifo(BASE, END, gp_write + 64);
  set_gp_fifo(BASE, END, gp_write + 64, gp_write + 64, 1);
  store_token(0x8004);
  store_frame(10);
  store_token(0x8005);
  store_flush();
  if (gx_linear_active) gx_linear_settle(1);
  CHECK(chip_caught_up());
  gx_run_on_graphics(count_parsed, 0);
  scan_seen(0);
  static const uint32_t want[] = {0x8000, 0x8001, 0x9000, 0x8002, 0x8003, 0x8004, 0x8005};
  printf("abort: wait %d, %u tokens:", waits, tokens_count);
  for (uint32_t i = 0; i < tokens_count; i++) printf(" %x", tokens_seen[i]);
  printf(", %u unknown\n", unknown_seen);
  CHECK_EQ(tokens_count, (uint32_t)(sizeof want / sizeof *want));
  for (uint32_t i = 0; i < tokens_count && i < sizeof want / sizeof *want; i++) CHECK_EQ(tokens_seen[i], want[i]);
  CHECK_EQ(unknown_seen, 0);
  CHECK_EQ(cuts_added - cuts_passed, 0);  // Every cut passed.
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
  } else if (!strcmp(what, "recorded")) {
    recorded_test(arguments[2], count > 3 ? atoi(arguments[3]) : 0);
  } else if (!strcmp(what, "handover")) {
    handover_test();
  } else if (!strcmp(what, "relink")) {
    relink_test(count > 2 ? (size_t)atol(arguments[2]) : 4u << 20);
  } else if (!strcmp(what, "abort")) {
    abort_test();
  } else if (!strcmp(what, "breakpoint")) {
    breakpoint_test();
  } else {
    pipe_test(count > 2 ? (size_t)atol(arguments[2]) : 40u << 20);
  }
  return finish();
}
