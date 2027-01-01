// SPDX-License-Identifier: MPL-2.0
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
#include "nx_env_line.h"
#include "nx_census.h"
#include "nx_dev.h"
#include "../../../recomp/runtime/gx_zones.h"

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

// One env line (its end of line already cut): KEY=VALUE set unless KEY is set; blank and '#' lines
// skipped. 1 when it was a setting. A cut line (over NX_ENV_LINE_MAX - 1, nx_env_line.h) is NOT set: it is
// noted for nx_wii_env_cut instead (a cut route or path would run wrong without a word).
static char cut_note[256];
static int cuts;
int nx_wii_env_cut(const char **first) {
  if (first) *first = cut_note;
  return cuts;
}

static int env_line(char *line, int cut, int number, const char *path) {
  char *start = line;
  if (!strncmp(start, "\xef\xbb\xbf", 3)) start += 3;  // A UTF-8 byte order mark (strncmp: a line may be 1 byte).
  while (*start == ' ' || *start == '\t') start++;
  if (!*start || *start == '#') return 0;
  char *equals = strchr(start, '=');
  if (!equals || equals == start) return 0;
  *equals = 0;
  if (cut) {  // the caller logs it (nx_wii_env_cut): this file links into host tools without the log
    cuts++;
    if (cuts == 1) snprintf(cut_note, sizeof cut_note, "%.80s (line %d of %.120s)", start, number, path);
    return 0;
  }
  setenv(nx_env_runtime_name(start), equals + 1, 0);
  return 1;
}

// One KEY=VALUE a line, any length up to NX_ENV_LINE_MAX - 1; an existing variable keeps its value.
// Returns how many were read.
int nx_wii_load_env(const char *path) {
  FILE *file = fopen(path, "r");
  if (!file) return 0;
  char *line = 0;
  size_t capacity = 0;
  int count = 0, cut = 0, number = 0;
  long got;
  while ((got = nx_env_read_line(file, &line, &capacity, &cut)) >= 0) {
    number++;
    count += env_line(line, cut, number, path);
  }
  if (got == -2 && ++cuts == 1) snprintf(cut_note, sizeof cut_note, "(out of memory at line %d of %.120s: the rest NOT read)", number + 1, path);
  free(line);
  fclose(file);
  return count;
}

// The same lines from a text (the title's built-in settings, NX_WII_ENV_PRESET), read after env.txt so
// that file's lines win (a "WORD=0" there turns a preset word off). Returns how many were read.
int nx_wii_load_env_text(const char *text) {
  int count = 0;
  char line[512];
  while (text && *text) {
    size_t length = strcspn(text, "\r\n");
    if (length < sizeof line) {
      memcpy(line, text, length);
      line[length] = 0;
      count += env_line(line, 0, 0, 0);
    }
    text += length;
    while (*text == '\r' || *text == '\n') text++;
  }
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

// rename() that replaces `to` (include/stdio.h maps rename to it). Horizon's FAT refuses a rename
// onto an existing name (EEXIST). Then the old file is moved aside to a hidden backup beside it
// (".<name>.old"), the new one takes its name, and only then is the backup removed. If the second
// step fails the backup is put back, so a failed save never loses the old one; a power cut between
// the steps leaves the backup, which nx_wii_rename_recover() (files_find) puts back on the next read.
#undef rename
int nx_wii_backup_name(const char *to, char *out, size_t size) {
  const char *slash = strrchr(to, '/');
  int folder = slash ? (int)(slash - to) + 1 : 0;
  int n = snprintf(out, size, "%.*s.%s.old", folder, to, to + folder);
  return n > 0 && (size_t)n < size;
}

int nx_wii_rename_with(const char *from, const char *to, int (*do_rename)(const char *, const char *),
                       int (*do_unlink)(const char *)) {
  if (!do_rename(from, to)) return 0;
  int error = errno;
  struct stat info;
  char backup[1024];
  if (!strcmp(from, to) || stat(from, &info) || stat(to, &info) || S_ISDIR(info.st_mode) ||
      !nx_wii_backup_name(to, backup, sizeof backup)) {
    errno = error;
    return -1;
  }
  do_unlink(backup);  // A stale one: `to` exists, so it is not the only copy.
  if (do_rename(to, backup)) return -1;
  if (do_rename(from, to)) {
    error = errno;
    do_rename(backup, to);  // The old file keeps its name; the temporary stays for the caller.
    errno = error;
    return -1;
  }
  do_unlink(backup);
  return 0;
}

// A save whose name is missing while its backup exists was cut between the two renames above:
// the backup is the last whole save, so it takes the name back. 1 when one was put back.
int nx_wii_rename_recover(const char *path) {
  struct stat info;
  char backup[1024];
  if (!stat(path, &info) || !nx_wii_backup_name(path, backup, sizeof backup) || stat(backup, &info) ||
      S_ISDIR(info.st_mode))
    return 0;
  return !rename(backup, path);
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
                                                     "pipe writes", "bursts", "pump", "kicks"};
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

// The AX mix worker's core (NX_WII_MIX_CORE): a number the process may use that isn't the game's core; unset,
// 0 if allowed (the main thread's, which only polls the pads), else 3; -1 when none fits.
int nx_wii_mix_core(const char *word, uint64_t core_mask, int game_core) {
  if (word && *word) {
    char *end;
    long n = strtol(word, &end, 10);
    return !*end && n >= 0 && n < 4 && (core_mask >> n & 1) && n != game_core ? (int)n : -1;
  }
  if ((core_mask & 1) && game_core != 0) return 0;
  if ((core_mask >> 3 & 1) && game_core != 3) return 3;
  return -1;
}

// An engine word (NX_WII_LINEAR_PIPE, NX_WII_MIX_WORKER): on only for exactly "1"; anything else, or none, off.
int nx_wii_word_on(const char *value) { return value && !strcmp(value, "1"); }

// ---- clocks (nx_clocks.c) ----
// NX_WII_GPU_MHZ: an official Erista GPU step, as written ("384", "384.0", "460.8"), up to the
// handheld top allowed for tests (460.8); kHz, or 0 for anything else.
static const uint32_t gpu_steps_khz[] = {76800, 153600, 230400, 307200, 384000, 460800};
uint32_t nx_wii_gpu_step_khz(const char *text) {
  if (!text || !*text) return 0;
  char *end;
  double mhz = strtod(text, &end);
  if (end == text || *end || !(mhz > 0) || mhz > 10000) return 0;
  long long khz = (long long)(mhz * 1000.0 + 0.5);
  for (size_t i = 0; i < sizeof gpu_steps_khz / sizeof *gpu_steps_khz; i++) {
    if (khz == (long long)gpu_steps_khz[i]) return gpu_steps_khz[i];
  }
  return 0;
}

// NX_WII_CPU_MHZ: an official CPU clock for play, whole MHz: 1020 (the standard), 1224, 1581 (the
// test arms' top). 1785 is the console's load boost only (NX_WII_LOAD_BOOST); anything else 0.
uint32_t nx_wii_cpu_step_mhz(const char *text) {
  static const uint32_t steps[] = {1020, 1224, 1581};
  if (!text || !*text) return 0;
  char *end;
  long mhz = strtol(text, &end, 10);
  if (end == text || *end) return 0;
  for (size_t i = 0; i < sizeof steps / sizeof *steps; i++) {
    if (mhz == (long)steps[i]) return steps[i];
  }
  return 0;
}

// NX_WII_LOAD_BOOST: 0 never (default); 1 the console's CPU boost (FastLoad, 1785 MHz; the GPU drops
// to 76.8 meanwhile) from the start until the game has shown `boot_pictures` pictures, at most
// BOOST_BOOT_S; 2 as 1, then again while no picture comes for `gap` seconds (a load), off at
// the next picture, each time at most BOOST_ON_S and then BOOST_REST_S off.
enum { BOOST_BOOT_PICTURES = 300, BOOST_BOOT_S = 90, BOOST_ON_S = 30, BOOST_REST_S = 10 };
void nx_wii_boost_init(NxBoost *boost, const char *mode, double now) {
  memset(boost, 0, sizeof *boost);
  boost->mode = mode && (!strcmp(mode, "1") || !strcmp(mode, "2")) ? mode[0] - '0' : 0;
  boost->boot_pictures = BOOST_BOOT_PICTURES;
  boost->gap = 1.0;
  boost->start = boost->last_change = boost->off_since = now;
  boost->booting = boost->mode > 0;
}

int nx_wii_boost_step(NxBoost *boost, double now, unsigned pictures) {
  if (!boost->mode) return 0;
  int new_picture = pictures != boost->last_pictures;
  if (new_picture) boost->last_pictures = pictures, boost->last_change = now;
  if (boost->booting) {
    if (pictures >= boost->boot_pictures || now - boost->start >= BOOST_BOOT_S) {
      boost->booting = 0;
      if (boost->on) {
        boost->on = 0, boost->off_since = now, boost->transitions++;
        return -1;
      }
      return 0;
    }
    if (!boost->on) {
      boost->on = 1, boost->on_since = now, boost->transitions++;
      return 1;
    }
    return 0;
  }
  if (boost->on) {
    if (new_picture || now - boost->on_since >= BOOST_ON_S) {
      boost->on = 0, boost->off_since = now, boost->transitions++;
      return -1;
    }
    return 0;
  }
  if (boost->mode == 2 && now - boost->last_change >= boost->gap && now - boost->off_since >= BOOST_REST_S) {
    boost->on = 1, boost->on_since = now, boost->transitions++;
    return 1;
  }
  return 0;
}

// A core for work beside the game (the sound's output, the log's writer, the sampler): "auto"
// takes core 0 (the main thread's, which only polls the pads) or else 3, one the process may
// use and that isn't `avoid_a` or `avoid_b` (the game's and the graphics thread's; -1 none);
// a number 0-3 in the mask is taken as given. -1: none (the thread stays where it starts).
int nx_wii_side_core(const char *asked, uint64_t core_mask, int avoid_a, int avoid_b) {
  if (!asked || !*asked) return -1;
  if (!strcmp(asked, "auto")) {
    static const int order[] = {0, 3};
    for (int i = 0; i < 2; i++) {
      int n = order[i];
      if ((core_mask >> n & 1) && n != avoid_a && n != avoid_b) return n;
    }
    return -1;
  }
  char *end;
  long n = strtol(asked, &end, 10);
  if (end == asked || *end || n < 0 || n > 3 || !(core_mask >> n & 1)) return -1;
  return (int)n;
}

// ---- the sampler's file (nx_sampler.c), as swhd-base's yexp_prof_text.h writes it ----
//   YEXPPROFT1 <threads> / one tag a line / base <hex> / <thread> <frame>... a record a line,
// a frame: <hex> inside the program (minus its base), g<hex> a guest return address, x<hex> other.
int nx_prof_frame_text(char *out, size_t size, uint64_t frame, uint64_t base) {
  if (frame & NX_PROF_GUEST) return snprintf(out, size, "g%llx", (unsigned long long)(frame & ~NX_PROF_GUEST));
  if (frame >= base && frame - base < (1ull << 32)) return snprintf(out, size, "%llx", (unsigned long long)(frame - base));
  return snprintf(out, size, "x%llx", (unsigned long long)frame);
}

int nx_prof_record_text(char *out, size_t size, uint32_t thread, const uint64_t *frames, uint32_t count, uint64_t base) {
  int at = snprintf(out, size, "%u", thread);
  for (uint32_t i = 0; i < count && at > 0 && (size_t)at + 1 < size; i++) {
    out[at++] = ' ';
    out[at] = 0;
    at += nx_prof_frame_text(out + at, size - (size_t)at, frames[i], base);
  }
  if (at < 0 || (size_t)at + 2 > size) return -1;  // Cut off: the caller's line is too small.
  out[at++] = '\n';
  out[at] = 0;
  return at;
}

// The host's call chain from a paused thread: pc, lr, then the frame records (x29 -> {x29, x30})
// while they stay inside [low, high) of the thread's stack and climb. `frames` holds at most `most`.
uint32_t nx_prof_host_chain(uint64_t pc, uint64_t lr, uint64_t fp, uint64_t low, uint64_t high, uint64_t *frames, uint32_t most) {
  uint32_t n = 0;
  if (n < most) frames[n++] = pc;
  if (lr && n < most) frames[n++] = lr;
  while (n < most && high >= 16 && fp >= low && fp <= high - 16 && !(fp & 7)) {
    const uint64_t *record = (const uint64_t *)(uintptr_t)fp;
    uint64_t next = record[0], back = record[1];
    if (!back) break;
    frames[n++] = back;
    if (next <= fp) break;
    fp = next;
  }
  return n;
}

// The guest's call chain from r1: each frame's back chain, and the return address its caller's
// frame keeps one word after it (the PowerPC EABI's LR save word), while both stay in guest
// memory (`word` says 0 for a place that isn't) and the chain climbs. Return addresses are kept
// only inside [code_low, code_high), tagged NX_PROF_GUEST.
uint32_t nx_prof_guest_chain(uint32_t sp, int (*word)(uint32_t address, uint32_t *value), uint32_t code_low, uint32_t code_high,
                             uint64_t *frames, uint32_t n, uint32_t most) {
  for (int depth = 0; n < most && depth < 32; depth++) {
    uint32_t next, back;
    if ((sp & 3) || !word(sp, &next)) break;
    if (next <= sp || (next & 3) || !word(next + 4, &back)) break;
    if (back >= code_low && back < code_high) frames[n++] = NX_PROF_GUEST | back;
    sp = next;
  }
  return n;
}

// NX_WII_PROF_S: seconds to sample, 1-120 (0 or anything else: off); NX_WII_PROF_AFTER: pictures
// shown before it starts (default 0), or "slow": once the game runs slow (nx_prof_slow).
int nx_prof_words(const char *seconds, const char *after, double *out_seconds, unsigned *out_after) {
  *out_seconds = 0;
  *out_after = 0;
  if (!seconds || !*seconds) return 0;
  char *end;
  double s = strtod(seconds, &end);
  if (end == seconds || *end || !(s >= 1) || s > 120) return 0;
  if (after && !strcmp(after, "slow")) {
    *out_after = NX_PROF_AFTER_SLOW;
  } else if (after && *after) {
    unsigned long n = strtoul(after, &end, 10);
    if (end != after && !*end && n < 1000000) *out_after = (unsigned)n;
  }
  *out_seconds = s;
  return 1;
}

// NX_WII_PROF_AFTER=slow: past the first PROF_SLOW_FROM pictures (boot and menus), the last five
// seconds' pictures (`seconds[0..4]`, one count a second) came at 1 to 29 a second: a busy scene, not
// a menu at 60 and not a load (none).
enum { PROF_SLOW_FROM = 600 };
int nx_prof_slow(unsigned pictures, const unsigned seconds[5]) {
  if (pictures < PROF_SLOW_FROM) return 0;
  unsigned sum = 0;
  for (int i = 0; i < 5; i++) sum += seconds[i];
  return sum >= 5 && sum < 150;
}

// The sampler's line for one sampled thread (kirbyhw8slow): its processor ms a picture over the
// sampling, e.g. "prof: thread gx 21.3 ms of processor a picture" (wii_prof.py --log scales that
// thread's table by it). Horizon counts a thread's running time, spinning included. -1 when it
// doesn't fit.
int nx_prof_thread_ms_text(char *out, size_t size, const char *tag, uint64_t ticks, double tick_hz, unsigned pictures) {
  if (!out || !tag || !*tag || tick_hz <= 0) return -1;
  double ms = pictures ? (double)ticks * 1000.0 / tick_hz / pictures : 0.0;
  int n = snprintf(out, size, "prof: thread %s %.1f ms of processor a picture", tag, ms);
  return n > 0 && (size_t)n < size ? n : -1;
}

// A shader text the pack lacks, also kept in the run folder that nxremote pulls (flat: no
// subfolders there): <run>/glsl_<key>.<v|f>.glsl; wii_dksh_pack.py takes these names too.
int nx_wii_run_glsl_path(char *out, size_t size, const char *run_folder, uint64_t key, int vertex) {
  if (!out || !run_folder || !*run_folder) return -1;
  int n = snprintf(out, size, "%s/glsl_%016llx.%c.glsl", run_folder, (unsigned long long)key, vertex ? 'v' : 'f');
  return n > 0 && (size_t)n < size ? n : -1;
}

// NX_WII_GPU_KICK: draws between hand-overs of the frame's commands to the GPU, 8 to 100000;
// 0 (off) for anything else.
unsigned nx_wii_gpu_kick_word(const char *text) {
  if (!text || !*text) return 0;
  char *end;
  unsigned long n = strtoul(text, &end, 10);
  if (end == text || *end || text[0] == '-' || n < 8 || n > 100000) return 0;
  return (unsigned)n;
}

int nx_wii_log_put(FILE *stream, int flush, const char *format, va_list list) {
  int bad = vfprintf(stream, format, list) < 0;
  bad |= fputc('\n', stream) == EOF;
  if (flush) bad |= fflush(stream) != 0;
  return bad ? -1 : 0;
}

int nx_wii_log_direct(FILE *stream, int fd, const char *text, size_t n, unsigned wait_ms,
                      long (*write_fd)(int fd, const void *data, size_t n), void (*sleep_ms)(unsigned ms)) {
  if (fd < 0) return -1;
  int locked = 0;
  for (unsigned waited = 0;; waited++) {
    if (!ftrylockfile(stream)) {
      locked = 1;
      break;
    }
    if (waited >= wait_ms) break;
    sleep_ms(1);
  }
  if (locked) fflush(stream);
  (void)write_fd(fd, text, n);
  if (locked) funlockfile(stream);
  return locked ? 0 : 1;
}

// ---- dev-only words (nx_dev.h) ----
const char *nx_wii_dev_word(const char *name) { return NX_WII_DEV ? getenv(name) : 0; }

int nx_wii_shader_report(const char *run_folder, const char *root, uint64_t key, int vertex, const char *text) {
  const char *word = nx_wii_dev_word("NX_WII_SHADER_REPORT");
  if (!word || strcmp(word, "1") || !run_folder || !*run_folder || !strcmp(run_folder, root)) return -1;
  char path[320];
  int n = snprintf(path, sizeof path, "%s/missing-shaders.txt", run_folder);
  if (n <= 0 || (size_t)n >= sizeof path) return -1;
  FILE *file = fopen(path, "ab");
  if (!file) return -1;
  int ok = fprintf(file, "== %016llx %c %zu\n%s\n", (unsigned long long)key, vertex ? 'v' : 'f', strlen(text), text) > 0;
  return fclose(file) || !ok ? -1 : 0;
}

int nx_wii_prof_split(void) {
  const char *word = nx_wii_dev_word("NX_WII_PROF_SPLIT");
  return word && !strcmp(word, "1");
}

void nx_wii_prof_gpu_add(NxProfGpu *gpu, uint64_t begin_ns, uint64_t end_ns) {
  if (!begin_ns || end_ns <= begin_ns) {
    gpu->unread++;
    return;
  }
  double ms = (double)(end_ns - begin_ns) / 1e6;
  gpu->pictures++;
  gpu->sum_ms += ms;
  if (ms > gpu->most_ms) gpu->most_ms = ms;
}

int nx_wii_prof_format(const double *zone_ms, int zones, const NxProfGpu *gpu, char *out, size_t size) {
  if (!size) return 0;
  out[0] = 0;
  if (zones != ZONE_COUNT) return 0;
  const double *z = zone_ms;
  size_t at = 0;
#define PROF_PUT(...) do { if (at < size) { int n = snprintf(out + at, size - at, __VA_ARGS__); at += n > 0 ? (size_t)n : 0; } } while (0)
  if (gpu)
    PROF_PUT("[prof] gpu ms/pic %.2f max %.2f (%llu pictures, %llu unread)\n", gpu->pictures ? gpu->sum_ms / (double)gpu->pictures : 0.0,
             gpu->most_ms, (unsigned long long)gpu->pictures, (unsigned long long)gpu->unread);
  double game_all = 0;
  for (int i = ZONE_GAME; i <= ZONE_GAME_IRQ; i++) game_all += z[i];
  PROF_PUT("[prof] game split ms/pic: all %.2f game %.2f pipe %.2f audio %.2f irq %.2f disc %.2f ring-full %.2f handed %.2f idle %.2f "
           "(gx library: sampler, wii_prof.py --ranges)\n",
           game_all, z[ZONE_GAME], z[ZONE_GAME_PIPE], z[ZONE_GAME_AUDIO], z[ZONE_GAME_IRQ], z[ZONE_GAME_DISC], z[ZONE_RING_FULL],
           z[ZONE_HAND_WAIT], z[ZONE_GAME_IDLE]);
  double busy = 0;
  for (int i = ZONE_GX_PARSE; i <= ZONE_GX_CLEAR; i++) busy += z[i];
  PROF_PUT("[prof] gx busy %.2f spin %.2f sleep %.2f gpu-wait %.2f handed %.2f held %.2f ms/pic; mix run %.2f wait %.2f\n", busy,
           z[ZONE_GX_YIELD], z[ZONE_GX_IDLE], z[ZONE_GX_FENCE] + z[ZONE_GX_ACQUIRE], z[ZONE_GX_HANDED], z[ZONE_GX_HELD],
           z[ZONE_MIX_RUN], z[ZONE_MIX_WAIT]);
#undef PROF_PUT
  if (at >= size) at = size - 1;
  return (int)at;
}

uint32_t nx_wii_swap_interval(void) {
  const char *interval = nx_wii_dev_word("NX_WII_SWAP_INTERVAL");
  return interval ? (uint32_t)atoi(interval) : 1;
}

void nx_wii_dev_summary(char *out, size_t size) {
#define NX_WII_DEV_NAME(name) name,
  static const char *const words[] = {NX_WII_DEV_WORDS(NX_WII_DEV_NAME)};
#undef NX_WII_DEV_NAME
  char set[768] = "";  // Room for every word on the list.
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (!getenv(words[i])) continue;
    size_t used = strlen(set);
    snprintf(set + used, sizeof set - used, " %s", words[i]);
  }
  snprintf(out, size, "debug=%s%s%s", NX_WII_DEV ? "on (dev build)" : "off (dev words not read)",
           !*set ? "" : NX_WII_DEV ? ", dev words set:" : ", dev words set but ignored:", set);
}

// ---- kirbyplay1230: the picture chord and the recipe harvest (nx_wii.h) ----
int nx_wii_shot_chord(int on, uint32_t buttons, int *held) {
  enum { MINUS = 1 << 9, DOWN = 1 << 15 };  // pad_map.h's PAD_MINUS, PAD_DOWN.
  int both = on && (buttons & (MINUS | DOWN)) == (MINUS | DOWN);
  int made = both && !*held;
  *held = both;
  return made;
}

static int hex_line(FILE *file, char tag, const void *bytes, size_t count) {
  static const char digits[] = "0123456789abcdef";
  const uint8_t *at = bytes;
  if (fputc(tag, file) == EOF || fputc(' ', file) == EOF) return -1;
  for (size_t i = 0; i < count; i++)
    if (fputc(digits[at[i] >> 4], file) == EOF || fputc(digits[at[i] & 15], file) == EOF) return -1;
  return fputc('\n', file) == EOF ? -1 : 0;
}

int nx_wii_recipe_harvest(const char *run_folder, const char *root, const void *header, size_t header_bytes, const void *record,
                          size_t record_bytes) {
  if (!run_folder || !*run_folder || (root && !strcmp(run_folder, root)) || !header || !record || !record_bytes) return -1;
  char path[320];
  struct stat info;
  for (int chunk = 0; chunk < 100; chunk++) {
    int n = snprintf(path, sizeof path, "%s/recipes-harvest-%02d.txt", run_folder, chunk);
    if (n <= 0 || (size_t)n >= sizeof path) return -1;
    int fresh = stat(path, &info) != 0 || info.st_size == 0;  // An empty file (a crash after fopen) gets its header too.
    if (!fresh && info.st_size >= NX_WII_HARVEST_CHUNK) continue;
    FILE *file = fopen(path, "ab");
    if (!file) return -1;
    int bad = (fresh && hex_line(file, 'H', header, header_bytes)) || hex_line(file, 'R', record, record_bytes);
    return fclose(file) || bad ? -1 : 0;
  }
  return -1;
}
