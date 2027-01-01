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
  ring_parsed = 30;
  return unused;
}
// The cuts (gx_fifo.c's queue): none, one, or the newest.
static void set_cut(uint64_t at) {
  cuts_added = cuts_passed = 0;
  if (at) cut_add(at);
}
static uint64_t newest_cut(void) { return cuts_added != cuts_passed ? cut_at[(cuts_added - 1) % CUTS] : 0; }
static long elapsed_ms(struct timespec a) {
  struct timespec b;
  clock_gettime(CLOCK_MONOTONIC, &b);
  return (b.tv_sec - a.tv_sec) * 1000L + (b.tv_nsec - a.tv_nsec) / 1000000L;
}
int main(void) {
  unsetenv("WII_RECOMP_ABORT_DROP_ALL");  // The default path first, whatever the shell has.
  unsetenv("WII_RECOMP_ABORT_WAIT_MS");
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
  set_cut(0);
  // Nobody parses here: the reset waits for the thread (WII_RECOMP_ABORT_WAIT_MS, default 2000 ms; 30 here), then gives up.
  struct timespec began;
  ring_parsed = 10;  // First a reset the thread is already past: no wait, and the default read.
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(abort_wait_ms, 2000);
  abort_wait_ms = 30;
  ring_parsed = 0;
  set_cut(0);
  clock_gettime(CLOCK_MONOTONIC, &began);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK(elapsed_ms(began) >= 25);
  CHECK_EQ(newest_cut(), 10);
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
  // Two resets before the thread reaches the first (boomblox-abortfix-0101): both cuts stand. The
  // command cut short at the first is dropped there, and the second's fresh commands run: with one
  // place, the second reset moved it, the cut-short XF load ran on into the fresh token and swallowed it.
  memcpy(bytes + 15, xf_start, 5);
  ring_written = 20;
  ring_parsed = 15;  // The thread is held up before that cut (each reset waits 30 ms for it, then gives up).
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(newest_cut(), 20);
  memcpy(bytes + 20, token_8001, 5);
  ring_written = 25;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(newest_cut(), 25);
  CHECK_EQ(cuts_added - cuts_passed, 2);
  token_parsed = 0;
  CHECK_EQ(ring_step(15, ring_written), 5);  // Cut short at 20: dropped there, not finished with the token.
  CHECK_EQ(token_parsed, 0);
  CHECK_EQ(ring_step(20, ring_written), 5);  // The fresh token runs.
  CHECK_EQ(token_parsed, 0x8001);
  CHECK_EQ(ring_step(25, ring_written), 0);
  CHECK_EQ(cuts_added - cuts_passed, 0);  // Both passed.
  // The thread catching up a little later: the reset waits until it has run everything sent before it.
  memcpy(bytes + 25, token_8003, 5);
  ring_written = 30;
  ring_parsed = 25;
  abort_wait_ms = 2000;
  pthread_t helper;
  pthread_create(&helper, 0, catch_up, 0);
  clock_gettime(CLOCK_MONOTONIC, &began);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(ring_parsed, 30);  // It returned only once the thread had run it all...
  CHECK(elapsed_ms(began) < 1000);  // ...not after giving up.
  CHECK_EQ(newest_cut(), 30);
  pthread_join(helper, 0);
  abort_wait_ms = 30;
  // A full queue of cuts (the thread stuck through 32 resets) moves its newest, as the one place did.
  set_cut(0);
  ring_parsed = 0;
  for (int i = 0; i < CUTS + 3; i++) {
    ring_written = 100 + (uint64_t)i;
    abort_wait_ms = 0;
    CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  }
  CHECK_EQ(cuts_added - cuts_passed, CUTS);
  CHECK_EQ(newest_cut(), 100 + CUTS + 2);
  CHECK_EQ(cut_at[cuts_passed % CUTS], 100);  // The oldest stays.
  CHECK_EQ(cut_after(0), 100);
  CHECK_EQ(cut_after(100 + CUTS + 2), 0);  // Passing them all lets them go.
  CHECK_EQ(cuts_added - cuts_passed, 0);
  // A reset with nothing new since the last cut adds none.
  ring_written = 200;
  ring_parsed = 200;
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK_EQ(cuts_added - cuts_passed, 1);
  abort_wait_ms = 30;
  // A plain ring (the Switch's): commands crossing its end run or are cut as anywhere else.
  uint8_t *plain = calloc(RING_BYTES, 1);
  ring = plain;
  ring_copies = 1;
  uint64_t edge = RING_BYTES - 2;
  memcpy(plain + edge, token_8003, 2);
  memcpy(plain, token_8003 + 2, 3);
  set_cut(0);
  token_parsed = 0;
  CHECK_EQ(ring_step(edge, edge + 5), 5);
  CHECK_EQ(token_parsed, 0x8003);
  memcpy(plain + edge, xf_start, 2);
  memcpy(plain, xf_start + 2, 3);
  memcpy(plain + 3, token_8001, 5);
  CHECK_EQ(ring_step(edge, edge + 10), 0);  // Its values not all here.
  set_cut(edge + 5);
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
  ring_parsed = 0;  // Behind the cut: dropping everything, the reset doesn't wait.
  abort_wait_ms = 2000;
  abandoned_cut = 0;  // The full wait would apply.
  set_cut(0);
  clock_gettime(CLOCK_MONOTONIC, &began);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK(elapsed_ms(began) < 100);
  abort_wait_ms = 30;
  CHECK_EQ(abort_drop_all, 1);
  CHECK_EQ(newest_cut(), 10);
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
  set_cut(edge + 5);
  token_parsed = 0;
  CHECK_EQ(ring_step(edge, edge + 10), 5);   // Whole, but before the cut: dropped.
  CHECK_EQ(token_parsed, 0);
  CHECK_EQ(ring_step(edge + 5, edge + 10), 5);
  CHECK_EQ(token_parsed, 0x8003);
  free(plain);
  // With it on, a second reset before the thread reaches the first cut adds its cut at once (no wait).
  ring = bytes;
  ring_copies = 0;
  set_cut(10);
  ring_parsed = 0;
  ring_written = 15;
  abort_wait_ms = 2000;
  abandoned_cut = 0;
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  clock_gettime(CLOCK_MONOTONIC, &t1);
  abort_wait_ms = 30;
  CHECK_EQ(newest_cut(), 15);
  CHECK((t1.tv_sec - t0.tv_sec) * 1000000000L + (t1.tv_nsec - t0.tv_nsec) < 500000000L);  // Not the 2000 ms wait.
  CHECK_EQ(ring_step(0, ring_written), 10);
  CHECK_EQ(ring_step(10, ring_written), 5);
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
  // After a give-up, a reset while the thread still hasn't passed that cut waits only 20 ms, not the full wait.
  setenv("WII_RECOMP_ABORT_DROP_ALL", "0", 1);
  abort_drop_all = -1;
  set_cut(0);
  abort_wait_ms = 100;
  abandoned_cut = 0;  // No earlier give-up still ahead of the thread.
  ring_parsed = 0;
  ring_written = 40;
  clock_gettime(CLOCK_MONOTONIC, &began);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));  // Gives up after 100 ms.
  CHECK(elapsed_ms(began) >= 90);
  CHECK_EQ(abandoned_cut, 40);
  ring_written = 45;
  clock_gettime(CLOCK_MONOTONIC, &began);
  CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
  CHECK(elapsed_ms(began) < 80);
  CHECK(abort_give_ups >= 2);
  // WII_RECOMP_ABORT_WAIT_MS: 0 to 60000 ms, anything else the default 2000.
  static const struct { const char *word; int ms; } waits[] = {{"0", 0}, {"500", 500}, {"60000", 60000}, {"60001", 2000},
                                                               {"-5", 2000}, {"junk", 2000}, {"20ms", 2000}, {"", 2000}};
  for (size_t i = 0; i < sizeof waits / sizeof *waits; i++) {
    setenv("WII_RECOMP_ABORT_WAIT_MS", waits[i].word, 1);
    abort_wait_ms = -1;
    ring_parsed = ring_written;  // Nothing to wait for.
    CHECK(graphics_write(PI_FIFO_RESET, 1, 4));
    CHECK_EQ(abort_wait_ms, waits[i].ms);
  }
  return finish();
}
