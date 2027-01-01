// Rare commands and registers of the command stream, through the real gx_fifo.c: the
// metrics command, a draw larger than the old 4 MB stream, and the FIFO's read-write distance.
#include "../../recomp/runtime/gx_fifo.c"
#include "../../recomp/runtime/gx_zones.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"
#include "fifo_stubs.h"
void raise_irq(int b) {}
void clear_irq(int b) {}
static int gaps;
static const char *last_gap;
void gap_hit(const char *i, uint32_t d) { gaps++; last_gap = i; }
static int vertices_read;
// Every vertex of format 0 is the largest a vertex can be.
uint32_t gx_vertices_size(int f, int c) { return (uint32_t)c * LARGEST_VERTEX_BYTES; }
int gx_read_vertices(const uint8_t *d, int f, int c, Vertex *o) { vertices_read += c; return c; }

enum { BASE = 0x100000, END = BASE + 0x10000 - 4, LIMIT = BASE + 0x10000 };

static void send(uint32_t value, int bytes) { graphics_write(PIPE_FIRST, value, bytes); }
int main(void) {
  memory_start();
  static const GxBackend none = {.name = "none"};
  gx_backend = &none;  // The commands thread asks it for held pictures (it was 0: a crash now and then at exit).

  setenv("WII_RECOMP_GX_INLINE", "1", 1);  // The chip reads on this thread, so the test sees it finish.

  // The metrics command is one byte, and the BP command after it lands whole.
  const uint8_t metrics[] = {COMMAND_METRICS, COMMAND_BP, 0xf3, 0x12, 0x34, 0x56};
  gx_parse(metrics, sizeof metrics);
  CHECK_EQ(gx.bp[0xf3], 0x123456);
  CHECK_EQ(gaps, 0);

  // Frozen depth is followed now, so setting it names nothing: only a frozen draw with no
  // plane kept yet does (gx_tev.c).
  const uint8_t settings[] = {COMMAND_BP, BP_PRELOAD, 0, 0, 0, COMMAND_BP, BP_GEN_MODE, 0x08, 0, 0};
  gx_parse(settings, sizeof settings);
  CHECK_EQ(gaps, 0);
  const uint8_t clip[] = {COMMAND_XF, 0, 1, 0x10, 0x04, 0, 0, 0, 0, 0, 0, 0, 1};  // 0x1004 and 0x1005.
  gx_parse(clip, sizeof clip);
  CHECK(last_gap && !strcmp(last_gap, "gx.0x1005_clip_disable"));

  // The largest draw passes through the FIFO, a ring far smaller than it, in bursts.
  hw_poke(PI_FIFO_BASE, BASE, 4);
  hw_poke(PI_FIFO_END, END, 4);
  hw_poke(PI_FIFO_WRITE, BASE, 4);
  write_pair(CP_FIFO_BASE, BASE);
  write_pair(CP_FIFO_END, END);
  write_pair(CP_FIFO_READ, BASE);
  write_pair(CP_FIFO_WRITE, BASE);
  hw_poke(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_LINK, 2);
  send(COMMAND_DRAW, 1);
  send(65535, 2);
  for (uint32_t i = 0; i < 65535u * LARGEST_VERTEX_BYTES; i++) send(0, 1);
  send(COMMAND_BP, 1);  // Then something to finish the last burst.
  send(0xf3654321, 4);
  for (int i = 0; i < 27; i++) send(COMMAND_NOP, 1);
  CHECK_EQ(vertices_read, 65535);
  CHECK_EQ(gx.bp[0xf3], 0x654321);
  CHECK_EQ(stream_used, 0);

  // How much the chip has still to read, straight and across the turn.
  write_pair(CP_FIFO_READ, BASE + 0x100);
  write_pair(CP_FIFO_WRITE, BASE + 0x340);
  uint32_t value = 0;
  CHECK(graphics_read(CP_DISTANCE_LOW, &value));
  CHECK_EQ(value, 0x240);
  CHECK(graphics_read(CP_DISTANCE_HIGH, &value));
  CHECK_EQ(value, 0);
  write_pair(CP_FIFO_READ, LIMIT - 0x40);
  write_pair(CP_FIFO_WRITE, BASE + 0x20);
  CHECK(graphics_read(CP_DISTANCE_LOW, &value));
  CHECK_EQ(value, 0x60);

  // A called list is read only when all of it is memory: one that ends exactly at the end
  // of main memory is, one a byte longer, or with a length from stray bytes, is skipped,
  // where before the parser walked on past the end and out of the window.
  const uint32_t tail = 0x80000000u + MEM1_SIZE - 0x20;
  uint8_t *at = host(tail);
  memset(at, COMMAND_NOP, 0x20);
  const uint8_t set[] = {COMMAND_BP, 0xf4, 0x00, 0x00, 0x01};
  memcpy(at, set, sizeof set);
  uint8_t call[9] = {COMMAND_CALL_LIST, tail >> 24, tail >> 16, tail >> 8, tail, 0, 0, 0, 0x20};
  gx.bp[0xf4] = 0;
  gx_parse(call, sizeof call);
  CHECK_EQ(gx.bp[0xf4], 1);
  at[4] = 2;
  call[8] = 0x21;
  gx_parse(call, sizeof call);
  CHECK_EQ(gx.bp[0xf4], 1);
  call[5] = 0x40, call[8] = 0x20;  // 0x40000020 bytes.
  gx_parse(call, sizeof call);
  CHECK_EQ(gx.bp[0xf4], 1);
  // A list of one byte, at the very last byte, is still memory.
  at[0x1f] = COMMAND_NOP;
  const uint32_t last = tail + 0x1f;
  uint8_t one[9] = {COMMAND_CALL_LIST, last >> 24, last >> 16, last >> 8, last, 0, 0, 0, 1};
  gx_parse(one, sizeof one);
  CHECK(list_memory(last, 1) == at + 0x1f);
  CHECK(list_memory(last, 2) == 0);
  CHECK(list_memory(0x80000000u + MEM1_SIZE, 4) == 0);
  CHECK(list_memory(0x90000000u, MEM2_SIZE) == host(0x90000000u));
  CHECK(list_memory(0x90000000u, MEM2_SIZE + 1) == 0);
  CHECK(list_memory(0xfffffff0u, 0x20) == 0);  // Wraps past the top of the address space.
  // Starting in MEM1 and ending in MEM2: both ends are memory, the space between isn't.
  CHECK(list_memory(tail, MEM2_START - (MEM1_SIZE - 0x20) + 0x40) == 0);
  CHECK(list_memory(tail, 0xffffffffu) == 0);
  CHECK(list_memory(0x80000000u, MEM1_SIZE) == host(0x80000000u));
  CHECK(list_memory(0x80000000u, 0) == host(0x80000000u));
  CHECK(list_memory(0xe0000000u, LOCKED_CACHE_SIZE) == host(0xe0000000u));
  CHECK(list_memory(0xe0000000u, LOCKED_CACHE_SIZE + 1) == 0);
  CHECK(list_memory(0x93fffff0u, 0x10) == host(0x93fffff0u));
  CHECK(list_memory(0x93fffff0u, 0x11) == 0);
  return finish();
}
