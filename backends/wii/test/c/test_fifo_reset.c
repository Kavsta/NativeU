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
  return finish();
}
