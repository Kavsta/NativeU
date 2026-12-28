// Switch: what the Horizon platform files share.
#pragma once
#include <stdint.h>

// The folder on the SD card that holds everything (env.txt, disc/, saves, logs).
// The build may move it (CMake NX_WII_ROOT), e.g. under sdmc:/switch/nxremote/ for hardware test kits.
#ifndef NX_WII_ROOT
#define NX_WII_ROOT "sdmc:/wii_recomp"
#endif

void nx_wii_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
// The screen the backend draws into, made once (src/gx_nx.c), and whether the HOME menu asked to close.
int nx_wii_should_close(void);
void nx_wii_request_close(void);

// nx_portable.c, tested on the host:
typedef struct { const char *overlay, *remote_home; } NxWiiLaunch;
int nx_wii_launch_words(int count, char **words, NxWiiLaunch *launch);
int nx_wii_run_folder(char *out, size_t size, const char *runs, const char *name, long long unix_time);
// Where the log and frame pictures go: NX_WII_ROOT, or the nxremote run folder under the agent.
extern char nx_wii_out_dir[256];
int nx_wii_rename_with(const char *from, const char *to, int (*do_rename)(const char *, const char *),
                       int (*do_unlink)(const char *));
const char *nx_wii_overlay_file(const char *overlay, char *out, size_t size);
int nx_wii_input_due(const char *script, double before, double now, void (*run)(const char *command, void *user), void *user);
// 32 kHz stereo to 48 kHz: `in_frames` (even) in, in_frames * 3 / 2 out; `last` carries the frame before.
typedef struct { int core, buffers; } NxAudioPlan;  // core -1: the default placement.
void nx_wii_audio_plan(const char *core, const char *buffers, uint64_t core_mask, NxAudioPlan *plan);
int nx_wii_gx_core(const char *asked, uint64_t core_mask, int game_core, int *asked_ok);
const char *nx_wii_pipe_fast_word(const char *gx_thread, const char *pipe_fast);
void nx_resample_32_to_48(const int16_t *in, int in_frames, int16_t last[2], int16_t *out);
int nx_wii_load_env(const char *path);              // KEY=VALUE lines; set variables keep their value.
uint64_t nx_glsl_key(int kind, const char *text);    // A shader text's key (FNV-1a 64, salted by stage).
char *nx_dirname(char *path);                        // POSIX dirname.
// gx_nx.c: writes a shader text once to NX_WII_ROOT/glsl/<key>.<v|f>.glsl (NX_WII_DUMP_GLSL=0: never).
void nx_wii_dump_glsl(int kind, uint64_t key, const char *text);
