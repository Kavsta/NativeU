#define _GNU_SOURCE
// Reads the stream of commands the game sends to the graphics chip.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#if defined(__linux__) || defined(__APPLE__)
#include <sys/mman.h>
#ifdef __linux__
#include <linux/futex.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/semaphore.h>
#endif
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#undef interface
#endif

#include "timeline.h"
#include "cpu.h"
#include "cpu_log.h"
#include "gx_zones.h"
#include "debug.h"
#include "title.h"
#include "gx_tint.h"
#include "gx.h"
#include "gx_backend.h"
#include "gaps.h"
#include "hardware.h"
#include "memory_watch.h"
#ifdef __SWITCH__
#include "../../platform/switch/src/nx_census.h"  // NX_WII_CENSUS=1: the pipe's counts and times.
// Off (the play arms), one load and a branch a burst: no calls.
#define CENSUS_START() (nx_census_on ? nx_census_start_pipe() : 0)
#define CENSUS_ADD(kind, start, bytes) do { if (nx_census_on) nx_census_add_pipe(NX_CENSUS_##kind, (start), (bytes)); } while (0)
#else
#define CENSUS_START() 0
#define CENSUS_ADD(kind, start, bytes) ((void)(start))
#endif

enum {
  COMMAND_NOP = 0x00, COMMAND_CP = 0x08, COMMAND_XF = 0x10, COMMAND_XF_INDEXED_A = 0x20,
  COMMAND_XF_INDEXED_D = 0x38, COMMAND_CALL_LIST = 0x40, COMMAND_METRICS = 0x44, COMMAND_INVALIDATE = 0x48, COMMAND_BP = 0x61,
  COMMAND_DRAW = 0x80, COMMAND_DRAW_LAST = 0xbf,
};
enum {
  BP_MASK = 0xfe, BP_DRAW_DONE = 0x45, BP_TOKEN = 0x47, BP_TOKEN_NOW = 0x48, BP_COPY = 0x52,
  BP_LOAD_PALETTE = 0x65, BP_BOUNDING_BOX = 0x55, BP_PIXEL_FORMAT = 0x43, PIXEL_FORMAT_MASK = 7, PIXEL_FORMAT_DEPTH = 3, BP_TEV_REGISTER = 0xe0, TEV_KONST_FLAG = 0x800000,
  BP_GEN_MODE = 0x00, MULTISAMPLE_BIT = 9, BP_PRELOAD = 0x63,
  PIXEL_FORMAT_RGB565_Z16 = 2, PIXEL_FORMAT_Y8 = 4, DEPTH_FORMAT_SHIFT = 3,
};
enum { XF_CLIP_DISABLE = 0x1005 };
enum {
  PIPE_FIRST = 0xcc008000u, PIPE_LAST = 0xcc008fffu, CP_STATUS = 0xcc000000u, PE_STATUS = 0xcc00100au,
  PE_TOKEN_VALUE = 0xcc00100eu, CP_IDLE = 0x0c, PE_ENABLE_BITS = 3, PE_TOKEN_DONE = 4, PE_FINISH_DONE = 8,
  COPY_CLEAR_BIT = 11, COPY_TO_SCREEN_BIT = 14,
  PI_FIFO_BASE = 0xcc00300cu, PI_FIFO_END = 0xcc003010u, PI_FIFO_WRITE = 0xcc003014u, PI_ADDRESS_MASK = 0x1fffffffu,
  PI_FIFO_RESET = 0xcc003018u, FIFO_RESET = 1,
  CP_CONTROL = 0xcc000002u, CP_FIFO_BASE = 0xcc000020u, CP_FIFO_END = 0xcc000024u,
  CP_FIFO_WRITE = 0xcc000034u, CP_FIFO_READ = 0xcc000038u, CP_REGISTERS_END = 0xcc000040u,
  CP_DISTANCE_LOW = 0xcc000030u, CP_DISTANCE_HIGH = 0xcc000032u,
  CONTROL_READ_ENABLE = 1, CONTROL_INTERRUPT_ENABLE = 2, CONTROL_LINK = 0x10, CONTROL_BREAK_ENABLE = 0x20,
  MSR_INTERRUPTS = 0x8000,
  CP_BREAKPOINT = 0xcc00003cu, CP_STATUS_BREAK = 0x10, CP_STATUS_OVERFLOW = 1, CP_STATUS_UNDERFLOW = 2,
  CONTROL_OVERFLOW_ENABLE = 4, CONTROL_UNDERFLOW_ENABLE = 8, CP_CLEAR = 0xcc000004u, CP_HIGH_MARK = 0xcc000028u, CP_LOW_MARK = 0xcc00002cu,
};
enum { MAX_UNDRAWN_VERTICES = 3 };
// The stream holds at least one whole command, or the largest draw would wait forever.
// That is 65,535 vertices of 129 bytes: nine matrix indexes, a position and nine normal
// values as floats, two four-byte colors and eight pairs of float coordinates.
enum { LARGEST_VERTEX_BYTES = 9 + 3 * 4 + 9 * 4 + 2 * 4 + 8 * 2 * 4, LARGEST_DRAW_BYTES = 3 + 65535 * LARGEST_VERTEX_BYTES };
#define STREAM_BYTES (9u * 1024u * 1024u)
_Static_assert(STREAM_BYTES >= LARGEST_DRAW_BYTES, "a draw must fit the stream");
#define BURST_BYTES 32u
#define CP_ARRAY_BASE 0xa0
#define CP_ARRAY_STRIDE 0xb0
#define XF_INDEXED_FIRST_ARRAY 12
// The game finishes its bookkeeping just after asking, as a real chip takes time,
// so "finished" and "token reached" must not arrive at once.
#define SIGNAL_DELAY_TICKS 12000u

GxState gx;
GxStats gx_stats;
unsigned gx_cp_written = 1, gx_settings_written = 1, gx_xf_written[XF_PARTS] = {1, 1, 1, 1};

// The XF memory a write lands in: matrices from 0, normal matrices from 0x400, the
// matrices applied after from 0x500, lights from 0x600, and settings from 0x1000.
void gx_xf_note(uint32_t address, uint32_t count) {
  static const uint32_t starts[XF_PARTS + 1] = {0, 0x400, 0x500, 0x600, 0x1000};
  uint32_t end = address + count;
  for (int part = 0; part < XF_PARTS; part++) {
    if (address < starts[part + 1] && end > starts[part]) gx_xf_written[part]++;
  }
  if (end > starts[XF_PARTS]) gx_settings_written++;
}

// Also, while the commands have a thread with a ring that is not mapped twice, the place a
// command crossing the ring's end is put together (parse_wrapped): the stream is unused then.
static uint8_t stream[STREAM_BYTES];
static uint32_t stream_used;
// The CPU's write-gather pipe (cpu.h): translated stores may append to it inline.
_Static_assert(sizeof(((GxPipe *)0)->bytes) == BURST_BYTES, "the pipe holds one burst");
GxPipe gx_pipe;
#define burst gx_pipe.bytes
#define burst_used gx_pipe.used
static uint32_t pe_enabled;
// The token's value and the signals' status are set by the game's thread, and with a
// BP_TOKEN_NOW also by the commands thread, which reads the status to do it.
static _Atomic uint32_t pe_status, pe_token;
// The last token the chip came to. The game sees it (pe_token) when that token's interrupt
// is raised, not when it's parsed: the chip here is through a frame's tokens in
// microseconds, and a handler still on its way for an earlier one would read the frame's
// last token, which then came round again with its own interrupt. Mario & Sonic at the
// Olympic Winter Games wakes its main thread on that token, so the second one ended its
// wait for the screen and the game ran hundreds of frames a second.
static _Atomic uint32_t token_parsed;
static int frame_shown;  // A copy to the screen was just read.
void interrupts_signal_sent(void);  // interrupts.c
// Every token and draw done the chip comes to gets its own interrupt, in the order the chip
// came to them, a token's with its own value. The chip here can be through several before the
// game's thread looks (a frame's end token, then the next frame's start token, while that
// thread is busy or not scheduled): kept in one place, a later one overwrote the one waiting,
// so the game read the frame's start token where its end should have been, never freed the
// frame, gave up on it 10 retraces later (GXAbortFrame) and showed no picture again (Boom
// Blox, more often on a loaded machine). Written on the commands thread, taken on the game's.
enum { SIGNALS = 256 };
typedef struct { uint64_t due; uint32_t token; int finish; } Signal;
static Signal signals[SIGNALS];
static unsigned signal_first, signal_count;  // Under signal_lock.
static atomic_flag signal_lock = ATOMIC_FLAG_INIT;
static _Atomic unsigned tokens_waiting, finishes_waiting;
static _Atomic uint64_t signal_next_due;  // The first's, or 0 with none waiting.
static _Atomic unsigned long long signals_merged;  // A full queue: the newest joins the last of its kind.

static void signals_lock(void) { while (atomic_flag_test_and_set_explicit(&signal_lock, memory_order_acquire)) {} }
static void signals_unlock(void) { atomic_flag_clear_explicit(&signal_lock, memory_order_release); }

static void signal_add(int finish, uint32_t token) {
  uint64_t due = time_base() + SIGNAL_DELAY_TICKS;
  signals_lock();
  if (signal_count == SIGNALS) {
    atomic_fetch_add(&signals_merged, 1);
    unsigned i = signal_count;
    while (i-- > 0 && signals[(signal_first + i) % SIGNALS].finish != finish) {}
    if (i == (unsigned)-1) {  // All of the other kind: the newest becomes this one, so it isn't lost.
      i = signal_count - 1;
      atomic_fetch_sub(finish ? &tokens_waiting : &finishes_waiting, 1);
      atomic_fetch_add(finish ? &finishes_waiting : &tokens_waiting, 1);
      signals[(signal_first + i) % SIGNALS].finish = finish;
    }
    signals[(signal_first + i) % SIGNALS].token = token;
  } else {
    signals[(signal_first + signal_count++) % SIGNALS] = (Signal){due, token, finish};
    atomic_fetch_add(finish ? &finishes_waiting : &tokens_waiting, 1);
    if (signal_count == 1) atomic_store(&signal_next_due, due);
  }
  signals_unlock();
}

// The first signal waiting, if it's due by `now`.
static int signal_take(uint64_t now, Signal *taken) {
  if (!atomic_load(&signal_next_due) || now < atomic_load(&signal_next_due)) return 0;
  signals_lock();
  int got = signal_count && now >= signals[signal_first].due;
  if (got) {
    *taken = signals[signal_first];
    signal_first = (signal_first + 1) % SIGNALS;
    signal_count--;  // The caller lowers the waiting count once the signal is raised.
    atomic_store(&signal_next_due, signal_count ? signals[signal_first].due : 0);
  }
  signals_unlock();
  return got;
}
static int at_breakpoint;
static uint32_t fifo_flags;  // Overflow and underflow, until the game clears them.
// Games that drive the chip with breakpoints check at a retrace that the frame token is
// exactly the next one, as a real chip takes that long over a frame. They may check only
// every other retrace, at 30 fps. This chip is instant, so it pauses after each token
// until the game has read it, or a few retraces pass if it never does.
enum { HOLD_RETRACES_AT_MOST = 120 };  // A last resort: a retrace can pass while interrupts are off.
enum { BP_COPY_ADDRESS = 0x4b };  // Where a copy goes, in 32-byte units.
static int paces_by_token, held_at_token, token_seen, retraces_held;
enum { SCREEN_COPIES_KEPT = 4 };  // Enough for triple buffering.
static uint32_t screen_copies[SCREEN_COPIES_KEPT];  // Where the latest copies to the screen went.
static unsigned screen_copy_count;

int gx_screen_copy_went_to(uint32_t address) {
  for (int i = 0; i < SCREEN_COPIES_KEPT; i++) if (screen_copies[i] && ((screen_copies[i] ^ address) & 0x1fffffff) == 0) return 1;
  return 0;
}
static enum { RUNNING, WAITING_FOR_RETRACE, RESUME_DUE } resume_state;

// WII_RECOMP_FIFO_TRACE=1 (a diagnostic, off by default; boomblox-abortfix-0101): the FIFO's register writes
// (with the caller), reads of the token and status, tokens and draw-dones as the chip comes to them and as
// their interrupts are raised, and what each pump hands the chip, kept in a ring of the last events. Printed
// at each of the first aborts (the events since the last print), 1.5 s after the last abort and in the stall
// report. WII_RECOMP_FIFO_TRACE_PEEK=r13-5ee0,8064e908x4,... adds guest words to each print (r13-relative or
// absolute, xN for N words).
enum { TRACE_EVENTS = 2048 };
enum { T_WRITE = 1, T_READ, T_ABORT, T_TOKEN, T_TOKEN_NOW, T_DONE, T_RAISE_TOKEN, T_RAISE_DONE, T_PUMP, T_STALL };
typedef struct { uint64_t ns; uint32_t kind, a, b, c; } TraceEvent;
static TraceEvent trace_ring[TRACE_EVENTS];
static _Atomic uint64_t trace_count;
static int trace_on = -1;
static uint64_t trace_printed, trace_last_abort_ns;
static int trace_after_printed = 1;
static uint32_t trace_last_read_address, trace_last_read_value;

static int tracing(void) {
  if (trace_on < 0) {
    const char *word = getenv("WII_RECOMP_FIFO_TRACE");
    trace_on = word && !strcmp(word, "1");
    if (trace_on) fprintf(stderr, "gx: FIFO trace on (WII_RECOMP_FIFO_TRACE=1)\n");
  }
  return trace_on;
}

static void trace(uint32_t kind, uint32_t a, uint32_t b, uint32_t c) {
  if (trace_on <= 0 && !tracing()) return;
  uint64_t n = atomic_fetch_add(&trace_count, 1);
  trace_ring[n % TRACE_EVENTS] = (TraceEvent){host_nanoseconds(), kind, a, b, c};
}

static void trace_peeks(void) {
  const char *list = getenv("WII_RECOMP_FIFO_TRACE_PEEK");
  if (!list) return;
  char copy[512];
  snprintf(copy, sizeof copy, "%s", list);
  fprintf(stderr, "fifo trace peek:");
  for (char *save = 0, *item = strtok_r(copy, ",", &save); item; item = strtok_r(0, ",", &save)) {
    uint32_t address, count = 1;
    char *times = strchr(item, 'x');
    if (times) count = (uint32_t)strtoul(times + 1, 0, 10), *times = 0;
    if (!strncmp(item, "r13", 3)) address = cpu.r[13] + (uint32_t)strtol(item + 3, 0, 16);
    else address = (uint32_t)strtoul(item, 0, 16);
    fprintf(stderr, " %s=", item);
    for (uint32_t i = 0; i < count && i < 16; i++) fprintf(stderr, "%s%08x", i ? "," : "", host(address + 4 * i) ? rd32(address + 4 * i) : 0xdeadbeefu);
  }
  fprintf(stderr, "\n");
}

static void trace_print(const char *why, unsigned most) {
  if (trace_on <= 0) return;
  uint64_t end = atomic_load(&trace_count), start = trace_printed;
  if (end - start > most) start = end - most;
  if (end - start > TRACE_EVENTS) start = end - TRACE_EVENTS;
  static const char *const names[] = {"?", "write", "read", "abort", "token", "token-now", "draw-done", "raise-token", "raise-done", "pump", "stall"};
  fprintf(stderr, "fifo trace (%s): events %llu..%llu\n", why, (unsigned long long)start, (unsigned long long)end);
  uint64_t first_ns = trace_ring[start % TRACE_EVENTS].ns;
  for (uint64_t i = start; i < end; i++) {
    TraceEvent e = trace_ring[i % TRACE_EVENTS];
    fprintf(stderr, "ft %8.3f %-11s %08x %08x %08x\n", (double)(e.ns - first_ns) / 1e6, e.kind < sizeof names / sizeof *names ? names[e.kind] : "?", e.a, e.b, e.c);
  }
  trace_peeks();
  trace_printed = end;
}

// WII_RECOMP_GX_STALL_TEST=<ms>@<picture>[t<token>][@...] (a test word, off by default): the commands thread
// sleeps that long once, at the first copy to the screen from that picture on (or with t<token>, at the first
// token of that value, hex), as a real chip never would: the game's frame watchdog then aborts the frame, the
// way a first host shader compile on an emulator made it (boomblox-abortfix-0101). Up to 8 stalls.
static void stall_test(int token) {
  static int read;
  static unsigned ms, pictures[8], tokens[8], done[8], count;
  if (!read) {
    read = 1;
    const char *word = getenv("WII_RECOMP_GX_STALL_TEST");
    if (word) {
      ms = (unsigned)strtoul(word, 0, 10);
      for (const char *at = strchr(word, '@'); at && count < 8; at = strchr(at + 1, '@')) {
        char *rest;
        pictures[count] = (unsigned)strtoul(at + 1, &rest, 10);
        tokens[count++] = *rest == 't' ? (unsigned)strtoul(rest + 1, 0, 16) : 0;
      }
      fprintf(stderr, "gx: the chip stalls %u ms at %u places (WII_RECOMP_GX_STALL_TEST)\n", ms, count);
    }
  }
  for (unsigned i = 0; i < count; i++) {
    if (!done[i] && gx_stats.to_screen >= pictures[i] && (unsigned)token == tokens[i]) {
      done[i] = 1;
      trace(T_STALL, ms, gx_stats.to_screen, (uint32_t)token);
      struct timespec pause = {ms / 1000, (long)(ms % 1000) * 1000000L};
      nanosleep(&pause, 0);
    }
  }
}

static uint32_t big32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint32_t big16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

static void raise_pe(uint32_t done, uint32_t enable, int irq) {
  pe_status |= done;
  if (pe_enabled & enable) raise_irq(irq);
}

// Copy settings the picture copies don't follow yet. Bits from Dolphin's UPE_Copy.
static void copy_gaps(uint32_t control) {
  int to_screen = (control >> COPY_TO_SCREEN_BIT) & 1;
  uint32_t gamma = (control >> 7) & 3, field = (control >> 12) & 3, y_scale = gx.bp[0x4e] & 0x1ff;
  if (to_screen && gamma) gap_hit("pixel.gamma_on_xfb_copy_1_0_1_7_2_2", gamma);
  // A copy to the screen fills the window whatever its height, so scaling it taller for a
  // TV's lines, or copying half a picture for one field of it, shows the same: the field is
  // stretched over the window. Copies anywhere else would come out the wrong height.
  if (!to_screen && ((control >> 10) & 1) && y_scale != 0x100) gap_hit("pixel.copy_y_scale", y_scale);
  if (!to_screen && field) gap_hit("pixel.field_copy_frame_to_field", field);
}

// Pixel settings we don't follow, named as the game sets them. Bits from Dolphin's BPMemory.h.
static void setting_gaps(uint32_t reg, uint32_t data) {
  if (reg == BP_GEN_MODE) {
    if ((data >> MULTISAMPLE_BIT) & 1) gap_hit("pixel.multisample_and_aa_modes", MULTISAMPLE_BIT);
  } else if (reg == BP_PIXEL_FORMAT) {
    uint32_t format = data & PIXEL_FORMAT_MASK;
    if (format == PIXEL_FORMAT_RGB565_Z16) gap_hit("pixel.z16_precision_formats", (data >> DEPTH_FORMAT_SHIFT) & 7);
    else if (format >= PIXEL_FORMAT_Y8) gap_hit("pixel.efb_y8_u8_v8_yuv420", format);
  } else if (reg == BP_PRELOAD && data) {
    gap_hit("gx.0x60_0x63_texture_preload", data);  // The SDK writes 0 here to end a sync.
  }
}

// A real chip takes milliseconds over a frame, so it never finishes two for one field of
// the screen. This one is through a frame in microseconds, and a game paced by the chip
// rather than the screen runs away: Mario & Sonic at the Olympic Winter Games, once its
// "drawing done" flag is a frame out of step, is woken from its wait for the screen by each
// frame's end and made 600 to 900 frames a second. So a picture copied to a new
// framebuffer in the same field as the last, and less than a third of a field after it,
// waits on the commands thread until the screen's next field. Two further apart are let
// through: a frame that takes about a field (Mario Sports Mix on a small machine) ends
// now just before a field begins and now just after, and holding the second of those
// made every tenth picture late. But no more pictures than fields are let through over
// time: each field allows one, a field that passed with none leaves its one for the next
// (so the two of Mario Sports Mix pass), and a picture with none left waits for the next
// field. Without that the same game, in a scene its frames take 11 to 15 ms, made 68
// pictures a second for a screen that shows 60, and its models came out torn into long
// triangles across the picture; held to the screen's count they are whole.
// The wait also ends a field after the last one began by the host's clock: the game's
// thread, which counts the fields, may be waiting for this thread.
// WII_RECOMP_FRAMES_UNHELD=1 turns it off.
static _Atomic unsigned fields_begun;
static _Atomic uint64_t field_began;  // Host nanoseconds.
// Worked out by the video interface on the game's thread, as each field begins: the
// commands thread can't ask vi.c, whose timing the game's thread rewrites when it
// changes the video mode.
static _Atomic uint64_t field_length = 1000000000ull / 60;
static _Thread_local int on_commands_thread;
static void run_handed(int between);
static void idle_wait(void);
void graphics_show_commands(void);  // Bursts held back by WII_RECOMP_PIPE_BLOCK shown now (the game's thread; else nothing).

static void hold_for_field(uint32_t address) {
  enum { MOST_ALLOWED = 2 };
  static unsigned last_field = ~0u, counted_field;
  static uint32_t last_address;
  static uint64_t last_time;
  static int off = -1, allowed = MOST_ALLOWED;
  if (off < 0) off = getenv("WII_RECOMP_FRAMES_UNHELD") != 0;
  unsigned field = atomic_load(&fields_begun);
  uint64_t field_time = gx_field_nanoseconds(), now = host_nanoseconds();
  int new_picture = address != last_address;
  allowed += (int)(field - counted_field);
  if (allowed > MOST_ALLOWED) allowed = MOST_ALLOWED;
  counted_field = field;
  int close = field == last_field && now - last_time < field_time / 3;
  if (!off && on_commands_thread && new_picture && (close || allowed <= 0)) {
    uint64_t give_up = atomic_load(&field_began) + field_time + 2000000u;
    TIMELINE_BEGIN("held for the field");
    int zone = gx_zone_enter(ZONE_GX_HELD);
    while (atomic_load(&fields_begun) == field && host_nanoseconds() < give_up) {
      run_handed(1);
      // A picture held for its moment on the screen comes due during this wait as at any
      // other time: left until the wait was over, it was shown late and the next one right
      // after it, two pictures 3 ms apart and then none for 30.
      if (gx_backend->show_held) gx_backend->show_held();
      idle_wait();
    }
    gx_zone_leave(zone);
    TIMELINE_END("held for the field");
    unsigned after = atomic_load(&fields_begun);
    allowed += (int)(after - counted_field);
    if (allowed > MOST_ALLOWED) allowed = MOST_ALLOWED;
    counted_field = field = after;
    now = host_nanoseconds();
  }
  if (new_picture) {
    last_time = now;
    if (allowed > 0) allowed--;
  }
  last_field = field;
  last_address = address;
}

static void write_bp(uint32_t value) {
  uint32_t reg = value >> 24, data = value & 0xffffff;
  if (reg == GX_TINT_REGISTER) {  // The runtime's own mark (gx_tint.h): no register of the chip's, nothing is stored.
    if (gx_tint_marked(data)) {  // The colours and the textures differ: nothing kept from the registers holds.
      gx_settings_written++;
      for (int part = 0; part < XF_PARTS; part++) gx_xf_written[part]++;
    }
    return;
  }
  if (reg == GX_TINT_HIDE_REGISTER) {  // The runtime's hide window (gx_tint.h): only which draws are left out changes.
    gx_tint_hide_marked(data);
    return;
  }
  if (reg == GX_TRACE_REGISTER) {  // A test word's trace mark (gx_tint.h): nothing is stored.
    gx_trace_now = data;
    return;
  }
  gx_settings_written++;
  if (reg == BP_MASK) {
    gx.bp[BP_MASK] = data;
    return;
  }
  uint32_t mask = gx.bp[BP_MASK] ? gx.bp[BP_MASK] : 0xffffff;
  gx.bp[reg] = (gx.bp[reg] & ~mask) | (data & mask);
  gx.bp[BP_MASK] = 0;
  if (reg == BP_GEN_MODE || reg == BP_PIXEL_FORMAT || reg == BP_PRELOAD) setting_gaps(reg, gx.bp[reg]);
  if (reg >= BP_TEV_REGISTER && reg < BP_TEV_REGISTER + 8) {
    uint32_t *bank = data & TEV_KONST_FLAG ? gx.tev_konst : gx.tev_color;
    bank[reg - BP_TEV_REGISTER] = gx.bp[reg];
  }
  if (reg == BP_DRAW_DONE) {
    TIMELINE_MOMENT("draw done read");
    gx_stats.draw_done++;
    trace(T_DONE, 0, 0, 0);
    signal_add(1, 0);
    interrupts_signal_sent();
  }
  else if (reg == BP_TOKEN || reg == BP_TOKEN_NOW) {
    atomic_store(&token_parsed, data & 0xffff);
    trace(reg == BP_TOKEN ? T_TOKEN : T_TOKEN_NOW, data & 0xffff, atomic_load(&tokens_waiting), 0);
    // With no interrupt for it, the value shows at once unless a handler is on its way.
    if (reg == BP_TOKEN_NOW && !atomic_load(&tokens_waiting) && !(pe_status & PE_TOKEN_DONE)) pe_token = data & 0xffff;
    TIMELINE_MOMENT("token read");
    if (reg == BP_TOKEN) signal_add(0, data & 0xffff);
    interrupts_signal_sent();
    if (reg == BP_TOKEN && (data & 0xffff)) stall_test((int)(data & 0xffff));
    if (reg == BP_TOKEN && paces_by_token) {
      held_at_token = 1;
      token_seen = retraces_held = 0;
    }
  } else if (reg == BP_LOAD_PALETTE) {
    gx_load_palette();
  } else if (reg == BP_BOUNDING_BOX || reg == BP_BOUNDING_BOX + 1) {
    gx_bounding_box_write((int)reg, gx.bp[reg]);
  } else if (reg == BP_COPY) {
    gx_stats.copies++;
    copy_gaps(data);
    if (data & (1u << COPY_TO_SCREEN_BIT)) {
      static uint64_t last_frame;
      uint64_t frame_time = time_base();
      float gap = last_frame ? (float)(frame_time - last_frame) / 60750.0f : 0;  // 60,750 ticks to the millisecond.
      if (gap > gx_stats.worst_frame_ms) gx_stats.worst_frame_ms = gap;
      last_frame = frame_time;
      stage_frame(gap);
      gx_stats.to_screen++;
      screen_copies[screen_copy_count++ % SCREEN_COPIES_KEPT] = gx.bp[BP_COPY_ADDRESS] << 5;
    }
    // The chip copies the picture out first, then clears for the next frame.
    if (data & (1u << COPY_TO_SCREEN_BIT)) {
      stall_test(0);
      hold_for_field(gx.bp[BP_COPY_ADDRESS] << 5);
      gx_bounding_box_off();  // As Dolphin does at a copy to the screen.
      uint64_t present_start = time_base();
      TIMELINE_BEGIN("present");
      int zone = gx_zone_enter(ZONE_GX_PRESENT);
      gx_present();
      gx_zone_leave(zone);
      TIMELINE_END("present");
      timeline_frame_shown();
      stage_add(STAGE_PRESENT, time_base() - present_start);
      frame_shown = 1;
    }
    else {
      int zone = gx_zone_enter(ZONE_GX_COPY);
      gx_copy_to_texture(data, (gx.bp[BP_PIXEL_FORMAT] & PIXEL_FORMAT_MASK) == PIXEL_FORMAT_DEPTH);
      gx_zone_leave(zone);
    }
    if (data & (1u << COPY_CLEAR_BIT)) {
      TIMELINE_BEGIN("clear");
      int zone = gx_zone_enter(ZONE_GX_CLEAR);
      gx_clear();
      gx_zone_leave(zone);
      TIMELINE_END("clear");
    }
  }
}

static void load_indexed(int command, uint32_t value) {
  int array = XF_INDEXED_FIRST_ARRAY + (command - COMMAND_XF_INDEXED_A) / 8;
  uint32_t index = value >> 16, count = ((value >> 12) & 15) + 1, address = value & 0xfff;
  uint32_t source = (gx.cp[CP_ARRAY_BASE + array] + index * (gx.cp[CP_ARRAY_STRIDE + array] & 0xff)) | 0x80000000u;
  for (uint32_t i = 0; i < count && address + i < XF_SIZE; i++) gx.xf[address + i] = rd32(source + i * 4);
  gx_xf_note(address, count);
}

// The memory a called list reads, or 0 when any of it lies outside the memory it starts
// in, as Dolphin's InterpretDisplayList declines such a list. A length taken from stray
// bytes, as when the parser has strayed into data, would otherwise walk it past the end of
// main memory, through the guard pages and out of the window: Boom Blox did so once.
static uint8_t *list_memory(uint32_t address, uint32_t bytes) {
  uint8_t *first = host(address);
  if (!first) return 0;
  // The end of the one memory it starts in: MEM1, MEM2 or the locked cache. A list may not
  // cross from one into the next, though both ends would be memory.
  uint32_t physical = address & 0x3fffffffu;
  uint32_t end = physical < MEM1_SIZE ? MEM1_SIZE
               : physical - MEM2_START < MEM2_SIZE ? MEM2_START + MEM2_SIZE : LOCKED_CACHE_PHYSICAL + LOCKED_CACHE_SIZE;
  return bytes <= end - physical ? first : 0;
}

// Parses one command, returns its bytes, or 0 if it isn't all here yet.
static uint32_t parse_command(const uint8_t *p, uint32_t left) {
  int command = p[0];
  // 0x44 starts the chip's counters for a profiler, and is one byte, as Dolphin's OpcodeDecoding.cpp reads it.
  if (command == COMMAND_NOP || command == COMMAND_INVALIDATE || command == COMMAND_METRICS) return 1;
  if (command == COMMAND_BP) {
    if (left < 5) return 0;
    write_bp(big32(p + 1));
    return 5;
  }
  if (command == COMMAND_CP) {
    if (left < 6) return 0;
    gx.cp[p[1]] = big32(p + 2);
    gx_cp_written++;
    gx_settings_written++;
    return 6;
  }
  if (command == COMMAND_XF) {
    if (left < 5) return 0;
    uint32_t count = big16(p + 1) + 1, address = big16(p + 3), bytes = 5 + count * 4;
    if (left < bytes) return 0;
    for (uint32_t i = 0; i < count && address + i < XF_SIZE; i++) gx.xf[address + i] = big32(p + 5 + i * 4);
    gx_xf_note(address, count);
    // Turning clipping off only changes what lies outside the view. Not followed.
    if (address <= XF_CLIP_DISABLE && address + count > XF_CLIP_DISABLE && gx.xf[XF_CLIP_DISABLE]) gap_hit("gx.0x1005_clip_disable", gx.xf[XF_CLIP_DISABLE]);
    return bytes;
  }
  if (command >= COMMAND_XF_INDEXED_A && command <= COMMAND_XF_INDEXED_D && !(command & 7)) {
    if (left < 5) return 0;
    load_indexed(command, big32(p + 1));
    return 5;
  }
  if (command == COMMAND_CALL_LIST) {
    if (left < 9) return 0;
    uint32_t address = big32(p + 1) | 0x80000000u, list_bytes = big32(p + 5);
    uint8_t *list = list_memory(address, list_bytes);
    static int refused;
    if (!list && host(address) && refused++ < 20) fprintf(stderr, "gx: a list at %08x of %u bytes runs past its memory, so it's skipped\n", address, list_bytes);
    if (list) {
      GxCalledList outer = gx_called_list;
      // Watched only for keeping its draws (gx_read_list_vertices): watching takes a lock for each call,
      // and a list the game rewrites every frame would stop its thread at the first write each time.
      gx_called_list = (GxCalledList){address, list_bytes, gx_lists_kept() ? watch_range(address, list_bytes) : WATCH_NONE, list};
      gx_record_list_enter();
      gx_parse(list, list_bytes);
      gx_record_list_leave();
      gx_called_list = outer;
    }
    return 9;
  }
  if (command >= COMMAND_DRAW && command <= COMMAND_DRAW_LAST) {
    if (left < 3) return 0;
    int format = command & 7, primitive = (command >> 3) & 7, count = (int)big16(p + 1);
    uint32_t bytes = 3 + gx_vertices_size(format, count);
    if (left < bytes) return 0;
    if (count <= MAX_VERTICES) {
      gx_stats.draws++;
      gx_vertex_format = format;
      if (gx_draw_wanted(primitive, count)) {
        Vertex *room = gx_draw_reserve(count);
        int zone = gx_zone_enter(ZONE_GX_DRAW), part = gx_zone_enter_fine(ZONE_GX_VERTEX);
        int kept = gx_called_list.start ? gx_read_list_vertices(p + 3, format, count, room) : gx_read_vertices(p + 3, format, count, room);
        if (gx_tint_on()) gx_tint_vertex_colors(room[0].color[0], sizeof(Vertex), kept, 2);  // (gx_tint.h) kept lists stay untinted
        gx_zone_leave(part);
        gx_draw(primitive, kept);
        gx_zone_leave(zone);
      } else if (gx_draw_expanded(primitive, format, p + 3, count)) {
      } else if (count) {
        Vertex too_few[MAX_UNDRAWN_VERTICES];  // Nothing to draw, but the last normal still counts.
        gx_read_vertices(p + 3, format, count, too_few);
      }
    }
    return bytes;
  }
  static int warnings;
  if (warnings++ < 20) fprintf(stderr, "gx: unknown command %02x\n", command);
  return 1;
}

// Each command read is also offered to a recording (gx_record.c), which ends its frames
// after the command that showed one.
static uint32_t parse_one(const uint8_t *p, uint32_t left) {
  uint32_t used = parse_command(p, left);
  if (used && gx_recording) gx_record_command(p, used);
  if (frame_shown) {
    frame_shown = 0;
    gx_record_frame_shown();
  }
  return used;
}

void gx_parse(const uint8_t *data, uint32_t bytes) {
  uint32_t at = 0;
  while (at < bytes) {
    uint32_t used = parse_one(data + at, bytes - at);
    if (!used) break;
    at += used;
  }
}

static uint32_t read_pair(uint32_t low_address) {
  return ((hw_peek(low_address + 2, 2) << 16) | hw_peek(low_address, 2)) & PI_ADDRESS_MASK;
}

static void write_pair(uint32_t low_address, uint32_t value) {
  hw_poke(low_address, value & 0xffff, 2);
  hw_poke(low_address + 2, value >> 16, 2);
}

// The chip runs beside the CPU on a Wii, and the game already waits for it through
// tokens and draw done. So commands go to a thread of their own, through a ring mapped
// twice in a row, which lets a command crossing the end read as one piece. A game using
// FIFO breakpoints needs the chip in step with it, and stays on this thread, as does
// WII_RECOMP_GX_INLINE=1.
// Horizon can't map memory twice in a row, so there the ring is plain memory: the writer
// splits a copy across the end, and a command crossing it is put together in a spare buffer
// once it is all there (parse_wrapped). The Switch runs the commands on the game's thread
// unless NX_WII_GX_THREAD=1, which also puts the thread on a core of its own
// (NX_WII_GX_CORE, platform/switch/src/nx_gx_thread.c). WII_RECOMP_GX_RING=copy takes the
// plain ring on any system, for tests.
static int threaded = -1;
static int ring_copies;
static uint64_t ring_added;  // Every byte handed to the commands thread, for the stream report.
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32) || defined(__SWITCH__)
#ifdef WII_TEST_RING_BYTES
#define RING_BYTES (WII_TEST_RING_BYTES)  // Tests: a small ring, to turn over and fill often.
#else
#define RING_BYTES (16u * 1024u * 1024u)
#endif
#define EMPTY_TURNS_BEFORE_SLEEP 200
#define EMPTY_SLEEP_NANOSECONDS 50000
static uint8_t *ring;
static _Atomic uint64_t ring_written, ring_parsed;
// Where GXAbortFrame reset the FIFO, in the ring's bytes, oldest first. A command begun before a cut
// but not finished there is dropped, as Dolphin's PI_FIFO_RESET resets the video thread's buffer:
// what came after it is the game's fresh FIFO, not the rest of that command, and a draw waiting for
// vertices that will never come stopped the picture for good. Every cut the commands thread hasn't
// reached is kept (boomblox-abortfix-0101): with one place, a second reset while the thread was still
// held up before the first moved it, the command cut short at the first ran on into the fresh FIFO,
// and the parser lost its place ("unknown command", a token swallowed, the game's frame queue stuck:
// Boom Blox's level card on the Switch and its rig). Added by the game's thread, passed by the
// commands thread; a full queue moves its newest cut, as the one place did (the old hazard, for that cut only,
// after 32 resets the thread never reached; and if the thread passes every cut just as the newest moves, that
// move can be missed: both need a thread stuck through 32 give-ups).
enum { CUTS = 32 };
static _Atomic uint64_t cut_at[CUTS];
static _Atomic unsigned cuts_added, cuts_passed;
static uint64_t cuts_merged;

static void cut_add(uint64_t at) {
  unsigned added = atomic_load_explicit(&cuts_added, memory_order_relaxed);
  unsigned passed = atomic_load_explicit(&cuts_passed, memory_order_acquire);
  if (added != passed && atomic_load_explicit(&cut_at[(added - 1) % CUTS], memory_order_relaxed) >= at) return;  // Nothing new since.
  if (added - passed >= CUTS) {
    cuts_merged++;
    atomic_store_explicit(&cut_at[(added - 1) % CUTS], at, memory_order_release);
    return;
  }
  atomic_store_explicit(&cut_at[added % CUTS], at, memory_order_relaxed);
  atomic_store_explicit(&cuts_added, added + 1, memory_order_release);
}

// The commands thread: the first cut after `parsed`, or 0 with none; the ones it has passed are let go.
static uint64_t cut_after(uint64_t parsed) {
  unsigned passed = atomic_load_explicit(&cuts_passed, memory_order_relaxed), first = passed;
  unsigned added = atomic_load_explicit(&cuts_added, memory_order_acquire);
  while (passed != added && atomic_load_explicit(&cut_at[passed % CUTS], memory_order_acquire) <= parsed) passed++;
  if (passed != first) atomic_store_explicit(&cuts_passed, passed, memory_order_release);
  return passed != added ? atomic_load_explicit(&cut_at[passed % CUTS], memory_order_acquire) : 0;
}
// How long a reset waits for the commands thread to run what it was sent before it (ms):
// WII_RECOMP_ABORT_WAIT_MS, default 2000; 20 is the old wait.
static int abort_wait_ms = -1;
// After a reset gave up on a stuck thread, later resets wait only ABORT_WAIT_AFTER_GIVE_UP_MS until it has passed
// that cut (review: a chip stuck for good made every watchdog abort a 2 s freeze). Counts for the stream report.
enum { ABORT_WAIT_AFTER_GIVE_UP_MS = 20 };
static uint64_t abandoned_cut, abort_waits, abort_give_ups, abort_wait_ns_total, abort_wait_ns_most;
// WII_RECOMP_ABORT_DROP_ALL=1 (default off; boomblox-opt-0101): a reset drops every byte the commands
// thread hasn't parsed by the cut, whole commands too, as Dolphin's Fifo::ResetVideoBuffer empties the
// video buffer (read, write and the preprocessor's pointers back to its start). Without it, whole
// commands before the cut still run and only the one cut short is dropped. Not a cure for Boom Blox's
// level-card freeze (boomblox-abortfix-0101): its "unknown command" was a cut moved while the thread was
// held up (cut_add), and dropping the frame's end token leaves the game's frame queue stuck for good.
// Read at the first reset: -1 unread, 0 off, 1 on.
static int abort_drop_all = -1;
#ifdef __SWITCH__
int nx_gx_thread_wanted(void);   // NX_WII_GX_THREAD=1; asked on the game's thread.
void nx_gx_thread_placed(void);  // On the commands thread: its core (NX_WII_GX_CORE) and a log line.
static _Atomic int commands_placed;
#endif
static pthread_t commands_thread_id;

// Work another thread hands the commands thread, such as a peek at the picture or
// filling in a copy the processor touched. A peek runs once the commands before it have;
// work that's soon runs between the next two, so a touch doesn't wait out a frame's
// backlog of draws. The thread asking waits for it.
static struct { void (*work)(void *); void *argument; int soon; } handed;
static atomic_flag handing = ATOMIC_FLAG_INIT;
static _Atomic int handed_waiting, handed_done;

static void run_handed(int between) {
  if (!atomic_load_explicit(&handed_waiting, memory_order_acquire) || (between && !handed.soon)) return;
  // Work handed in between two draws may leave the backend's draw state (a held copy read
  // back when the game touches its page ends the pass): the next draw sets it all again.
  gx_settings_written++;
  TIMELINE_BEGIN("handed work");
  int zone = gx_zone_enter(ZONE_GX_HANDED);
  handed.work(handed.argument);
  gx_zone_leave(zone);
  TIMELINE_END("handed work");
  atomic_store_explicit(&handed_waiting, 0, memory_order_relaxed);
  atomic_store_explicit(&handed_done, 1, memory_order_release);
}

static void wait_briefly(void) {
  struct timespec pause = {0, EMPTY_SLEEP_NANOSECONDS};
  nanosleep(&pause, 0);
}

// The commands thread's wait when there's nothing to parse. A timer on Windows comes due
// about half a millisecond late however short it's set, and a thread handing work over
// waited that out each time: Mario Sports Mix touches eight held copies a picture, which
// cost it every other frame. So there the wait also ends when work is handed over.
#ifdef _WIN32
static HANDLE idle_wake;
static void idle_wait(void) {
  static HANDLE timer;
  if (!timer) timer = CreateWaitableTimerExW(0, 0, 2 /* high resolution */, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = -(EMPTY_SLEEP_NANOSECONDS / 100);
  if (!timer || !idle_wake || !SetWaitableTimer(timer, &due, 0, 0, 0, FALSE)) { wait_briefly(); return; }
  HANDLE either[2] = {idle_wake, timer};
  WaitForMultipleObjects(2, either, FALSE, INFINITE);
}
static void wake_idle(void) { if (idle_wake) SetEvent(idle_wake); }
#elif defined(__linux__)
// On Linux a sleep that short comes due 50 to 100 microseconds late as well (the kernel
// rounds a thread's timers together), and New Super Mario Bros. Wii touches some 25 held
// copies a picture: its thread waited a quarter of a millisecond for each, 2.6 ms of every
// frame, which left too little room for a frame with more to do, and one was missed every
// ten seconds or so. So here too the wait ends at once when work is handed over: the
// thread sleeps on a word the hander sets and wakes it by (a futex).
// Commands written to the ring wake it the same way, but only when it is asleep, as the
// game writes them a few bytes at a time and waking costs a call to the kernel.
static _Atomic int idle_word, idle_asleep;
static void idle_wait(void) {
  struct timespec pause = {0, EMPTY_SLEEP_NANOSECONDS};
  atomic_store_explicit(&idle_asleep, 1, memory_order_seq_cst);
  if (!atomic_exchange_explicit(&idle_word, 0, memory_order_seq_cst)) syscall(SYS_futex, &idle_word, FUTEX_WAIT_PRIVATE, 0, &pause, 0, 0);
  atomic_store_explicit(&idle_asleep, 0, memory_order_seq_cst);
  atomic_store_explicit(&idle_word, 0, memory_order_release);
}
static void wake_idle(void) {
  atomic_store_explicit(&idle_word, 1, memory_order_seq_cst);
  if (atomic_load_explicit(&idle_asleep, memory_order_seq_cst)) syscall(SYS_futex, &idle_word, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0);
}
#define WAKES_FOR_COMMANDS 1
#elif defined(__APPLE__)
// On a Mac a short sleep can come due tens of milliseconds late, whenever the system
// rounds timers together, as it does while the screen is locked or its user is away (see
// host_sleep.h), and the game then waited that long for its frame's token. So the wait
// ends at once when work is handed over or commands written, as on Linux, and when a
// field begins, which a picture held for its moment on the screen waits for. A semaphore
// the hander signals, only when the thread is asleep, stands in for Linux's futex.
static semaphore_t idle_semaphore;
static _Atomic int idle_word, idle_asleep, idle_ready;
static void idle_wait(void) {
  if (!atomic_load(&idle_ready)) { wait_briefly(); return; }
  mach_timespec_t pause = {0, EMPTY_SLEEP_NANOSECONDS};
  atomic_store_explicit(&idle_asleep, 1, memory_order_seq_cst);
  if (!atomic_exchange_explicit(&idle_word, 0, memory_order_seq_cst)) semaphore_timedwait(idle_semaphore, pause);
  atomic_store_explicit(&idle_asleep, 0, memory_order_seq_cst);
  atomic_store_explicit(&idle_word, 0, memory_order_release);
}
static void wake_idle(void) {
  atomic_store_explicit(&idle_word, 1, memory_order_seq_cst);
  if (atomic_load(&idle_ready) && atomic_load_explicit(&idle_asleep, memory_order_seq_cst)) semaphore_signal(idle_semaphore);
}
#define WAKES_FOR_COMMANDS 1
#elif defined(__SWITCH__)
// Horizon: a user-mode event in the platform (nx_gx_thread.c), signalled only while the
// thread sleeps, with the same short time limit.
void nx_gx_idle_start(void);
void nx_gx_idle_wait(uint64_t nanoseconds);
void nx_gx_idle_wake(void);
static void idle_wait(void) { nx_gx_idle_wait(EMPTY_SLEEP_NANOSECONDS); }
static void wake_idle(void) { nx_gx_idle_wake(); }
#define WAKES_FOR_COMMANDS 1
#else
static void idle_wait(void) { wait_briefly(); }
static void wake_idle(void) {}
#endif

// The bytes a command takes, from its first few (`have` of them, up to 8), as parse_command
// counts them; 0 while those few don't yet say.
static uint32_t command_bytes(const uint8_t *p, uint32_t have) {
  if (!have) return 0;
  int command = p[0];
  if (command == COMMAND_NOP || command == COMMAND_INVALIDATE || command == COMMAND_METRICS) return 1;
  if (command == COMMAND_BP) return 5;
  if (command == COMMAND_CP) return 6;
  if (command == COMMAND_XF) return have < 3 ? 0 : 5 + (big16(p + 1) + 1) * 4;
  if (command >= COMMAND_XF_INDEXED_A && command <= COMMAND_XF_INDEXED_D && !(command & 7)) return 5;
  if (command == COMMAND_CALL_LIST) return 9;
  if (command >= COMMAND_DRAW && command <= COMMAND_DRAW_LAST) return have < 3 ? 0 : 3 + gx_vertices_size(command & 7, (int)big16(p + 1));
  return 1;
}

// A plain ring's next command, which may cross its end. Such a command is put together in
// `stream` once all of it is in the ring, and read from there: parse_one's contract, one
// whole command at one pointer, holds. While it isn't all there, only its first bytes are read.
static uint32_t parse_wrapped(const uint8_t *ring_start, uint32_t ring_bytes, uint32_t at, uint32_t left) {
  uint32_t straight = ring_bytes - at;
  if (left <= straight) return parse_one(ring_start + at, left);
  uint32_t used = parse_one(ring_start + at, straight);
  if (used) return used;
  uint8_t head[8];
  uint32_t have = left < sizeof head ? left : (uint32_t)sizeof head;
  for (uint32_t i = 0; i < have; i++) head[i] = ring_start[(at + i) % ring_bytes];
  uint32_t need = command_bytes(head, have);
  if (!need || need > left || need > STREAM_BYTES) return 0;
  memcpy(stream, ring_start + at, straight);
  memcpy(stream + straight, ring_start, need - straight);
  used = parse_one(stream, need);
  if (used != need) {
    static int warnings;
    if (warnings++ < 5) fprintf(stderr, "gx: command %02x across the ring's end read as %u bytes, not %u\n", head[0], used, need);
  }
  return used;
}

static void linear_mirror_step(uint64_t written);
// The next command at `parsed`, of at most `left` bytes: a plain ring's may cross its end.
static uint32_t ring_parse(uint64_t parsed, uint32_t left) {
  uint32_t at = (uint32_t)(parsed & (RING_BYTES - 1));
  return ring_copies ? parse_wrapped(ring, RING_BYTES, at, left) : parse_one(ring + at, left);
}

// Parses the next command in the ring from parsed on. Returns the bytes it took, or 0
// when the next command isn't all there yet. `written`: ring_written as the caller read it. Before a reset's cut, a command that doesn't
// end by the cut is dropped whole.
static uint32_t ring_step(uint64_t parsed, uint64_t written) {
  uint64_t cut = cut_after(parsed);
  if (cut > parsed) {
    uint32_t left = (uint32_t)(cut - parsed);
    if (abort_drop_all > 0) return left;  // Everything before the cut goes, whole commands too.
    uint32_t used = ring_parse(parsed, left);
    return used ? used : left;
  }
  return written == parsed ? 0 : ring_parse(parsed, (uint32_t)(written - parsed));
}

static void *commands_thread(void *unused) {
  (void)unused;
  on_commands_thread = 1;
#ifdef __SWITCH__
  nx_gx_thread_placed();
  nx_census_thread("gx");
  atomic_store(&commands_placed, 1);
#endif
  stage_sample_thread(1);
  cpu_log_thread(CPU_LOG_COMMANDS);
#ifdef __linux__
  prctl(PR_SET_TIMERSLACK, 1000);  // Short sleeps end when asked, not 50 microseconds later (the kernel's usual rounding).
#endif
  uint64_t parsed = 0;
  int empty_turns = 0;
  while (1) {
    uint64_t written = atomic_load_explicit(&ring_written, memory_order_acquire);
    linear_mirror_step(written);  // The FIFO's memory before the commands are read (the ring's bytes stay till then).
    uint32_t used = ring_step(parsed, written);
    // Work handed over after commands came in after `written` was read: those commands go
    // first (the hand-over publishes them before the work), so the work sees every command
    // sent before it. Only a part of a command left over lets the work run in between.
    // One look at `handed_waiting` decides the turn, and `ring_written` is read after it: work
    // that comes in after the look, its commands not looked for, waits for the next turn.
    int waiting = atomic_load_explicit(&handed_waiting, memory_order_acquire);
    if (waiting && !used && atomic_load_explicit(&ring_written, memory_order_acquire) != written) continue;
    if (waiting) run_handed(used != 0);
    if (gx_backend->show_held) gx_backend->show_held();
    if (used) {
      parsed += used;
      atomic_store_explicit(&ring_parsed, parsed, memory_order_release);
      empty_turns = 0;
    } else if (++empty_turns < EMPTY_TURNS_BEFORE_SLEEP) {
      int zone = gx_zone_enter(ZONE_GX_YIELD);
      sched_yield();
      gx_zone_leave(zone);
    } else {
      TIMELINE_BEGIN("no commands");
      int zone = gx_zone_enter(ZONE_GX_IDLE);
      idle_wait();
      gx_zone_leave(zone);
      TIMELINE_END("no commands");
    }
  }
  return 0;
}

// Memory with no name in the file system, to map twice. macOS has no memfd_create, so it
// takes shared memory under a name, and drops the name at once.
#if !defined(_WIN32) && !defined(__SWITCH__)
static int ring_file(void) {
#ifdef __APPLE__
  char name[32];
  snprintf(name, sizeof name, "/wii-recomp-%d", (int)getpid());
  int file = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
  shm_unlink(name);
  return file;
#else
  return memfd_create("wii-recomp-commands", 0);
#endif
}
#endif

#ifdef _WIN32
// Windows maps a section twice in a row through placeholders (Windows 10 1803 on): a
// reservation split in two, each half replaced by a view of the same memory. The calls
// are looked up at run time, so an older Windows runs the commands on the game's thread.
typedef PVOID (WINAPI *VirtualAlloc2Call)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void *, ULONG);
typedef PVOID (WINAPI *MapViewOfFile3Call)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void *, ULONG);
#define PLACEHOLDER_RESERVE 0x00040000u   // MEM_RESERVE_PLACEHOLDER
#define PLACEHOLDER_REPLACE 0x00004000u   // MEM_REPLACE_PLACEHOLDER
#define PLACEHOLDER_PRESERVE 0x00000002u  // MEM_PRESERVE_PLACEHOLDER

static uint8_t *map_ring_twice(void) {
  HMODULE kernel = GetModuleHandleA("kernelbase.dll");
  VirtualAlloc2Call reserve = kernel ? (VirtualAlloc2Call)(void *)GetProcAddress(kernel, "VirtualAlloc2") : 0;
  MapViewOfFile3Call view = kernel ? (MapViewOfFile3Call)(void *)GetProcAddress(kernel, "MapViewOfFile3") : 0;
  if (!reserve || !view) return 0;
  HANDLE section = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, RING_BYTES, 0);
  if (!section) return 0;
  uint8_t *both = reserve(0, 0, RING_BYTES * 2, MEM_RESERVE | PLACEHOLDER_RESERVE, PAGE_NOACCESS, 0, 0);
  if (!both || !VirtualFree(both, RING_BYTES, MEM_RELEASE | PLACEHOLDER_PRESERVE)
      || !view(section, GetCurrentProcess(), both, 0, RING_BYTES, PLACEHOLDER_REPLACE, PAGE_READWRITE, 0, 0)
      || !view(section, GetCurrentProcess(), both + RING_BYTES, 0, RING_BYTES, PLACEHOLDER_REPLACE, PAGE_READWRITE, 0, 0)) {
    fprintf(stderr, "graphics: no ring of commands (error %lu), so they run on the game's thread\n", GetLastError());
    return 0;
  }
  return both;
}
#endif

static int start_commands_thread(void) {
#ifdef __SWITCH__
  if (!nx_gx_thread_wanted()) return 0;
  ring_copies = 1;
#else
  const char *kind = getenv("WII_RECOMP_GX_RING");
  ring_copies = kind && !strcmp(kind, "copy");
#endif
  uint8_t *both = 0;
  if (ring_copies) {
    both = malloc(RING_BYTES);
    if (!both) return 0;
  }
#ifdef _WIN32
  if (!both) both = map_ring_twice();
  if (!both) return 0;
#elif !defined(__SWITCH__)
  if (!both) {
    int file = ring_file();
    if (file < 0 || ftruncate(file, RING_BYTES)) return 0;
    both = mmap(0, RING_BYTES * 2, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (both == MAP_FAILED || mmap(both, RING_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) == MAP_FAILED
        || mmap(both + RING_BYTES, RING_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) == MAP_FAILED) {
      return 0;
    }
  }
#endif
  ring = both;
#ifdef _WIN32
  idle_wake = CreateEventW(0, FALSE, FALSE, 0);
#elif defined(__APPLE__)
  atomic_store(&idle_ready, semaphore_create(mach_task_self(), &idle_semaphore, SYNC_POLICY_FIFO, 0) == KERN_SUCCESS);
#elif defined(__SWITCH__)
  nx_gx_idle_start();
#endif
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 16u * 1024u * 1024u);
  gx_shows_held = 1;  // The thread shows a held picture between commands.
  if (pthread_create(&commands_thread_id, &attributes, commands_thread, 0)) {
    gx_shows_held = 0;
    if (ring_copies) free(ring);
    ring = 0;
    return 0;
  }
#ifdef __SWITCH__
  // Horizon starts it on this core below the game's priority, where a game spinning on it
  // (hand_over) would never let it run: it is waited for, asleep, until it has its own core.
  while (!atomic_load(&commands_placed)) wait_briefly();
#endif
  return 1;
}

static void lock_graphics(void);
static void unlock_graphics(void);
static int may_use_graphics(void);

static void hand_over(void (*work)(void *), void *argument, int soon) {
  if (threaded <= 0 || pthread_equal(pthread_self(), commands_thread_id)) {
    if (!may_use_graphics()) return;
    lock_graphics();
    work(argument);
    unlock_graphics();
    return;
  }
  graphics_show_commands();  // The work comes after every command the game sent before it.
  while (atomic_flag_test_and_set_explicit(&handing, memory_order_acquire)) wait_briefly();
  handed.work = work;
  handed.argument = argument;
  handed.soon = soon;
  atomic_store_explicit(&handed_done, 0, memory_order_relaxed);
  atomic_store_explicit(&handed_waiting, 1, memory_order_release);
  wake_idle();
  uint64_t waiting_since = time_base();
  int zone = gx_zone_enter(ZONE_HAND_WAIT);
  while (!atomic_load_explicit(&handed_done, memory_order_acquire)) sched_yield();
  gx_zone_leave(zone);
  stage_add(STAGE_HANDED, time_base() - waiting_since);
  atomic_flag_clear_explicit(&handing, memory_order_release);
}

void gx_run_on_graphics(void (*work)(void *), void *argument) { hand_over(work, argument, 0); }
void gx_run_on_graphics_soon(void (*work)(void *), void *argument) { hand_over(work, argument, 1); }

int graphics_busy(void) {
  graphics_show_commands();
  return threaded > 0 && atomic_load_explicit(&ring_parsed, memory_order_acquire) != atomic_load_explicit(&ring_written, memory_order_relaxed);
}

// WII_RECOMP_PIPE_BLOCK=<64-65536> (off: 0): the game's fast bursts (fast_burst) go into the ring
// without being shown to the commands thread until that many bytes are in, or the game does
// anything that could wait on or look at the chip: a register read or write, work handed over,
// an interrupt check (graphics_update, at most a slice of guest time away), the game going idle
// (graphics_next_due), the ring full. Each showing costs an atomic store and, with the commands
// thread asleep, a wake (on Horizon a kernel call that took 6 % of the game's thread on HW, hw9
// prof, when it came every 32 bytes). Only the producing thread shows what it put in.
// The linear pipe's state (see "linear pipe" below): `entry` is the ring count where it began, on a burst's
// first byte; `origin`/`origin_count` tie gx_pipe.lin_at to a ring count.
int gx_linear_active;
static struct {
  int wanted;              // WII_RECOMP_PIPE_LINEAR=1; -1 not read yet.
  uint32_t block;          // Shown to the commands thread at least every this many bytes.
  uint64_t entry, origin_count;
  uint8_t *origin;
  uint32_t base, limit, write0;  // The FIFO at entry: its ends and the write position (on a burst).
  uint64_t entries, leaves, bursts, shows;  // For the stream report and the tests.
} lin = {.wanted = -1};
// The FIFO's memory, filled from the ring by the commands thread while `live` (Dekker: it sets `busy` around
// each look; the game's thread clears `live` and waits `busy` out before it takes over). `done`: ring count
// filled up to.
static struct { _Atomic int live, busy; _Atomic uint64_t done; } mirror;
static void linear_sync_head(void);
static uint64_t linear_shown_end(void);

static uint32_t pipe_block = UINT32_MAX;  // UINT32_MAX: not read yet.
static uint64_t ring_head;                // Bytes put in by the producer, shown or not.
static _Thread_local int ring_producer;   // This thread puts bytes in (the game's).
static uint64_t ring_shown_times;         // For the stream report.

static uint32_t pipe_block_bytes(void) {
  if (pipe_block == UINT32_MAX) {
    const char *asked = getenv("WII_RECOMP_PIPE_BLOCK");
    long bytes = asked ? strtol(asked, 0, 10) : 0;
    pipe_block = bytes >= 64 && bytes <= 65536 ? (uint32_t)bytes : 0;
    if (pipe_block) fprintf(stderr, "graphics: pipe bursts shown to the commands thread %u bytes at a time\n", pipe_block);
  }
  return pipe_block;
}

static void ring_show(void) {
  if (!ring_producer) return;
  // In the linear mode only whole bursts are shown, as the pipe sends them; a part burst waits in the ring.
  uint64_t shown = gx_linear_active ? linear_shown_end() : ring_head;
  if (shown == atomic_load_explicit(&ring_written, memory_order_relaxed)) return;
  ring_shown_times++;
  atomic_store_explicit(&ring_written, shown, memory_order_release);
#ifdef WAKES_FOR_COMMANDS
  wake_idle();
#endif
}

// Puts bytes in the ring; shown to the commands thread only by ring_show.
static void ring_put(const uint8_t *bytes, uint32_t count) {
  if (!ring_producer) ring_producer = 1, ring_head = atomic_load_explicit(&ring_written, memory_order_relaxed);
  uint64_t written = ring_head;
  if (written + count - atomic_load_explicit(&ring_parsed, memory_order_acquire) > RING_BYTES) {
    int zone = gx_zone_enter(ZONE_RING_FULL);
    ring_show();  // What waits to be shown must be, or the commands thread never makes room.
    while (written + count - atomic_load_explicit(&ring_parsed, memory_order_acquire) > RING_BYTES) wait_briefly();
    gx_zone_leave(zone);
  }
  uint32_t at = (uint32_t)(written & (RING_BYTES - 1)), straight = RING_BYTES - at;
  if (ring_copies && count > straight) {
    memcpy(ring + at, bytes, straight);
    memcpy(ring, bytes + straight, count - straight);
  } else {
    memcpy(ring + at, bytes, count);
  }
  ring_added += count;
  ring_head = written + count;
}

static void ring_add(const uint8_t *bytes, uint32_t count) {
  ring_put(bytes, count);
  ring_show();
}

// A fast burst: shown at once, or once a block is in (WII_RECOMP_PIPE_BLOCK).
static void ring_add_burst(const uint8_t *bytes, uint32_t count) {
  ring_put(bytes, count);
  uint32_t block = pipe_block_bytes();
  if (!block || ring_head - atomic_load_explicit(&ring_written, memory_order_relaxed) >= block) ring_show();
}

void graphics_show_commands(void) {
  if (ring_producer) ring_show();
}
#else
#error "the commands thread's ring is built for Linux, macOS and Windows"
#endif

// With no thread of their own, commands run on the game's, which holds this while it
// runs them. Another thread that needs the backend, such as one touching a picture copy's
// memory, waits for it to be between commands. OpenGL works only on the thread that made
// it current, so there such a thread is refused and names it.
static atomic_flag graphics_lock = ATOMIC_FLAG_INIT;
static pthread_t lock_owner, first_runner;
static _Atomic int lock_owned, first_runner_known;
static int lock_depth;

static void lock_graphics(void) {
  if (atomic_load_explicit(&lock_owned, memory_order_acquire) && pthread_equal(lock_owner, pthread_self())) {
    lock_depth++;
    return;
  }
  while (atomic_flag_test_and_set_explicit(&graphics_lock, memory_order_acquire)) sched_yield();
  lock_owner = pthread_self();
  atomic_store_explicit(&lock_owned, 1, memory_order_release);
  lock_depth = 1;
  if (!atomic_load_explicit(&first_runner_known, memory_order_relaxed)) {
    first_runner = pthread_self();
    atomic_store_explicit(&first_runner_known, 1, memory_order_release);
  }
}

static void unlock_graphics(void) {
  if (--lock_depth) return;
  atomic_store_explicit(&lock_owned, 0, memory_order_release);
  atomic_flag_clear_explicit(&graphics_lock, memory_order_release);
}

static int may_use_graphics(void) {
  if (!gx_backend || strcmp(gx_backend->name, "opengl") || !atomic_load_explicit(&first_runner_known, memory_order_acquire)) return 1;
  if (pthread_equal(first_runner, pthread_self())) return 1;
  gap_hit("pixel.copy_to_texture", 0x0e1u);  // OpenGL from another thread.
  return 0;
}

static void run_stream(void) {
  uint32_t at = 0;
  lock_graphics();
  while (at < stream_used && !held_at_token) {
    uint32_t used = parse_one(stream + at, stream_used - at);
    if (!used) break;
    at += used;
  }
  if (at) {
    memmove(stream, stream + at, stream_used - at);
    stream_used -= at;
  }
  unlock_graphics();
}

// The FIFO's end register is 4 bytes short of the true end, and writes arrive in
// 32-byte bursts, so the ring really turns over at the next 32-byte boundary.
static uint32_t ring_limit(uint32_t end) { return (end + 31) & ~31u; }

// A real chip trails the CPU, so a game can set a breakpoint at a place it has already
// finished writing. This chip keeps up with the CPU, so it may already be past there,
// and must stop as if it had just arrived. "Past" means less than half a ring ago.
static int reached_breakpoint(uint32_t read, uint32_t breakpoint, uint32_t base, uint32_t limit) {
  if (breakpoint < base || breakpoint >= limit) return read == breakpoint;
  uint32_t size = limit - base;
  return (read + size - breakpoint) % size < size / 2;
}

// A chip paused at a token can be lapped by the CPU, losing what it hadn't read. A real
// one is slower than the CPU all the time, so the FIFO has marks: past the high one the
// SDK suspends the writing thread, and at the low one it wakes it again.
static void check_fifo_marks(uint32_t control, uint32_t read, uint32_t write, uint32_t size) {
  uint32_t waiting = (write + size - read) % size;
  if ((control & CONTROL_OVERFLOW_ENABLE) && waiting >= read_pair(CP_HIGH_MARK)) fifo_flags |= CP_STATUS_OVERFLOW;
  if ((control & CONTROL_UNDERFLOW_ENABLE) && waiting <= read_pair(CP_LOW_MARK)) fifo_flags |= CP_STATUS_UNDERFLOW;
  if (fifo_flags) raise_irq(IRQ_CP);
}

static int chip_follows_cpu(void) {
  uint32_t cpu_base = hw_peek(PI_FIFO_BASE, 4) & PI_ADDRESS_MASK;
  return (hw_peek(CP_CONTROL, 2) & CONTROL_LINK) && read_pair(CP_FIFO_BASE) == cpu_base;
}

// WII_RECOMP_PIPE_FAST=1 (the Switch: NX_WII_GX_THREAD=1 or NX_WII_PIPE_FAST=1): the pipe's
// stores append inline (cpu.h), the chip's own FIFO is copied in blocks rather than a byte
// at a time, and while the FIFO is the live, linked one with nothing to hold it (fast_burst)
// a burst goes straight on to the chip without the registers being read again.
static int pipe_fast = -1;
static void pipe_fast_decide(void) {
  const char *asked = getenv("WII_RECOMP_PIPE_FAST");
  pipe_fast = asked && !strcmp(asked, "1");
  gx_pipe.on = pipe_fast;
}
// What fast_burst knows of the registers, good while the game has written none (hardware.c
// counts its writes): `usable` = linked, reading, no breakpoints, both ends alike, and every
// byte so far read by the chip.
extern unsigned hw_registers_written;
static struct { int known, usable; unsigned written; uint32_t base, limit, write; } fast;
static uint64_t fast_bursts;  // Taken by fast_burst (gx_stream_report).

// The chip's FIFO from `read`, up to `write` or the end, the stream's room or a breakpoint.
static uint32_t copy_fifo(uint32_t read, uint32_t write, uint32_t base, uint32_t limit, int breaking, uint32_t breakpoint) {
  while (read != write && stream_used < STREAM_BYTES && !(breaking && reached_breakpoint(read, breakpoint, base, limit))) {
    uint32_t stop = read < write && write < limit ? write : limit;
    // Not yet at the breakpoint, so it lies ahead: the copy stops on it.
    if (breaking && breakpoint > read && breakpoint < stop) stop = breakpoint;
    uint32_t count = read < base || read >= limit ? 1 : stop - read;  // Outside the FIFO: a byte, as before.
    if (count > STREAM_BYTES - stream_used) count = STREAM_BYTES - stream_used;
    const uint8_t *from = host(read | 0x80000000u);
    if (!from || count == 1 || host((read + count - 1) | 0x80000000u) != from + count - 1) {  // A byte at a time, as before.
      stream[stream_used++] = (uint8_t)rd8(read | 0x80000000u);
      count = 1;
    } else {
      memcpy(stream + stream_used, from, count);
      stream_used += count;
    }
    read = read + count >= limit ? base : read + count;
  }
  return read;
}

// A burst the CPU sent: while the chip's FIFO is linked to the CPU's, the chip's write
// position moves on by the burst, and the CPU's is set to it while the chip reads, as
// Dolphin's GatherPipeBursted does (CommandProcessor.cpp). Only bursts sent while linked
// move it: linking again, or the game setting the CPU's write position, moves nothing; a
// display list being recorded is not linked. Before, each pump took the CPU's write
// position as the chip's: what Boom Blox wrote while unlinked was read at the next link,
// and the CPU's position put back behind it then read as a whole turn of the FIFO, some
// 90 KB of old memory, which froze the picture on "unknown command" (boomblox-fifo-0101).
static void burst_linked(void) {
  if (!chip_follows_cpu()) return;
  uint32_t base = read_pair(CP_FIFO_BASE), limit = ring_limit(read_pair(CP_FIFO_END));
  uint32_t write = read_pair(CP_FIFO_WRITE) + BURST_BYTES;
  if (write >= limit || write < base) write = base;
  write_pair(CP_FIFO_WRITE, write);
  if (hw_peek(CP_CONTROL, 2) & CONTROL_READ_ENABLE) hw_poke(PI_FIFO_WRITE, write, 4);
}

// The chip reads its own FIFO up to its write position (burst_linked, or as the game set it).
static void pump(void) {
  fast.known = 0;
  graphics_show_commands();
  uint32_t control = hw_peek(CP_CONTROL, 2);
  uint32_t base = read_pair(CP_FIFO_BASE), end = read_pair(CP_FIFO_END);
  if (!(control & CONTROL_READ_ENABLE) || end <= base) return;
  uint32_t read = read_pair(CP_FIFO_READ), write = read_pair(CP_FIFO_WRITE);
  uint32_t limit = ring_limit(end);
  if (title->fifo_breakpoints) check_fifo_marks(control, read_pair(CP_FIFO_READ), read_pair(CP_FIFO_WRITE), limit - base);
  // A game that turns breakpoints on wants them: honoured whenever the chip runs on the
  // game's thread (WII_RECOMP_GX_INLINE=1, or no ring), not only in games built to keep
  // frames apart.
  int breaking = (title->fifo_breakpoints || threaded == 0) && (control & CONTROL_BREAK_ENABLE);
  uint32_t breakpoint = read_pair(CP_BREAKPOINT);
  if (at_breakpoint || held_at_token || resume_state != RUNNING) return;  // Bursts from the CPU land here too.
  if (threaded < 0) threaded = !title->fifo_breakpoints && !getenv("WII_RECOMP_GX_INLINE") && start_commands_thread();
  if (threaded) {
    uint64_t census = CENSUS_START();
    uint32_t from = read;
    while (read != write) {
      uint32_t stop = read < write ? write : limit, count = stop - read;
      ring_add(host(read | 0x80000000u), count);
      read = read + count >= limit ? base : read + count;
    }
    CENSUS_ADD(PIPE_PUMP, census, read >= from ? read - from : (limit - from) + (read - base));
    if (read != from) trace(T_PUMP, from, read, control);
    write_pair(CP_FIFO_READ, read);
    return;
  }
  uint64_t census = CENSUS_START();
  uint32_t copied_before = stream_used;
  if (pipe_fast > 0) {
    read = copy_fifo(read, write, base, limit, breaking, breakpoint);
  } else {
    while (read != write && stream_used < STREAM_BYTES && !(breaking && reached_breakpoint(read, breakpoint, base, limit))) {
      stream[stream_used++] = (uint8_t)rd8(read | 0x80000000u);
      read = read + 1 >= limit ? base : read + 1;
    }
  }
  CENSUS_ADD(PIPE_PUMP, census, stream_used - copied_before);
  write_pair(CP_FIFO_READ, read);
  uint64_t stream_start = time_base();
  run_stream();
  stage_add(STAGE_STREAM, time_base() - stream_start);
  // Games that keep several frames in the FIFO stop the chip here, and its handler
  // moves the breakpoint on to the next frame.
  if (title->fifo_breakpoints) check_fifo_marks(control, read, write, limit - base);
  if (breaking && reached_breakpoint(read, breakpoint, base, limit)) {
    at_breakpoint = 1;
    if (control & CONTROL_INTERRUPT_ENABLE) {
      paces_by_token = 1;
      raise_irq(IRQ_CP);
    }
  }
}

// The CPU's write pipe collects bytes and sends them in 32-byte bursts, so the write
// position is always aligned. The game relies on that when it saves and restores it.
// Set for a title whose code keeps registers in locals or reaches hardware by fault (title.c):
// its stores can't run an interrupt, which would see stale registers or run inside the fault
// handler, so the next check, at most a loop's turn away, takes it.
extern int gx_fifo_defers_interrupts;

// A burst on the live FIFO with nothing in the way, as send_burst and pump would take it:
// into memory, the write positions on, and the bytes to the chip (its ring, or the stream
// and read at once). 0 when it can't, and send_burst takes the whole way.
static int fast_burst(void) {
  if (at_breakpoint || held_at_token || resume_state != RUNNING || threaded < 0) return 0;
  if (!fast.known || fast.written != hw_registers_written) {
    uint32_t control = hw_peek(CP_CONTROL, 2), base = read_pair(CP_FIFO_BASE), end = read_pair(CP_FIFO_END);
    uint32_t pi_base = hw_peek(PI_FIFO_BASE, 4) & PI_ADDRESS_MASK;
    uint32_t pi_limit = ring_limit(hw_peek(PI_FIFO_END, 4) & PI_ADDRESS_MASK);
    uint32_t write = hw_peek(PI_FIFO_WRITE, 4) & PI_ADDRESS_MASK;
    fast.known = 1;
    fast.written = hw_registers_written;
    fast.base = base;
    fast.limit = ring_limit(end);
    fast.write = write;
    fast.usable = (control & CONTROL_READ_ENABLE) && (control & CONTROL_LINK) && !(control & CONTROL_BREAK_ENABLE) &&
                  !title->fifo_breakpoints && end > base && base == pi_base && fast.limit == pi_limit &&
                  write >= base && write < fast.limit && read_pair(CP_FIFO_READ) == write && read_pair(CP_FIFO_WRITE) == write;
  }
  if (!fast.usable || (!threaded && stream_used + BURST_BYTES > STREAM_BYTES)) return 0;
  uint32_t write = fast.write;
  uint8_t *to = host(write | 0x80000000u);
  if (!to) return 0;
  memcpy(to, burst, BURST_BYTES);
  write += BURST_BYTES;
  if (write >= fast.limit) write = fast.base;
  fast.write = write;
  hw_poke(PI_FIFO_WRITE, write, 4);
  write_pair(CP_FIFO_WRITE, write);
  fast_bursts++;
  if (threaded) {
    uint64_t census = CENSUS_START();
    ring_add_burst(burst, BURST_BYTES);
    CENSUS_ADD(PIPE_PUMP, census, BURST_BYTES);
    write_pair(CP_FIFO_READ, write);
    return 1;
  }
  memcpy(stream + stream_used, burst, BURST_BYTES);
  stream_used += BURST_BYTES;
  write_pair(CP_FIFO_READ, write);
  uint64_t stream_start = time_base();
  run_stream();
  stage_add(STAGE_STREAM, time_base() - stream_start);
  // The stream held back (a token to wait at): the next burst takes the whole way.
  if (held_at_token) fast.known = 0;
  return 1;
}

static void send_burst_whole(void);
static void send_burst(void) {
  uint64_t census = CENSUS_START();
  send_burst_whole();
  CENSUS_ADD(PIPE_BURST, census, BURST_BYTES);
}

static void send_burst_whole(void) {
  if (pipe_fast > 0 && fast_burst()) {
    if ((fifo_flags & CP_STATUS_OVERFLOW) && (cpu.msr & MSR_INTERRUPTS)) {
      if (gx_fifo_defers_interrupts) interrupt_budget = 0, cpu.preempt = 1;
      else poll_interrupts();
    }
    return;
  }
  uint32_t write = hw_peek(PI_FIFO_WRITE, 4) & PI_ADDRESS_MASK;
  uint32_t base = hw_peek(PI_FIFO_BASE, 4) & PI_ADDRESS_MASK;
  uint32_t limit = ring_limit(hw_peek(PI_FIFO_END, 4) & PI_ADDRESS_MASK);
  if (write >= limit) write = base;
  memcpy(host(write | 0x80000000u), burst, BURST_BYTES);
  write += BURST_BYTES;
  // The game reads a display list's size from the write position, and the Mii face
  // mask's list fills its buffer exactly, so only the live FIFO turns over at once.
  hw_poke(PI_FIFO_WRITE, write >= limit && chip_follows_cpu() ? base : write, 4);
  burst_linked();
  pump();
  // Checks for interrupts come too rarely to stop a fast writer before it laps the chip.
  if ((fifo_flags & CP_STATUS_OVERFLOW) && (cpu.msr & MSR_INTERRUPTS)) {
    if (gx_fifo_defers_interrupts) interrupt_budget = 0, cpu.preempt = 1;
    else poll_interrupts();
  }
}

// --- The linear pipe (WII_RECOMP_PIPE_LINEAR=1; the Switch: NX_WII_LINEAR_PIPE=1). ---
// While the fast path would take every burst (fast_burst: the live, linked FIFO, no breakpoint, nothing held,
// no pokes waiting), the game's pipe stores go straight into the commands thread's ring (cpu.h pipe_append, a
// window gx_pipe.lin_at..lin_end), with no burst copy, no register update and no showing per 32 bytes. The rest
// of what fast_burst did per burst is done later, with the same result:
//  - the ring is shown to the commands thread in whole bursts (a part burst is never shown, as the pipe never
//    sends one), when a window fills (at least every `block` bytes) and at every place ring_show was called.
//    Bounded with no register access and no idle: every interrupt check (poll_interrupts -> graphics_update ->
//    graphics_show_commands; on SWHD code the ticker sets cpu.preempt every 250 us, so a guest spinning on a
//    memory flag after a token still checks) shows every whole burst. test_fifo_ring.c checks that shape: a
//    token padded out short of a block, then one interrupt check alone, all shown. The old WII_RECOMP_PIPE_BLOCK
//    rig stall (kirbyperf3) had the same show points and is NOT explained by this; its cause is still open, so
//    a rig run with the linear pipe on is the check for it (the engine1 package's gate);
//  - the FIFO's memory is filled from the ring by the commands thread (linear_mirror_step), and by the game's
//    thread for the rest at any register access (linear_mirror_take: a read too, as the game may read the
//    memory next) and when it leaves the mode;
//  - the CPU's and the chip's write positions (and the chip's read position, which fast_burst set to the same)
//    are worked out from the bursts sent, before any register is read (gx_linear_settle(0), hardware.c);
//  - before any other register write, a WPAR write or anything that can change the FIFO, the mode is left
//    (gx_linear_settle(1)): every whole burst shown and in memory, the registers set, a part burst moved back
//    to gx_pipe.bytes, from where the old path goes on. It comes back after the next fast burst.
// What the chip reads, the FIFO's memory and the registers at every register access are the same bytes as the
// fast path's (test_recomp_fifo_ring.py: the pipe test in every mode, and recorded streams).
static void linear_mirror_copy(uint64_t from, uint64_t to) {
  uint32_t size = lin.limit - lin.base;
  while (from < to) {
    uint32_t in_ring = (uint32_t)(from & (RING_BYTES - 1));
    uint32_t offset = (uint32_t)(((uint64_t)(lin.write0 - lin.base) + (from - lin.entry)) % size);
    uint64_t count = to - from;
    if (count > RING_BYTES - in_ring) count = RING_BYTES - in_ring;
    if (count > size - offset) count = size - offset;
    memcpy(host((lin.base + offset) | 0x80000000u), ring + in_ring, (size_t)count);
    from += count;
  }
}

static void linear_mirror_step(uint64_t written) {
  if (!atomic_load_explicit(&mirror.live, memory_order_relaxed)) return;  // Off or left: no handshake (re-checked below).
  atomic_store_explicit(&mirror.busy, 1, memory_order_seq_cst);
  if (atomic_load_explicit(&mirror.live, memory_order_seq_cst)) {
    uint64_t done = atomic_load_explicit(&mirror.done, memory_order_relaxed);
    if (written > done) {
      linear_mirror_copy(done, written);
      atomic_store_explicit(&mirror.done, written, memory_order_release);
    }
  }
  atomic_store_explicit(&mirror.busy, 0, memory_order_seq_cst);
}

// The ring's count the game's thread has reached, from the window's pointer.
static void linear_sync_head(void) {
  if (!gx_pipe.lin_at) return;
  ring_added += (uint64_t)(gx_pipe.lin_at - lin.origin);  // The window's stores, for the stream report.
  ring_head = lin.origin_count + (uint64_t)(gx_pipe.lin_at - lin.origin);
  lin.origin_count = ring_head;
  lin.origin = gx_pipe.lin_at;
}

static uint64_t linear_shown_end(void) {
  linear_sync_head();
  return lin.entry + ((ring_head - lin.entry) & ~(uint64_t)(BURST_BYTES - 1));
}

static void linear_close_window(void) {
  linear_sync_head();
  gx_pipe.lin_at = gx_pipe.lin_end = 0;
  lin.origin = 0;
}

// A window from the ring's head: up to the ring's end (it never crosses it, so a store is one piece), the room
// the commands thread has left, and `block` bytes past what is shown.
static void linear_open_window(void) {
  uint64_t head = ring_head, shown = atomic_load_explicit(&ring_written, memory_order_relaxed);
  uint64_t end = atomic_load_explicit(&ring_parsed, memory_order_acquire) + RING_BYTES;
  uint64_t ring_end = head - (head & (RING_BYTES - 1)) + RING_BYTES;
  if (end > ring_end) end = ring_end;
  if (end > shown + lin.block) end = shown + lin.block;
  if (end < head) end = head;
  lin.origin = ring + (head & (RING_BYTES - 1));
  lin.origin_count = head;
  gx_pipe.lin_at = lin.origin;
  gx_pipe.lin_end = lin.origin + (end - head);
}

static uint32_t linear_block_bytes(void) {
  const char *asked = getenv("WII_RECOMP_PIPE_LINEAR_BLOCK");
  long bytes = asked ? strtol(asked, 0, 10) : 4096;
  return bytes >= 64 && bytes <= (1 << 20) ? (uint32_t)bytes & ~(BURST_BYTES - 1) : 4096;
}

// After a fast burst, with the pipe empty: in if fast_burst's view of the registers holds and allows it.
static void linear_try_enter(void) {
  if (lin.wanted < 0) {
    const char *asked = getenv("WII_RECOMP_PIPE_LINEAR");
    lin.wanted = asked && !strcmp(asked, "1") && pipe_fast > 0;
    lin.block = linear_block_bytes();
    if (lin.wanted) fprintf(stderr, "graphics: linear pipe on (shown every %u bytes)\n", lin.block);
  }
  if (!lin.wanted || gx_linear_active || threaded <= 0 || burst_used || gx_efb_pokes_waiting || fifo_flags || at_breakpoint ||
      held_at_token || resume_state != RUNNING || !ring_producer || !fast.known || !fast.usable ||
      fast.written != hw_registers_written) {
    return;
  }
  if ((fast.base | fast.write | fast.limit) & (BURST_BYTES - 1)) return;
  uint8_t *first = host(fast.base | 0x80000000u);
  if (!first || host((fast.limit - 1) | 0x80000000u) != first + (fast.limit - 1 - fast.base)) return;
  lin.entry = ring_head;
  lin.base = fast.base;
  lin.limit = fast.limit;
  lin.write0 = fast.write;
  lin.entries++;
  atomic_store_explicit(&mirror.done, ring_head, memory_order_relaxed);
  atomic_store_explicit(&mirror.live, 1, memory_order_release);
  gx_linear_active = 1;
  gx_pipe.on = 0;  // cpu.h's burst append is off: a store the window can't take comes here (linear_store).
  linear_open_window();
}

// The write positions after `bursts` whole bursts since entry, as fast_burst leaves them.
static void gx_linear_settle_now(int leave);
static void linear_set_registers(void) {
  uint64_t bursts = (linear_shown_end() - lin.entry) / BURST_BYTES;
  uint32_t size = lin.limit - lin.base;
  uint32_t write = lin.base + (uint32_t)(((uint64_t)(lin.write0 - lin.base) + bursts * BURST_BYTES) % size);
  if (fast.write != write) {
    hw_poke(PI_FIFO_WRITE, write, 4);
    write_pair(CP_FIFO_WRITE, write);
    write_pair(CP_FIFO_READ, write);
    fast.write = write;
  }
  fast_bursts += bursts - lin.bursts;
  lin.bursts = bursts;
}

void gx_linear_settle(int leave) {
  if (!gx_linear_active) return;
  int zone = gx_zone_enter(ZONE_GAME_PIPE);
  gx_linear_settle_now(leave);
  gx_zone_leave(zone);
}

// The FIFO's memory complete up to `shown` from this thread: the commands thread is held off (live 0, then its
// busy step finished), the rest copied here. As the old path, whose stores filled it before any register access.
static void linear_mirror_take(uint64_t shown) {
  atomic_store_explicit(&mirror.live, 0, memory_order_seq_cst);
  while (atomic_load_explicit(&mirror.busy, memory_order_seq_cst)) sched_yield();
  uint64_t done = atomic_load_explicit(&mirror.done, memory_order_acquire);
  if (shown > done) {
    linear_mirror_copy(done, shown);
    atomic_store_explicit(&mirror.done, shown, memory_order_release);
  }
}

static void gx_linear_settle_now(int leave) {
  ring_show();
  linear_set_registers();
  if (!leave) {
    // A register read: the game may read the FIFO's memory next (review 1), so it is complete now too.
    linear_mirror_take(linear_shown_end());
    atomic_store_explicit(&mirror.live, 1, memory_order_release);
    return;
  }
  linear_close_window();
  uint64_t shown = linear_shown_end();
  linear_mirror_take(shown);  // The commands thread stops filling the FIFO's memory; this thread fills what it hadn't.
  // A part burst goes back to the pipe, unshown, as the old path holds it.
  uint32_t part = (uint32_t)(ring_head - shown);
  for (uint32_t i = 0; i < part; i++) burst[i] = ring[(shown + i) & (RING_BYTES - 1)];
  burst_used = part;
  ring_head = shown;
  gx_linear_active = 0;
  gx_pipe.on = pipe_fast > 0;
  lin.bursts = 0;
  lin.leaves++;
}

// A store the window had no room for (its end, the ring's end or the commands thread behind): byte by byte
// into the ring, then a new window.
static void linear_store(uint32_t value, int bytes) {
  linear_close_window();
  uint64_t head = ring_head;
  if (head + (uint64_t)bytes - atomic_load_explicit(&ring_parsed, memory_order_acquire) > RING_BYTES) {
    int zone = gx_zone_enter(ZONE_RING_FULL);
    ring_show();
    while (head + (uint64_t)bytes - atomic_load_explicit(&ring_parsed, memory_order_acquire) > RING_BYTES) wait_briefly();
    gx_zone_leave(zone);
  }
  for (int i = bytes - 1; i >= 0; i--) ring[(head++) & (RING_BYTES - 1)] = (uint8_t)(value >> (i * 8));
  ring_added += (uint64_t)bytes;
  ring_head = head;
  if (ring_head - atomic_load_explicit(&ring_written, memory_order_relaxed) >= lin.block) {
    lin.shows++;
    ring_show();
  }
  linear_open_window();
}

static void feed_stream(uint32_t value, int bytes) {
  if (__builtin_expect(pipe_fast < 0, 0)) pipe_fast_decide();
  if (gx_linear_active) {
    linear_store(value, bytes);
    return;
  }
  if (gx_efb_pokes_waiting) gx_efb_send_pokes();
  if (burst_used + (uint32_t)bytes <= BURST_BYTES) {  // As it nearly always does: the value whole, high byte first.
    uint8_t *at = burst + burst_used;
    if (bytes == 4) at[0] = (uint8_t)(value >> 24), at[1] = (uint8_t)(value >> 16), at[2] = (uint8_t)(value >> 8), at[3] = (uint8_t)value;
    else if (bytes == 2) at[0] = (uint8_t)(value >> 8), at[1] = (uint8_t)value;
    else for (int i = 0; i < bytes; i++) at[i] = (uint8_t)(value >> ((bytes - 1 - i) * 8));
    burst_used += (uint32_t)bytes;
    if (burst_used == BURST_BYTES) {
      burst_used = 0;
      send_burst();
      linear_try_enter();
    }
    return;
  }
  for (int i = bytes - 1; i >= 0; i--) {
    burst[burst_used++] = (uint8_t)(value >> (i * 8));
    if (burst_used == BURST_BYTES) {
      burst_used = 0;
      send_burst();
    }
  }
}

// The census counts the pipe's writes that reach here: with inline appends (cpu.h) that's
// about one a burst, the one that fills it.
void graphics_pipe_write(uint32_t value, int bytes) {
  uint64_t census = CENSUS_START();
  int zone = gx_zone_enter(ZONE_GAME_PIPE);
  feed_stream(value, bytes);
  gx_zone_leave(zone);
  CENSUS_ADD(PIPE_WRITE, census, (uint64_t)bytes);
}

// A write to WPAR: the bytes the pipe hadn't sent are dropped, as Dolphin's
// GPFifoManager::ResetGatherPipe drops them. GXBeginDisplayList does it after pointing the
// CPU's FIFO at the list, so a partly filled burst from before never lands in the list:
// with them, a list came out 32 bytes longer than the game had measured it.
// Bytes the linear pipe has put in the ring and not yet shown (tests: never much more than a block).
uint64_t gx_linear_unshown(void) {
  if (!gx_linear_active) return 0;
  uint64_t head = ring_head + (gx_pipe.lin_at ? (uint64_t)(gx_pipe.lin_at - lin.origin) : 0);
  return head - atomic_load_explicit(&ring_written, memory_order_relaxed);
}

// The bytes of a burst not yet sent, wherever the pipe keeps them (tests: a sync point pads them out).
uint32_t gx_pipe_part_bytes(void) {
  if (!gx_linear_active) return burst_used;
  return (uint32_t)((ring_head + (gx_pipe.lin_at ? (uint64_t)(gx_pipe.lin_at - lin.origin) : 0) - lin.entry) & (BURST_BYTES - 1));
}

void graphics_pipe_reset(void) {
  gx_linear_settle(1);
  burst_used = 0;
}

uint64_t graphics_next_due(void) {
  graphics_show_commands();  // The game is going idle: the commands thread gets all it was sent.
  return atomic_load(&signal_next_due);
}

uint64_t gx_field_nanoseconds(void) { return atomic_load(&field_length); }

void graphics_retrace(double field_rate) {
  if (field_rate > 1) atomic_store(&field_length, (uint64_t)(1e9 / field_rate));
  atomic_store(&field_began, host_nanoseconds());
  atomic_fetch_add(&fields_begun, 1);
  if (resume_state == WAITING_FOR_RETRACE) resume_state = RESUME_DUE;
  if (held_at_token && ++retraces_held >= HOLD_RETRACES_AT_MOST) token_seen = 1;
#ifdef __APPLE__
  wake_idle();  // A picture held for this field goes now, however late the Mac's timers run.
#endif
}

void graphics_update(void) {
  graphics_show_commands();
  if (!trace_after_printed && host_nanoseconds() - trace_last_abort_ns > 1500000000ull) {
    trace_after_printed = 1;
    trace_print("1.5 s after the last abort", 600);
  }
  if (held_at_token && token_seen) {
    held_at_token = 0;
    pump();
  }
  if (resume_state == RESUME_DUE) {
    resume_state = RUNNING;
    pump();
  }
  // The game's acknowledgement rewrites the whole status register, so a signal
  // sent while another is waiting would be wiped. One at a time.
  if (pe_status & (PE_TOKEN_DONE | PE_FINISH_DONE)) return;
  Signal signal;
  if (!signal_take(time_base(), &signal)) return;
  // The waiting count stays up until the status shows it, so a token written meanwhile
  // can't take the value this one's handler is about to read.
  trace(signal.finish ? T_RAISE_DONE : T_RAISE_TOKEN, signal.token, pe_enabled, atomic_load(&tokens_waiting));
  if (signal.finish) {
    raise_pe(PE_FINISH_DONE, 2, IRQ_PE_FINISH);
    atomic_fetch_sub(&finishes_waiting, 1);
  } else {
    pe_token = signal.token;
    raise_pe(PE_TOKEN_DONE, 1, IRQ_PE_TOKEN);
    atomic_fetch_sub(&tokens_waiting, 1);
  }
}

void gx_stream_report(void) {
  gx_linear_settle(0);
  trace_print("stall report", 1200);
  fprintf(stderr, "linear pipe: on %d, wanted %d, entries %llu, leaves %llu, block shows %llu\n", gx_linear_active, lin.wanted,
          (unsigned long long)lin.entries, (unsigned long long)lin.leaves, (unsigned long long)lin.shows);
  fprintf(stderr, "stream: %u bytes waiting, control %x, read %x, write %x, cpu write %x:", stream_used,
          hw_peek(CP_CONTROL, 2), read_pair(CP_FIFO_READ), read_pair(CP_FIFO_WRITE), hw_peek(PI_FIFO_WRITE, 4));
  for (uint32_t i = 0; i < 24 && i < stream_used; i++) fprintf(stderr, " %02x", stream[i]);
  fprintf(stderr, "\n  held: at breakpoint %d, at token %d (seen %d, retraces %d, paces by token %d), resume state %d, threaded %d",
          at_breakpoint, held_at_token, token_seen, retraces_held, paces_by_token, (int)resume_state, threaded);
  fprintf(stderr, "\n  %llu bytes handed to the commands thread so far (plain ring %d, shown %llu times), FIFO %x to %x, %llu fast bursts (fast %d)",
          (unsigned long long)ring_added, ring_copies, (unsigned long long)ring_shown_times, read_pair(CP_FIFO_BASE), read_pair(CP_FIFO_END),
          (unsigned long long)fast_bursts, pipe_fast);
  fprintf(stderr, "\n  the CPU's write pipe holds %u bytes not yet sent:", burst_used);
  for (uint32_t i = 0; i < burst_used; i++) fprintf(stderr, " %02x", burst[i]);
  if (threaded > 0) {
    uint64_t parsed = atomic_load(&ring_parsed), written = atomic_load(&ring_written);
    fprintf(stderr, "\n  the commands thread has %llu bytes it hasn't parsed:", (unsigned long long)(written - parsed));
    for (uint64_t i = 0; i < 24 && parsed + i < written; i++) fprintf(stderr, " %02x", ring[(parsed + i) & (RING_BYTES - 1)]);
  }
  fprintf(stderr, "\n  resets waited %llu times (%.1f ms in all, longest %.1f), gave up %llu times, cuts merged %llu",
          (unsigned long long)abort_waits, (double)abort_wait_ns_total / 1e6, (double)abort_wait_ns_most / 1e6,
          (unsigned long long)abort_give_ups, (unsigned long long)cuts_merged);
  fprintf(stderr, "\n  vertex format %x %x, needs %u for one vertex of format 0\n", gx.cp[0x50], gx.cp[0x60], gx_vertices_size(0, 1));
}

// GXAbortFrame throws away what the chip hasn't drawn yet, as Dolphin's
// ProcessorInterface.cpp does it: the CPU's half-filled burst and the commands read but
// not run are dropped, and the chip's FIFO control goes back to linked, with reads and
// interrupts off and the marks at their limits. Whole commands already handed to the
// commands thread count as drawn, as this chip is never behind by more; one it has only
// part of is dropped there (cut_add). So the reset waits until the thread has run them
// (boomblox-abortfix-0101): a real chip is never most of a second behind, but this one can
// be, held up by a first shader compile, and Boom Blox aborts a frame whose end token hasn't
// come after 10 retraces. Its frame queue moves on only at that token: run late, after the
// game had gone on, the same tokens came while it aborted again and again, and its queue
// fell out of step with the chip for good. Waiting, they come in the order the game sent
// them, parsed before it goes on (their interrupts are raised after, by graphics_update, in that order). At most WII_RECOMP_ABORT_WAIT_MS (2000), then the cut stands and
// the thread runs them when it can, as before. WII_RECOMP_ABORT_DROP_ALL=1: every command
// not yet parsed by the cut is dropped, whole ones too (Dolphin's ResetVideoBuffer), without
// a wait; Boom Blox's end token goes with them, so its queue never moves again.
static void fifo_reset(void) {
  static int told;
  if (told++ < 8) {
    fprintf(stderr, "gx: the game aborted the frame (FIFO reset): %llu bytes not yet parsed, stream %u, burst %u, control %x, read %x, write %x, cpu write %x, at breakpoint %d, held at token %d, resume %d, pe status %x, tokens due %u, draws done due %u, merged %llu\n",
            (unsigned long long)(threaded > 0 ? atomic_load(&ring_written) - atomic_load(&ring_parsed) : 0), stream_used, burst_used,
            hw_peek(CP_CONTROL, 2), read_pair(CP_FIFO_READ), read_pair(CP_FIFO_WRITE), hw_peek(PI_FIFO_WRITE, 4), at_breakpoint,
            held_at_token, (int)resume_state, (unsigned)pe_status, atomic_load(&tokens_waiting), atomic_load(&finishes_waiting), (unsigned long long)atomic_load(&signals_merged));
  }
  trace(T_ABORT, (uint32_t)(threaded > 0 ? atomic_load(&ring_written) - atomic_load(&ring_parsed) : 0), cpu.lr, hw_peek(CP_CONTROL, 2));
  if (told <= 6) trace_print("abort", 400);
  trace_last_abort_ns = host_nanoseconds();
  trace_after_printed = trace_on <= 0;
  burst_used = 0;
  stream_used = 0;
  if (abort_drop_all < 0) {
    const char *word = getenv("WII_RECOMP_ABORT_DROP_ALL");
    abort_drop_all = word && !strcmp(word, "1");
    if (abort_drop_all) fprintf(stderr, "gx: a frame the game aborts drops every command not yet parsed (WII_RECOMP_ABORT_DROP_ALL=1)\n");
  }
  if (abort_wait_ms < 0) {
    const char *word = getenv("WII_RECOMP_ABORT_WAIT_MS");
    char *end = 0;
    long ms = word ? strtol(word, &end, 10) : 2000;
    abort_wait_ms = (!word || (end != word && !*end)) && ms >= 0 && ms <= 60000 ? (int)ms : 2000;  // Else the default.
  }
  if (threaded > 0) {
    uint64_t cut = atomic_load_explicit(&ring_written, memory_order_relaxed);
    cut_add(cut);
    wake_idle();
    // Dropping everything, the thread drops up to the cut at once: no wait.
    if (abort_drop_all <= 0 && atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut) {
      int ms = atomic_load_explicit(&ring_parsed, memory_order_acquire) < abandoned_cut && abort_wait_ms > ABORT_WAIT_AFTER_GIVE_UP_MS
                   ? ABORT_WAIT_AFTER_GIVE_UP_MS : abort_wait_ms;
      uint64_t give_up = host_nanoseconds() + (uint64_t)ms * 1000000u, began = host_nanoseconds();
      int zone = gx_zone_enter(ZONE_HAND_WAIT);
      while (atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut && host_nanoseconds() < give_up) {
        wake_idle();
        wait_briefly();
      }
      gx_zone_leave(zone);
      int gave_up = atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut;
      uint64_t waited = host_nanoseconds() - began;
      abort_waits++, abort_wait_ns_total += waited;
      if (waited > abort_wait_ns_most) abort_wait_ns_most = waited;
      if (gave_up) abort_give_ups++, abandoned_cut = cut;
      static int waits_told, give_ups_told;
      if (gave_up ? give_ups_told++ < 20 : waited > 5000000u && waits_told++ < 20) {
        fprintf(stderr, "gx: the reset waited %.1f ms for the chip to run what it was sent before it%s\n",
                (double)waited / 1e6, gave_up ? ", and gave up (the cut stands)" : "");
      }
    }
  }
  at_breakpoint = 0;
  resume_state = RUNNING;
  fifo_flags = 0;
  hw_poke(CP_CONTROL, CONTROL_LINK, 2);
  write_pair(CP_LOW_MARK, 0);
  write_pair(CP_HIGH_MARK, PI_ADDRESS_MASK & ~31u);
  clear_irq(IRQ_CP);
}

int graphics_write(uint32_t address, uint32_t value, int bytes) {
  if (!(address >= PIPE_FIRST && address <= PIPE_LAST)) graphics_show_commands();
  if (trace_on != 0 && ((address >= CP_STATUS && address < CP_REGISTERS_END) || (address >= 0xcc001000u && address < 0xcc001010u) ||
                        (address >= PI_FIFO_BASE && address <= PI_FIFO_RESET))) {
    trace(T_WRITE, address, value, cpu.lr);
  }
  if (address == PI_FIFO_RESET) {
    if (value & FIFO_RESET) fifo_reset();
    return 1;
  }
  if (address >= PIPE_FIRST && address <= PIPE_LAST) {
    feed_stream(value, bytes);
    return 1;
  }
  if (address >= CP_CONTROL && address < CP_REGISTERS_END) {
    if (address == CP_CLEAR) {
      fifo_flags &= ~value;
      if (!fifo_flags && !at_breakpoint) clear_irq(IRQ_CP);
      return 1;
    }
    hw_poke(address, value, bytes);
    // The handler lifts the breakpoint before its callback sets the next one. A real
    // chip barely moves between the two, and takes milliseconds over a frame, so the
    // game sees each frame's token at a retrace. This chip is instant, so it waits for
    // that retrace, or it would run past the next stop and overwrite the token.
    if (address == CP_CONTROL && !(value & CONTROL_BREAK_ENABLE) && at_breakpoint) {
      at_breakpoint = 0;
      resume_state = WAITING_FOR_RETRACE;
      clear_irq(IRQ_CP);
      return 1;
    }
    if (address == CP_CONTROL && !(value & CONTROL_READ_ENABLE)) return 1;
    resume_state = RUNNING;
    pump();
    return 1;
  }
  if (address == PE_STATUS) {
    pe_enabled = value & PE_ENABLE_BITS;
    pe_status &= ~(value & (PE_TOKEN_DONE | PE_FINISH_DONE));
    if (value & PE_TOKEN_DONE) clear_irq(IRQ_PE_TOKEN);
    if ((value & PE_TOKEN_DONE) && !atomic_load(&tokens_waiting)) pe_token = atomic_load(&token_parsed);  // Nothing on its way: up to date.
    // The SDK's handler acknowledges the token's interrupt once it has read the value and
    // run the game's draw-sync callback. While the chip is held at that token the value
    // can't have moved on, so the game has seen it. Games that pace frames through the
    // callback alone (Mario Power Tennis) never read the token otherwise, and would wait
    // out the hold's last resort, a frame every two seconds.
    if ((value & PE_TOKEN_DONE) && held_at_token && !atomic_load(&tokens_waiting)) token_seen = 1;
    if (value & PE_FINISH_DONE) clear_irq(IRQ_PE_FINISH);
    return 1;
  }
  return 0;
}

// How many bytes of the FIFO the chip has still to read, as Dolphin's CommandProcessor.cpp
// works it out when the chip runs on its own thread: across the turn if the writer has
// wrapped. The SDK reads it to tell how full the FIFO is.
static uint32_t fifo_distance(void) {
  uint32_t base = read_pair(CP_FIFO_BASE), limit = ring_limit(read_pair(CP_FIFO_END));
  uint32_t read = read_pair(CP_FIFO_READ), write = read_pair(CP_FIFO_WRITE);
  return write >= read ? write - read : (limit - read) + (write - base);
}

static int graphics_read_now(uint32_t address, uint32_t *value);
int graphics_read(uint32_t address, uint32_t *value) {
  int known = graphics_read_now(address, value);
  if (trace_on != 0 && ((address >= CP_STATUS && address < CP_REGISTERS_END) || address == PE_STATUS || address == PE_TOKEN_VALUE)) {
    uint32_t seen = known ? *value : hw_peek(address, 2);
    if (address != trace_last_read_address || seen != trace_last_read_value) trace(T_READ, address, seen, cpu.lr);
    trace_last_read_address = address, trace_last_read_value = seen;
  }
  return known;
}

static int graphics_read_now(uint32_t address, uint32_t *value) {
  graphics_show_commands();
  if (address == CP_DISTANCE_LOW) *value = fifo_distance() & 0xffff;
  else if (address == CP_DISTANCE_HIGH) *value = fifo_distance() >> 16;
  else if (address == CP_STATUS) *value = CP_IDLE | (at_breakpoint ? CP_STATUS_BREAK : 0) | fifo_flags;
  else if (address == PE_STATUS) *value = pe_enabled | pe_status;
  else if (gx_bounding_box_read(address, value)) {}
  else if (address == PE_TOKEN_VALUE) {
    *value = pe_token;
    stage_note(NOTE_TOKEN_READ);
    // The SDK's interrupt handler also reads it, which doesn't count. That read comes
    // with the token's signal still up, and can be late enough to land on a newer token.
    int signal_up = atomic_load(&tokens_waiting) || ((pe_status & PE_TOKEN_DONE) && (pe_enabled & 1));
    if (held_at_token && !signal_up) token_seen = 1;
  }
  else return 0;
  return 1;
}
