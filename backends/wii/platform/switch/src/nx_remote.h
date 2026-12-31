// SPDX-License-Identifier: MPL-2.0
// Switch: unattended runs under the nxremote agent (kirbyremote, 2026-12-29), the Wii port's
// side of the contract the Yoshi fork keeps (swhd-base runtime/src/yexp/yexp_fresh.h,
// yexp_exit_switch.cpp) and NativeU's nx/remote_fresh.h + nx/remote_mode.h.
//
// Every way a remote run ends (the game quits, the exit chord, a timed exit, the watchdog, a GPU
// fence that never signals, abort(), a CPU exception, a failed boot check) goes through one exit,
// run by a thread of its own: the end record (sdmc:/switch/nxremote/last.txt and the run folder's
// record.txt), the clocks put back, then appletRestartProgram and the end of the process, so the
// agent-boot kit starts the agent again in a FRESH process. No teardown in the process: the kit
// ends it the same way. A record is also written at the START of the run (last.txt
// "status=running", sdmc:/nxport/latest.txt), so a run that dies without its exit still names its
// run folder.
//
// Words (env.txt; the Yoshi names are read too, so one arm file reads the same):
//   NX_WII_REMOTE_FRESH=1      (or YEXP_REMOTE_FRESH / NWIIU_NX_REMOTE_FRESH) the fresh way home; default: on when the agent-boot
//                              kit launched us, else off
//   NX_WII_EXIT_AFTER_S=<s>    (or YEXP_EXIT_AFTER_S) leave <s> seconds after the start: status ok
//   NX_WII_EXIT_AFTER_FRAMES=<n>  leave after <n> pictures shown: status ok
//   NX_WII_EXIT_AFTER_MARK_S=<s>  leave <s> seconds after the level mark: status ok
//   NX_WII_WATCHDOG_S=<s>      (or YEXP_WATCHDOG_S) no new picture for <s> s (before the first picture at
//                              least 90 s, for the boot) -> leave: status timeout
//   NX_WII_GPU_HANG_S=<s>      a GPU fence not signalled within <s> s -> leave: status timeout
//                              (default 20 in remote mode; 0 = wait for ever, the old way)
//   NX_WII_PREFLIGHT=0         skip the boot checks (disc pack / folder, shader pack, NX_WII_SHADER_PACK_SHA=
//                              <16 hex of its sha256>, NX_WII_SAVES_FROM); a failed one: status aborted:preflight
//   NX_WII_SAVES_FROM=<dir>    the pristine home (<dir>/saves, <dir>/title-data) copied to NX_WII_ROOT/fresh-home
//                              at every start and used: each run starts from the same save
//   NX_WII_EXIT_CHORD=0        no exit chord (default on, remote run or not): Plus + D-pad Up 2 s (or L+R+Plus+Minus 1 s)
//   NX_WII_FILE_LOG=1          "[file] <disc path> t=<s> picture=<n>" each time another disc file is read
//   NX_WII_MARK_FILE=<part>    the first read of a disc file whose path holds <part> is the level mark:
//                              "[mark] level <path> t=<s> picture=<n>"; route times "m+<s>" count from it
//   NX_WII_MEASURE_S=<a>,<b>   "[mark] measure_start" / "[mark] measure_end" lines <a> and <b> s after the mark
//   NX_WII_FRESH_DRYRUN=1      (rig) decide and log as if the kit booted us, but no appletRestartProgram
//   NX_WII_RIG_ARGV=<words>    (rig: read from NX_WII_ROOT/env.txt only when the launch has no agent words) the
//                              agent's launch words, "--overlay=sdmc:/switch/nxremote/arms/<a> --remote-home=..."
//   NX_WII_DEBUG_CRASH_S=<s>   (gate tests only; dev builds only, nx_dev.h) abort() from a thread of its own after <s> s
//                              (NX_WII_DEBUG_CRASH_KIND=fault: a bad memory write: the CPU exception path)
//   NX_WII_DEBUG_HANG_S=<s>    (gate tests only; dev builds only, nx_dev.h) the game's thread is stopped for good after <s> s
#pragma once
#include <stddef.h>
#include <stdint.h>

#define NX_REMOTE_HOME_NRO "sdmc:/switch/nxremote/nxremote.nro"
#define NX_REMOTE_ARMS "sdmc:/switch/nxremote/arms/"
#define NX_REMOTE_BUILDS "sdmc:/switch/nxremote/builds/"
#define NX_REMOTE_LAST "sdmc:/switch/nxremote/last.txt"
#define NX_REMOTE_LATEST "sdmc:/nxport/latest.txt"
#define NX_REMOTE_KIT_ARG "--remote-kit=agent1"
#define NX_REMOTE_KIT_TAG "nxkit=agent1"
#define NX_REMOTE_EXIT_NRO "sdmc:/switch/nxremote/.nxkit-exit"
#define NX_REMOTE_MAX_PARAM 0x1000

// ---- the launch words (nx/remote_mode.h's parse_args, in C) ----
typedef struct {
  int remote;      // --overlay under arms/ and --remote-home = the agent, both valid
  int kit;         // --remote-kit=agent1
  char id[9];      // --remote-id (8 lower-case hex), "-" when none
  char arm[64];    // the overlay's last part
  char build[17];  // argv[0] = builds/<sha16>.nro, else "-"
  const char *rejected;  // why agent words were given but refused (0: none)
} NxRemoteArgs;
void nx_remote_parse_args(int count, char **words, NxRemoteArgs *args);
// "a b  c" -> words (pointers into `text`, which is changed); at most `most`. Returns the count.
int nx_remote_split_words(char *text, char **words, int most);
// The value of KEY in a KEY=VALUE file (any line length, nx_env_line.h), nothing else read or set. 1 when found,
// 0 when not, -1 when the value is too long for `out` or over NX_ENV_LINE_MAX (nothing written: never a cut value).
int nx_remote_env_value(const char *path, const char *key, char *out, size_t size);
int nx_remote_word_on(const char *value);  // "1" only.
// The fresh way home wanted: the word when set, else yes exactly when the kit launched us (it can only
// take us back so; an arm env without the word went the old way and crashed the console, 12-29).
int nx_remote_fresh_wanted(const char *word, int kit);
// The first of two words that is set and not empty (ours, then the Yoshi fork's name), else 0.
const char *nx_remote_either(const char *ours, const char *theirs);

// ---- the way home (yexp_fresh.h decide) ----
enum { NX_EXIT_NONE, NX_EXIT_NEXT_LOAD, NX_EXIT_RESTART };
typedef struct {
  int remote, has_next_load, word, kit, applet_type;  // applet_type: appletGetAppletType(), 0 = Application
} NxExitIn;
int nx_remote_decide(const NxExitIn *in, const char **why);
int nx_remote_loader_is_kit(const char *info, uint64_t size);

// ---- reasons, statuses, records ----
typedef enum {
  NX_END_QUIT,       // the game ended itself (exit / return): ok with code 0, else error
  NX_END_TIMED,      // NX_WII_EXIT_AFTER_S
  NX_END_FRAMES,     // NX_WII_EXIT_AFTER_FRAMES
  NX_END_MARK,       // NX_WII_EXIT_AFTER_MARK_S
  NX_END_CHORD,      // the player's exit chord
  NX_END_WATCHDOG,   // no picture for NX_WII_WATCHDOG_S
  NX_END_GPU_HANG,   // a fence past NX_WII_GPU_HANG_S
  NX_END_PREFLIGHT,  // a boot check failed
  NX_END_ABORT,      // abort()
  NX_END_CRASH,      // a CPU exception
  NX_END_KINDS
} NxEnd;
const char *nx_remote_end_name(NxEnd end);
// -> nxremote's last.txt status (ok | timeout | error | aborted:<step>)
const char *nx_remote_status(NxEnd end, int code);
int nx_remote_exit_code(NxEnd end, int code);  // the record's exit=: the game's own code, else a fixed one per kind
void nx_remote_field(char *out, size_t size, const char *text);  // printable, ' ' -> '_', "-" when empty, <= 96
// One last.txt line (with its '\n') in nxremote's format: t= id= arm= build= status= exit= run= report=-
int nx_remote_format_record(char *out, size_t size, long long t, const char *id, const char *arm, const char *build,
                            const char *status, int code, const char *run);
int nx_remote_restart_param(char *out, size_t size, const char *id, const char *status);  // <= 0x1000, printable
const char *nx_remote_leaf(const char *path);

// ---- the exit chord: buttons held for a time; a slip shorter than slip_ns doesn't start the count again ----
enum { NX_CHORD_NONE, NX_CHORD_DOWN, NX_CHORD_LET_GO, NX_CHORD_FIRED };
typedef struct {
  const char *name;
  uint64_t mask, hold_ns, slip_ns;
  uint64_t down_at, seen_at;
  int down, fired;
} NxChord;
int nx_chord_step(NxChord *chord, uint64_t held, uint64_t now_ns);

// The player's exit combos, with libnx's button bits (nx_remote_nx.c checks them against HidNpadButton_*).
// NX_KEY_UP is the D-pad's Up alone, never a stick's.
#define NX_KEY_L (1ull << 6)
#define NX_KEY_R (1ull << 7)
#define NX_KEY_PLUS (1ull << 10)
#define NX_KEY_MINUS (1ull << 11)
#define NX_KEY_UP (1ull << 13)
#define NX_EXIT_CHORDS 2
void nx_exit_chords_init(NxChord chords[NX_EXIT_CHORDS]);
// The buttons to keep from the game (nx_pads.c): Plus and D-pad Up once both are down, each until it is
// let go, so letting one go first doesn't hand the other over as a fresh press. `hidden`: kept between polls.
uint64_t nx_exit_hidden(uint64_t *hidden, uint64_t held);
// The buttons the combos look at: the real ones, plus a scripted route's Plus / Up (rig runs).
uint64_t nx_exit_keys(uint64_t held, int script_plus, int script_up);

// ---- run control: the timed exits, the watchdog and the measure marks, from the time and pictures ----
#define NX_BOOT_WATCHDOG_MIN_S 90.0
typedef struct {
  double exit_after_s, watchdog_s, exit_after_mark_s, measure_from, measure_to;
  unsigned exit_after_frames;
  double last_change, mark_at;  // mark_at < 0: no mark yet
  unsigned last_pictures;
  int measure_said;  // 1: start said, 2: end said
} NxRunControl;
void nx_run_control_init(NxRunControl *rc, double exit_after_s, unsigned exit_after_frames, double watchdog_s);
enum { NX_RC_GO_ON = -1, NX_RC_MEASURE_START = -2, NX_RC_MEASURE_END = -3 };
// NX_RC_GO_ON, a measure event, or the NxEnd to leave with. `now`: seconds from the start.
int nx_run_control_step(NxRunControl *rc, double now, unsigned pictures);
// "a,b" -> from, to (0 <= a < b). 1 when valid.
int nx_remote_measure_words(const char *text, double *from, double *to);

// ---- the scripted route: entries "<t>:<cmd>" split by ';' or new lines; t = "m..." counts from the mark ----
// Copies the entries counted from the start into `start` and those from the mark (the 'm' taken off) into
// `mark`, both ';'-joined; '#' starts a comment line. Returns the number of entries.
int nx_remote_route_split(const char *text, char *start, size_t start_size, char *mark, size_t mark_size);

// ---- the boot checks (host-tested with stand-ins for the file system and the hash) ----
typedef struct {
  const char *disc_pack, *disc_folder, *shader_pack, *shader_sha, *saves_from;
  int (*size_of)(const char *path, long long *size, int *folder);  // 0 when it exists
  int (*sha16_of)(const char *path, char out[17]);                // 0 when hashed
} NxPreflight;
int nx_remote_preflight(const NxPreflight *p, char *why, size_t size);  // 1 = ok

// ---- the console side (nx_remote_nx.c) ----
// After the env file is read. Returns 1 in remote mode.
int nx_remote_start(const NxRemoteArgs *args, const char *run_folder, long long started);
int nx_remote_active(void);
// Ends the run (any thread). In remote mode on the fresh way it never returns; else it returns
// when the old way out (the caller's) should be taken.
void nx_remote_leave(NxEnd end, int code, const char *detail);
// Called by every exit after its records on a timed, asked or game end (not a crash, abort or hang, where a
// stuck thread may hold its locks): what still waits to be written (main: the shader recipes kept for later).
extern void (*nx_remote_before_end)(void);
uint64_t nx_remote_buttons(uint64_t held);      // nx_pads.c, each poll: the exit chord; -> nx_exit_hidden
void nx_remote_thread_named(const char *name);  // nx_census_thread: the game's thread is remembered
double nx_remote_gpu_hang_s(void);              // gx_deko.c's fence waits (0: for ever)
double nx_remote_mark_seconds(void);            // seconds since the level mark, < 0 before it
int nx_remote_preflight_boot(void);             // the boot checks on the card; 0 = it left (never returns then)
int nx_remote_fresh_home(void);                 // NX_WII_SAVES_FROM; 0 = the copy failed (it left, or the caller stops)
// The fresh home's last copy, kept one deep: drops <home>.prev, then moves <home> there. 1 moved, 0 no home
// to move, -1 it could not be moved (the home is left as it was, never cleared). nx_remote_remove_tree: a file or a folder
// and all in it; 0 when it is gone (or was never there).
int nx_remote_keep_previous(const char *home);
int nx_remote_remove_tree(const char *path);
void nx_remote_args(NxRemoteArgs *out);         // the launch words as parsed (the route file's arm folder)
