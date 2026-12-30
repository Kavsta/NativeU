// What the graphics files expect of the rest of the runtime. With no game running there
// are no hardware registers, interrupts or clocks to answer them.
#include "audio.h"
#include "cpu.h"
#include "title.h"
#include "gx.h"
#include "gx_backend.h"
#include "hardware.h"

static const Title no_title;  // No game, so no FIFO breakpoints.
const Title *title = &no_title;

uint64_t time_base(void) { return 0; }
uint32_t hw_read(uint32_t address, int bytes) { (void)address; (void)bytes; return 0; }
void hw_write(uint32_t address, uint32_t value, int bytes) { (void)address; (void)value; (void)bytes; }
uint32_t hw_peek(uint32_t address, int bytes) { (void)address; (void)bytes; return 0; }
void hw_poke(uint32_t address, uint32_t value, int bytes) { (void)address; (void)value; (void)bytes; }
void raise_irq(int bit) { (void)bit; }
void clear_irq(int bit) { (void)bit; }
void poll_interrupts(void) {}
// What debug.c reports once a second and with each frame: a recording has no sound ring
// to count, and no title whose code counts its work.
void audio_take_counts(AudioCounts *counts) { *counts = (AudioCounts){.fill_low = UINT32_MAX}; }
int title_counts_work;
uint64_t work_cycles_taken(void) { return 0; }
void window_refresh_size(void) {}
void window_size(int *width, int *height) { *width = *height = 0; }

// The player has no title, so it keeps no shader recipes.
void gx_recipe_note(GxShader shader, const GxRenderState *state) { (void)shader; (void)state; }
void gx_recipes_start(void) {}

// The player saves every picture itself, so the control pipe's shot is never asked for.
#include "gx_shot.h"
int gx_shot_wanted(void) { return 0; }
void gx_shot_write(const uint8_t *rgba, int width, int height) { (void)rgba; (void)width; (void)height; }

// No processor, so no interrupts to defer and no game writes to the FIFO's registers
// (gx_fifo.c's fast bursts), and no CPU log (cpu_log.h).
int interrupt_budget;
int gx_fifo_defers_interrupts;
unsigned hw_registers_written;
void cpu_log_thread(int role) { (void)role; }
void cpu_log_second(unsigned frames) { (void)frames; }

void interrupts_signal_sent(void) {}
