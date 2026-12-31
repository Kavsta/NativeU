// The chip's tokens and draws done, through the real gx_fifo.c: each gets its own interrupt,
// in the order the chip came to them, a token's with its own value, however many the chip is
// through before the game's thread looks. One waiting at a time: the game acknowledges each.
#define FIFO_STUBS_OWN_CLOCK
#include "../../recomp/runtime/gx_fifo.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"
#include <sched.h>
static _Atomic uint64_t now_ticks;
uint64_t time_base(void) { return atomic_load(&now_ticks); }
#include "fifo_stubs.h"

// What the game saw: 'T' and the token's value, or 'F'.
static struct { char kind; uint32_t token; } seen[16];
static int seen_count;
static char last_kind;
void raise_irq(int b) {
  if (b != IRQ_PE_TOKEN && b != IRQ_PE_FINISH) return;
  last_kind = b == IRQ_PE_TOKEN ? 'T' : 'F';
  if (seen_count < 16) seen[seen_count].kind = last_kind, seen[seen_count].token = pe_token;
  seen_count++;
}
void clear_irq(int b) {}
void gap_hit(const char *i, uint32_t d) {}
uint32_t gx_vertices_size(int f, int c) { return 0; }
int gx_read_vertices(const uint8_t *d, int f, int c, Vertex *o) { return c; }

static void token(uint32_t value) { write_bp(((uint32_t)BP_TOKEN << 24) | value); }
static void draw_done(void) { write_bp(((uint32_t)BP_DRAW_DONE << 24) | 2); }
// The SDK's handler: reads the value, then acknowledges the one that was raised.
static uint32_t handle(void) {
  uint32_t value = 0;
  graphics_read(PE_TOKEN_VALUE, &value);
  uint32_t done = last_kind == 'T' ? PE_TOKEN_DONE : PE_FINISH_DONE;
  graphics_write(PE_STATUS, PE_ENABLE_BITS | done, 2);
  return value;
}

static void *producer(void *unused) {
  for (uint32_t i = 1; i <= 20000; i++) {
    while (atomic_load(&tokens_waiting) > 200) sched_yield();
    token(i & 0xffff);
  }
  return unused;
}

int main(void) {
  memory_start();
  graphics_write(PE_STATUS, PE_ENABLE_BITS, 2);
  // A frame's start token, its draw done and end token, and the next frame's start, all
  // read by the chip before the game's thread looks.
  token(0x8001);
  draw_done();
  token(0x8003);
  token(0x8005);
  CHECK_EQ(graphics_next_due(), SIGNAL_DELAY_TICKS);
  graphics_update();
  CHECK_EQ(seen_count, 0);  // Not before the chip would have got there.
  now_ticks = SIGNAL_DELAY_TICKS;
  graphics_update();
  CHECK_EQ(seen_count, 1);
  graphics_update();
  CHECK_EQ(seen_count, 1);  // One at a time: the next waits for the acknowledgement.
  CHECK_EQ(handle(), 0x8001);
  graphics_update();
  CHECK_EQ(handle(), 0x8001);  // Acknowledging a token with more to come leaves the value as it was (not 0x8005).
  graphics_update();
  CHECK_EQ(handle(), 0x8003);  // The frame's end token keeps its own value.
  graphics_update();
  CHECK_EQ(handle(), 0x8005);
  graphics_update();
  CHECK_EQ(seen_count, 4);
  static const char kinds[] = "TFTT";
  static const uint32_t tokens[] = {0x8001, 0, 0x8003, 0x8005};
  for (int i = 0; i < 4; i++) {
    CHECK_EQ(seen[i].kind, kinds[i]);
    if (kinds[i] == 'T') CHECK_EQ(seen[i].token, tokens[i]);
  }
  CHECK_EQ(graphics_next_due(), 0);
  CHECK_EQ(atomic_load(&tokens_waiting) + atomic_load(&finishes_waiting), 0);

  // More than the queue holds: the newest joins the last of its kind, counted, none lost from the front.
  seen_count = 0;
  for (uint32_t i = 1; i <= SIGNALS + 10; i++) token(i);
  CHECK_EQ(signals_merged, 10);
  CHECK_EQ(atomic_load(&tokens_waiting), SIGNALS);
  now_ticks += SIGNAL_DELAY_TICKS;
  uint32_t last = 0;
  for (int i = 0; i < SIGNALS; i++) {
    graphics_update();
    uint32_t value = handle();
    if (i < SIGNALS - 1) CHECK_EQ(value, (uint32_t)i + 1);
    last = value;
  }
  CHECK_EQ(last, SIGNALS + 10);
  graphics_update();
  CHECK_EQ(seen_count, SIGNALS);

  // A full queue of tokens, then a draw done: the draw done isn't lost (GXDrawDone would wait
  // forever); it takes the newest token's place.
  seen_count = 0;
  signals_merged = 0;
  for (uint32_t i = 1; i <= SIGNALS; i++) token(i);
  draw_done();
  CHECK_EQ(signals_merged, 1);
  CHECK_EQ(atomic_load(&tokens_waiting), SIGNALS - 1);
  CHECK_EQ(atomic_load(&finishes_waiting), 1);
  now_ticks += SIGNAL_DELAY_TICKS;
  for (int i = 0; i < SIGNALS; i++) {
    graphics_update();
    handle();
  }
  CHECK_EQ(seen_count, SIGNALS);
  CHECK_EQ(last_kind, 'F');
  CHECK_EQ(atomic_load(&tokens_waiting) + atomic_load(&finishes_waiting), 0);

  // The commands thread adding while the game's takes: every token once, in order.
  signals_merged = 0;
  seen_count = 0;
  now_ticks = 1ull << 40;
  pthread_t thread;
  pthread_create(&thread, 0, producer, 0);
  uint32_t expected = 1;
  int out_of_order = 0;
  for (int spins = 0; expected <= 20000 && spins < 200000000; spins++) {
    atomic_fetch_add(&now_ticks, SIGNAL_DELAY_TICKS);
    int before = seen_count;
    graphics_update();
    if (seen_count == before) continue;
    if (handle() != (expected & 0xffff)) out_of_order++;
    expected++;
  }
  pthread_join(thread, 0);
  CHECK_EQ(expected, 20001);
  CHECK_EQ(out_of_order, 0);
  CHECK_EQ(signals_merged, 0);
  return finish();
}
