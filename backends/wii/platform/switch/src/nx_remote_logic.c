// SPDX-License-Identifier: MPL-2.0
// Switch: the libnx-free parts of unattended runs (nx_remote.h), tested on the host
// (test/c/test_switch_remote.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nx_remote.h"
#include "nx_env_line.h"

int nx_remote_word_on(const char *value) { return value && value[0] == '1' && value[1] == 0; }

const char *nx_remote_either(const char *ours, const char *theirs) {
  if (ours && *ours) return ours;
  if (theirs && *theirs) return theirs;
  return 0;
}

const char *nx_remote_leaf(const char *path) {
  if (!path) return "";
  const char *slash = strrchr(path, '/');
  return slash ? slash + 1 : path;
}

static int lower_hex(const char *text, size_t length) {
  if (strlen(text) != length) return 0;
  for (size_t i = 0; i < length; i++) {
    char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
  }
  return 1;
}

static int arm_name_ok(const char *name, size_t length) {
  if (length == 0 || length >= 64) return 0;
  if (length == 1 && name[0] == '.') return 0;
  if (length == 2 && name[0] == '.' && name[1] == '.') return 0;
  for (size_t i = 0; i < length; i++) {
    char c = name[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.')) return 0;
  }
  return 1;
}

void nx_remote_parse_args(int count, char **words, NxRemoteArgs *args) {
  memset(args, 0, sizeof *args);
  strcpy(args->id, "-");
  strcpy(args->build, "-");
  const char *overlay = 0, *home = 0, *id = 0;
  int any = 0, kit = 0;
  for (int i = 1; words && i < count; i++) {
    const char *w = words[i];
    if (!w) continue;
    if (!strncmp(w, "--overlay=", 10)) overlay = w + 10, any = 1;
    else if (!strncmp(w, "--remote-home=", 14)) home = w + 14, any = 1;
    else if (!strncmp(w, "--remote-id=", 12)) id = w + 12, any = 1;
    else if (!strcmp(w, NX_REMOTE_KIT_ARG)) kit = 1;
  }
  if (!any) return;
  if (!overlay || !*overlay || !home || !*home) { args->rejected = "--overlay and --remote-home must both be given"; return; }
  if (strcmp(home, NX_REMOTE_HOME_NRO)) { args->rejected = "--remote-home is not " NX_REMOTE_HOME_NRO; return; }
  size_t prefix = strlen(NX_REMOTE_ARMS);
  if (strncmp(overlay, NX_REMOTE_ARMS, prefix)) { args->rejected = "--overlay is not under " NX_REMOTE_ARMS; return; }
  // The arm folder, or its env.txt (older launches named the file).
  const char *arm = overlay + prefix;
  size_t length = strlen(arm);
  if (length > 8 && !strcmp(arm + length - 8, "/env.txt")) length -= 8;
  while (length && arm[length - 1] == '/') length--;
  if (!arm_name_ok(arm, length)) { args->rejected = "--overlay arm name refused"; return; }
  if (id && !lower_hex(id, 8)) { args->rejected = "--remote-id must be 8 lower-case hex"; return; }
  args->remote = 1;
  args->kit = kit;
  memcpy(args->arm, arm, length);
  args->arm[length] = 0;
  if (id) strcpy(args->id, id);
  if (count > 0 && words && words[0]) {
    const char *zero = words[0];
    size_t bp = strlen(NX_REMOTE_BUILDS);
    if (!strncmp(zero, NX_REMOTE_BUILDS, bp) && strlen(zero) == bp + 20 && !strcmp(zero + bp + 16, ".nro")) {
      char sha[17];
      memcpy(sha, zero + bp, 16);
      sha[16] = 0;
      if (lower_hex(sha, 16)) strcpy(args->build, sha);
    }
  }
}

int nx_remote_split_words(char *text, char **words, int most) {
  int n = 0;
  if (!text) return 0;
  for (char *at = text; *at && n < most;) {
    while (*at == ' ' || *at == '\t') *at++ = 0;
    if (!*at) break;
    words[n++] = at;
    while (*at && *at != ' ' && *at != '\t') at++;
  }
  return n;
}

int nx_remote_env_value(const char *path, const char *key, char *out, size_t size) {
  FILE *file = path ? fopen(path, "r") : 0;
  if (!file) return 0;
  char *line = 0;
  size_t capacity = 0, key_length = strlen(key);
  int found = 0, cut = 0;
  while (nx_env_read_line(file, &line, &capacity, &cut) >= 0) {
    char *start = line;
    while (*start == ' ' || *start == '\t') start++;
    start = nx_env_runtime_name(start);
    if (strncmp(start, key, key_length) || start[key_length] != '=') continue;
    // The first one wins, as nx_wii_load_env keeps a set value. Cut, or too long for `out`: -1, nothing written.
    const char *value = start + key_length + 1;
    if (cut || strlen(value) + 1 > size) found = -1;
    else snprintf(out, size, "%s", value), found = 1;
    break;
  }
  free(line);
  fclose(file);
  return found;
}

int nx_remote_fresh_wanted(const char *word, int kit) { return word && *word ? nx_remote_word_on(word) : kit; }

int nx_remote_decide(const NxExitIn *in, const char **why) {
  const char *unused;
  if (!why) why = &unused;
  if (!in->remote) return *why = "no agent to go back to", NX_EXIT_NONE;
  if (!in->has_next_load) return *why = "loader has no next-load", NX_EXIT_NONE;
  if (!in->word) return *why = "fresh word off", NX_EXIT_NEXT_LOAD;
  if (!in->kit) return *why = "fresh word on but no agent-boot kit: next load", NX_EXIT_NEXT_LOAD;
  if (in->applet_type != 0) return *why = "not an Application: next load", NX_EXIT_NEXT_LOAD;
  return *why = "fresh process via appletRestartProgram", NX_EXIT_RESTART;
}

int nx_remote_loader_is_kit(const char *info, uint64_t size) {
  if (!info || !size) return 0;
  size_t tag = strlen(NX_REMOTE_KIT_TAG);
  for (uint64_t i = 0; i + tag <= size; i++) {
    if (!memcmp(info + i, NX_REMOTE_KIT_TAG, tag)) return 1;
  }
  return 0;
}

static const char *const end_names[NX_END_KINDS] = {"quit", "timed", "frames", "mark", "chord", "watchdog", "gpu-hang",
                                                    "preflight", "abort", "crash"};

const char *nx_remote_end_name(NxEnd end) { return (unsigned)end < NX_END_KINDS ? end_names[end] : "unknown"; }

const char *nx_remote_status(NxEnd end, int code) {
  switch (end) {
    case NX_END_QUIT: return code == 0 ? "ok" : "error";
    case NX_END_TIMED: case NX_END_FRAMES: case NX_END_MARK: case NX_END_CHORD: return "ok";
    case NX_END_WATCHDOG: case NX_END_GPU_HANG: return "timeout";
    case NX_END_PREFLIGHT: return "aborted:preflight";
    default: return "error";
  }
}

int nx_remote_exit_code(NxEnd end, int code) {
  switch (end) {
    case NX_END_QUIT: return code;
    case NX_END_TIMED: case NX_END_FRAMES: case NX_END_MARK: case NX_END_CHORD: return 0;
    case NX_END_WATCHDOG: return 124;
    case NX_END_GPU_HANG: return 125;
    case NX_END_PREFLIGHT: return 3;
    case NX_END_ABORT: return 134;
    case NX_END_CRASH: return 139;
    default: return 1;
  }
}

void nx_remote_field(char *out, size_t size, const char *text) {
  if (!size) return;
  size_t n = 0;
  if (!text || !*text) text = "-";
  for (; *text && n < 96 && n + 1 < size; text++) out[n++] = *text > ' ' && *text <= '~' ? *text : '_';
  out[n] = 0;
}

int nx_remote_format_record(char *out, size_t size, long long t, const char *id, const char *arm, const char *build,
                            const char *status, int code, const char *run) {
  char f[5][100];
  nx_remote_field(f[0], sizeof f[0], id);
  nx_remote_field(f[1], sizeof f[1], arm);
  nx_remote_field(f[2], sizeof f[2], build);
  nx_remote_field(f[3], sizeof f[3], status);
  nx_remote_field(f[4], sizeof f[4], nx_remote_leaf(run));
  return snprintf(out, size, "t=%lld id=%s arm=%s build=%s status=%s exit=%d run=%s report=-\n", t, f[0], f[1], f[2], f[3], code, f[4]);
}

int nx_remote_restart_param(char *out, size_t size, const char *id, const char *status) {
  if (size > NX_REMOTE_MAX_PARAM) size = NX_REMOTE_MAX_PARAM;
  int n = snprintf(out, size, "nxfresh1 from=kirby id=%.16s status=%.32s", id ? id : "-", status ? status : "-");
  for (char *c = out; *c; c++) {
    if (*c < ' ' || *c > '~') *c = '_';
  }
  return n < 0 ? 0 : n >= (int)size ? (int)size - 1 : n;
}

void nx_exit_chords_init(NxChord chords[NX_EXIT_CHORDS]) {
  chords[0] = (NxChord){"Plus + D-pad Up", NX_KEY_PLUS | NX_KEY_UP, 2000000000ull, 400000000ull, 0, 0, 0, 0};
  chords[1] = (NxChord){"L + R + Plus + Minus", NX_KEY_L | NX_KEY_R | NX_KEY_PLUS | NX_KEY_MINUS, 1000000000ull, 400000000ull, 0, 0, 0, 0};
}

uint64_t nx_exit_hidden(uint64_t *hidden, uint64_t held) {
  const uint64_t both = NX_KEY_PLUS | NX_KEY_UP;
  if ((held & both) == both) *hidden = both;
  *hidden &= held;
  return *hidden;
}

uint64_t nx_exit_keys(uint64_t held, int script_plus, int script_up) {
  return held | (script_plus ? NX_KEY_PLUS : 0) | (script_up ? NX_KEY_UP : 0);
}

int nx_chord_step(NxChord *chord, uint64_t held, uint64_t now_ns) {
  int all = chord->mask && (held & chord->mask) == chord->mask;
  if (all) {
    // Not seen for longer than a slip (a poll that stalled): what was held before doesn't count (review).
    int gap = chord->down && now_ns - chord->seen_at > chord->slip_ns;
    chord->seen_at = now_ns;
    if (gap) chord->down_at = now_ns;
    if (chord->fired) return NX_CHORD_NONE;  // Let go first.
    if (!chord->down) {
      chord->down = 1;
      chord->down_at = now_ns;
      return NX_CHORD_DOWN;
    }
    if (now_ns - chord->down_at >= chord->hold_ns) {
      chord->down = 0;
      chord->fired = 1;
      return NX_CHORD_FIRED;
    }
    return NX_CHORD_NONE;
  }
  if (now_ns - chord->seen_at <= chord->slip_ns) return NX_CHORD_NONE;  // A slip: still held.
  chord->fired = 0;
  if (chord->down) {
    chord->down = 0;
    return NX_CHORD_LET_GO;
  }
  return NX_CHORD_NONE;
}

void nx_run_control_init(NxRunControl *rc, double exit_after_s, unsigned exit_after_frames, double watchdog_s) {
  memset(rc, 0, sizeof *rc);
  rc->exit_after_s = exit_after_s > 0 ? exit_after_s : 0;
  rc->exit_after_frames = exit_after_frames;
  rc->watchdog_s = watchdog_s > 0 ? watchdog_s : 0;
  rc->mark_at = -1;
}

int nx_run_control_step(NxRunControl *rc, double now, unsigned pictures) {
  if (pictures != rc->last_pictures) rc->last_pictures = pictures, rc->last_change = now;
  if (rc->watchdog_s > 0) {
    double limit = rc->watchdog_s;
    if (pictures == 0 && limit < NX_BOOT_WATCHDOG_MIN_S) limit = NX_BOOT_WATCHDOG_MIN_S;
    if (now - rc->last_change >= limit) return NX_END_WATCHDOG;
  }
  if (rc->exit_after_frames && pictures >= rc->exit_after_frames) return NX_END_FRAMES;
  if (rc->exit_after_s > 0 && now >= rc->exit_after_s) return NX_END_TIMED;
  if (rc->mark_at >= 0) {
    double since = now - rc->mark_at;
    if (rc->measure_to > rc->measure_from) {
      if (rc->measure_said == 0 && since >= rc->measure_from) return rc->measure_said = 1, NX_RC_MEASURE_START;
      if (rc->measure_said == 1 && since >= rc->measure_to) return rc->measure_said = 2, NX_RC_MEASURE_END;
    }
    if (rc->exit_after_mark_s > 0 && since >= rc->exit_after_mark_s) return NX_END_MARK;
  }
  return NX_RC_GO_ON;
}

int nx_remote_measure_words(const char *text, double *from, double *to) {
  if (!text) return 0;
  char *end = 0;
  double a = strtod(text, &end);
  if (end == text || *end != ',') return 0;
  const char *second = end + 1;
  double b = strtod(second, &end);
  if (end == second || *end) return 0;
  if (!(a >= 0 && b > a)) return 0;
  *from = a, *to = b;
  return 1;
}

static void append_entry(char *out, size_t size, const char *entry, size_t length) {
  size_t used = strlen(out);
  if (used + (used ? 1 : 0) + length + 1 > size) return;  // Too long: left out, never cut in half.
  if (used) out[used++] = ';';
  memcpy(out + used, entry, length);
  out[used + length] = 0;
}

int nx_remote_route_split(const char *text, char *start, size_t start_size, char *mark, size_t mark_size) {
  if (start_size) start[0] = 0;
  if (mark_size) mark[0] = 0;
  int entries = 0;
  for (const char *at = text; at && *at;) {
    size_t length = strcspn(at, ";\n");
    const char *entry = at;
    at += length;
    if (*at) at++;
    while (length && (*entry == ' ' || *entry == '\t' || *entry == '\r')) entry++, length--;
    while (length && (entry[length - 1] == ' ' || entry[length - 1] == '\t' || entry[length - 1] == '\r')) length--;
    if (!length || *entry == '#' || !memchr(entry, ':', length)) continue;
    if (*entry == 'm') {
      entry++, length--;
      if (length && *entry == '+') entry++, length--;  // "m+2" = "m2" = 2 s after the mark.
      if (!length || *entry == ':') continue;
      append_entry(mark, mark_size, entry, length);
    } else {
      append_entry(start, start_size, entry, length);
    }
    entries++;
  }
  return entries;
}

static int lower_hex16(const char *text) { return text && lower_hex(text, 16); }

int nx_remote_preflight(const NxPreflight *p, char *why, size_t size) {
  long long bytes = 0;
  int folder = 0;
  if (p->disc_pack && *p->disc_pack) {
    if (p->size_of(p->disc_pack, &bytes, &folder) || folder || bytes <= 0)
      return snprintf(why, size, "disc pack %s missing or empty", p->disc_pack), 0;
  } else if (!p->disc_folder || p->size_of(p->disc_folder, &bytes, &folder) || !folder) {
    return snprintf(why, size, "no disc pack and no disc folder %s", p->disc_folder ? p->disc_folder : "(none)"), 0;
  }
  if (!p->shader_pack || !*p->shader_pack) return snprintf(why, size, "no shader pack named (NX_WII_SHADER_PACK)"), 0;
  if (p->size_of(p->shader_pack, &bytes, &folder) || folder || bytes <= 0)
    return snprintf(why, size, "shader pack %s missing or empty", p->shader_pack), 0;
  if (p->shader_sha && *p->shader_sha) {
    if (!lower_hex16(p->shader_sha)) return snprintf(why, size, "NX_WII_SHADER_PACK_SHA must be 16 lower-case hex"), 0;
    char got[17] = {0};
    if (p->sha16_of(p->shader_pack, got)) return snprintf(why, size, "shader pack %s not readable", p->shader_pack), 0;
    if (strcmp(got, p->shader_sha)) return snprintf(why, size, "shader pack sha %s, the arm wants %s", got, p->shader_sha), 0;
  }
  if (p->saves_from && *p->saves_from) {
    char path[512];
    snprintf(path, sizeof path, "%s/saves", p->saves_from);
    if (p->size_of(path, &bytes, &folder) || !folder) return snprintf(why, size, "NX_WII_SAVES_FROM has no saves folder: %s", path), 0;
  }
  snprintf(why, size, "ok");
  return 1;
}

// ---- the fresh home's previous copy (kirbyplay1230) ----
int nx_remote_remove_tree(const char *path) {
  DIR *dir = opendir(path);
  if (!dir) return unlink(path) && errno != ENOENT ? -1 : 0;
  struct dirent *entry;
  char child[512];
  int bad = 0;
  while ((entry = readdir(dir))) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
    snprintf(child, sizeof child, "%s/%s", path, entry->d_name);
    bad |= nx_remote_remove_tree(child);
  }
  closedir(dir);
  return rmdir(path) ? -1 : bad;
}

int nx_remote_keep_previous(const char *home) {
  struct stat info;
  if (stat(home, &info)) return 0;
  char previous[512];
  if (snprintf(previous, sizeof previous, "%s.prev", home) >= (int)sizeof previous) return -1;
  if (nx_remote_remove_tree(previous)) return -1;  // The older copy would not go: the home is left as it was.
  return rename(home, previous) ? -1 : 1;
}
