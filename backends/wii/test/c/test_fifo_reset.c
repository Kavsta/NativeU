// GXAbortFrame's FIFO reset, through the real gx_fifo.c.
#include "../../recomp/runtime/gx_fifo.c"
#include "../../recomp/runtime/gx_zones.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"
#include "fifo_stubs.h"
static int cp_irq;
void raise_irq(int b) { if (b == IRQ_CP) cp_irq = 1; }
void clear_irq(int b) { if (b == IRQ_CP) cp_irq = 0; }
void gap_hit(const char *i, uint32_t d) {}
uint32_t gx_vertices_size(int f, int c) { return 0; }
int gx_read_vertices(const uint8_t *d, int f, int c, Vertex *o) { return c; }
static void *catch_up(void *unused) {
  struct timespec pause = {0, 3000000};
  nanosleep(&pause, 0);
  ring_parsed = 25;
  return unused;
}
int main(void) {
  unsetenv("WII_RECOMP_ABORT_DROP_ALL");  // The default path first, whatever the shell has.
  memory_start();
  static const GxBackend none = {.name = "none"};
  gx_backend = &none;  // The commands thread asks it for held pictures (it was 0: a crash now and then at exit).

  hw_poke(CP_CONTROL, CONTROL_READ_ENABLE | CONTROL_INTERRUPT_ENABLE | CONTROL_LINK, 2);
  graphics_write(PIPE_FIRST, 0x61000000u, 4);  // Half a burst, not yet sent.
  CHECK_EQ(burst_used, 4);
  fifo_flags = CP_STATUS_OVERFLOW;
  cp_irq = 1;
  CHECK(graphics_write(PI_FIFO_RESET, 0, 4));  // Only the reset bit acts.
  CHECK_EQ(burst_used, 4);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(burst_used, 0);
  CHECK_EQ(stream_used, 0);
  CHECK_EQ(fifo_flags, 0);
  CHECK(!cp_irq);
  CHECK_EQ(hw_peek(CP_CONTROL, 2), CONTROL_LINK);  // Linked, with reads and interrupts off.
  CHECK_EQ(read_pair(CP_HIGH_MARK), 0x1fffffe0u);
  CHECK_EQ(read_pair(CP_LOW_MARK), 0);

  // A burst sent past the high mark runs the interrupt at once, unless the title defers it
  // (registers in locals or hardware by fault): then its next check takes it.
  cpu.msr |= MSR_INTERRUPTS;
  for (int deferring = 0; deferring < 2; deferring++) {
    gx_fifo_defers_interrupts = deferring;
    fifo_flags = CP_STATUS_OVERFLOW;
    polls_run = 0, interrupt_budget = 100;
    for (int i = 0; i < 8; i++) graphics_write(PIPE_FIRST, 0, 4);
    CHECK_EQ(polls_run, deferring ? 0 : 1);
    CHECK_EQ(interrupt_budget, deferring ? 0 : 100);
  }

  // With the commands thread: a whole command before the reset still runs, the one it has
  // only the start of is dropped, and the game's fresh FIFO after it parses as commands.
  static uint8_t bytes[64];
  ring = bytes;
  threaded = 1;
  static const uint8_t token_8001[] = {0x61, 0x47, 0x00, 0x80, 0x01};
  static const uint8_t xf_start[] = {0x10, 0x00, 0x03, 0x10, 0x00};  // Four values to come, none here.
  static const uint8_t token_8003[] = {0x61, 0x47, 0x00, 0x80, 0x03};
  memcpy(bytes, token_8001, 5);
  memcpy(bytes + 5, xf_start, 5);
  ring_written = 10;
  CHECK_EQ(ring_step(0, ring_written), 5);
  CHECK_EQ(token_parsed, 0x8001);
  CHECK_EQ(ring_step(5, ring_written), 0);  // Waits for the rest, as it should before a reset.
  memcpy(bytes, token_8001, 5);
  ring_written = 10;
  ring_cut = 0;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_cut, 10);
  token_parsed = 0;
  CHECK_EQ(ring_step(0, ring_written), 5);  // Whole before the cut: runs.
  CHECK_EQ(token_parsed, 0x8001);
  // Fresh commands after the cut, enough to complete the cut-short one if it ran on.
  for (int i = 0; i < 4; i++) memcpy(bytes + 10 + 5 * i, token_8003, 5);
  ring_written = 30;
  CHECK_EQ(ring_step(5, ring_written), 5);  // Cut short: dropped, not finished with fresh bytes.
  token_parsed = 0;
  CHECK_EQ(ring_step(10, ring_written), 5);
  CHECK_EQ(token_parsed, 0x8003);
  ring_parsed = 30;
  CHECK_EQ(ring_step(15, ring_written), 5);
  CHECK_EQ(ring_step(20, ring_written), 5);
  CHECK_EQ(ring_step(25, ring_written), 5);
  CHECK_EQ(ring_step(30, ring_written), 0);
  bytes[30] = 0x00;  // A one-byte command (no-op) parses on its own.
  ring_written = 31;
  CHECK_EQ(ring_step(30, ring_written), 1);
  ring_written = 15;  // Back to one fresh command for the checks below.
  // A reset with nothing waiting changes nothing.
  ring_parsed = 15;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_step(15, ring_written), 0);
  // Two resets before the thread reaches the first: the second waits for the first cut
  // (here the thread never comes, so it gives up and moves it), never earlier.
  memcpy(bytes + 15, xf_start, 5);
  ring_written = 20;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_cut, 20);
  ring_parsed = 15;  // The thread is still before that cut.
  memcpy(bytes + 20, token_8001, 5);
  ring_written = 25;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));  // Waits out its 20 ms, then moves the cut.
  CHECK_EQ(ring_cut, 25);
  // The thread catching up a little later: the reset waits for it before moving the cut.
  memcpy(bytes + 25, xf_start, 5);
  ring_written = 30;
  ring_parsed = 20;
  pthread_t helper;
  pthread_create(&helper, 0, catch_up, 0);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_parsed, 25);  // Reached the earlier cut before the new one was set.
  CHECK_EQ(ring_cut, 30);
  pthread_join(helper, 0);
  // A plain ring (the Switch's): commands crossing its end run or are cut as anywhere else.
  uint8_t *plain = calloc(RING_BYTES, 1);
  ring = plain;
  ring_copies = 1;
  uint64_t edge = RING_BYTES - 2;
  memcpy(plain + edge, token_8003, 2);
  memcpy(plain, token_8003 + 2, 3);
  ring_cut = 0;
  token_parsed = 0;
  CHECK_EQ(ring_step(edge, edge + 5), 5);
  CHECK_EQ(token_parsed, 0x8003);
  memcpy(plain + edge, xf_start, 2);
  memcpy(plain, xf_start + 2, 3);
  memcpy(plain + 3, token_8001, 5);
  CHECK_EQ(ring_step(edge, edge + 10), 0);  // Its values not all here.
  ring_cut = edge + 5;
  token_parsed = 0;
  CHECK_EQ(ring_step(edge, edge + 10), 5);  // Cut: dropped.
  CHECK_EQ(token_parsed, 0);
  CHECK_EQ(ring_step(edge + 5, edge + 10), 5);
  CHECK_EQ(token_parsed, 0x8001);
  free(plain);
  CHECK_EQ(abort_drop_all, 0);  // Unset: read as off at the first reset, the checks above are the default.

  // WII_RECOMP_ABORT_DROP_ALL=1 (boomblox-opt-0101): everything not parsed by the cut goes,
  // whole commands too (Dolphin's ResetVideoBuffer), and the fresh FIFO after it runs.
  ring = bytes;
  ring_copies = 0;
  abort_drop_all = -1;
  setenv("WII_RECOMP_ABORT_DROP_ALL", "1", 1);
  memcpy(bytes, token_8001, 5);
  memcpy(bytes + 5, xf_start, 5);
  ring_written = 10;
  ring_parsed = 30;  // Past any earlier cut: the reset doesn't wait.
  ring_cut = 0;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(abort_drop_all, 1);
  CHECK_EQ(ring_cut, 10);
  token_parsed = 0;
  CHECK_EQ(ring_step(0, ring_written), 10);  // The whole token and the cut-short XF load: all dropped.
  CHECK_EQ(token_parsed, 0);
  CHECK_EQ(ring_step(3, ring_written), 7);   // From inside a command too: up to the cut, no further.
  memcpy(bytes + 10, token_8003, 5);
  ring_written = 15;
  CHECK_EQ(ring_step(10, ring_written), 5);  // After the cut: the fresh commands run.
  CHECK_EQ(token_parsed, 0x8003);
  CHECK_EQ(ring_step(15, ring_written), 0);
  // The same over a plain ring's end.
  plain = calloc(RING_BYTES, 1);
  ring = plain;
  ring_copies = 1;
  memcpy(plain + edge, token_8001, 2);
  memcpy(plain, token_8001 + 2, 3);
  memcpy(plain + 3, token_8003, 5);
  ring_cut = edge + 5;
  token_parsed = 0;
  CHECK_EQ(ring_step(edge, edge + 10), 5);   // Whole, but before the cut: dropped.
  CHECK_EQ(token_parsed, 0);
  CHECK_EQ(ring_step(edge + 5, edge + 10), 5);
  CHECK_EQ(token_parsed, 0x8003);
  free(plain);
  // With it on, a second reset before the thread reaches the first cut moves the cut at once (no 20 ms wait).
  ring = bytes;
  ring_copies = 0;
  ring_cut = 10;
  ring_parsed = 0;
  ring_written = 15;
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  clock_gettime(CLOCK_MONOTONIC, &t1);
  CHECK_EQ(ring_cut, 15);
  CHECK((t1.tv_sec - t0.tv_sec) * 1000000000L + (t1.tv_nsec - t0.tv_nsec) < 5000000L);
  CHECK_EQ(ring_step(0, ring_written), 15);
  // Any other value is off ("10" too).
  abort_drop_all = -1;
  setenv("WII_RECOMP_ABORT_DROP_ALL", "10", 1);
  ring_written = 15;
  ring_parsed = 30;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(abort_drop_all, 0);
  abort_drop_all = -1;
  setenv("WII_RECOMP_ABORT_DROP_ALL", "0", 1);
  ring = bytes;
  ring_copies = 0;
  ring_written = 15;
  ring_parsed = 30;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(abort_drop_all, 0);
  return finish();
}
