// The unattended-run logic of the Switch platform (platform/switch/src/nx_remote_logic.c), on
// synthetic data: launch words, the way home, statuses and records, the exit chord, run control,
// route splitting, the boot checks.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../../platform/switch/src/nx_remote.h"

static int failures;
#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

static char *words_unused[4];

static void launch_words(void) {
  NxRemoteArgs a;
  char *plain[] = {"sdmc:/switch/x.nro", 0};
  nx_remote_parse_args(1, plain, &a);
  CHECK(!a.remote && !a.rejected && !strcmp(a.id, "-") && !strcmp(a.build, "-"));
  char *full[] = {"sdmc:/switch/nxremote/builds/1d99f45c3fc9648a.nro", "--overlay=sdmc:/switch/nxremote/arms/kirby-hw10r-gate",
                  "--remote-home=sdmc:/switch/nxremote/nxremote.nro", "--remote-id=0a1b2c3d", "--remote-kit=agent1"};
  nx_remote_parse_args(5, full, &a);
  CHECK(a.remote && a.kit && !a.rejected);
  CHECK(!strcmp(a.arm, "kirby-hw10r-gate") && !strcmp(a.id, "0a1b2c3d") && !strcmp(a.build, "1d99f45c3fc9648a"));
  // The overlay may name the env file or end in '/'; no kit word: kit 0.
  char *file[] = {"x.nro", "--overlay=sdmc:/switch/nxremote/arms/kirby/env.txt", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, file, &a);
  CHECK(a.remote && !a.kit && !strcmp(a.arm, "kirby") && !strcmp(a.build, "-") && !strcmp(a.id, "-"));
  char *slash[] = {"x.nro", "--overlay=sdmc:/switch/nxremote/arms/k1/", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, slash, &a);
  CHECK(a.remote && !strcmp(a.arm, "k1"));
  // Refusals: one word alone, another home, outside arms/, a bad arm name, a bad id, a build name that isn't hex.
  char *alone[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/k"};
  nx_remote_parse_args(2, alone, &a);
  CHECK(!a.remote && a.rejected);
  char *home[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home=sdmc:/hbmenu.nro"};
  nx_remote_parse_args(3, home, &a);
  CHECK(!a.remote && a.rejected);
  char *outside[] = {"x", "--overlay=sdmc:/switch/other/k", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, outside, &a);
  CHECK(!a.remote && a.rejected);
  char *dots[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/..", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, dots, &a);
  CHECK(!a.remote && a.rejected);
  char *nested[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/a/b", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, nested, &a);
  CHECK(!a.remote && a.rejected);
  char *id[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home=sdmc:/switch/nxremote/nxremote.nro", "--remote-id=0A1B2C3D"};
  nx_remote_parse_args(4, id, &a);
  CHECK(!a.remote && a.rejected);
  char *build[] = {"sdmc:/switch/nxremote/builds/1d99f45c3fc9648Z.nro", "--overlay=sdmc:/switch/nxremote/arms/k",
                   "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, build, &a);
  CHECK(a.remote && !strcmp(a.build, "-"));
  char *empty[] = {"x", "--overlay=", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, empty, &a);
  CHECK(!a.remote && a.rejected);
  char *nohome[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home="};
  nx_remote_parse_args(3, nohome, &a);
  CHECK(!a.remote && a.rejected);
  char *envonly[] = {"x", "--overlay=sdmc:/switch/nxremote/arms//env.txt", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, envonly, &a);
  CHECK(!a.remote && a.rejected);  // "/env.txt" alone names no arm.
  char *arm8[] = {"x", "--overlay=sdmc:/switch/nxremote/arms/abcdefgh", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, arm8, &a);
  CHECK(a.remote && !strcmp(a.arm, "abcdefgh"));
  char *noargv0[] = {0, "--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
  nx_remote_parse_args(3, noargv0, &a);
  CHECK(a.remote && !strcmp(a.build, "-"));
  nx_remote_parse_args(0, full, &a);
  CHECK(!a.remote && !a.rejected);
  const char *wrong_builds[] = {"sdmc:/switch/nxremote/other/1d99f45c3fc9648a.nro", "sdmc:/switch/nxremote/builds/1d99f45c3fc9648a.nrx",
                                "sdmc:/switch/nxremote/builds/1d99f45c3fc9648.nro", "sdmc:/switch/nxremote/builds/1d99f45c3fc9648aa.nro"};
  for (int i = 0; i < 4; i++) {
    char *w[] = {(char *)wrong_builds[i], "--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
    nx_remote_parse_args(3, w, &a);
    CHECK(a.remote && !strcmp(a.build, "-"));
  }
  CHECK(nx_remote_split_words(0, words_unused, 4) == 0);
  {
    char over[160];
    const char *names[] = {"azAZ09-_.x", ".", "a b", "a\\b"};
    const int ok[] = {1, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
      snprintf(over, sizeof over, "--overlay=sdmc:/switch/nxremote/arms/%s", names[i]);
      char *w[] = {"x", over, "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
      nx_remote_parse_args(3, w, &a);
      CHECK(a.remote == ok[i]);
    }
    char name[80];
    memset(name, 'k', 63), name[63] = 0;
    snprintf(over, sizeof over, "--overlay=sdmc:/switch/nxremote/arms/%s", name);
    char *w63[] = {"x", over, "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
    nx_remote_parse_args(3, w63, &a);
    CHECK(a.remote && strlen(a.arm) == 63);
    snprintf(over, sizeof over, "--overlay=sdmc:/switch/nxremote/arms/%sk", name);
    nx_remote_parse_args(3, w63, &a);
    CHECK(!a.remote && a.rejected);  // 64: too long for the record's field.
    char *first[] = {"--overlay=sdmc:/switch/nxremote/arms/k", "--remote-home=sdmc:/switch/nxremote/nxremote.nro"};
    nx_remote_parse_args(2, first, &a);
    CHECK(!a.remote);  // argv[0] is the program, never a word.
  }
  // Rig words, split.
  char text[] = "  --overlay=a   --remote-home=b --remote-kit=agent1 ";
  char *words[8];
  CHECK(nx_remote_split_words(text, words, 8) == 3 && !strcmp(words[0], "--overlay=a") && !strcmp(words[2], "--remote-kit=agent1"));
  char two[] = "a b c";
  CHECK(nx_remote_split_words(two, words, 2) == 2);
  CHECK(nx_remote_word_on("1") && !nx_remote_word_on("10") && !nx_remote_word_on("0") && !nx_remote_word_on(0));
  CHECK(!strcmp(nx_remote_either("", "7"), "7") && !strcmp(nx_remote_either("3", "7"), "3") && !nx_remote_either(0, ""));
}

static void env_value(const char *folder) {
  char path[512], out[64];
  snprintf(path, sizeof path, "%s/env.txt", folder);
  FILE *file = fopen(path, "w");
  fputs("NATIVEU_WII_ENGINE_TEST_ALIAS=engine\nNATIVEU_WII_TEST_ALIAS=ok\n# a comment\nNX_WII_RIG_ARGVX=no\n  NX_WII_RIG_ARGV=--overlay=a b\r\nNX_WII_RIG_ARGV=second\n", file);
  fclose(file);
  CHECK(nx_remote_env_value(path, "WII_RECOMP_TEST_ALIAS", out, sizeof out) == 1 && !strcmp(out, "engine"));
  CHECK(nx_remote_env_value(path, "NX_WII_TEST_ALIAS", out, sizeof out) == 1 && !strcmp(out, "ok"));
  CHECK(nx_remote_env_value(path, "NX_WII_RIG_ARGV", out, sizeof out) && !strcmp(out, "--overlay=a b"));
  CHECK(!nx_remote_env_value(path, "NX_WII", out, sizeof out));
  CHECK(!nx_remote_env_value("/no/such/file", "X", out, sizeof out));
  // Long lines: a long line before the key does not split into a fake line; a value too long for `out` is -1, unwritten.
  enum { LONG = 3000 };
  static char text[LONG + 1];
  memset(text, 'a', LONG), text[LONG] = 0;
  file = fopen(path, "w");
  // The old 1024-byte fgets cut "NX_OTHER=" + 1014 characters, then read the tail "NX_WII_RIG_ARGV=fake" as a line.
  fprintf(file, "NX_OTHER=%.1014sNX_WII_RIG_ARGV=fake\nNX_WII_RIG_ARGV=%s\nNX_SHORT=ok", text, text);
  fclose(file);
  strcpy(out, "untouched");
  CHECK(nx_remote_env_value(path, "NX_WII_RIG_ARGV", out, sizeof out) == -1 && !strcmp(out, "untouched"));
  static char big[LONG + 8];
  CHECK(nx_remote_env_value(path, "NX_WII_RIG_ARGV", big, sizeof big) == 1 && !strcmp(big, text));
  CHECK(nx_remote_env_value(path, "NX_WII_RIG_ARGV", big, LONG + 1) == 1 && nx_remote_env_value(path, "NX_WII_RIG_ARGV", big, LONG) == -1);
  CHECK(nx_remote_env_value(path, "NX_SHORT", out, sizeof out) == 1 && !strcmp(out, "ok"));
}

static void way_home(void) {
  const char *why = 0;
  NxExitIn in = {1, 1, 1, 1, 0};
  CHECK(nx_remote_decide(&in, &why) == NX_EXIT_RESTART && strstr(why, "appletRestartProgram"));
  in.applet_type = 1;
  CHECK(nx_remote_decide(&in, &why) == NX_EXIT_NEXT_LOAD);
  in.applet_type = 0, in.kit = 0;
  CHECK(nx_remote_decide(&in, &why) == NX_EXIT_NEXT_LOAD);
  in.kit = 1, in.word = 0;
  CHECK(nx_remote_decide(&in, &why) == NX_EXIT_NEXT_LOAD && strstr(why, "word off"));
  in.word = 1, in.has_next_load = 0;
  CHECK(nx_remote_decide(&in, &why) == NX_EXIT_NONE);
  in.has_next_load = 1, in.remote = 0;
  CHECK(nx_remote_decide(&in, 0) == NX_EXIT_NONE);
  const char info[] = "hbloader 2.4.5 nxkit=agent1 x";
  CHECK(nx_remote_loader_is_kit(info, sizeof info - 1));
  CHECK(!nx_remote_loader_is_kit(info, 20));  // The tag past the given size doesn't count.
  CHECK(nx_remote_loader_is_kit("nxkit=agent1", 12) && !nx_remote_loader_is_kit("nxkit=agent1", 0));
  CHECK(!nx_remote_loader_is_kit("nxkit=agent", 11) && !nx_remote_loader_is_kit(0, 5));
}

static void statuses_and_records(void) {
  CHECK(!strcmp(nx_remote_status(NX_END_QUIT, 0), "ok") && !strcmp(nx_remote_status(NX_END_QUIT, 1), "error"));
  CHECK(!strcmp(nx_remote_status(NX_END_TIMED, 0), "ok") && !strcmp(nx_remote_status(NX_END_FRAMES, 0), "ok"));
  CHECK(!strcmp(nx_remote_status(NX_END_MARK, 0), "ok") && !strcmp(nx_remote_status(NX_END_CHORD, 0), "ok"));
  CHECK(!strcmp(nx_remote_status(NX_END_WATCHDOG, 0), "timeout") && !strcmp(nx_remote_status(NX_END_GPU_HANG, 0), "timeout"));
  CHECK(!strcmp(nx_remote_status(NX_END_PREFLIGHT, 3), "aborted:preflight"));
  CHECK(!strcmp(nx_remote_status(NX_END_ABORT, 0), "error") && !strcmp(nx_remote_status(NX_END_CRASH, 0), "error"));
  CHECK(nx_remote_exit_code(NX_END_QUIT, 7) == 7 && nx_remote_exit_code(NX_END_TIMED, 9) == 0);
  CHECK(nx_remote_exit_code(NX_END_WATCHDOG, 0) == 124 && nx_remote_exit_code(NX_END_ABORT, 0) == 134);
  CHECK(nx_remote_exit_code(NX_END_CRASH, 0) == 139 && nx_remote_exit_code(NX_END_PREFLIGHT, 0) == 3);
  CHECK(!strcmp(nx_remote_end_name(NX_END_GPU_HANG), "gpu-hang") && !strcmp(nx_remote_end_name((NxEnd)99), "unknown"));
  CHECK(!strcmp(nx_remote_end_name(NX_END_KINDS), "unknown") && !strcmp(nx_remote_end_name(NX_END_CRASH), "crash"));
  CHECK(nx_remote_exit_code(NX_END_KINDS, 5) == 1 && nx_remote_exit_code(NX_END_GPU_HANG, 0) == 125);
  char line[400];
  nx_remote_format_record(line, sizeof line, 1798560000ll, "0a1b2c3d", "kirby-hw10r-gate", "1d99f45c3fc9648a", "ok", 0,
                          "sdmc:/nxport/runs/kirby-1798560000");
  CHECK(!strcmp(line, "t=1798560000 id=0a1b2c3d arm=kirby-hw10r-gate build=1d99f45c3fc9648a status=ok exit=0 "
                      "run=kirby-1798560000 report=-\n"));
  nx_remote_format_record(line, sizeof line, 5, "-", "a b", "", "running", -1, "kirby-5");
  CHECK(!strcmp(line, "t=5 id=- arm=a_b build=- status=running exit=-1 run=kirby-5 report=-\n"));
  char field[200], long_text[300];
  memset(long_text, 'x', sizeof long_text - 1);
  long_text[sizeof long_text - 1] = 0;
  nx_remote_field(field, sizeof field, long_text);
  CHECK(strlen(field) == 96);
  nx_remote_field(field, sizeof field, "a\tb\x7f");
  CHECK(!strcmp(field, "a_b_"));
  nx_remote_field(field, 4, "abcdef");
  CHECK(!strcmp(field, "abc"));
  nx_remote_field(field, sizeof field, "~ !");
  CHECK(!strcmp(field, "~_!"));
  nx_remote_field(field, sizeof field, "");
  CHECK(!strcmp(field, "-"));
  char param[0x1100];
  int n = nx_remote_restart_param(param, sizeof param, "0a1b2c3d", "ok");
  CHECK(!strcmp(param, "nxfresh1 from=kirby id=0a1b2c3d status=ok") && n == (int)strlen(param));
  n = nx_remote_restart_param(param, sizeof param, "0123456789abcdefXYZ", "aborted:preflight\n");
  CHECK(strstr(param, "id=0123456789abcdef status=") && !strchr(param, '\n') && n <= NX_REMOTE_MAX_PARAM);
  char small[12];
  n = nx_remote_restart_param(small, sizeof small, "0a1b2c3d", "ok");
  CHECK(n == 11 && strlen(small) == 11);
  char big[0x2000];
  char status[40];
  memset(status, '~', 39), status[39] = 0;
  n = nx_remote_restart_param(big, sizeof big, "0a1b2c3d", status);
  CHECK(strstr(big, "~~~~") && n == (int)strlen(big));  // '~' is printable: kept.
  CHECK(!strcmp(nx_remote_leaf("sdmc:/nxport/runs/kirby-1"), "kirby-1") && !strcmp(nx_remote_leaf("x"), "x"));
}

// Polls every 10 ms from `from` to `to` (ns) with `held`; the first event other than NONE, and when.
static int poll(NxChord *c, uint64_t held, uint64_t from, uint64_t to, uint64_t *when) {
  for (uint64_t t = from; t <= to; t += 10000000ull) {
    int e = nx_chord_step(c, held, t);
    if (e != NX_CHORD_NONE) return *when = t, e;
  }
  return *when = to, NX_CHORD_NONE;
}

static void chord(void) {
  const uint64_t s = 1000000000ull, ms = 1000000ull;
  uint64_t when;
  NxChord c = {"P+M", 0x3, 2 * s, 400 * ms, 0, 0, 0, 0};
  CHECK(poll(&c, 0, 10 * s, 11 * s, &when) == NX_CHORD_NONE);
  CHECK(poll(&c, 0x1, 11 * s, 12 * s - 10 * ms, &when) == NX_CHORD_NONE);  // One button alone isn't the chord.
  CHECK(poll(&c, 0x7, 12 * s, 12 * s, &when) == NX_CHORD_DOWN);            // Others held too: still the chord.
  CHECK(poll(&c, 0x3, 12 * s + 10 * ms, 13 * s, &when) == NX_CHORD_NONE);
  CHECK(poll(&c, 0, 13 * s + 10 * ms, 13 * s + 300 * ms, &when) == NX_CHORD_NONE);  // A slip of 0.3 s.
  CHECK(poll(&c, 0x3, 13 * s + 310 * ms, 15 * s, &when) == NX_CHORD_FIRED && when == 14 * s);  // 2 s from the first press.
  CHECK(poll(&c, 0x3, 14 * s + 10 * ms, 15 * s, &when) == NX_CHORD_NONE);  // Fires once until let go.
  CHECK(poll(&c, 0, 15 * s + 10 * ms, 16 * s, &when) == NX_CHORD_NONE);    // (fired: no let-go event)
  CHECK(poll(&c, 0x3, 16 * s + 10 * ms, 16 * s + 10 * ms, &when) == NX_CHORD_DOWN);  // Pressed again: a new count.
  CHECK(poll(&c, 0, 16 * s + 20 * ms, 17 * s, &when) == NX_CHORD_LET_GO && when == 16 * s + 420 * ms);  // Past the slip.
  CHECK(poll(&c, 0x3, 18 * s, 18 * s, &when) == NX_CHORD_DOWN);
  CHECK(poll(&c, 0x3, 18 * s + 10 * ms, 21 * s, &when) == NX_CHORD_FIRED && when == 20 * s);
  NxChord e = {"P+M", 0x3, 2 * s, s / 2, 0, 0, 0, 0};
  CHECK(nx_chord_step(&e, 0x3, 30 * s) == NX_CHORD_DOWN);
  CHECK(nx_chord_step(&e, 0, 30 * s + s / 2) == NX_CHORD_NONE);  // Exactly the slip time: still held.
  CHECK(nx_chord_step(&e, 0, 30 * s + s / 2 + 1) == NX_CHORD_LET_GO);
  NxChord stall = {"P+M", 0x3, 2 * s, s / 2, 0, 0, 0, 0};
  CHECK(nx_chord_step(&stall, 0x3, 40 * s) == NX_CHORD_DOWN);
  CHECK(nx_chord_step(&stall, 0x3, 40 * s + s / 2) == NX_CHORD_NONE);  // A gap of exactly the slip: the count goes on.
  CHECK(nx_chord_step(&stall, 0x3, 43 * s) == NX_CHORD_NONE);  // 2.5 s without a poll: the count starts again here.
  CHECK(poll(&stall, 0x3, 43 * s + 10 * ms, 46 * s, &when) == NX_CHORD_FIRED && when == 45 * s);
  NxChord none = {"none", 0, s, s, 0, 0, 0, 0};
  CHECK(nx_chord_step(&none, ~0ull, 5 * s) == NX_CHORD_NONE);  // An empty mask never fires.
}

// The exit combos as shipped (nx_exit_chords_init), both stepped each poll; the name of the first to fire.
static const char *exits(NxChord *c, uint64_t held, uint64_t from, uint64_t to, uint64_t *when) {
  for (uint64_t t = from; t <= to; t += 10000000ull) {
    for (int i = 0; i < NX_EXIT_CHORDS; i++) {
      if (nx_chord_step(&c[i], held, t) == NX_CHORD_FIRED) return *when = t, c[i].name;
    }
  }
  return *when = to, "";
}

static void exit_combo(void) {
  const uint64_t s = 1000000000ull, ms = 1000000ull, plus = NX_KEY_PLUS, up = NX_KEY_UP;
  uint64_t when;
  NxChord c[NX_EXIT_CHORDS];
  nx_exit_chords_init(c);
  CHECK(!*exits(c, plus, 10 * s, 15 * s, &when));                  // Plus alone.
  CHECK(!*exits(c, up, 16 * s, 21 * s, &when));                    // Up alone.
  CHECK(!*exits(c, plus | NX_KEY_MINUS, 22 * s, 27 * s, &when));   // The Wii's HOME: no exit any more.
  CHECK(!*exits(c, up | NX_KEY_MINUS, 28 * s, 33 * s, &when));
  CHECK(!*exits(c, plus | up, 40 * s, 42 * s - 10 * ms, &when));   // Not yet 2 s.
  CHECK(!*exits(c, 0, 42 * s, 43 * s, &when));                     // Let go: the count is gone.
  CHECK(!*exits(c, plus | up, 44 * s, 46 * s - 10 * ms, &when));
  CHECK(!*exits(c, plus, 46 * s, 47 * s, &when));                  // One of the two let go resets too.
  CHECK(!strcmp(exits(c, plus | up, 50 * s, 55 * s, &when), "Plus + D-pad Up") && when == 52 * s);
  nx_exit_chords_init(c);
  CHECK(!*exits(c, NX_KEY_L | NX_KEY_R | NX_KEY_MINUS, 56 * s, 58 * s, &when));  // Three of the four.
  const uint64_t four = NX_KEY_L | NX_KEY_R | plus | NX_KEY_MINUS;
  CHECK(!strcmp(exits(c, four, 60 * s, 65 * s, &when), "L + R + Plus + Minus") && when == 61 * s);
  uint64_t hidden = 0;
  CHECK(nx_exit_hidden(&hidden, plus) == 0 && nx_exit_hidden(&hidden, up) == 0);    // Alone: the game's.
  CHECK(nx_exit_hidden(&hidden, plus | up | NX_KEY_L) == (plus | up));
  CHECK(nx_exit_hidden(&hidden, plus) == plus);                                     // Up let go first: Plus stays hidden.
  CHECK(nx_exit_hidden(&hidden, 0) == 0 && nx_exit_hidden(&hidden, plus) == 0);     // Pressed anew: the game's.
  CHECK(nx_exit_hidden(&hidden, plus | up) && nx_exit_hidden(&hidden, up) == up);
  CHECK(nx_exit_keys(0, 1, 1) == (plus | up) && nx_exit_keys(0, 1, 0) == plus && nx_exit_keys(0, 0, 1) == up);
  CHECK(nx_exit_keys(NX_KEY_L, 0, 0) == NX_KEY_L);
}

static void fresh_wanted(void) {
  CHECK(nx_remote_fresh_wanted(0, 1) == 1 && nx_remote_fresh_wanted("", 1) == 1);  // The kit launched us: fresh.
  CHECK(nx_remote_fresh_wanted(0, 0) == 0 && nx_remote_fresh_wanted("", 0) == 0);
  CHECK(nx_remote_fresh_wanted("0", 1) == 0 && nx_remote_fresh_wanted("1", 0) == 1);  // A set word wins.
}

static void run_control(void) {
  NxRunControl rc;
  nx_run_control_init(&rc, 90, 0, 30);
  CHECK(nx_run_control_step(&rc, 10, 0) == NX_RC_GO_ON);
  CHECK(nx_run_control_step(&rc, 60, 0) == NX_RC_GO_ON);        // Boot: no picture yet, 90 s allowed.
  CHECK(nx_run_control_step(&rc, 89.9, 0) == NX_RC_GO_ON);
  nx_run_control_init(&rc, 0, 0, 30);
  CHECK(nx_run_control_step(&rc, 90, 0) == NX_END_WATCHDOG);    // A boot that never shows a picture.
  nx_run_control_init(&rc, 90, 0, 30);
  CHECK(nx_run_control_step(&rc, 20, 5) == NX_RC_GO_ON);
  CHECK(nx_run_control_step(&rc, 49, 5) == NX_RC_GO_ON);        // 29 s without a new picture.
  CHECK(nx_run_control_step(&rc, 50, 5) == NX_END_WATCHDOG);
  nx_run_control_init(&rc, 90, 0, 30);
  for (int t = 1; t < 90; t++) CHECK(nx_run_control_step(&rc, t, (unsigned)t * 30) == NX_RC_GO_ON);
  CHECK(nx_run_control_step(&rc, 90, 2700) == NX_END_TIMED);
  nx_run_control_init(&rc, 0, 600, 0);
  CHECK(nx_run_control_step(&rc, 5, 599) == NX_RC_GO_ON && nx_run_control_step(&rc, 6, 600) == NX_END_FRAMES);
  nx_run_control_init(&rc, 0, 0, 0);
  CHECK(nx_run_control_step(&rc, 100000, 0) == NX_RC_GO_ON);   // All off: nothing ever.
  // The mark: measure window then the exit after the mark.
  nx_run_control_init(&rc, 300, 0, 30);
  rc.exit_after_mark_s = 40, rc.measure_from = 10, rc.measure_to = 30;
  CHECK(nx_run_control_step(&rc, 50, 100) == NX_RC_GO_ON);
  rc.mark_at = 50;
  CHECK(nx_run_control_step(&rc, 59, 200) == NX_RC_GO_ON);
  CHECK(nx_run_control_step(&rc, 60, 300) == NX_RC_MEASURE_START);
  CHECK(nx_run_control_step(&rc, 61, 330) == NX_RC_GO_ON);     // Said once.
  CHECK(nx_run_control_step(&rc, 80, 900) == NX_RC_MEASURE_END);
  CHECK(nx_run_control_step(&rc, 89, 1100) == NX_RC_GO_ON);
  CHECK(nx_run_control_step(&rc, 90, 1130) == NX_END_MARK);
  nx_run_control_init(&rc, -5, 0, -1);
  CHECK(rc.exit_after_s == 0 && rc.watchdog_s == 0);
  nx_run_control_init(&rc, 0, 0, 90);
  CHECK(nx_run_control_step(&rc, 89.5, 0) == NX_RC_GO_ON && nx_run_control_step(&rc, 90, 0) == NX_END_WATCHDOG);
  nx_run_control_init(&rc, 0, 0, 0);
  rc.mark_at = 0, rc.exit_after_mark_s = 5;  // A mark right at the start counts.
  CHECK(nx_run_control_step(&rc, 5, 10) == NX_END_MARK);
  nx_run_control_init(&rc, 0, 0, 0);
  rc.mark_at = 1, rc.measure_from = 3, rc.measure_to = 3, rc.exit_after_mark_s = 0;
  CHECK(nx_run_control_step(&rc, 10, 10) == NX_RC_GO_ON);  // An empty window says nothing; no exit after the mark when 0.
  double a, b;
  CHECK(nx_remote_measure_words("10,30", &a, &b) && a == 10 && b == 30);
  CHECK(!nx_remote_measure_words("30,10", &a, &b) && !nx_remote_measure_words("10", &a, &b) && !nx_remote_measure_words("a,b", &a, &b));
  CHECK(nx_remote_measure_words("0,1", &a, &b) && a == 0 && b == 1);
  CHECK(!nx_remote_measure_words("-1,4", &a, &b) && !nx_remote_measure_words("5,5", &a, &b) && !nx_remote_measure_words(",5", &a, &b));
  CHECK(!nx_remote_measure_words("10,30x", &a, &b) && !nx_remote_measure_words(0, &a, &b));
}

static void route_split(void) {
  char start[256], mark[256];
  int n = nx_remote_route_split("3+1.5:press two\n# a comment\n m+1:pad stick 1 0 ;m0+2:press two;\nnot an entry\n95:pad press a\r\n",
                                start, sizeof start, mark, sizeof mark);
  CHECK(n == 4);
  CHECK(!strcmp(start, "3+1.5:press two;95:pad press a"));
  CHECK(!strcmp(mark, "1:pad stick 1 0;0+2:press two"));
  n = nx_remote_route_split("m:press a;m+:press b", start, sizeof start, mark, sizeof mark);
  CHECK(n == 0 && !*start && !*mark);  // A mark entry needs a time.
  char tiny[8];
  n = nx_remote_route_split("1:press two;2:x", tiny, sizeof tiny, mark, sizeof mark);
  CHECK(!strcmp(tiny, "2:x"));  // An entry too long for the room is left out whole.
  char room[12];
  n = nx_remote_route_split("1:press two", room, sizeof room, mark, sizeof mark);
  CHECK(!strcmp(room, "1:press two"));  // Exactly the room it needs.
  n = nx_remote_route_split("\t 2:a\t\r\n#1:b;x;\t#m1:c", start, sizeof start, mark, sizeof mark);
  CHECK(n == 1 && !strcmp(start, "2:a") && !*mark);
  CHECK(nx_remote_route_split(0, start, sizeof start, mark, sizeof mark) == 0);
}

// The file system and the hash, as tables.
static const char *existing[8];
static long long sizes[8];
static int folders[8];
static const char *hash = "0123456789abcdef";
static int fake_size(const char *path, long long *size, int *folder) {
  for (int i = 0; existing[i]; i++) {
    if (!strcmp(existing[i], path)) return *size = sizes[i], *folder = folders[i], 0;
  }
  return -1;
}
static int fake_sha(const char *path, char out[17]) {
  (void)path;
  if (!hash) return -1;
  strcpy(out, hash);
  return 0;
}

static void preflight(void) {
  char why[300];
  existing[0] = "p/disc.cpak", sizes[0] = 1000, folders[0] = 0;
  existing[1] = "p/shaders.dkp", sizes[1] = 500, folders[1] = 0;
  existing[2] = "p/home0/saves", sizes[2] = 0, folders[2] = 1;
  existing[3] = "p/disc/sys", sizes[3] = 0, folders[3] = 1;
  existing[4] = 0;
  NxPreflight p = {"p/disc.cpak", "p/disc/sys", "p/shaders.dkp", "0123456789abcdef", "p/home0", fake_size, fake_sha};
  CHECK(nx_remote_preflight(&p, why, sizeof why) && !strcmp(why, "ok"));
  p.shader_sha = "0123456789abcdee";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "sha"));
  p.shader_sha = "0123456789ABCDEF";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "16 lower-case hex"));
  p.shader_sha = "0123456789abcdef", hash = 0;
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "not readable"));
  hash = "0123456789abcdef", p.shader_sha = 0;
  CHECK(nx_remote_preflight(&p, why, sizeof why));  // No sha asked: not hashed.
  p.disc_pack = "p/missing.cpak";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "disc pack"));
  p.disc_pack = "";  // No pack: the folder must be there.
  CHECK(nx_remote_preflight(&p, why, sizeof why));
  p.disc_folder = "p/nofolder";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "disc folder"));
  p.disc_folder = "p/shaders.dkp";  // A file isn't a folder.
  CHECK(!nx_remote_preflight(&p, why, sizeof why));
  p.disc_pack = "p/disc/sys";  // A folder isn't a pack.
  CHECK(!nx_remote_preflight(&p, why, sizeof why));
  p.disc_pack = "p/disc.cpak", p.shader_pack = "p/none.dkp";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "shader pack"));
  p.shader_pack = 0;
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "NX_WII_SHADER_PACK"));
  p.shader_pack = "p/shaders.dkp", p.shader_sha = "", p.saves_from = "";
  CHECK(nx_remote_preflight(&p, why, sizeof why));  // Empty words: not asked.
  sizes[0] = 0;
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "disc pack"));
  sizes[0] = 1000, p.saves_from = "p";
  existing[4] = "p/saves", sizes[4] = 10, folders[4] = 0, existing[5] = 0;
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "NX_WII_SAVES_FROM"));  // A file named saves isn't the folder.
  existing[4] = 0, p.saves_from = 0;
  sizes[1] = 0, p.shader_pack = "p/shaders.dkp";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "empty"));
  sizes[1] = 500, p.saves_from = "p/nohome";
  CHECK(!nx_remote_preflight(&p, why, sizeof why) && strstr(why, "NX_WII_SAVES_FROM"));
}


// kirbyplay1230: the fresh home's last copy is kept one deep, not cleared.
static int write_file(const char *path, const char *text) {
  FILE *file = fopen(path, "wb");
  if (!file) return -1;
  fputs(text, file);
  return fclose(file);
}
static int file_says(const char *path, const char *text) {
  char got[64] = {0};
  FILE *file = fopen(path, "rb");
  if (!file) return 0;
  size_t n = fread(got, 1, sizeof got - 1, file);
  fclose(file);
  return n == strlen(text) && !memcmp(got, text, n);
}
static void keep_previous(const char *folder) {
  char home[300], prev[320], path[400];
  struct stat info;
  snprintf(home, sizeof home, "%s/fresh-home", folder);
  snprintf(prev, sizeof prev, "%s.prev", home);
  CHECK(nx_remote_keep_previous(home) == 0);  // Nothing there yet.
  CHECK(stat(prev, &info) != 0);
  mkdir(home, 0777);
  snprintf(path, sizeof path, "%s/saves", home);
  mkdir(path, 0777);
  snprintf(path, sizeof path, "%s/saves/play1.bin", home);
  CHECK(write_file(path, "session one") == 0);
  CHECK(nx_remote_keep_previous(home) == 1);
  CHECK(stat(home, &info) != 0);  // Moved, not copied.
  snprintf(path, sizeof path, "%s/saves/play1.bin", prev);
  CHECK(file_says(path, "session one"));
  // The next run's home replaces the older copy: one deep.
  mkdir(home, 0777);
  snprintf(path, sizeof path, "%s/two.txt", home);
  CHECK(write_file(path, "session two") == 0);
  CHECK(nx_remote_keep_previous(home) == 1);
  snprintf(path, sizeof path, "%s/two.txt", prev);
  CHECK(file_says(path, "session two"));
  snprintf(path, sizeof path, "%s/saves/play1.bin", prev);
  CHECK(stat(path, &info) != 0);
  // An older copy that will not go (a locked folder in it): the home is left exactly as it was.
  mkdir(home, 0777);
  snprintf(path, sizeof path, "%s/three.txt", home);
  CHECK(write_file(path, "session three") == 0);
  char locked[400], inside[420];
  snprintf(locked, sizeof locked, "%s/locked", prev);
  mkdir(locked, 0777);
  snprintf(inside, sizeof inside, "%s/f", locked);
  CHECK(write_file(inside, "x") == 0);
  chmod(locked, 0500);
  CHECK(nx_remote_keep_previous(home) == -1);
  CHECK(file_says(path, "session three"));
  chmod(locked, 0700);
  CHECK(nx_remote_keep_previous(home) == 1);
  snprintf(path, sizeof path, "%s/three.txt", prev);
  CHECK(file_says(path, "session three"));
  CHECK(nx_remote_remove_tree(prev) == 0 && stat(prev, &info) != 0);
  CHECK(nx_remote_remove_tree(prev) == 0);  // Already gone.
}

int main(int count, char **arguments) {
  launch_words();
  env_value(count > 1 ? arguments[1] : ".");
  way_home();
  keep_previous(count > 1 ? arguments[1] : ".");
  statuses_and_records();
  chord();
  exit_combo();
  fresh_wanted();
  run_control();
  route_split();
  preflight();
  if (failures) return 1;
  printf("all passed\n");
  return 0;
}
