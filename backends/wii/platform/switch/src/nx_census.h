// SPDX-License-Identifier: MPL-2.0
// NX_WII_CENSUS=1: where a frame's time goes on the console, one line every 5 seconds, plus the
// clocks, the cores the process may use and the core each named thread runs on at the start.
// Off, a start is 0 and an add returns at once: nothing is read and nothing is printed.
#pragma once
#include <stdint.h>

enum {
  NX_CENSUS_FENCE,       // gx_deko frame_begin: waiting for the GPU to finish the slot's last frame.
  NX_CENSUS_ACQUIRE,     // dkQueueAcquireImage: waiting for a screen image.
  NX_CENSUS_PRESENT,     // dkQueuePresentImage.
  NX_CENSUS_FLUSH,       // flush_wait: a ring ran full, everything drawn and waited for.
  NX_CENSUS_UPLOAD,      // texture_upload (bytes: the texels).
  NX_CENSUS_READ_WAIT,   // read_wait: the game waiting for read-back pixels.
  NX_CENSUS_LOG,         // the log flusher's writes to the SD card (its own thread).
  NX_CENSUS_PIPE_WRITE,  // the write-gather pipe: hardware writes into it (bytes).
  NX_CENSUS_PIPE_BURST,  // 32-byte bursts sent on.
  NX_CENSUS_PIPE_PUMP,   // the FIFO copied to the command stream (bytes).
  NX_CENSUS_KICK,        // gx_deko kick: the frame's commands so far handed to the GPU (NX_WII_GPU_KICK).
  NX_CENSUS_KINDS
};

typedef struct {
  uint64_t ticks[NX_CENSUS_KINDS], count[NX_CENSUS_KINDS], bytes[NX_CENSUS_KINDS];
} NxCensusTotals;

extern int nx_census_on;
uint64_t nx_census_start(void);  // The tick now, or 0 when off.
void nx_census_add(int kind, uint64_t start, uint64_t bytes);
// The pipe's kinds (gx_fifo.c): every one counted, one in NX_CENSUS_PIPE_EVERY timed (times scaled up).
enum { NX_CENSUS_PIPE_EVERY = 64 };
uint64_t nx_census_start_pipe(void);
void nx_census_add_pipe(int kind, uint64_t start, uint64_t bytes);
void nx_census_begin(void);      // Reads NX_WII_CENSUS; logs the clocks and the core mask.
void nx_census_thread(const char *name);  // Logs the calling thread's core (when on); the sampler takes it.
void nx_census_frame(void);
unsigned nx_census_pictures(void);  // Pictures shown since the start (counted with the census off too).      // Once a picture: every 5 s, a line, and the totals start over.
// The line for `totals` over `frames` pictures in `seconds` (ticks at `tick_hz`); its length.
int nx_census_format(const NxCensusTotals *totals, unsigned frames, double seconds, double tick_hz, char *out, int size);
