// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// The deadline ticker (NX_WII_TICK_DEADLINE=1): interrupts.c's part and swhd_glue_title.h's, against a synthetic
// guest program on a clock of its own. The same program and the same 250 us ticks run with the word off and on
// ("off|on SEED SECONDS timed|switch|mixed|quiet|<a source>" prints every interrupt taken and the counts; test_recomp_ticker.py
// compares). Built with REAL_THREADS it runs the real ticker thread and a second thread that raises signals (TSan).
#include <setjmp.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <mach/mach_time.h>
#endif
#ifndef REAL_THREADS
static uint64_t fake_ns = 1000000000ull;
#ifdef __APPLE__
#define mach_absolute_time() fake_ns
#define mach_timebase_info(rate) ((rate)->numer = (rate)->denom = 1)
#else
static int fake_clock(struct timespec *t) { t->tv_sec = (time_t)(fake_ns / 1000000000ull), t->tv_nsec = (long)(fake_ns % 1000000000ull); return 0; }
#define clock_gettime(which, to) fake_clock(to)
#endif
#endif
#include "../../recomp/runtime/interrupts.c"
#include "../../recomp/runtime/gx_zones.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"

// --- The devices, each with the contract of the runtime's own: an update that raises, and a next due. ---
enum { DEV_VI, DEV_AUDIO, DEV_DSP, DEV_GX, DEV_DISC, DEV_NET, DEV_AI, DEV_INPUT, DEV_COUNT, TIMER = DEV_COUNT, KINDS };
static const char *const names[KINDS] = {"vi", "audio", "dsp", "gx", "disc", "net", "ai", "input", "timer"};
static _Atomic uint32_t lines;
static _Atomic uint64_t due_at[DEV_COUNT];  // 0: nothing on its way.
static uint64_t raised_due[KINDS];          // The due time of the line that's up.
static int ai_playing;
static uint64_t dsp_answer;  // Set by the next check, whoever runs it, with no register written (dsp.c: a program's update sends mail).
unsigned hw_registers_written;
static uint64_t shown_at, longest_unshown;

static void device_update(int d, uint64_t now) {
  uint64_t due = atomic_load(&due_at[d]);
  if (!due || now < due || (lines & (1u << d))) return;
  atomic_store(&due_at[d], 0);
  raised_due[d] = due;
  atomic_fetch_or(&lines, 1u << d);
}
int irq_pending(void) { return atomic_load(&lines) != 0; }
void debug_poll(uint64_t s) {}
int gamecube_mode, title_counts_work;
const Title *title = &(Title){.virtual_bluetooth = 1};
void bluetooth_update(uint64_t now) { device_update(DEV_INPUT, now); }
void stage_add(int s, uint64_t t) {}
void ipc_update(void) {}
uint32_t hw_read(uint32_t a, int n) { return 0; }
void hw_write(uint32_t a, uint32_t v, int n) { hw_registers_written++; }
uint32_t hw_peek(uint32_t a, int n) { return a == 0xcc006c00u && ai_playing ? 5 : 0; }
void graphics_show_commands(void) {
  uint64_t now = time_base();
  if (shown_at && now - shown_at > longest_unshown) longest_unshown = now - shown_at;
  shown_at = now;
}
void graphics_update(void) { graphics_show_commands(); device_update(DEV_GX, time_base()); }
uint64_t graphics_next_due(void) { graphics_show_commands(); return atomic_load(&due_at[DEV_GX]); }
int graphics_busy(void) { return 0; }
void audio_update(uint64_t now) { device_update(DEV_AUDIO, now); }
uint64_t audio_next_due(void) { return atomic_load(&due_at[DEV_AUDIO]); }
void hardware_update(uint64_t now) {
  if (dsp_answer) atomic_store(&due_at[DEV_DSP], dsp_answer), dsp_answer = 0;
  device_update(DEV_DSP, now); device_update(DEV_AI, now);
}
static int interpreted;  // An answer nobody has a time for, from a program the interpreter runs.
int dsp_interpreting(void) { return interpreted; }
uint64_t dsp_next_due(void) { return interpreted ? time_base() + TIME_BASE_HZ / 1000 : atomic_load(&due_at[DEV_DSP]); }
void floating_point_exceptions_check(void) {}
void vi_update(uint64_t now) { device_update(DEV_VI, now); }
uint64_t vi_next_due(uint64_t now) { return atomic_load(&due_at[DEV_VI]); }
void net_update(uint64_t now) { device_update(DEV_NET, now); }
int net_waiting(void) { return atomic_load(&due_at[DEV_NET]) != 0; }
static void disc_poll(void) { device_update(DEV_DISC, time_base()); }
static int disc_busy(void) { return atomic_load(&due_at[DEV_DISC]) != 0; }
void dispatch(uint32_t a) {}
void unimplemented(uint32_t a, const char *n) {}
void trap_taken(uint32_t a) {}

#include "swhd/swhd_glue.h"
const SwhdEntry swhd_table[1];
const int swhd_table_count = 0;
#ifndef REAL_THREADS
#include <pthread.h>
#define pthread_create(...) 1  // The ticks here are the program's: no thread.
#endif
#include "swhd/swhd_glue_title.h"

// --- The guest's program ---
#define US (TIME_BASE_HZ / 1000000.0)
static uint64_t seed;
static uint32_t dice(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)((seed >> 11) % n); }
static jmp_buf other_thread;
static int may_switch, print_events, with_input;
static int alone = -1;  // Only this source, interrupts always on: how late one can be with nothing in its way.
static int same_signals;  // The check a signal asks for comes with the word off too, so that both runs check at the same moments.
static unsigned long taken[KINDS];
static uint64_t late_sum[KINDS], late_most[KINDS];

// In the runs compared event by event nothing falls due in the first 40 us after a tick: there the old ticker's check,
// asked for by a tick just before the due time, could still find it on its way in, where the new one waits a tick.
#define TICK_NS 250000ull
static uint64_t next_tick;
static int clear_of_ticks;
static uint64_t placed(uint64_t due) {
  if (!clear_of_ticks) return due;
  uint64_t tick_ticks = TICK_NS * TIME_BASE_HZ / NANOSECONDS, grid = next_tick * TIME_BASE_HZ / NANOSECONDS % tick_ticks;
  uint64_t past = (due + tick_ticks - grid) % tick_ticks, least = (uint64_t)(40 * US);
  return past < least ? due + least - past : due;
}

// What the game sets going: a register write, except for the devices no write announces.
static void start_device(int d, double microseconds) {
  hw_write(0xcc000000u, 0, 4);
  atomic_store(&due_at[d], placed(time_base() + (uint64_t)(microseconds * US)));
}

static void took(int kind, uint64_t due) {
  uint64_t late = time_base() - due;
  taken[kind]++, late_sum[kind] += late;
  if (late > late_most[kind]) late_most[kind] = late;
  if (print_events) printf("take %s due %.1f at %.1f\n", names[kind], (double)due / US, (double)time_base() / US);
}

void enter_exception(uint32_t kind, uint32_t handler) {
#ifndef REAL_THREADS
  extern int cr_differs(void);
  cr_differs();
#endif
  uint32_t was = cpu.msr;
  uint8_t cr[8];
  memcpy(cr, cpu.cr, sizeof cr);
  cpu.msr &= ~INTERRUPTS_ENABLED;
  if (kind == EXCEPTION_DECREMENTER) took(TIMER, decrementer_deadline);
  else for (int d = 0; d < DEV_COUNT; d++) {
    if (!(lines & (1u << d))) continue;
    took(d, raised_due[d]);
    hw_write(0xcc003000u, 1u << d, 4);
    atomic_fetch_and(&lines, ~(1u << d));
    if (d == DEV_VI) atomic_store(&due_at[d], placed(raised_due[d] + TIME_BASE_HZ / 60));
    if (d == DEV_AUDIO) atomic_store(&due_at[d], placed(raised_due[d] + TIME_BASE_HZ / 333));
    if (d == DEV_INPUT) atomic_store(&due_at[d], placed(raised_due[d] + TIME_BASE_HZ / 100));
    break;
  }
  memset(cpu.cr, 5, sizeof cpu.cr);
  memcpy(cpu.cr, cr, sizeof cr);
  cpu.msr = was;
  if (may_switch && !((time_base() / 977) % 5)) longjmp(other_thread, 1);  // The handler goes on in another thread.
}

#ifndef REAL_THREADS
static unsigned long sets, all_ticks;
// The host's time goes on; ticks come on the same grid whatever the game does.
static void pass(uint64_t ns) {
  uint64_t until = fake_ns + ns;
  while (next_tick <= until) {
    fake_ns = next_tick;
    next_tick += TICK_NS;
    int before = cpu.preempt;
    swhd_tick();
    all_ticks++, sets += !before && cpu.preempt;
  }
  fake_ns = until;
}

static int cr_lost;
static uint8_t cr_now[8];  // The code's condition register: what a check, and a context saved in it, must see.
static void guest_entry(void) {
  uint32_t v = (uint32_t)(fake_ns * 2654435761u >> 7);
  for (int f = 0; f < 8; f++) {
    cr_now[f] = (uint8_t)(v >> (f * 4) & 15);
    for (int b = 0; b < 4; b++) cpu.crb[4 * f + b] = cr_now[f] >> (3 - b) & 1;
  }
  if (cpu.preempt) swhd_poll(&cpu);
}

int cr_differs(void) { return cr_lost |= memcmp(cpu.cr, cr_now, sizeof cr_now) != 0; }

// One seed, one program: every choice comes from the seed alone, by turn, never from what the ticker did.
static int run(uint64_t from, double seconds, int quiet) {
  seed = from * 0x9e3779b97f4a7c15ull + 1;
  static uint64_t gx_signal;  // The commands thread's: raised at a moment of its own, with interrupts_signal_sent.
  uint64_t end = fake_ns + (uint64_t)(seconds * 1e9);
  next_tick = fake_ns + 100000;
  cpu.msr = INTERRUPTS_ENABLED;
  interrupts_io_poll = disc_poll, interrupts_io_busy = disc_busy;
  if (may_switch) setjmp(other_thread);
  static int begun;
  if (!begun) {
    begun = 1;
    if (alone < 0 || alone == DEV_VI) start_device(DEV_VI, 5000);
    if (alone < 0 || alone == DEV_AUDIO) start_device(DEV_AUDIO, 700);
    if (with_input) start_device(DEV_INPUT, 3000);  // Only the floor brings it.
  }
  while (fake_ns < end) {
    // A stretch of guest code: 1 to 20 us to its next function entry.
    pass(1000 + dice(19000));
    guest_entry();
    uint32_t what = dice(quiet ? 4000 : 400);
    if (alone >= 0) {
      static const int turns[KINDS] = {[DEV_VI] = -1, [DEV_AUDIO] = -1, [DEV_INPUT] = -1, [TIMER] = 0, [DEV_DSP] = 1, [DEV_DISC] = 2, [DEV_NET] = 3, [DEV_AI] = 4, [DEV_GX] = 5};
      what = what < 2 && !(alone == TIMER && decrementer_armed) ? (uint32_t)turns[alone] : 400;
    }
    if (what == 0) decrementer_set((uint32_t)(placed(time_base() + (uint64_t)(dice(4000) * US)) - time_base()));
    else if (what == 1 && !due_at[DEV_DSP] && !(lines & 1u << DEV_DSP)) start_device(DEV_DSP, 20 + dice(900));
    else if (what == 2 && !due_at[DEV_DISC] && !(lines & 1u << DEV_DISC)) start_device(DEV_DISC, 100 + dice(3000));
    else if (what == 3 && !due_at[DEV_NET] && !(lines & 1u << DEV_NET)) start_device(DEV_NET, 100 + dice(3000));
    else if (what == 4 && !due_at[DEV_AI] && !(lines & 1u << DEV_AI)) ai_playing = 1, start_device(DEV_AI, 100 + dice(3000));
    else if (what == 5 && !due_at[DEV_GX] && !(lines & 1u << DEV_GX)) {
      atomic_store(&due_at[DEV_GX], placed(time_base() + 12000));  // From the commands thread: no register write.
      interrupts_signal_sent();
      if (same_signals) cpu.preempt = 1;
    } else if (what == 6) {  // Interrupts off for a while, then on (mtmsr).
      cpu.msr = 0;
      for (uint32_t i = dice(60); i; i--) { pass(1000 + dice(19000)); guest_entry(); }
      cpu.msr = INTERRUPTS_ENABLED;
      swhd_cr_out(&cpu); interrupts_turned_on(); swhd_cr_in(&cpu);
    } else if (what == 7) {  // A check from kept code (emit.py's form), which the ticker isn't told of.
      if (!due_at[DEV_DSP] && !(lines & 1u << DEV_DSP)) dsp_answer = placed(time_base() + (uint64_t)((20 + dice(600)) * US));
      swhd_cr_out(&cpu); poll_interrupts(); swhd_cr_in(&cpu);
    }
    if (!due_at[DEV_AI]) ai_playing = 0;
  }
  return 0;
}
#endif

#ifdef REAL_THREADS
static atomic_int stop;
static void *commands_thread(void *unused) {
  while (!atomic_load(&stop)) {
    if (!atomic_load(&due_at[DEV_GX])) {
      atomic_store(&due_at[DEV_GX], time_base() + 12000);
      interrupts_signal_sent();
    }
    nanosleep(&(struct timespec){0, 700000}, 0);
  }
  return 0;
}
int main(void) {
  memory_start();
  wr32(0x80003010u, 1), wr32(0x80003020u, 1);
  cpu.msr = INTERRUPTS_ENABLED;
  start_device(DEV_VI, 5000), start_device(DEV_AUDIO, 700);
  pthread_t thread;
  if (pthread_create(&thread, 0, commands_thread, 0)) return 3;
  uint64_t end = time_base() + TIME_BASE_HZ * 20;
  // Until each has come often enough: TSan looks up a suppressed race the first time, and that holds this thread for
  // a second (the devices then catch up).
  while (time_base() < end && (taken[DEV_VI] < 60 || taken[DEV_AUDIO] < 100 || taken[DEV_GX] < 200 || taken[TIMER] < 100)) {
    if (__atomic_load_n(&cpu.preempt, __ATOMIC_RELAXED)) swhd_poll(&cpu);
    if (!decrementer_armed) decrementer_set((uint32_t)(1500 * US));
  }
  atomic_store(&stop, 1);
  pthread_join(thread, 0);
  CHECK(swhd_tick_deadline);
  CHECK(taken[DEV_VI] >= 60); CHECK(taken[DEV_AUDIO] >= 100); CHECK(taken[DEV_GX] >= 200); CHECK(taken[TIMER] >= 100);
  printf("ticks %lu polls %lu vi %lu audio %lu gx %lu timer %lu\n", swhd_ticks, swhd_polls, taken[DEV_VI], taken[DEV_AUDIO], taken[DEV_GX], taken[TIMER]);
  return finish();
}
#else
int main(int count, char **arguments) {
  if (count < 5) return 2;
  memory_start();
  wr32(0x80003010u, 1), wr32(0x80003020u, 1);  // The game's handlers (enter_exception).
  if (!strcmp(arguments[1], "on")) setenv("NX_WII_TICK_DEADLINE", "1", 1);
  else unsetenv("NX_WII_TICK_DEADLINE");
  swhd_tick_choose();
  CHECK_EQ(swhd_tick_deadline, !strcmp(arguments[1], "on"));
  int quiet = !strcmp(arguments[4], "quiet");
  with_input = quiet || !strcmp(arguments[4], "mixed");
  may_switch = !strcmp(arguments[4], "switch");
  for (int k = 0; k < KINDS; k++) if (!strcmp(arguments[4], names[k])) alone = k;
  if (!strcmp(arguments[4], "interpreted")) alone = DEV_DSP, interpreted = 1;
  with_input |= alone == DEV_INPUT;
  same_signals = clear_of_ticks = may_switch || !strcmp(arguments[4], "timed");
  print_events = !quiet;
  run(strtoull(arguments[2], 0, 10), atof(arguments[3]), quiet);
  for (int k = 0; k < KINDS; k++)
    printf("late %s %lu most %.1f mean %.1f\n", names[k], taken[k], (double)late_most[k] / US, taken[k] ? (double)late_sum[k] / taken[k] / US : 0.0);
  if (!cr_lost) printf("cr kept\n");
  printf("count ticks %lu sets %lu polls %lu unshown %.1f\n", all_ticks, sets, swhd_polls, (double)longest_unshown / US);
  printf("reasons");
  for (int i = 0; i < 9; i++) printf(" %lu", swhd_tick_reasons[i]);
  printf("\n");
  return finish();
}
#endif
