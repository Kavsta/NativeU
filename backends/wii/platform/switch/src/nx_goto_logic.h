// SPDX-License-Identifier: MPL-2.0
// Direct level entry for shader harvests (kirbygoto, 2026-12-30): dev builds only (nx_dev.h words), default off.
//
// NX_WII_GOTO_STAGE=<stage>        the first LEVEL the game starts in this run is <stage> instead (the pristine save's
//                                  first level, or whatever the player picks): the game's own start path, only its
//                                  stage code / section (or start config) swapped at the entry of the function.
// NX_WII_GOTO_LIST=<stage>,<stage>,...  one per run: the run takes entry k of the counter file NX_WII_GOTO_NEXT
//                                  (default NX_WII_ROOT/goto-next.txt, "k\n") and writes k+1 at once; k past the end:
//                                  "[goto] list done", the run leaves at once.
// NX_WII_GOTO_SECONDS=<s>          leave <s> s after the first disc read under stage/stageNNN/ (the mark; also sets
//                                  NX_WII_MARK_FILE / NX_WII_EXIT_AFTER_MARK_S when those are not set).
// <stage>: stageNNN, stageNNN/S (section S, default 1), or the game's 4-character code (SN12, SN12/2).
//
// The guest side is a title profile (configs/<title>/goto.txt) the translator builds in (translate/entryhooks.py):
//   hook ADDR enter_code     a function entered with r3 = a stage code, r4 = the section: both swapped
//   hook ADDR start_config   a function entered with r3 = the start config (index, number, section words at the
//                            offsets below): logged; rewritten when no enter_code was seen and it starts a level
//   stage_table SDA TABLE COUNT STRIDE CODE NUMBER   the game's stage table: base = word at r13+SDA, rows = word at
//                            base+TABLE, COUNT rows of STRIDE bytes, the code word at +CODE, the stage number at +NUMBER
//   config INDEX NUMBER SECTION SIZE   start config word offsets and its size (the rest written as 0)
//   level_from N             a stage number >= N is a level (lower: hubs, rooms): only levels are replaced
// Host-tested (test/c/test_switch_goto.c); the console side is nx_goto_nx.c.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define NX_GOTO_MAX_ROWS 128

typedef struct {
  uint32_t enter_code, start_config;  // 0: none
  int32_t sda;
  uint32_t table, count, stride, code_at, number_at;
  uint32_t cfg_index, cfg_number, cfg_section, cfg_size;
  uint32_t level_from;
  int has_table, has_config;
} NxGotoProfile;
// 1 when usable (at least one hook and the stage table; start_config needs `config`). why: the first problem.
int nx_goto_profile_parse(const char *text, NxGotoProfile *p, char *why, size_t size);

typedef struct {
  uint32_t code;    // 4 characters big-endian, 0 when given by number
  uint32_t number;  // 0 when given by code
  uint32_t section;
} NxGotoTarget;
// "stage102", "stage102/2", "SN12", "SN12/3" (surrounding blanks allowed). 1 when valid.
int nx_goto_target_parse(const char *text, size_t length, NxGotoTarget *t);
// The entries of a ','-list (blanks around entries allowed, empty entries refused): count, or -1 when one is bad.
int nx_goto_list_count(const char *list);
int nx_goto_list_item(const char *list, int k, NxGotoTarget *t);  // 1 when entry k exists and is valid
// The counter file's text -> k (0 for none / not a number).
int nx_goto_counter(const char *text);
// "stage/stageNNN/" for the mark (out >= 16 bytes).
void nx_goto_mark_part(uint32_t number, char *out, size_t size);
// The target as text, "stage102/1 (SN12)".
void nx_goto_describe(const NxGotoTarget *t, uint32_t code, uint32_t number, char *out, size_t size);

// Guest reads: 0 when the address is not readable (then *ok = 0).
typedef uint32_t (*NxGotoRead32)(void *ctx, uint32_t address, int *ok);
typedef struct {
  uint32_t index, code, number;
} NxGotoRow;
// The row of the table for a target (by code or number); 1 when found. r13: the game's small-data base.
int nx_goto_find(const NxGotoProfile *p, NxGotoRead32 read, void *ctx, uint32_t r13, uint32_t code, uint32_t number,
                 NxGotoRow *row);

// What a hook does. state: kept by the caller between calls.
typedef struct {
  int done;      // the swap happened (or the start it was for went by): pass every later call through
  int swapped;   // an enter_code swap was made: the next start_config is its own, logged only
} NxGotoState;
enum { NX_GOTO_PASS, NX_GOTO_SWAP_CODE, NX_GOTO_REWRITE_CONFIG, NX_GOTO_NOT_FOUND };
// enter_code: the game asked `asked_code` (its row, if any, in asked_row/asked_found). -> PASS or SWAP_CODE
// (then r3 = want.code, r4 = section).
int nx_goto_on_enter_code(NxGotoState *s, const NxGotoProfile *p, int asked_found, const NxGotoRow *asked_row,
                          int want_found);
// start_config: the config's number word. -> PASS or REWRITE_CONFIG (then nx_goto_config_words).
int nx_goto_on_start_config(NxGotoState *s, const NxGotoProfile *p, uint32_t asked_number, int want_found);
// The config as the game's own "start by code" builds it: SIZE bytes of 0, then index, number, section.
// out: cfg_size / 4 words (big-endian values as numbers; the caller writes them).
int nx_goto_config_words(const NxGotoProfile *p, const NxGotoRow *want, uint32_t section, uint32_t *out, int most);

// ---- the console side (nx_goto_nx.c), from nx_remote_start after the env file ----
// 1 when a goto is on (the hook is set); mark: "stage/stageNNN/" for the level mark (empty when given by code);
// seconds: NX_WII_GOTO_SECONDS (0: none); list_done: the list is used up, the run should leave at once.
int nx_goto_start(char *mark, size_t mark_size, double *seconds, int *list_done);
