// SPDX-License-Identifier: MPL-2.0
// Direct level entry: the parts with no console in them (nx_goto_logic.h). kirbygoto, 2026-12-30.
#include "nx_goto_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int word_number(const char *text, long long *out) {
  char *end;
  if (!*text) return 0;
  long long v = strtoll(text, &end, 0);
  if (*end) return 0;
  *out = v;
  return 1;
}

static int all_numbers(char **words, int n, long long *out) {
  for (int i = 0; i < n; i++) {
    if (!word_number(words[i], &out[i])) return 0;
  }
  return 1;
}

int nx_goto_profile_parse(const char *text, NxGotoProfile *p, char *why, size_t size) {
  memset(p, 0, sizeof *p);
  p->level_from = 100;
  if (size) why[0] = 0;
  if (!text) return snprintf(why, size, "no profile in this build"), 0;
  char line[200];
  while (*text) {
    size_t n = strcspn(text, "\n");
    size_t keep = n < sizeof line - 1 ? n : sizeof line - 1;
    memcpy(line, text, keep);
    line[keep] = 0;
    text += n + (text[n] == '\n');
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    char *words[10];
    int count = 0;
    for (char *w = strtok(line, " \t\r"); w && count < 10; w = strtok(0, " \t\r")) words[count++] = w;
    if (!count) continue;
    long long v[9];
    if (!strcmp(words[0], "hook") && count == 3) {
      uint32_t address = (uint32_t)strtoul(words[1], 0, 16);
      uint32_t *slot = !strcmp(words[2], "enter_code") ? &p->enter_code : !strcmp(words[2], "start_config") ? &p->start_config : 0;
      if (!slot) return snprintf(why, size, "unknown hook role %s", words[2]), 0;
      if (*slot) return snprintf(why, size, "hook role %s named twice", words[2]), 0;
      if (!address) return snprintf(why, size, "hook %s at 0", words[2]), 0;
      *slot = address;
    } else if (!strcmp(words[0], "stage_table") && count == 7 && all_numbers(words + 1, 6, v)) {
      if (v[2] <= 0 || v[2] > NX_GOTO_MAX_ROWS || v[3] < 8 || v[4] < 0 || v[5] < 0 || v[4] + 4 > v[3] || v[5] + 4 > v[3])
        return snprintf(why, size, "stage_table out of range"), 0;
      p->sda = (int32_t)v[0], p->table = (uint32_t)v[1], p->count = (uint32_t)v[2], p->stride = (uint32_t)v[3];
      p->code_at = (uint32_t)v[4], p->number_at = (uint32_t)v[5], p->has_table = 1;
    } else if (!strcmp(words[0], "config") && count == 5 && all_numbers(words + 1, 4, v)) {
      if (v[3] < 12 || v[3] > 256 || v[3] % 4) return snprintf(why, size, "config size out of range"), 0;
      for (int i = 0; i < 3; i++) {
        if (v[i] < 0 || v[i] % 4 || v[i] + 4 > v[3]) return snprintf(why, size, "config offset out of range"), 0;
      }
      p->cfg_index = (uint32_t)v[0], p->cfg_number = (uint32_t)v[1], p->cfg_section = (uint32_t)v[2];
      p->cfg_size = (uint32_t)v[3], p->has_config = 1;
    } else if (!strcmp(words[0], "level_from") && count == 2 && all_numbers(words + 1, 1, v) && v[0] >= 0) {
      p->level_from = (uint32_t)v[0];
    } else if (!strcmp(words[0], "skip") || !strcmp(words[0], "boost_stages")) {
      // (kirbysmooth) runtime/smooth_logic.c's lines of the same profile: not this module's.
    } else {
      return snprintf(why, size, "line not understood: %s", words[0]), 0;
    }
  }
  if (!p->enter_code && !p->start_config) return snprintf(why, size, "no enter_code or start_config hook"), 0;
  if (!p->has_table) return snprintf(why, size, "no stage_table"), 0;
  if (p->start_config && !p->has_config) return snprintf(why, size, "start_config without config"), 0;
  return 1;
}

int nx_goto_target_parse(const char *text, size_t length, NxGotoTarget *t) {
  memset(t, 0, sizeof *t);
  while (length && isspace((unsigned char)*text)) text++, length--;
  while (length && isspace((unsigned char)text[length - 1])) length--;
  char buf[40];
  if (!length || length >= sizeof buf) return 0;
  memcpy(buf, text, length);
  buf[length] = 0;
  char *slash = strchr(buf, '/');
  t->section = 1;
  if (slash) {
    *slash = 0;
    const char *s = slash + 1;
    if (!strncmp(s, "section", 7)) s += 7;
    if (!*s || strlen(s) > 3) return 0;
    for (const char *c = s; *c; c++) {
      if (!isdigit((unsigned char)*c)) return 0;
    }
    t->section = (uint32_t)atoi(s);
  }
  if (!strncmp(buf, "stage", 5)) {
    const char *d = buf + 5;
    if (strlen(d) != 3) return 0;
    for (const char *c = d; *c; c++) {
      if (!isdigit((unsigned char)*c)) return 0;
    }
    t->number = (uint32_t)atoi(d);
    return 1;
  }
  if (strlen(buf) != 4) return 0;
  for (int i = 0; i < 4; i++) {
    unsigned char c = (unsigned char)buf[i];
    if (!isupper(c) && !isdigit(c)) return 0;
    t->code = t->code << 8 | c;
  }
  return 1;
}

static const char *list_entry(const char *list, int k, size_t *length) {
  for (int i = 0;; i++) {
    size_t n = strcspn(list, ",");
    if (i == k) return *length = n, list;
    if (!list[n]) return 0;
    list += n + 1;
  }
}

int nx_goto_list_count(const char *list) {
  if (!list) return -1;
  NxGotoTarget t;
  int n = 0;
  size_t length;
  for (const char *e; (e = list_entry(list, n, &length)); n++) {
    if (!nx_goto_target_parse(e, length, &t)) return -1;
  }
  return n;
}

int nx_goto_list_item(const char *list, int k, NxGotoTarget *t) {
  size_t length;
  const char *e = list && k >= 0 ? list_entry(list, k, &length) : 0;
  return e && nx_goto_target_parse(e, length, t);
}

int nx_goto_counter(const char *text) {
  if (!text) return 0;
  char *end;
  long v = strtol(text, &end, 10);
  if (end == text || v < 0 || v > 100000) return 0;
  return (int)v;
}

void nx_goto_mark_part(uint32_t number, char *out, size_t size) { snprintf(out, size, "stage/stage%03u/", number % 1000); }

void nx_goto_describe(const NxGotoTarget *t, uint32_t code, uint32_t number, char *out, size_t size) {
  char c[5] = "----";
  for (int i = 0; i < 4 && code; i++) {
    unsigned char ch = (unsigned char)(code >> (24 - 8 * i));
    c[i] = ch >= ' ' && ch <= '~' ? (char)ch : '?';
  }
  snprintf(out, size, "stage%03u/%u (%s)", number % 1000, t->section, c);
}

int nx_goto_find(const NxGotoProfile *p, NxGotoRead32 read, void *ctx, uint32_t r13, uint32_t code, uint32_t number,
                 NxGotoRow *row) {
  if (!p->has_table || (!code && !number)) return 0;
  int ok = 1;
  uint32_t base = read(ctx, r13 + (uint32_t)p->sda, &ok);
  if (!ok || !base) return 0;
  uint32_t rows = read(ctx, base + p->table, &ok);
  if (!ok || !rows) return 0;
  for (uint32_t i = 0; i < p->count; i++) {
    uint32_t at = rows + i * p->stride;
    uint32_t c = read(ctx, at + p->code_at, &ok);
    if (!ok) return 0;
    uint32_t n = read(ctx, at + p->number_at, &ok);
    if (!ok) return 0;
    if ((code && c == code) || (!code && n == number)) {
      row->index = i, row->code = c, row->number = n;
      return 1;
    }
  }
  return 0;
}

int nx_goto_on_enter_code(NxGotoState *s, const NxGotoProfile *p, int asked_found, const NxGotoRow *asked_row,
                          int want_found) {
  if (s->done || s->swapped) return NX_GOTO_PASS;
  if (!asked_found || asked_row->number < p->level_from) return NX_GOTO_PASS;  // a hub or room: wait for a level
  if (!want_found) {
    s->done = 1;  // nothing to go to: let this level be
    return NX_GOTO_NOT_FOUND;
  }
  s->swapped = 1;
  return NX_GOTO_SWAP_CODE;
}

int nx_goto_on_start_config(NxGotoState *s, const NxGotoProfile *p, uint32_t asked_number, int want_found) {
  if (s->done) return NX_GOTO_PASS;
  if (s->swapped) {  // the start built from the swapped code: ours already
    s->done = 1;
    return NX_GOTO_PASS;
  }
  if (!p->has_config || asked_number < p->level_from) return NX_GOTO_PASS;
  s->done = 1;
  return want_found ? NX_GOTO_REWRITE_CONFIG : NX_GOTO_NOT_FOUND;
}

int nx_goto_config_words(const NxGotoProfile *p, const NxGotoRow *want, uint32_t section, uint32_t *out, int most) {
  int n = (int)(p->cfg_size / 4);
  if (!p->has_config || n > most) return 0;
  memset(out, 0, (size_t)n * sizeof *out);
  out[p->cfg_index / 4] = want->index;
  out[p->cfg_number / 4] = want->number;
  out[p->cfg_section / 4] = section;
  return n;
}
