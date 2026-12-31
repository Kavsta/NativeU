// SPDX-License-Identifier: MPL-2.0
// Switch: what the Horizon platform files share.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// The folder on the SD card that holds everything (env.txt, disc/, saves, logs).
// The build may move it (CMake NX_WII_ROOT), e.g. under sdmc:/switch/nxremote/ for hardware test kits.
#ifndef NX_WII_ROOT
#define NX_WII_ROOT "sdmc:/wii_recomp"
#endif

void nx_wii_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
// The same line, left in stdio's buffer for the log writer (nx_wii_main.c), which pushes it out within a
// second. For lines a busy thread prints over and over (the 5 s statistics at present, route steps in
// the pads): nx_wii_log writes to the SD card on the caller's thread, and four such writes at a present
// cost the picture 50-60 ms on hardware (kirbyhitch-1231). With NX_WII_LOG_LINES=1 (line buffered) it is
// written at once like nx_wii_log. The writer's own push holds stdio's lock while it writes, so a line printed
// in that moment still waits for it.
void nx_wii_log_soon(const char *format, ...) __attribute__((format(printf, 1, 2)));
// The screen the backend draws into, made once (src/gx_nx.c), and whether the HOME menu asked to close.
int nx_wii_should_close(void);
void nx_wii_request_close(void);

// nx_portable.c, tested on the host:
// One log line into `stream`, then a line end; written out at once only with `flush`. 0, or -1 on an error.
int nx_wii_log_put(FILE *stream, int flush, const char *format, va_list list);
// A line written straight to the stream's file (nxremote's say: the exit and crash paths). It waits up to `wait_ms`
// for stdio's lock, pushes out what stdio holds and writes `text` while it holds the lock, so it never writes beside
// the log writer's push: on the Switch two writes at once on one file can take the same offset (HW 711, kirbyhitch-1231:
// "[exit] leaving" behind 17 stray bytes, the run judged NOEXIT). If the lock stays taken (a crashed thread holds it),
// it writes without it. `fd` is the stream's, taken once beforehand: fileno itself waits for the lock (newlib, macOS).
// 0 = written under the lock, 1 = without it, -1 = no file.
int nx_wii_log_direct(FILE *stream, int fd, const char *text, size_t n, unsigned wait_ms, long (*write_fd)(int fd, const void *data, size_t n),
                      void (*sleep_ms)(unsigned ms));
typedef struct { const char *overlay, *remote_home; } NxWiiLaunch;
int nx_wii_launch_words(int count, char **words, NxWiiLaunch *launch);
int nx_wii_run_folder(char *out, size_t size, const char *runs, const char *name, long long unix_time);
// Where the log and frame pictures go: NX_WII_ROOT, or the nxremote run folder under the agent.
extern char nx_wii_out_dir[256];
int nx_wii_backup_name(const char *to, char *out, size_t size);
int nx_wii_rename_recover(const char *path);
int nx_wii_rename_with(const char *from, const char *to, int (*do_rename)(const char *, const char *),
                       int (*do_unlink)(const char *));
const char *nx_wii_overlay_file(const char *overlay, char *out, size_t size);
int nx_wii_input_due(const char *script, double before, double now, void (*run)(const char *command, void *user), void *user);
// 32 kHz stereo to 48 kHz: `in_frames` (even) in, in_frames * 3 / 2 out; `last` carries the frame before.
typedef struct { int core, buffers; } NxAudioPlan;  // core -1: the default placement.
void nx_wii_audio_plan(const char *core, const char *buffers, uint64_t core_mask, NxAudioPlan *plan);
int nx_wii_gx_core(const char *asked, uint64_t core_mask, int game_core, int *asked_ok);
const char *nx_wii_pipe_fast_word(const char *gx_thread, const char *pipe_fast);
int nx_wii_word_on(const char *value);
int nx_wii_mix_core(const char *word, uint64_t core_mask, int game_core);
void nx_resample_32_to_48(const int16_t *in, int in_frames, int16_t last[2], int16_t *out);
int nx_wii_load_env(const char *path);              // KEY=VALUE lines; set variables keep their value.
int nx_wii_load_env_text(const char *text);         // The same, from a text (built-in text: lines longer than 511 skipped).
// The title's built-in settings (CMake NX_WII_ENV_PRESET, e.g. configs/wii-epic-yarn/env.txt), 0 when none:
// read after env.txt, whose lines win.
extern const char *nx_wii_env_preset;
// Lines nx_wii_load_env did NOT set because they are over NX_ENV_LINE_MAX - 1 characters (nx_env_line.h), all calls
// so far; *first names the first (KEY, line, file). The caller logs "env value truncated" (12-30: long inline routes).
int nx_wii_env_cut(const char **first);
uint64_t nx_glsl_key(int kind, const char *text);    // A shader text's key (FNV-1a 64, salted by stage).
char *nx_dirname(char *path);                        // POSIX dirname.
// Clocks (nx_clocks.c: NX_WII_GPU_MHZ, NX_WII_CPU_MHZ, NX_WII_LOAD_BOOST), tested on the host.
uint32_t nx_wii_gpu_step_khz(const char *text);
uint32_t nx_wii_cpu_step_mhz(const char *text);
typedef struct {
  int mode, on, booting;
  unsigned boot_pictures, last_pictures, transitions;
  double start, gap, last_change, on_since, off_since;
} NxBoost;
void nx_wii_boost_init(NxBoost *boost, const char *mode, double now);
int nx_wii_boost_step(NxBoost *boost, double now, unsigned pictures);  // +1 boost on, -1 off, 0 as it is.
unsigned nx_wii_gpu_kick_word(const char *text);  // NX_WII_GPU_KICK (gx_deko.c).
int nx_wii_side_core(const char *asked, uint64_t core_mask, int avoid_a, int avoid_b);
void nx_clocks_start(void);  // nx_clocks.c, on the console.
// The sampler (nx_sampler.c: NX_WII_PROF_S, NX_WII_PROF_AFTER) and its file's text, tested on the host.
#define NX_PROF_GUEST (1ull << 63)
int nx_prof_frame_text(char *out, size_t size, uint64_t frame, uint64_t base);
int nx_prof_record_text(char *out, size_t size, uint32_t thread, const uint64_t *frames, uint32_t count, uint64_t base);
uint32_t nx_prof_host_chain(uint64_t pc, uint64_t lr, uint64_t fp, uint64_t low, uint64_t high, uint64_t *frames, uint32_t most);
uint32_t nx_prof_guest_chain(uint32_t sp, int (*word)(uint32_t address, uint32_t *value), uint32_t code_low, uint32_t code_high,
                             uint64_t *frames, uint32_t n, uint32_t most);
#define NX_PROF_AFTER_SLOW 0xffffffffu  // NX_WII_PROF_AFTER=slow.
int nx_prof_words(const char *seconds, const char *after, double *out_seconds, unsigned *out_after);
int nx_prof_slow(unsigned pictures, const unsigned seconds[5]);
int nx_prof_thread_ms_text(char *out, size_t size, const char *tag, uint64_t ticks, double tick_hz, unsigned pictures);
int nx_wii_run_glsl_path(char *out, size_t size, const char *run_folder, uint64_t key, int vertex);
void nx_sampler_start(void);                 // nx_sampler.c: reads the words; a thread when asked.
void nx_sampler_register(const char *tag);   // The calling thread, sampled when the sampler runs.
// The sound output's and the log writer's cores as placed (-1: where they started), for the threads line.
extern int nx_wii_audio_core_placed;
int nx_wii_planned_gx_core(uint64_t core_mask);  // nx_gx_thread.c.
// gx_nx.c: writes a shader text once to NX_WII_ROOT/glsl/<key>.<v|f>.glsl (NX_WII_DUMP_GLSL=0: never).
void nx_wii_dump_glsl(int kind, uint64_t key, const char *text);

// ---- kirbyplay1230: pictures on demand, recipes the agent can fetch ----
// The picture chord: Minus + D-pad Down held together (buttons in pad_map.h's PAD_ bits). With `on`, 1 the
// moment both are down (a shot wanted), 0 otherwise; *held carries the state between polls. NX_WII_SHOT_CHORD=1.
int nx_wii_shot_chord(int on, uint32_t buttons, int *held);
enum { NX_WII_SHOT_CHORD_MAX = 24 };  // Shots a run may take this way (each ~4 MB on the card).
// A new shader recipe, as text the agent can fetch from the run folder (nxremote GETs .txt only): appended to
// <run_folder>/recipes-harvest-NN.txt, NN from 00, a new file once one passes NX_WII_HARVEST_CHUNK bytes. Each
// file starts "H <header hex>" (the shaders.bin header) and has one "R <record hex>" line a recipe. Nothing
// outside an nxremote run (no run folder, or run_folder == root). 0 written, -1 not.
enum { NX_WII_HARVEST_CHUNK = 256 << 10 };
int nx_wii_recipe_harvest(const char *run_folder, const char *root, const void *header, size_t header_bytes, const void *record,
                          size_t record_bytes);
// gx_deko.c: take a picture at the next present (the chord); 0 once the run's NX_WII_SHOT_CHORD_MAX are taken.
int nx_wii_shot_request(void);
