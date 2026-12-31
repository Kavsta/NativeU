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
int main(void) {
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
  CHECK_EQ(ring_step(5, ring_written), 5);  // Cut short: dropped.
  memcpy(bytes + 10, token_8003, 5);
  ring_written = 15;
  CHECK_EQ(ring_step(10, ring_written), 5);
  CHECK_EQ(token_parsed, 0x8003);
  CHECK_EQ(ring_step(15, ring_written), 0);
  // A reset with nothing waiting changes nothing.
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_step(15, ring_written), 0);
  return finish();
}
