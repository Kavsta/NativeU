// SPDX-License-Identifier: MPL-2.0
// Switch: unattended runs under the nxremote agent, the console side (see nx_remote.h).
//
// One exit for every way a run ends. Any thread asks (nx_remote_leave); the exit thread, which
// runs from the start on a stack of its own at a priority above the game's, does it:
//   1. the end record: the run folder's record.txt and a line appended to last.txt (plain open /
//      write: a thread that crashed may hold stdio's locks), the device committed;
//   2. the log pushed out if its lock is free, the clocks put back;
//   3. appletRestartProgram (the way home decided at the start, yexp_fresh.h's decide) and the
//      end of the process (svcExitProcess): the kit's loader ends it the same way, then am starts
//      the program again and the kit boots the agent in a new process. No teardown here: nothing
//      of this process outlives it, so nothing can be left for the agent (process=dirty).
// A guard thread ends the process 8 s after the ask if the exit itself gets stuck (a lock a
// crashed thread holds). Without the kit or without NX_WII_REMOTE_FRESH=1 the record is still
// written; the timed exits and the chord then close the window the old way, and the watchdog,
// a GPU hang and crashes end the process (the console's home menu, not a hung program).
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>

#include <switch.h>

#include "../../../recomp/runtime/drive.h"
#include "../../../recomp/runtime/dsp.h"
#include "nx_census.h"
#include "nx_remote.h"
#include "nx_dev.h"
#include "nx_goto_logic.h"
#include "nx_wii.h"

void nx_clocks_put_back(void);  // nx_clocks.c
void nx_clocks_crash_put_back(void);  // (kirbysmooth) from a crash: the clock thread does it
void nx_pads_stop(void);        // nx_pads.c (nxinput-1230): the Joy-Cons' assignment / hold type back
void nx_pads_stop_quiet(void);  // the same without a log line (crash / abort / the last way out)

static NxRemoteArgs args;
static int remote, fresh_word, dry, plan = NX_EXIT_NONE, chord_on;
static const char *plan_why = "";
static char run_folder[256] = "-", run_leaf[96] = "-";
static long long started_unix;
static uint64_t start_tick;
static double gpu_hang_s;

static _Atomic int leaving;           // the latch: one exit
static _Atomic int exit_done;
static _Atomic uint64_t leave_tick;   // when it was asked (0: not yet)
static NxEnd end_kind;
static int end_code;
static char end_detail[160];

static Thread exit_thread, guard_thread, debug_thread;
static int exit_thread_on;
static uint8_t exit_stack[0x8000] __attribute__((aligned(0x1000)));
static uint8_t guard_stack[0x4000] __attribute__((aligned(0x1000)));
static uint8_t debug_stack[0x4000] __attribute__((aligned(0x1000)));
static _Atomic Handle game_handle;
static _Atomic uint64_t mark_tick;  // the level mark (0: none yet)
static const char *mark_part;
static char goto_mark[32];  // (kirbygoto) NX_WII_GOTO_*: the stage's folder as the mark, its seconds, a used-up list
static double goto_seconds;
static int goto_list_done;
static int file_log;

static double seconds_since(uint64_t tick) { return (double)(armGetSystemTick() - tick) / (double)armGetSystemTickFreq(); }

static long fd_write(int fd, const void *data, size_t n) { return (long)write(fd, data, n); }
static void sleep_ms(unsigned ms) { svcSleepThread((int64_t)ms * 1000000ll); }

// A line into the log, straight to the file: under stdio's lock, waited for up to 250 ms (the log writer's push takes
// it), else without it (a crashed thread may hold it). nx_wii_log_direct (kirbyhitch-1231: never beside the push).
static void say(const char *format, ...) {
  char line[400];
  va_list list;
  va_start(list, format);
  int n = vsnprintf(line, sizeof line - 1, format, list);
  va_end(list);
  if (n < 0) return;
  if (n > (int)sizeof line - 2) n = sizeof line - 2;
  line[n++] = '\n';
  static int fd = -2;  // fileno waits for stdio's lock: taken at the first line (the start record), never on an exit.
  if (fd == -2) fd = fileno(stderr);
  if (nx_wii_log_direct(stderr, fd, line, (size_t)n, 250, fd_write, sleep_ms) >= 0) fsync(fd);
}

static int write_file(const char *path, const char *text, int append) {
  int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0666);
  if (fd < 0 && append) {
    // A file system that refuses appending (the rig's emulator: errno 13): the old text written again with the new.
    int error = errno;
    static char old[64 << 10];
    ssize_t got = 0;
    int in = open(path, O_RDONLY);
    if (in >= 0) {
      got = read(in, old, sizeof old - 1);
      close(in);
      if (got < 0) got = 0;
    }
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return -1;
    if (got) (void)!write(fd, old, (size_t)got);
    say("[remote] %s: append refused (errno %d), %d old bytes written again", path, error, (int)got);
  }
  if (fd < 0) return -1;
  ssize_t length = (ssize_t)strlen(text), wrote = write(fd, text, (size_t)length);
  fsync(fd);
  close(fd);
  return wrote == length ? 0 : -1;
}

static void record_folder(const char *phase, const char *status, int code, const char *reason, const char *detail) {
  if (!strcmp(run_folder, "-")) return;
  char path[300], text[900];
  snprintf(path, sizeof path, "%s/record.txt", run_folder);
  snprintf(text, sizeof text,
           "phase=%s\nid=%s\narm=%s\nbuild=%s\nrun=%s\nstatus=%s\nexit=%d\nreason=%s\ndetail=%s\nplan=%s\nfresh_word=%d\nkit=%d\n"
           "dry_run=%d\npictures=%u\nseconds=%d\nmark_seconds=%d\nunix=%lld\n",
           phase, args.id, args.arm, args.build, run_leaf, status, code, reason, detail && *detail ? detail : "-", plan_why,
           fresh_word, args.kit, dry, nx_census_pictures(), (int)seconds_since(start_tick), (int)nx_remote_mark_seconds(), (long long)time(0));
  write_file(path, text, 0);
}

// last.txt through the file system service itself (review): no devoptab handle, no malloc, integer
// formatting only, so a thread that crashed inside malloc or stdio can't stop the record.
static int append_raw(const char *path, const char *text) {
  FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
  if (!fs) return -1;
  static char fs_path[FS_MAX_PATH];
  snprintf(fs_path, sizeof fs_path, "%s", path + 5);  // "sdmc:/x" -> "/x"
  fsFsCreateFile(fs, fs_path, 0, 0);  // Fails when it exists: fine.
  FsFile file;
  Result rc = fsFsOpenFile(fs, fs_path, FsOpenMode_Write | FsOpenMode_Append, &file);
  if (R_FAILED(rc)) return -1;
  s64 size = 0;
  if (R_SUCCEEDED(rc = fsFileGetSize(&file, &size))) rc = fsFileWrite(&file, size, text, strlen(text), FsWriteOption_Flush);
  fsFileClose(&file);
  return R_SUCCEEDED(rc) ? 0 : -1;
}

static _Atomic int last_written;  // the end line is in last.txt
static char last_status[40] = "error";
static int last_code = 1;

static void record_last(const char *status, int code) {
  static char line[600];
  nx_remote_format_record(line, sizeof line, (long long)time(0), args.id, args.arm, args.build, status, code, run_leaf);
  if (append_raw(NX_REMOTE_LAST, line)) say("[remote] last.txt: could not write");
  else say("[remote] last.txt: %.*s", (int)strlen(line) - 1, line);
}

static void record_end(void) {  // once, from the exit or the guard
  if (atomic_exchange(&last_written, 1)) return;
  record_last(last_status, last_code);
  fsdevCommitDevice("sdmc");
}

int nx_remote_active(void) { return remote; }
double nx_remote_gpu_hang_s(void) { return gpu_hang_s; }

double nx_remote_mark_seconds(void) {
  uint64_t at = atomic_load(&mark_tick);
  return at ? seconds_since(at) : -1;
}

// ---- the exit ----
__attribute__((noreturn)) static void end_process(const char *why) {
  say("[exit] process ends (%s)", why);
  nx_pads_stop_quiet();  // (nxinput-1230) the guard, a second stop, a hang: every way that ends here (once)
  atomic_store(&exit_done, 1);
  svcExitProcess();
  for (;;) svcSleepThread(1000000000ll);
}

static void restart_program(const char *status) {
  char param[160];
  int n = nx_remote_restart_param(param, sizeof param, args.id, status);
  if (dry) {
    say("[exit] fresh restart asked (dry run): appletRestartProgram(%d B \"%s\") not called", n, param);
    return;
  }
  Result next = envSetNextLoad(NX_REMOTE_EXIT_NRO, NX_REMOTE_EXIT_NRO);
  Result rc = appletRestartProgram(param, (size_t)n);
  say("[exit] fresh restart: appletRestartProgram(%d B) rc %#x, next load %s rc %#x%s", n, rc, NX_REMOTE_EXIT_NRO, next,
      R_SUCCEEDED(rc) ? ": am starts the agent in a new process" : ": FAILED, the process ends (home menu)");
}

void (*nx_remote_before_end)(void);

// After the end record (a slow card can't cost the record under the exit guard), not where a stuck thread may hold its locks.
static void before_end(NxEnd end) {
  if (nx_remote_before_end && end != NX_END_CRASH && end != NX_END_ABORT && end != NX_END_GPU_HANG && end != NX_END_WATCHDOG)
    nx_remote_before_end();
}

static void do_exit(void) {
  const char *status = nx_remote_status(end_kind, end_code);
  int code = nx_remote_exit_code(end_kind, end_code);
  record_end();  // First: nothing before it that a crashed thread's lock could stop.
  say("[exit] leaving: %s (%s), status %s exit %d, picture %u, %d s", nx_remote_end_name(end_kind), end_detail, status, code,
      nx_census_pictures(), (int)seconds_since(start_tick));
  record_folder("end", status, code, nx_remote_end_name(end_kind), end_detail);
  before_end(end_kind);
  fsdevCommitDevice("sdmc");
  if (end_kind == NX_END_CRASH || end_kind == NX_END_ABORT) nx_pads_stop_quiet();  // hid only: also after a crash
  else nx_pads_stop();
  if (end_kind != NX_END_CRASH && end_kind != NX_END_ABORT) nx_clocks_put_back();  // A crashed thread may hold a lock it needs.
  say("[exit] way home: %s (plan %d, fresh word %d, kit %d, dry run %d)", plan_why, plan, fresh_word, args.kit, dry);
  fsdevCommitDevice("sdmc");
  if (plan == NX_EXIT_RESTART) restart_program(status);
  end_process(plan == NX_EXIT_RESTART ? "fresh way home" : "no fresh way home: console home menu");
}

// The fresh exit stuck for 8 s, or the old way's window close not ended in 30 s: the process ends.
static void guard_main(void *unused) {
  (void)unused;
  for (;;) {
    svcSleepThread(250000000ll);
    uint64_t at = atomic_load(&leave_tick);
    if (!at || atomic_load(&exit_done)) continue;
    int fresh = remote && plan == NX_EXIT_RESTART;
    if (seconds_since(at) < (fresh ? 8 : 30)) continue;
    say("[exit] the exit is stuck for %d s: the guard ends the process", fresh ? 8 : 30);
    if (remote) record_end();
    if (fresh) restart_program("error");
    end_process("guard");
  }
}

static int on_exit_thread(void) { return exit_thread_on && threadGetCurHandle() == exit_thread.handle; }

void nx_remote_leave(NxEnd end, int code, const char *detail) {
  int fresh = remote && plan == NX_EXIT_RESTART;
  if (atomic_exchange(&leaving, 1)) {
    // A second way out while the first is under way: a remote run waits for it. A fault in the exit itself
    // (the exit thread) leaves at once; a hang after the old way's close ends the process.
    if (fresh && on_exit_thread()) {
      say("[exit] a second stop inside the exit (%s): leaving at once", nx_remote_end_name(end));
      record_end();
      restart_program("error");
      end_process("second stop inside the exit");
    }
    if (fresh) for (;;) svcSleepThread(1000000000ll);
    if (end == NX_END_WATCHDOG || end == NX_END_GPU_HANG) end_process("a hang while leaving the old way");
    return;
  }
  end_kind = end, end_code = code;
  snprintf(last_status, sizeof last_status, "%s", nx_remote_status(end, code));
  last_code = nx_remote_exit_code(end, code);
  snprintf(end_detail, sizeof end_detail, "%s", detail && *detail ? detail : "-");
  atomic_store(&leave_tick, armGetSystemTick() | 1);
  if (fresh) {
    if (!exit_thread_on || on_exit_thread()) do_exit();
    for (;;) svcSleepThread(1000000000ll);  // The exit thread takes it from here.
  }
  // Not the fresh way: the record if remote, then the old way out.
  const char *status = nx_remote_status(end, code);
  say("[exit] leaving: %s (%s), status %s; %s", nx_remote_end_name(end), end_detail, status,
      remote ? "no fresh way home" : "not a remote run");
  if (remote) {
    record_end();
    record_folder("end", status, nx_remote_exit_code(end, code), nx_remote_end_name(end), end_detail);
    before_end(end);
    fsdevCommitDevice("sdmc");
  }
  switch (end) {
    case NX_END_QUIT: case NX_END_PREFLIGHT: atomic_store(&exit_done, 1); return;  // The caller's way out.
    case NX_END_TIMED: case NX_END_FRAMES: case NX_END_MARK: case NX_END_CHORD:
      nx_wii_request_close();  // The window closes: the console turns off the old way (the guard: 30 s at most).
      return;
    case NX_END_ABORT: case NX_END_CRASH:
      atomic_store(&exit_done, 1);
      return;  // As before: libnx's svcBreak, Atmosphere's report.
    default:
      nx_clocks_put_back();
      end_process("watchdog / GPU hang without the fresh way home");
  }
}

// ---- the exit thread: run control, debug words, asked exits ----
static void exit_main(void *unused) {
  (void)unused;
  double exit_after_s = atof(nx_remote_either(getenv("NX_WII_EXIT_AFTER_S"), getenv("YEXP_EXIT_AFTER_S")) ?: "0");
  const char *watchdog = nx_remote_either(getenv("NX_WII_WATCHDOG_S"), getenv("YEXP_WATCHDOG_S"));
  double watchdog_s = watchdog ? atof(watchdog) : remote ? 45 : 0;  // A remote run is never without one unless "=0".
  const char *frames = getenv("NX_WII_EXIT_AFTER_FRAMES");
  NxRunControl rc;
  nx_run_control_init(&rc, exit_after_s, frames ? (unsigned)strtoul(frames, 0, 10) : 0, watchdog_s);
  const char *after_mark = getenv("NX_WII_EXIT_AFTER_MARK_S");
  if (after_mark) rc.exit_after_mark_s = atof(after_mark);
  else if (goto_seconds > 0) rc.exit_after_mark_s = goto_seconds;
  const char *measure = getenv("NX_WII_MEASURE_S");
  if (measure && !nx_remote_measure_words(measure, &rc.measure_from, &rc.measure_to))
    say("[remote] NX_WII_MEASURE_S=%s refused (want <from>,<to> seconds after the mark)", measure);
  const char *hang = nx_wii_dev_word("NX_WII_DEBUG_HANG_S");
  double hang_s = hang ? atof(hang) : 0;
  int hung = 0;
  say("[remote] run control: exit after %.0f s / %u pictures / %.0f s after the mark, watchdog %.0f s (boot %.0f), GPU hang %.0f s, "
      "measure %.0f..%.0f s after the mark%s (0 = off)",
      rc.exit_after_s, rc.exit_after_frames, rc.exit_after_mark_s, rc.watchdog_s,
      rc.watchdog_s > 0 && rc.watchdog_s < NX_BOOT_WATCHDOG_MIN_S ? NX_BOOT_WATCHDOG_MIN_S : rc.watchdog_s, gpu_hang_s,
      rc.measure_from, rc.measure_to, hang_s > 0 ? ", DEBUG HANG word set" : "");
  for (;;) {
    if (atomic_load(&leave_tick)) {
      if (remote && plan == NX_EXIT_RESTART && !atomic_load(&exit_done)) do_exit();
      svcSleepThread(100000000ll);
      continue;
    }
    double now = seconds_since(start_tick);
    uint64_t at = atomic_load(&mark_tick);
    if (at && rc.mark_at < 0) rc.mark_at = (double)(at - start_tick) / (double)armGetSystemTickFreq();
    unsigned pictures = nx_census_pictures();
    int step = nx_run_control_step(&rc, now, pictures);
    if (step == NX_RC_MEASURE_START || step == NX_RC_MEASURE_END) {
      say("[mark] %s picture=%u t=%.1f", step == NX_RC_MEASURE_START ? "measure_start" : "measure_end", pictures, now);
    } else if (step >= 0) {
      char detail[96];
      snprintf(detail, sizeof detail, step == NX_END_WATCHDOG ? "no new picture for %.0f s (picture %u)" : "at %.0f s, picture %u",
               step == NX_END_WATCHDOG ? now - rc.last_change : now, pictures);
      nx_remote_leave((NxEnd)step, 0, detail);
      continue;
    }
    if (hang_s > 0 && !hung && now >= hang_s) {
      hung = 1;
      Handle h = atomic_load(&game_handle);
      Result r = h ? svcSetThreadActivity(h, ThreadActivity_Paused) : MAKERESULT(Module_Libnx, LibnxError_NotFound);
      say("[remote] DEBUG: the game's thread stopped for good at %.1f s (rc %#x): the watchdog must end the run", now, r);
    }
    svcSleepThread(100000000ll);
  }
}

static void debug_crash_main(void *unused) {
  (void)unused;
  double at = atof(nx_wii_dev_word("NX_WII_DEBUG_CRASH_S"));
  const char *kind = nx_wii_dev_word("NX_WII_DEBUG_CRASH_KIND");
  while (seconds_since(start_tick) < at) {
    svcSleepThread(100000000ll);
  }
  if (kind && !strcmp(kind, "fault")) {
    say("[remote] DEBUG: a bad memory write at %.1f s (NX_WII_DEBUG_CRASH_KIND=fault)", seconds_since(start_tick));
    *(volatile uint32_t *)(uintptr_t)8 = 1;
  }
  say("[remote] DEBUG: abort() at %.1f s (NX_WII_DEBUG_CRASH_S)", seconds_since(start_tick));
  abort();
}

// ---- disc files: the log and the level mark ----
static void file_read(const char *name) {
  if (file_log) nx_wii_log("[file] %s t=%.1f picture=%u", name, seconds_since(start_tick), nx_census_pictures());
  if (mark_part && !atomic_load(&mark_tick) && strstr(name, mark_part)) {
    atomic_store(&mark_tick, armGetSystemTick());
    nx_wii_log("[mark] level %s t=%.1f picture=%u", name, seconds_since(start_tick), nx_census_pictures());
  }
}

void nx_remote_thread_named(const char *name) {
  if (name && !strcmp(name, "game")) atomic_store(&game_handle, threadGetCurHandle());
}

_Static_assert(NX_KEY_L == HidNpadButton_L && NX_KEY_R == HidNpadButton_R && NX_KEY_PLUS == HidNpadButton_Plus &&
               NX_KEY_MINUS == HidNpadButton_Minus && NX_KEY_UP == HidNpadButton_Up, "nx_remote.h's button bits are libnx's");

uint64_t nx_remote_buttons(uint64_t held) {
  static NxChord chords[NX_EXIT_CHORDS];
  static int ready;
  static uint64_t hidden;
  if (!chord_on) return 0;
  uint64_t swallow = nx_exit_hidden(&hidden, held);
  if (atomic_load(&leaving)) return swallow;
  if (!ready) nx_exit_chords_init(chords), ready = 1;
  uint64_t now = armTicksToNs(armGetSystemTick());
  for (int i = 0; i < NX_EXIT_CHORDS; i++) {
    switch (nx_chord_step(&chords[i], held, now)) {
      case NX_CHORD_DOWN: nx_wii_log("[remote] exit buttons down: %s", chords[i].name); break;
      case NX_CHORD_LET_GO: nx_wii_log("[remote] exit buttons let go: %s", chords[i].name); break;
      case NX_CHORD_FIRED: nx_remote_leave(NX_END_CHORD, 0, chords[i].name); return swallow;
      default: break;
    }
  }
  return swallow;
}

void nx_remote_args(NxRemoteArgs *out) { *out = args; }

static int guard_on, debug_on;

// `on` is set between the create and the start (review): an exit asked at once from the new thread knows it.
static int start_thread(Thread *thread, ThreadFunc entry, uint8_t *stack, size_t size, int priority, int *on) {
  if (R_FAILED(threadCreate(thread, entry, 0, stack, size, priority, -2))) return 0;
  *on = 1;
  if (R_SUCCEEDED(threadStart(thread))) return 1;
  *on = 0;
  threadClose(thread);
  return 0;
}

int nx_remote_start(const NxRemoteArgs *given, const char *folder, long long started) {
  args = *given;
  remote = args.remote;
  start_tick = armGetSystemTick();
  started_unix = started;
  if (folder) {
    snprintf(run_folder, sizeof run_folder, "%s", folder);
    snprintf(run_leaf, sizeof run_leaf, "%s", nx_remote_leaf(folder));
  }
  fresh_word = nx_remote_fresh_wanted(
      nx_remote_either(nx_wii_dev_word("NX_WII_REMOTE_FRESH"),
                       nx_remote_either(nx_wii_dev_word("YEXP_REMOTE_FRESH"), nx_wii_dev_word("NWIIU_NX_REMOTE_FRESH"))),
      args.kit);
  dry = nx_remote_word_on(nx_wii_dev_word("NX_WII_FRESH_DRYRUN"));
  NxExitIn in = {remote, envHasNextLoad() || dry, fresh_word,
                 args.kit && (dry || nx_remote_loader_is_kit(envGetLoaderInfo(), envGetLoaderInfoSize())), (int)appletGetAppletType()};
  plan = nx_remote_decide(&in, &plan_why);
  const char *chord = getenv("NX_WII_EXIT_CHORD");
  chord_on = !chord || strcmp(chord, "0") != 0;  // The player's way out, agent or not.
  if (chord_on) nx_wii_log("[remote] to leave: hold Plus + D-pad Up for 2 s");
  const char *hang = getenv("NX_WII_GPU_HANG_S");
  gpu_hang_s = hang ? atof(hang) : remote ? 20 : 0;
  file_log = nx_remote_word_on(getenv("NX_WII_FILE_LOG"));
  nx_goto_start(goto_mark, sizeof goto_mark, &goto_seconds, &goto_list_done);
  mark_part = getenv("NX_WII_MARK_FILE");
  if (mark_part && !*mark_part) mark_part = 0;
  if (!mark_part && goto_mark[0]) mark_part = goto_mark;
  if (file_log || mark_part) drive_file_read_hook = file_read;
  if (args.rejected) nx_wii_log("[remote] agent words refused: %s (a normal launch)", args.rejected);
  if (remote) {
    nx_wii_log("[remote] run %s: id %s arm %s build %s; way home: %s (next-load %d, fresh word %d, kit %d, applet %d%s)", run_leaf,
               args.id, args.arm, args.build, plan_why, in.has_next_load, fresh_word, in.kit, in.applet_type, dry ? ", DRY RUN" : "");
    // The start record: even a run that never reaches its exit names its folder.
    mkdir("sdmc:/nxport", 0777);
    char latest[128];
    snprintf(latest, sizeof latest, "%s\n", run_leaf);
    if (write_file(NX_REMOTE_LATEST, latest, 0)) nx_wii_log("[remote] %s: could not write (errno %d)", NX_REMOTE_LATEST, errno);
    record_folder("start", "running", -1, "-", "-");
    record_last("running", -1);
    fsdevCommitDevice("sdmc");
  }
  // Priority 0x2b: above the game's 0x2c, so a spinning game thread doesn't keep it off its core.
  int wanted = remote || getenv("NX_WII_EXIT_AFTER_S") || getenv("YEXP_EXIT_AFTER_S") || getenv("NX_WII_WATCHDOG_S") ||
               getenv("YEXP_WATCHDOG_S") || getenv("NX_WII_EXIT_AFTER_FRAMES") || getenv("NX_WII_MEASURE_S") ||
               getenv("NX_WII_EXIT_AFTER_MARK_S") || nx_wii_dev_word("NX_WII_DEBUG_HANG_S") || goto_seconds > 0 || goto_list_done;
  if (wanted) {
    if (!start_thread(&exit_thread, exit_main, exit_stack, sizeof exit_stack, 0x2b, &exit_thread_on))
      nx_wii_log("[remote] no exit thread: exits run on the thread that asks");
    if (!start_thread(&guard_thread, guard_main, guard_stack, sizeof guard_stack, 0x2b, &guard_on)) nx_wii_log("[remote] no guard thread");
  }
  if (goto_list_done) nx_remote_leave(NX_END_TIMED, 0, "goto list done");  // (kirbygoto) both threads there
  if (nx_wii_dev_word("NX_WII_DEBUG_CRASH_S") && atof(nx_wii_dev_word("NX_WII_DEBUG_CRASH_S")) > 0) {
    nx_wii_log("[remote] DEBUG: NX_WII_DEBUG_CRASH_S=%s (%s): this run crashes on purpose", nx_wii_dev_word("NX_WII_DEBUG_CRASH_S"),
               nx_wii_dev_word("NX_WII_DEBUG_CRASH_KIND") ? nx_wii_dev_word("NX_WII_DEBUG_CRASH_KIND") : "abort");
    start_thread(&debug_thread, debug_crash_main, debug_stack, sizeof debug_stack, 0x2c, &debug_on);
  }
  return remote;
}

// ---- the boot checks and the pristine home ----
static int size_of(const char *path, long long *size, int *folder) {
  struct stat info;
  if (stat(path, &info)) return -1;
  *size = (long long)info.st_size;
  *folder = S_ISDIR(info.st_mode);
  return 0;
}

static int sha16_of(const char *path, char out[17]) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) return -1;
  Sha256Context context;
  sha256ContextCreate(&context);
  static uint8_t buffer[256 << 10];
  for (ssize_t got; (got = read(fd, buffer, sizeof buffer)) > 0;) sha256ContextUpdate(&context, buffer, (size_t)got);
  close(fd);
  uint8_t hash[SHA256_HASH_SIZE];
  sha256ContextGetHash(&context, hash);
  for (int i = 0; i < 8; i++) snprintf(out + i * 2, 3, "%02x", hash[i]);
  return 0;
}

int nx_remote_preflight_boot(void) {
  const char *off = getenv("NX_WII_PREFLIGHT");
  if (!remote || (off && !strcmp(off, "0"))) return 1;
  NxPreflight p = {getenv("NX_WII_DISC_PACK"), getenv("NX_WII_DISC") ? getenv("NX_WII_DISC") : NX_WII_ROOT "/disc/sys",
                   getenv("NX_WII_SHADER_PACK") ? getenv("NX_WII_SHADER_PACK") : NX_WII_ROOT "/shaders.dkp",
                   getenv("NX_WII_SHADER_PACK_SHA"), nx_wii_dev_word("NX_WII_SAVES_FROM"), size_of, sha16_of};
  char why[400];
  if (nx_remote_preflight(&p, why, sizeof why)) {
    nx_wii_log("[remote] preflight ok (disc %s, shaders %s%s)", p.disc_pack && *p.disc_pack ? p.disc_pack : p.disc_folder,
               p.shader_pack, p.shader_sha && *p.shader_sha ? ", sha checked" : "");
    return 1;
  }
  nx_wii_log("[remote] preflight FAILED: %s", why);
  nx_remote_leave(NX_END_PREFLIGHT, 3, why);
  return 0;
}

static int copy_tree(const char *from, const char *to, long long *bytes, int *files) {
  DIR *dir = opendir(from);
  if (!dir) {
    int in = open(from, O_RDONLY);
    if (in < 0) return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) return close(in), -1;
    static uint8_t buffer[128 << 10];
    int bad = 0;
    ssize_t got;
    while ((got = read(in, buffer, sizeof buffer)) > 0) {
      if (write(out, buffer, (size_t)got) != got) bad = -1;
      *bytes += got;
    }
    if (got < 0) bad = -1;
    close(in);
    if (close(out)) bad = -1;
    ++*files;
    return bad;
  }
  mkdir(to, 0777);
  struct dirent *entry;
  char a[512], b[512];
  int bad = 0;
  while ((entry = readdir(dir))) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
    snprintf(a, sizeof a, "%s/%s", from, entry->d_name);
    snprintf(b, sizeof b, "%s/%s", to, entry->d_name);
    bad |= copy_tree(a, b, bytes, files);
  }
  closedir(dir);
  return bad;
}

int nx_remote_fresh_home(void) {
  const char *from = nx_wii_dev_word("NX_WII_SAVES_FROM");  // Dev builds only (nx_dev.h).
  if (!from || !*from) return 1;
  const char *home = NX_WII_ROOT "/fresh-home";
  uint64_t t0 = armGetSystemTick();
  // The last run's home is kept as fresh-home.prev, one deep: a played session's saves and shader recipes
  // survive the next fresh run until the one after (kirbyplay1230; nx_remote_keep_previous).
  int kept = nx_remote_keep_previous(home);
  if (kept < 0) {
    // Never cleared: moved aside under the time instead, else the run stops before touching it.
    char aside[96];
    snprintf(aside, sizeof aside, "%s.kept-%lld", home, (long long)time(0));
    if (rename(home, aside)) {
      nx_wii_log("[remote] fresh home: could not keep the last one as %s.prev or %s: left as it was, run stopped", home, aside);
      nx_remote_leave(NX_END_PREFLIGHT, 3, "fresh home could not be kept aside");
      return 0;
    }
    nx_wii_log("[remote] fresh home: %s.prev could not be replaced: the last one is kept as %s", home, aside);
  } else if (kept) {
    nx_wii_log("[remote] fresh home: the last one is kept as %s.prev", home);
  }
  mkdir(home, 0777);
  long long bytes = 0;
  int files = 0, bad = 0;
  char a[300], b[300];
  static const char *const parts[] = {"saves", "title-data"};
  for (int i = 0; i < 2; i++) {
    snprintf(a, sizeof a, "%s/%s", from, parts[i]);
    snprintf(b, sizeof b, "%s/%s", home, parts[i]);
    struct stat info;
    if (stat(a, &info)) {
      if (i == 0) bad = 1;
      continue;
    }
    bad |= copy_tree(a, b, &bytes, &files) != 0;
  }
  if (bad) {
    nx_wii_log("[remote] fresh home: copy from %s FAILED", from);
    nx_remote_leave(NX_END_PREFLIGHT, 3, "NX_WII_SAVES_FROM copy failed");
    return 0;
  }
  snprintf(b, sizeof b, "%s/saves", home);
  setenv("WII_RECOMP_SAVES", b, 1);
  snprintf(b, sizeof b, "%s/title-data", home);
  setenv("WII_RECOMP_TITLE_DATA", b, 1);
  nx_wii_log("[remote] fresh home: %d files, %lld KiB from %s in %.1f s (saves and title data from there)", files, bytes >> 10, from,
             seconds_since(t0));
  return 1;
}

// ---- every other way out ----
// exit(), _exit(), a return from main, from anywhere (-Wl,--wrap=__libnx_exit).
// Never back to the loader: the game's threads (and the log's, audio's, the graphics worker) still run
// this program's code, which the loader unmaps. That crashed the console (HW 12-29). The process ends,
// as on the fresh way; the atexit handlers _exit() skips don't run, so the clocks are put back here.
void __wrap___libnx_exit(int rc) __attribute__((noreturn));
void __wrap___libnx_exit(int rc) {
  if (remote && !atomic_load(&leaving)) {
    char detail[32];
    snprintf(detail, sizeof detail, "exit(%d)", rc);
    nx_remote_leave(NX_END_QUIT, rc, detail);
  } else if (remote && plan == NX_EXIT_RESTART) {
    // An exit while another is under way (the console's own exit after the window closed): wait for it.
    for (;;) svcSleepThread(1000000000ll);
  }
  nx_pads_stop();
  nx_clocks_put_back();  // exit_done not set yet: the guard still ends a remote run stuck here.
  fsdevCommitDevice("sdmc");
  end_process("the program ended: no return to the loader");
}

// abort() raises svcBreak, which the exception handler doesn't see (-Wl,--wrap=abort).
void __real_abort(void) __attribute__((noreturn));
void __wrap_abort(void) {
  char detail[64];
  snprintf(detail, sizeof detail, "abort() called from %p", __builtin_return_address(0));
  say("[crash] %s, picture %u", detail, nx_census_pictures());
  nx_clocks_crash_put_back();
  if (remote) nx_remote_leave(NX_END_ABORT, 134, detail);
  nx_pads_stop_quiet();  // (nxinput-1230)
  __real_abort();
}

// CPU exceptions: hbloader passes them to this NRO's crt0, which calls the handler on this stack, as
// normal code of the thread that crashed.
uint8_t __nx_exception_stack[0x10000] __attribute__((aligned(16)));
uint64_t __nx_exception_stack_size = sizeof(__nx_exception_stack);
void __libnx_exception_handler(ThreadExceptionDump *context) {
  static _Atomic int entered;
  uint32_t ec = context->esr >> 26;
  const char *what = ec == 0x24 || ec == 0x25 ? "data abort" : ec == 0x20 || ec == 0x21 ? "instruction abort"
                     : ec == 0x22 ? "misaligned pc" : ec == 0x26 ? "misaligned sp" : ec == 0x3c ? "breakpoint"
                     : ec == 0 ? "undefined instruction" : "other";
  char detail[160];
  snprintf(detail, sizeof detail, "CPU exception %s esr %#x pc %#llx lr %#llx far %#llx", what, context->esr,
           (unsigned long long)context->pc.x, (unsigned long long)context->lr.x, (unsigned long long)context->far.x);
  if (atomic_fetch_add(&entered, 1)) {
    if (remote && plan == NX_EXIT_RESTART) for (;;) svcSleepThread(1000000000ll);  // A second crash: the first one leaves.
    return;
  }
  say("[crash] %s, picture %u", detail, nx_census_pictures());
  nx_clocks_crash_put_back();
  nx_pads_stop_quiet();  // (nxinput-1230) not a remote run: nobody else puts the Joy-Cons back (no log: stdio's lock)
  if (remote) nx_remote_leave(NX_END_CRASH, 139, detail);
}

// libnx's own fatal stop (diagAbortWithResult: deko3d and services call it) skips abort() (-Wl,--wrap).
void __real_diagAbortWithResult(Result rc) __attribute__((noreturn));
void __wrap_diagAbortWithResult(Result rc) {
  char detail[64];
  snprintf(detail, sizeof detail, "diagAbortWithResult(%#x) from %p", rc, __builtin_return_address(0));
  say("[crash] %s, picture %u", detail, nx_census_pictures());
  nx_clocks_crash_put_back();
  if (remote) nx_remote_leave(NX_END_ABORT, 134, detail);
  nx_pads_stop_quiet();  // (nxinput-1230)
  __real_diagAbortWithResult(rc);
}
