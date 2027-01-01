// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Direct level entry on desktop hosts (kirbymac-parity, 2026-12-31): the Switch's NX_WII_GOTO_STAGE
// (platform/switch/src/nx_goto_nx.c) for the Mac/Linux/Windows console, so a host before/after can start in a busy level
// or a boss without a save there. Same title profile (configs/<title>/goto.txt, built in by --entry-hooks), same logic
// (nx_goto_logic.c, host-tested), default off.
//
// WII_RECOMP_GOTO_STAGE=<stage> (or NX_WII_GOTO_STAGE): the first LEVEL the game starts in this run becomes <stage>
// (stageNNN, stageNNN/S or the game's 4-character code). Only the game's own start path is used: its stage code /
// section (or the start config) are swapped at the entry of the function. No list, counter or timed exit here: the
// caller's run script ends the run.
#if defined(WII_RECOMP_DEV) && !defined(__SWITCH__)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "goto_host.h"
#include "title.h"

#include "../../platform/switch/src/nx_goto_logic.c"

static NxGotoProfile profile;
static NxGotoTarget want;
static NxGotoState state;
static int table_said;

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

// The table's size once: the evidence that the profile reads what it should.
static void say_table(uint32_t r13) {
  if (table_said) return;
  int ok = 1;
  uint32_t base = read32(0, r13 + (uint32_t)profile.sda, &ok);
  uint32_t rows = ok && base ? read32(0, base + profile.table, &ok) : 0;
  if (!ok || !rows) return;
  table_said = 1;
  fprintf(stderr, "[goto] stage table at %08x, %u rows\n", rows, profile.count);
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
      fprintf(stderr, "[goto] enter_code %08x: the game asked %s (stage%03u) section %u -> %s (stage%03u) section %u\n",
              address, asked_c, asked.number, section, to_c, to.number, want.section);
      c->r[3] = to.code;
      c->r[4] = want.section;
    } else if (what == NX_GOTO_NOT_FOUND) {
      fprintf(stderr, "[goto] enter_code: %s is not in the game's stage table: the game's own %s goes on\n", want_text,
              asked_c);
    }
  } else if (address == profile.start_config) {
    uint32_t config = c->r[3];
    int ok = 1;
    uint32_t number = read32(0, config + profile.cfg_number, &ok);
    if (!config || !ok) return;
    int what = nx_goto_on_start_config(&state, &profile, number, to_found);
    fprintf(stderr, "[goto] start_config %08x: stage%03u%s\n", address, number,
            what == NX_GOTO_REWRITE_CONFIG ? " -> rewritten" : what == NX_GOTO_NOT_FOUND ? " (target not found)" : "");
    if (what == NX_GOTO_REWRITE_CONFIG) {
      uint32_t words[64];
      int n = nx_goto_config_words(&profile, &to, want.section, words, 64);
      for (int i = 0; i < n; i++) {
        uint8_t *h = host(config + 4 * (uint32_t)i);
        if (!h) return;
        uint32_t v = __builtin_bswap32(words[i]);
        memcpy(h, &v, 4);
      }
      fprintf(stderr, "[goto] start config now index %u stage%03u section %u: %s\n", to.index, to.number, want.section,
              want_text);
    }
  }
}

int goto_host_start(void) {
  const char *stage = getenv("WII_RECOMP_GOTO_STAGE");
  if (!stage || !*stage) stage = getenv("NX_WII_GOTO_STAGE");
  if (!stage || !*stage) return 0;
  void (*volatile *hook_at)(Cpu *, uint32_t) = title_symbol("wii_entry_hook");
  const char *text = title_symbol("wii_entry_hook_profile");
  char why[120];
  if (!hook_at || !text || !nx_goto_profile_parse(text, &profile, why, sizeof why)) {
    fprintf(stderr, "[goto] refused: %s\n", !text ? "this title was translated without entry hooks (--entry-hooks)"
                                            : !hook_at ? "this title doesn't export wii_entry_hook (translated before 12-31)"
                                                       : why);
    return 0;
  }
  if (!nx_goto_target_parse(stage, strlen(stage), &want)) {
    fprintf(stderr, "[goto] refused: GOTO_STAGE=%s (want stageNNN, stageNNN/S, or a 4-character code)\n", stage);
    return 0;
  }
  char text_want[48];
  nx_goto_describe(&want, want.code, want.number, text_want, sizeof text_want);
  *hook_at = hook;
  fprintf(stderr, "[goto] on: the first level started becomes %s; hooks enter_code %08x start_config %08x\n", text_want,
          profile.enter_code, profile.start_config);
  return 1;
}
#else
typedef int goto_host_left_out;  // a release build, or the Switch (nx_goto_nx.c)
#endif
