// SPDX-License-Identifier: MPL-2.0
// Direct level entry, the console side (nx_goto_logic.h): the dev words, the list counter, the entry hook.
// kirbygoto, 2026-12-30. Dev builds only: in a release build nx_wii_dev_word reads nothing and this sets nothing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../recomp/runtime/cpu.h"
#include "nx_dev.h"
#include "nx_goto_logic.h"
#include "nx_remote.h"
#include "nx_wii.h"

#ifndef NX_WII_ROOT
#define NX_WII_ROOT "sdmc:/wii_recomp"
#endif

// From the title's last glue part when it was translated with --entry-hooks (translate/entryhooks.py).
extern void (*volatile wii_entry_hook)(Cpu *c, uint32_t address) __attribute__((weak));
extern const char wii_entry_hook_profile[] __attribute__((weak));

static NxGotoProfile profile;
static NxGotoTarget want;
static NxGotoState state;
static int table_said, table_late_said;

static uint32_t read32(void *ctx, uint32_t address, int *ok) {
  (void)ctx;
  uint8_t *h = (address & 3) ? 0 : host(address);
  if (!h || !host(address + 3)) return *ok = 0, 0;
  uint32_t v;
  memcpy(&v, h, 4);
  return __builtin_bswap32(v);
}

static void code_text(uint32_t code, char out[5]) {
  for (int i = 0; i < 4; i++) {
    unsigned char ch = (unsigned char)(code >> (24 - 8 * i));
    out[i] = ch >= ' ' && ch <= '~' ? (char)ch : '?';
  }
  out[4] = 0;
}

// The game's table, once: the evidence that the profile reads what it should.
static void say_table(uint32_t r13) {
  if (table_said) return;
  char line[200] = "";
  int ok = 1;
  uint32_t base = read32(0, r13 + (uint32_t)profile.sda, &ok);
  uint32_t rows = ok && base ? read32(0, base + profile.table, &ok) : 0;
  if (!ok || !rows) {
    if (!table_late_said) nx_wii_log("[goto] stage table not readable yet (game work %08x)", base);
    table_late_said = 1;
    return;
  }
  table_said = 1;
  for (uint32_t i = 0; i < profile.count; i++) {
    char c[5];
    code_text(read32(0, rows + i * profile.stride + profile.code_at, &ok), c);
    uint32_t n = read32(0, rows + i * profile.stride + profile.number_at, &ok);
    size_t used = strlen(line);
    snprintf(line + used, sizeof line - used, " %u:%s=%u", i, c, n);
    if (strlen(line) > 150 || i + 1 == profile.count) {
      nx_wii_log("[goto] table at %08x:%s", rows, line);
      line[0] = 0;
    }
  }
}

static void hook(Cpu *c, uint32_t address) {
  if (state.done) return;
  // (kirby3p) other modules' entries arrive here too (--entry-hooks-extra), some many times a frame.
  if (address != profile.enter_code && address != profile.start_config) return;
  uint32_t r13 = c->r[13];
  say_table(r13);
  NxGotoRow to, asked;
  int to_found = nx_goto_find(&profile, read32, 0, r13, want.code, want.number, &to);
  char want_text[48], asked_c[5], to_c[5];
  nx_goto_describe(&want, to_found ? to.code : want.code, to_found ? to.number : want.number, want_text, sizeof want_text);
  if (address == profile.enter_code) {
    uint32_t code = c->r[3], section = c->r[4];
    int asked_found = nx_goto_find(&profile, read32, 0, r13, code, 0, &asked);
    code_text(code, asked_c);
    int what = nx_goto_on_enter_code(&state, &profile, asked_found, &asked, to_found);
    if (what == NX_GOTO_SWAP_CODE) {
      code_text(to.code, to_c);
      nx_wii_log("[goto] enter_code %08x: the game asked %s (stage%03u) section %u -> %s (stage%03u) section %u", address,
                 asked_c, asked.number, section, to_c, to.number, want.section);
      c->r[3] = to.code;
      c->r[4] = want.section;
    } else if (what == NX_GOTO_NOT_FOUND) {
      nx_wii_log("[goto] enter_code: %s is not in the game's stage table: the game's own %s goes on", want_text, asked_c);
      nx_remote_leave(NX_END_TIMED, 0, "goto target not in the stage table");
    } else {
      nx_wii_log("[goto] enter_code %08x: %s section %u (%s), not swapped", address, asked_c, section,
                 asked_found ? "not a level" : "not in the table");
    }
  } else if (address == profile.start_config) {
    uint32_t config = c->r[3];
    int ok = 1;
    uint32_t index = read32(0, config + profile.cfg_index, &ok), number = read32(0, config + profile.cfg_number, &ok),
             section = read32(0, config + profile.cfg_section, &ok);
    if (!config || !ok) return;
    int what = nx_goto_on_start_config(&state, &profile, number, to_found);
    nx_wii_log("[goto] start_config %08x: index %u stage%03u section %u%s", address, index, number, section,
               what == NX_GOTO_REWRITE_CONFIG ? " -> rewritten" : what == NX_GOTO_NOT_FOUND ? " (target not found)" : "");
    if (what == NX_GOTO_NOT_FOUND) nx_remote_leave(NX_END_TIMED, 0, "goto target not in the stage table");
    if (what == NX_GOTO_REWRITE_CONFIG) {
      uint32_t words[64];
      int n = nx_goto_config_words(&profile, &to, want.section, words, 64);
      for (int i = 0; i < n; i++) {
        uint8_t *h = host(config + 4 * (uint32_t)i);
        if (!h) return;
        uint32_t v = __builtin_bswap32(words[i]);
        memcpy(h, &v, 4);
      }
      nx_wii_log("[goto] start config now index %u stage%03u section %u: %s", to.index, to.number, want.section, want_text);
    }
  }
}

static int counter_take(const char *path, int count, int *k) {
  char text[32] = "";
  FILE *f = fopen(path, "rb");
  if (f) {
    size_t n = fread(text, 1, sizeof text - 1, f);
    text[n] = 0;
    fclose(f);
  }
  *k = nx_goto_counter(text);
  if (*k >= count) return 0;
  f = fopen(path, "wb");
  if (f) {
    int ok = fprintf(f, "%d\n", *k + 1) > 0;
    if (!fclose(f) && ok) return 1;
  }
  nx_wii_log("[goto] %s: can't write the counter: no goto (the next run would take entry %d again)", path, *k);
  return -1;
}

int nx_goto_start(char *mark, size_t mark_size, double *seconds, int *list_done) {
  *seconds = 0, *list_done = 0;
  if (mark_size) mark[0] = 0;
  const char *stage = nx_wii_dev_word("NX_WII_GOTO_STAGE"), *list = nx_wii_dev_word("NX_WII_GOTO_LIST");
  if (!stage && !list) return 0;
  char why[120];
  if (!&wii_entry_hook || !wii_entry_hook_profile ||
      !nx_goto_profile_parse(wii_entry_hook_profile, &profile, why, sizeof why)) {
    nx_wii_log("[goto] refused: %s", !&wii_entry_hook || !wii_entry_hook_profile
                                         ? "this build was translated without entry hooks (--entry-hooks configs/<title>/goto.txt)"
                                         : why);
    return 0;
  }
  if (stage && list) nx_wii_log("[goto] NX_WII_GOTO_STAGE and NX_WII_GOTO_LIST both set: the list is used");
  if (list) {
    int count = nx_goto_list_count(list), k = 0;
    const char *path = nx_wii_dev_word("NX_WII_GOTO_NEXT") ?: NX_WII_ROOT "/goto-next.txt";
    if (count <= 0) return nx_wii_log("[goto] refused: NX_WII_GOTO_LIST=%s (want stageNNN[/S] or a code, ','-joined)", list), 0;
    int took = counter_take(path, count, &k);
    if (took < 0) return 0;
    if (!took) {
      nx_wii_log("[goto] list done (%d entries, counter %s at %d): the run leaves", count, path, k);
      *list_done = 1;
      return 0;
    }
    nx_goto_list_item(list, k, &want);
    nx_wii_log("[goto] list entry %d of %d (counter %s now %d)", k + 1, count, path, k + 1);
  } else if (!nx_goto_target_parse(stage, strlen(stage), &want)) {
    return nx_wii_log("[goto] refused: NX_WII_GOTO_STAGE=%s (want stageNNN, stageNNN/S, or a 4-character code)", stage), 0;
  }
  const char *s = nx_wii_dev_word("NX_WII_GOTO_SECONDS");
  *seconds = s ? atof(s) : 0;
  if (*seconds > 0 && !want.number)  // the mark is the stage's folder: only known from a number
    return nx_wii_log("[goto] refused: NX_WII_GOTO_SECONDS with a code target: give stageNNN"), *seconds = 0, 0;
  char text[48];
  nx_goto_describe(&want, want.code, want.number, text, sizeof text);
  if (want.number) nx_goto_mark_part(want.number, mark, mark_size);  // by code: the number is known in game only
  wii_entry_hook = hook;
  nx_wii_log("[goto] on: the first level started becomes %s; hooks enter_code %08x start_config %08x; leave %.0f s after "
             "the mark %s", text, profile.enter_code, profile.start_config, *seconds, mark_size && mark[0] ? mark : "(none: by code)");
  return 1;
}
