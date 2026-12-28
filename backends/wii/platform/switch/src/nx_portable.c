// Switch: the Horizon platform's parts that need nothing of libnx, so the host's unit
// tests (backends/wii/platform/switch/tests) run them as they are.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nx_wii.h"
#include "nx_census.h"

// 32 kHz to 48 kHz, one input frame late: out[i] sits at input frame i * 2 / 3 - 1, between
// two read frames, with `last` the frame before in[0]. So it never reads ahead of in[].
void nx_resample_32_to_48(const int16_t *in, int in_frames, int16_t last[2], int16_t *out) {
  for (int i = 0; i < in_frames * 3 / 2; i++) {
    int position = i * 2;  // In thirds of an input frame.
    int whole = position / 3, part = position % 3;
    for (int c = 0; c < 2; c++) {
      int a = whole == 0 ? last[c] : in[(whole - 1) * 2 + c];
      int b = in[whole * 2 + c];
      out[i * 2 + c] = (int16_t)((a * (3 - part) + b * part) / 3);
    }
  }
  last[0] = in[(in_frames - 1) * 2], last[1] = in[(in_frames - 1) * 2 + 1];
}

// One KEY=VALUE a line; an existing variable keeps its value. Returns how many were read.
int nx_wii_load_env(const char *path) {
  FILE *file = fopen(path, "r");
  if (!file) return 0;
  char line[512];
  int count = 0;
  while (fgets(line, sizeof line, file)) {
    line[strcspn(line, "\r\n")] = 0;
    char *start = line;
    while (*start == ' ' || *start == '\t') start++;
    if (!*start || *start == '#') continue;
    char *equals = strchr(start, '=');
    if (!equals || equals == start) continue;
    *equals = 0;
    setenv(start, equals + 1, 0);
    count++;
  }
  fclose(file);
  return count;
}

uint64_t nx_glsl_key(int kind, const char *text) {
  uint64_t value = 0xcbf29ce484222325ull ^ (uint64_t)(kind + 1);
  for (const unsigned char *at = (const unsigned char *)text; *at; at++) value = (value ^ *at) * 0x100000001b3ull;
  return value;
}

// POSIX dirname: the folder part of a path, changing the path in place.
char *nx_dirname(char *path) {
  static char dot[] = ".";
  if (!path || !*path) return dot;
  char *end = path + strlen(path) - 1;
  while (end > path && *end == '/') *end-- = 0;
  char *slash = strrchr(path, '/');
  if (!slash) return dot;
  if (slash == path) { path[1] = 0; return path; }
  while (slash > path && slash[-1] == '/') slash--;
  *slash = 0;
  return path;
}

// The nxremote agent's launch words (work/research/nx-remote-test-design-2026-12-27.md):
// "--overlay=<env file>" replaces <root>/env.txt, "--remote-home=<nro>" is loaded next at exit.
// Anything else is the program's own path or ignored. Returns how many of the two were given.
int nx_wii_launch_words(int count, char **words, NxWiiLaunch *launch) {
  memset(launch, 0, sizeof *launch);
  int found = 0;
  for (int i = 1; i < count; i++) {
    if (!words[i]) continue;
    if (!strncmp(words[i], "--overlay=", 10) && words[i][10]) launch->overlay = words[i] + 10, found++;
    else if (!strncmp(words[i], "--remote-home=", 14) && words[i][14]) launch->remote_home = words[i] + 14, found++;
  }
  return found;
}

// The run folder the agent fetches from: <runs>/<name>-<unix time>, name and time as given.
int nx_wii_run_folder(char *out, size_t size, const char *runs, const char *name, long long unix_time) {
  int length = snprintf(out, size, "%s/%s-%lld", runs, name, unix_time);
  return length > 0 && (size_t)length < size;
}

// A scripted route for unattended runs (NX_WII_INPUT): "seconds:command" entries split by ';', where
// seconds may be "start+every" to repeat, e.g. "20+1.5:press two;95:press a". Calls `run` with each
// command whose time falls in (before, now]; seconds count from the pads' start. Returns how many ran.
int nx_wii_input_due(const char *script, double before, double now, void (*run)(const char *command, void *user), void *user) {
  int ran = 0;
  if (!script || now <= before) return 0;
  while (*script) {
    const char *end = strchr(script, ';');
    size_t length = end ? (size_t)(end - script) : strlen(script);
    char entry[96];
    if (length < sizeof entry) {
      memcpy(entry, script, length);
      entry[length] = 0;
      char *colon = strchr(entry, ':');
      double start = 0, every = 0;
      int fields = colon ? sscanf(entry, "%lf+%lf", &start, &every) : 0;
      if (colon && fields >= 1 && start >= 0 && colon[1]) {
        const char *command = colon + 1;
        while (*command == ' ') command++;
        if (fields == 2 && every > 0) {
          // Firings at start + k * every: is there one in (before, now]?
          double k = before < start ? 0 : (double)(long long)((before - start) / every) + 1;
          double at = start + k * every;
          if (at > before && at <= now && *command) run(command, user), ran++;
        } else if (fields == 1 && start > before && start <= now && *command) {
          run(command, user), ran++;
        }
      }
    }
    if (!end) break;
    script = end + 1;
  }
  return ran;
}

// rename() that replaces `to` (include/stdio.h maps rename to it). Horizon's FAT answers EEXIST when
// `to` exists: then the old file goes first. Not atomic like POSIX: a power cut between the two
// steps leaves only the temporary file, which the next save writes again.
#undef rename
int nx_wii_rename_with(const char *from, const char *to, int (*do_rename)(const char *, const char *),
                       int (*do_unlink)(const char *)) {
  if (!do_rename(from, to)) return 0;
  int error = errno;
  struct stat info;
  if (stat(from, &info) || stat(to, &info) || S_ISDIR(info.st_mode)) {
    errno = error;
    return -1;
  }
  if (do_unlink(to)) return -1;
  return do_rename(from, to);
}

int nx_wii_rename(const char *from, const char *to) { return nx_wii_rename_with(from, to, rename, unlink); }

// The env file an --overlay= word names: the word itself when it is a file, else <word>/env.txt
// (the nxremote agent passes the arm's folder). `out` holds the joined path when one is made.
const char *nx_wii_overlay_file(const char *overlay, char *out, size_t size) {
  struct stat info;
  if (!stat(overlay, &info) && !S_ISDIR(info.st_mode)) return overlay;
  size_t length = strlen(overlay);
  int slash = length && overlay[length - 1] == '/';
  if (snprintf(out, size, "%s%senv.txt", overlay, slash ? "" : "/") >= (int)size) return overlay;
  return out;
}

// Where the sound's output thread runs (NX_WII_AUDIO_CORE) and how many buffers it keeps
// queued (NX_WII_AUDIO_BUFFERS). By default it shares the game's core at the game's
// priority, so it waits for the game to block before it can queue the next buffer. With a
// core the process has (mask bit), it moves there above the game's priority. Buffers stay
// within 2..8 (30 ms each); an unset or unreadable word leaves the default.
void nx_wii_audio_plan(const char *core, const char *buffers, uint64_t core_mask, NxAudioPlan *plan) {
  plan->core = -1;
  plan->buffers = 3;
  if (core && *core) {
    char *end;
    long n = strtol(core, &end, 10);
    if (!*end && n >= 0 && n < 4 && (core_mask >> n & 1)) plan->core = (int)n;
  }
  if (buffers && *buffers) {
    char *end;
    long n = strtol(buffers, &end, 10);
    if (!*end && n >= 2 && n <= 8) plan->buffers = (int)n;
  }
}

// nx_census.h's line: per kind, ms a picture, times a picture, and KiB a picture where bytes count.
int nx_census_format(const NxCensusTotals *totals, unsigned frames, double seconds, double tick_hz, char *out, int size) {
  static const char *const names[NX_CENSUS_KINDS] = {"fence", "acquire", "present", "flush", "upload", "read wait", "log",
                                                     "pipe writes", "bursts", "pump"};
  int at = snprintf(out, (size_t)size, "census %.1f s, %u pictures (%.1f a second)", seconds, frames, seconds > 0 ? frames / seconds : 0);
  double per = frames ? 1.0 / frames : 0;
  for (int k = 0; k < NX_CENSUS_KINDS && at < size; k++) {
    if (!totals->count[k]) continue;
    at += snprintf(out + at, (size_t)(size - at), ", %s %.2f ms %.1fx", names[k], totals->ticks[k] * 1000.0 / tick_hz * per,
                   totals->count[k] * per);
    if (totals->bytes[k] && at < size) at += snprintf(out + at, (size_t)(size - at), " %.1f KiB", totals->bytes[k] / 1024.0 * per);
  }
  return at < size ? at : size - 1;
}

// The commands thread's core (NX_WII_GX_CORE): one the process may use and the game's thread
// isn't on. Asked for and allowed, it's that; otherwise 2, else the lowest other allowed core;
// -1 when there is none (the thread then shares the game's core). `asked_ok` says whether the
// word was taken as given (0 for an empty word too).
int nx_wii_gx_core(const char *asked, uint64_t core_mask, int game_core, int *asked_ok) {
  int ok = 0, core = -1;
  if (asked && *asked) {
    char *end;
    long n = strtol(asked, &end, 10);
    if (!*end && n >= 0 && n < 4 && (core_mask >> n & 1) && n != game_core) core = (int)n, ok = 1;
  }
  if (core < 0 && (core_mask >> 2 & 1) && game_core != 2) core = 2;
  for (int n = 0; core < 0 && n < 4; n++) {
    if ((core_mask >> n & 1) && n != game_core) core = n;
  }
  if (asked_ok) *asked_ok = ok;
  return core;
}

// NX_WII_GX_THREAD=1 turns the commands thread on; the pipe's fast path (WII_RECOMP_PIPE_FAST)
// follows it unless NX_WII_PIPE_FAST says otherwise. Returns the WII_RECOMP_PIPE_FAST value
// to set, or 0 to leave it alone.
const char *nx_wii_pipe_fast_word(const char *gx_thread, const char *pipe_fast) {
  if (pipe_fast && *pipe_fast) return !strcmp(pipe_fast, "1") ? "1" : "0";
  if (gx_thread && !strcmp(gx_thread, "1")) return "1";
  return 0;
}
