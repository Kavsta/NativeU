// WII_RECOMP_GX_ZONES=1: where the game's and the graphics thread's wall time goes, once a
// second beside the cpu line, in milliseconds a frame shown:
//   zones game G ring-full R handed H idle I audio A pipe P disc D irq Q | gx parse P draw D vertex V tev T xf X
//         shader S texture X state S backend B copy C present P clear C fence F acquire A handed H held H yield Y
//         idle I | mix run R wait W
// Lap timing: each thread has a zone it is in; entering another adds the time since the last
// change to the zone left. A thread's zones add up to its wall time (preemption included),
// so the busiest thread's zones show what a frame waits for, on any build, the emulator
// included (Ryujinx gives a sampler no real pc). "parse" is everything on the graphics thread
// not named (register loads, display lists, the parser itself). Off: one load and a branch.
// The census (Switch, NX_WII_CENSUS) is separate: it times the pipe, which costs too much
// under an emulator.
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

enum {
  ZONE_NONE = -1,
  ZONE_GAME,       // The game's thread outside the zones below (game code, audio, IOS ...).
  ZONE_RING_FULL,  // The game's thread waiting for room in the commands ring (the graphics thread behind).
  ZONE_HAND_WAIT,  // The game's thread waiting for work handed to the graphics thread.
  ZONE_GAME_IDLE,  // The game's thread asleep with nothing to run (interrupts.c idle_wait: the frame's slack).
  ZONE_GAME_AUDIO, // The game's thread mixing sound (the AX list run; with the mix worker only its hand-over).
  ZONE_GAME_PIPE,  // The game's thread in the pipe's slow path (graphics_pipe_write: bursts, pump; linear: a window's end).
  ZONE_GAME_DISC,  // The game's thread reading the disc (dvd.c's reads).
  ZONE_GAME_IRQ,   // The game's thread in an interrupt handler (threads.c: from enter_exception to the handler's
                   // context load; the SDK's audio frame, graphics and other handlers).
  ZONE_GX_PARSE,   // The graphics thread outside the zones below.
  ZONE_GX_DRAW,    // A draw command, outside the draw's own zones below (all of it at level 1).
  ZONE_GX_VERTEX,  // Reading a draw's vertices (gx_read_vertices / list vertices).
  ZONE_GX_TEV,     // A draw's color stages and transform shape worked out (gx_tev_apply, gx_transform_read).
  ZONE_GX_XF,      // A draw's matrices and lights sent (gx_transform_apply).
  ZONE_GX_SHADER,  // A draw's shader looked up (gx_shader_use).
  ZONE_GX_TEXTURE, // A draw's textures looked at, decoded and uploaded (bind_texture).
  ZONE_GX_STATE,   // Blending, viewport, scissor.
  ZONE_GX_BACKEND, // The backend's vertices_send + draw (deko: recording).
  ZONE_GX_COPY,    // Picture copies to textures (gx_copy_to_texture).
  ZONE_GX_PRESENT, // A picture shown (gx_present: the backend's fence wait, acquire, present).
  ZONE_GX_CLEAR,   // The clear after a copy.
  ZONE_GX_FENCE,   // The backend waiting for the GPU: a frame slot's fence, a read back (deko).
  ZONE_GX_ACQUIRE, // The backend waiting for a screen image (deko: dkQueueAcquireImage).
  ZONE_GX_HANDED,  // Work the game's thread handed over.
  ZONE_GX_HELD,    // A picture held for its field (pacing to the screen).
  ZONE_GX_YIELD,   // No commands: turns given up before sleeping.
  ZONE_GX_IDLE,    // No commands: asleep.
  ZONE_MIX_RUN,    // The AX mix worker (WII_RECOMP_MIX_WORKER) running a list.
  ZONE_MIX_WAIT,   // The AX mix worker waiting for one.
  ZONE_COUNT
};

// WII_RECOMP_GX_ZONES: 1 = the threads' zones and whole draws (a few clock reads a draw); 2 = also
// each draw's parts (about ten a draw: under Ryujinx, whose clock read is a slow trap, that
// halved the frame rate, so level 2 is for the console and the Mac).
// Weak, identical in every file that includes this (gx_zones.c too, which reads the word into gx_zones_on), so a
// test or tool that links a file using the zones (dvd.c, threads.c, ax.c ...) without gx_zones.c still links,
// and a file that #includes several runtime .c files gets one copy. Off and no thread timed until gx_zones.c
// says otherwise.
__attribute__((weak)) int gx_zones_on;
__attribute__((weak)) _Atomic uint64_t gx_zone_ticks[ZONE_COUNT];
__attribute__((weak)) _Thread_local int gx_zone_current = ZONE_NONE;
__attribute__((weak)) _Thread_local uint64_t gx_zone_since;

static inline uint64_t gx_zone_now(void) {
#if defined(__SWITCH__)
  uint64_t ticks;  // armGetSystemTick, without switch.h (whose names meet the runtime's).
  __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(ticks));
  return ticks;
#elif defined(__APPLE__)
  return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
#endif
}

// Ticks a second of gx_zone_now.
double gx_zone_tick_hz(void);

// Enters `zone`; returns the zone left (give it back to gx_zone_enter when done). A thread
// with no base zone (gx_zones_thread) times nothing.
static inline int gx_zone_enter(int zone) {
  int left = gx_zone_current;
  if (!gx_zones_on || left < 0) return ZONE_NONE;
  uint64_t now = gx_zone_now();
  // One writer a zone (each zone belongs to one thread at a time), so a plain add is enough.
  atomic_store_explicit(&gx_zone_ticks[left], atomic_load_explicit(&gx_zone_ticks[left], memory_order_relaxed) + (now - gx_zone_since),
                        memory_order_relaxed);
  gx_zone_since = now;
  gx_zone_current = zone;
  return left;
}
static inline void gx_zone_leave(int left) {
  if (left >= 0) gx_zone_enter(left);
}
// A draw's parts: level 2 only.
static inline int gx_zone_enter_fine(int zone) { return gx_zones_on >= 2 ? gx_zone_enter(zone) : ZONE_NONE; }
static inline void gx_zone_fine(int zone) {
  if (gx_zones_on >= 2) gx_zone_enter(zone);
}

void gx_zones_thread(int base);  // The calling thread is timed from now, in `base` (ZONE_GAME or ZONE_GX_PARSE).
void gx_zones_second(unsigned frames);  // Once a second: the line, and the totals start over.
// The line for `ms` (milliseconds a frame of each zone), its length. For tests.
int gx_zones_format(const double *ms, char *out, int size);
