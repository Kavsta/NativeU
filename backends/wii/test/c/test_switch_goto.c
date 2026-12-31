// Direct level entry's logic (platform/switch/src/nx_goto_logic.c), on synthetic data: no game bytes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../platform/switch/src/nx_goto_logic.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static const char *GOOD =
    "hook 80058428 enter_code\n"
    "hook 8005857C start_config\n"
    "stage_table -0x2388 0x5F8 4 0x30 0 4\n"
    "config 0x10 0x14 0x18 0x20\n"
    "level_from 100\n";

// A small guest memory: r13 = 0x1000, game work at 0x2000, rows at 0x3000 (4 rows of 0x30).
enum { MEM = 0x4000, R13 = 0x10000 };
static uint32_t mem[MEM / 4];
static int reads_fail_at = -1;  // a row number whose words can't be read
static uint32_t fail_address = 1, game_work = 0x2000;
static uint32_t rd(void *ctx, uint32_t a, int *ok) {
  (void)ctx;
  if (a == fail_address) return *ok = 0, 0;
  if (a == R13 - 0x2388) return game_work;
  if (a >= MEM || (a & 3) || (reads_fail_at >= 0 && a >= 0x3000 + 0x30u * (uint32_t)reads_fail_at &&
                              a < 0x3000 + 0x30u * (uint32_t)(reads_fail_at + 1))) return *ok = 0, 0;
  return mem[a / 4];
}
static uint32_t code(const char *s) { return (uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | (uint32_t)s[3]; }
static void table(void) {
  memset(mem, 0, sizeof mem);
  mem[(0x2000 + 0x5F8) / 4] = 0x3000;
  const char *codes[] = {"SN01", "SN11", "SN12", "ROOM"};
  uint32_t numbers[] = {100, 101, 102, 0};
  for (int i = 0; i < 4; i++) {
    mem[(0x3000 + 0x30 * i) / 4] = code(codes[i]);
    mem[(0x3000 + 0x30 * i + 4) / 4] = numbers[i];
  }
}

int main(void) {
  NxGotoProfile p;
  char why[120];
  // ---- the profile ----
  CHECK(nx_goto_profile_parse(GOOD, &p, why, sizeof why));
  CHECK(p.enter_code == 0x80058428u && p.start_config == 0x8005857Cu);
  CHECK(p.sda == -0x2388 && p.table == 0x5F8 && p.count == 4 && p.stride == 0x30 && p.code_at == 0 && p.number_at == 4);
  CHECK(p.cfg_index == 0x10 && p.cfg_number == 0x14 && p.cfg_section == 0x18 && p.cfg_size == 0x20 && p.level_from == 100);
  CHECK(nx_goto_profile_parse("# only a comment\nhook 80058428 enter_code # trailing\nstage_table 8 0 3 16 0 4\nlevel_from 7\n", &p, why, sizeof why));
  CHECK(p.enter_code == 0x80058428u && !p.start_config && p.sda == 8 && p.level_from == 7 && !p.has_config);
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nhook 80000000 enter_cod\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why) && strstr(why, "unknown hook role"));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nhook 80000000 enter_code\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why) && strstr(why, "twice"));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code extra\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 00000000 enter_code\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why));
  // (kirbysmooth) the smoothing module's lines of the same profile are let by, each by its own name; nothing else is.
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nskip 80646850 draw_pass 0\n", &p, why, sizeof why) && p.enter_code == 0x80058428);
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nboost_stages 301 307\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nskipx 80646850 draw_pass\n", &p, why, sizeof why) && strstr(why, "not understood"));
  CHECK(!nx_goto_profile_parse(0, &p, why, sizeof why) && strstr(why, "no profile"));
  CHECK(!nx_goto_profile_parse("stage_table 8 0 3 16 0 4\n", &p, why, sizeof why) && strstr(why, "no enter_code"));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\n", &p, why, sizeof why) && strstr(why, "no stage_table"));
  CHECK(!nx_goto_profile_parse("hook 8005857C start_config\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why) && strstr(why, "without config"));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 0 16 0 4\n", &p, why, sizeof why));    // no rows
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 129 16 0 4\n", &p, why, sizeof why));  // too many
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 128 8 4 0\n", &p, why, sizeof why));    // the most
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 8 5 0\n", &p, why, sizeof why));     // past the row
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 8 0 5\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 7 0 0\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 -4 0\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 -4\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 x 0 4\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0x10 0x14 0x18 0x1E\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0x10 0x14 0x20 0x20\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0x11 0x14 0x18 0x20\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0x10 0x14 0x18 8\n", &p, why, sizeof why));
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0 4 8 12\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nlevel_from -1\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nwhat 1\n", &p, why, sizeof why) && strstr(why, "what"));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nlevel_from x\n", &p, why, sizeof why));
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nlevel_from 0\n", &p, why, sizeof why) && !p.level_from);
  CHECK(!nx_goto_profile_parse("hook 80058428\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nhook 80058428\nstage_table 8 0 3 16 0 4\n", &p, why, sizeof why));
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 128 8 0 4\n", &p, why, sizeof why));
  CHECK(nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0 4 8 256\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0 4 8 260\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0 4 4 8\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 0 4 8 14\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4\nconfig 2 4 8 12\n", &p, why, sizeof why));
  CHECK(!nx_goto_profile_parse("hook 80058428 enter_code\nstage_table 8 0 3 16 0 4 1 2 3 4 5\n", &p, why, sizeof why));
  // ---- targets ----
  NxGotoTarget t;
  CHECK(nx_goto_target_parse("stage102", 8, &t) && t.number == 102 && !t.code && t.section == 1);
  CHECK(nx_goto_target_parse(" stage307/2 ", 12, &t) && t.number == 307 && t.section == 2);
  CHECK(nx_goto_target_parse("stage102/section003", 19, &t) && t.number == 102 && t.section == 3);
  CHECK(nx_goto_target_parse("stage100/0", 10, &t) && t.section == 0);
  CHECK(nx_goto_target_parse("SN12", 4, &t) && t.code == code("SN12") && !t.number && t.section == 1);
  CHECK(nx_goto_target_parse("SB10/4", 6, &t) && t.code == code("SB10") && t.section == 4);
  CHECK(!nx_goto_target_parse("stage1020", 9, &t));
  CHECK(!nx_goto_target_parse("stage10", 7, &t));
  CHECK(!nx_goto_target_parse("stage1x2", 8, &t));
  CHECK(!nx_goto_target_parse("sn12", 4, &t));
  CHECK(!nx_goto_target_parse("SN123", 5, &t));
  CHECK(!nx_goto_target_parse("SN1", 3, &t));
  CHECK(!nx_goto_target_parse("SN12/", 5, &t));
  CHECK(!nx_goto_target_parse("SN12/1234", 9, &t));
  CHECK(!nx_goto_target_parse("SN12/a", 6, &t));
  CHECK(!nx_goto_target_parse("", 0, &t));
  CHECK(!nx_goto_target_parse("   ", 3, &t));
  CHECK(!nx_goto_target_parse("stage102stage102stage102stage102stage102", 40, &t));
  CHECK(nx_goto_target_parse("stage102,stage103", 8, &t) && t.number == 102);  // only `length` is read
  // ---- lists and the counter ----
  CHECK(nx_goto_list_count("stage101") == 1);
  CHECK(nx_goto_list_count("stage101, stage102/2 ,SN12") == 3);
  CHECK(nx_goto_list_count("stage101,,stage102") == -1);
  CHECK(nx_goto_list_count("stage101,") == -1);
  CHECK(nx_goto_list_count("stage101,x") == -1);
  CHECK(nx_goto_list_count("") == -1);
  CHECK(nx_goto_list_count(0) == -1);
  CHECK(nx_goto_list_item("stage101, stage102/2 ,SN12", 0, &t) && t.number == 101 && t.section == 1);
  CHECK(nx_goto_list_item("stage101, stage102/2 ,SN12", 1, &t) && t.number == 102 && t.section == 2);
  CHECK(nx_goto_list_item("stage101, stage102/2 ,SN12", 2, &t) && t.code == code("SN12"));
  CHECK(!nx_goto_list_item("stage101, stage102/2 ,SN12", 3, &t));
  CHECK(!nx_goto_list_item("stage101", -1, &t));
  CHECK(!nx_goto_list_item(0, 0, &t));
  CHECK(nx_goto_counter(0) == 0 && nx_goto_counter("") == 0 && nx_goto_counter("x") == 0 && nx_goto_counter("-3\n") == 0);
  CHECK(nx_goto_counter("7\n") == 7 && nx_goto_counter("100000") == 100000 && nx_goto_counter("100001") == 0);
  char text[48];
  nx_goto_mark_part(102, text, sizeof text);
  CHECK(!strcmp(text, "stage/stage102/"));
  nx_goto_mark_part(7, text, sizeof text);
  CHECK(!strcmp(text, "stage/stage007/"));
  nx_goto_mark_part(999, text, sizeof text);
  CHECK(!strcmp(text, "stage/stage999/"));
  nx_goto_target_parse("stage102/2", 10, &t);
  nx_goto_describe(&t, 0x7E202001u, 999, text, sizeof text);
  CHECK(!strcmp(text, "stage999/2 (~  ?)"));
  nx_goto_describe(&t, 0x1F7F4141u, 1, text, sizeof text);
  CHECK(!strcmp(text, "stage001/2 (??AA)"));
  nx_goto_describe(&t, code("SN12"), 102, text, sizeof text);
  CHECK(!strcmp(text, "stage102/2 (SN12)"));
  nx_goto_describe(&t, 0, 102, text, sizeof text);
  CHECK(!strcmp(text, "stage102/2 (----)"));
  // ---- the table ----
  CHECK(nx_goto_profile_parse(GOOD, &p, why, sizeof why));
  table();
  NxGotoRow row;
  CHECK(nx_goto_find(&p, rd, 0, R13, 0, 102, &row) && row.index == 2 && row.code == code("SN12") && row.number == 102);
  CHECK(nx_goto_find(&p, rd, 0, R13, code("SN11"), 0, &row) && row.index == 1 && row.number == 101);
  CHECK(nx_goto_find(&p, rd, 0, R13, code("ROOM"), 0, &row) && row.index == 3 && row.number == 0);
  CHECK(nx_goto_find(&p, rd, 0, R13, code("SN01"), 999, &row) && row.index == 0);  // the code wins
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 103, &row));
  CHECK(!nx_goto_find(&p, rd, 0, R13, code("SN13"), 0, &row));
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 0, &row));  // nothing asked (number 0 = the ROOM row's: never by number)
  CHECK(!nx_goto_find(&p, rd, 0, R13 + 4, 0, 102, &row));  // the game work not readable
  mem[(0x2000 + 0x5F8) / 4] = 0;
  mem[0x60 / 4] = code("SN12"), mem[0x64 / 4] = 102;  // what a table at 0 would hold: never read
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));  // no table yet
  table();
  reads_fail_at = 1;
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));  // a row not readable
  CHECK(nx_goto_find(&p, rd, 0, R13, 0, 100, &row) && row.index == 0);
  reads_fail_at = -1;
  game_work = 0;
  mem[0x5F8 / 4] = 0x3000;  // what a game work at 0 would point to: never read
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));  // no game work yet
  game_work = 0x2000;
  fail_address = 0x2000 + 0x5F8;
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));  // its table word not readable
  fail_address = 0x3000 + 4;
  CHECK(!nx_goto_find(&p, rd, 0, R13, code("SN11"), 0, &row));  // row 0's number not readable
  fail_address = 1;
  p.code_at = 4, p.number_at = 0;  // swapped fields: the code is read at +CODE
  CHECK(!nx_goto_find(&p, rd, 0, R13, code("SN11"), 0, &row));
  CHECK(nx_goto_find(&p, rd, 0, R13, 101, 0, &row) && row.index == 1 && row.number == code("SN11"));
  p.code_at = 0, p.number_at = 4;
  p.count = 2;
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));  // past COUNT rows: not looked at
  p.count = 4;
  p.has_table = 0;
  CHECK(!nx_goto_find(&p, rd, 0, R13, 0, 102, &row));
  p.has_table = 1;
  // ---- the hooks' decisions ----
  NxGotoState s = {0};
  NxGotoRow room = {3, code("ROOM"), 0}, first = {0, code("SN01"), 100};
  CHECK(nx_goto_on_enter_code(&s, &p, 1, &room, 1) == NX_GOTO_PASS && !s.done && !s.swapped);  // a hub: wait
  CHECK(nx_goto_on_enter_code(&s, &p, 0, &first, 1) == NX_GOTO_PASS && !s.done);  // not in the table: wait
  CHECK(nx_goto_on_start_config(&s, &p, 0, 1) == NX_GOTO_PASS && !s.done);        // the hub's start
  CHECK(nx_goto_on_enter_code(&s, &p, 1, &first, 1) == NX_GOTO_SWAP_CODE && s.swapped && !s.done);
  CHECK(nx_goto_on_enter_code(&s, &p, 1, &first, 1) == NX_GOTO_PASS);              // once
  CHECK(nx_goto_on_start_config(&s, &p, 102, 1) == NX_GOTO_PASS && s.done);        // its own start: logged only
  CHECK(nx_goto_on_start_config(&s, &p, 101, 1) == NX_GOTO_PASS);                  // later starts: the game's
  CHECK(nx_goto_on_enter_code(&s, &p, 1, &first, 1) == NX_GOTO_PASS);
  memset(&s, 0, sizeof s);
  CHECK(nx_goto_on_enter_code(&s, &p, 1, &first, 0) == NX_GOTO_NOT_FOUND && s.done);  // target unknown: give up
  CHECK(nx_goto_on_start_config(&s, &p, 100, 1) == NX_GOTO_PASS);
  memset(&s, 0, sizeof s);
  CHECK(nx_goto_on_start_config(&s, &p, 99, 1) == NX_GOTO_PASS && !s.done);   // below level_from
  CHECK(nx_goto_on_start_config(&s, &p, 100, 1) == NX_GOTO_REWRITE_CONFIG && s.done);  // no enter_code seen: rewrite
  CHECK(nx_goto_on_start_config(&s, &p, 100, 1) == NX_GOTO_PASS);
  memset(&s, 0, sizeof s);
  CHECK(nx_goto_on_start_config(&s, &p, 100, 0) == NX_GOTO_NOT_FOUND && s.done);
  memset(&s, 0, sizeof s);
  p.has_config = 0;
  CHECK(nx_goto_on_start_config(&s, &p, 100, 1) == NX_GOTO_PASS && !s.done);
  p.has_config = 1;
  // ---- the config ----
  uint32_t words[16];
  for (int i = 0; i < 16; i++) words[i] = 0xEEEEEEEEu;
  NxGotoRow want = {2, code("SN12"), 102};
  CHECK(nx_goto_config_words(&p, &want, 3, words, 16) == 8);
  CHECK(words[0] == 0 && words[1] == 0 && words[2] == 0 && words[3] == 0 && words[4] == 2 && words[5] == 102 &&
        words[6] == 3 && words[7] == 0 && words[8] == 0xEEEEEEEEu);
  CHECK(nx_goto_config_words(&p, &want, 3, words, 7) == 0);
  CHECK(nx_goto_config_words(&p, &want, 3, words, 8) == 8);
  p.has_config = 0;
  CHECK(nx_goto_config_words(&p, &want, 3, words, 16) == 0);
  puts("goto logic ok");
  return 0;
}
