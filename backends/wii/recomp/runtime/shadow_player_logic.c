// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A shadow player's profile and decisions: see shadow_player_logic.h.
#include "shadow_player_logic.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NAME_SDA, NAME_ARG, FIRST_FREE_NAME };

// ---- expressions ----

typedef struct {
  const SpState *state;
  const SpSpec *spec;
  const SpMachine *machine;  // 0: only the form is checked
  uint32_t arg;
  const char *at;
  int depth;
} Reader;

static int name_index(const SpSpec *spec, const char *name, size_t length) {
  for (int i = 0; i < spec->name_count; i++) {
    if (strlen(spec->names[i]) == length && !memcmp(spec->names[i], name, length)) return i;
  }
  return -1;
}

static int read_sum(Reader *r, uint32_t *value);

static int read_term(Reader *r, uint32_t *value) {
  if (*r->at == '[') {
    r->at++;
    if (++r->depth > 6) return 0;
    uint32_t address;
    if (!read_sum(r, &address) || *r->at != ']') return 0;
    r->at++;
    r->depth--;
    int bytes = 4;
    if (*r->at == 'b') bytes = 1, r->at++;
    else if (*r->at == 'h') bytes = 2, r->at++;
    if (!r->machine) return *value = 0, 1;
    return r->machine->read(r->machine->context, address, bytes, value);
  }
  if (isdigit((unsigned char)*r->at)) {
    char *end;
    unsigned long long number = strtoull(r->at, &end, 0);
    if (end == r->at || number > 0xffffffffull) return 0;
    r->at = end;
    *value = (uint32_t)number;
    return 1;
  }
  if (isalpha((unsigned char)*r->at) || *r->at == '_') {
    const char *start = r->at;
    while (isalnum((unsigned char)*r->at) || *r->at == '_') r->at++;
    int index = name_index(r->spec, start, (size_t)(r->at - start));
    if (index < 0) return 0;
    if (!r->machine) return *value = 0, 1;
    if (index == NAME_SDA) return *value = r->machine->reg(r->machine->context, r->spec->sda), 1;
    if (index == NAME_ARG) return *value = r->arg, 1;
    if (!r->state->known[index]) return 0;
    *value = r->state->values[index];
    return 1;
  }
  return 0;
}

static int read_sum(Reader *r, uint32_t *value) {
  if (!read_term(r, value)) return 0;
  while (*r->at == '+' || *r->at == '-') {
    char sign = *r->at++;
    uint32_t more;
    if (!read_term(r, &more)) return 0;
    *value = sign == '+' ? *value + more : *value - more;
  }
  return 1;
}

static int evaluate(const SpState *state, const SpSpec *spec, const SpMachine *machine, const char *text, uint32_t arg, uint32_t *value) {
  Reader r = {state, spec, machine, arg, text, 0};
  uint32_t got = 0;
  if (!*text || !read_sum(&r, &got) || *r.at) return 0;
  if (value) *value = got;
  return 1;
}

int sp_evaluate(const SpState *state, const SpSpec *spec, const SpMachine *machine, const char *expression, uint32_t arg, uint32_t *value) {
  return evaluate(state, spec, machine, expression, arg, value);
}

static int holds(const SpState *state, const SpSpec *spec, const SpMachine *machine, const SpCondition *c, uint32_t arg, int *ok) {
  uint32_t a, b;
  if (!evaluate(state, spec, machine, c->a.text, arg, &a) || !evaluate(state, spec, machine, c->b.text, arg, &b)) return *ok = 0, 0;
  switch (c->op) {
    case SP_EQ: return a == b;
    case SP_NE: return a != b;
    case SP_LT: return a < b;
    case SP_GT: return a > b;
    case SP_LE: return a <= b;
    default: return a >= b;
  }
}

// ---- the profile ----

static int fail(char *why, size_t size, const char *format, const char *detail) {
  if (size) snprintf(why, size, format, detail);
  return 0;
}

static int number(const char *word, long low, long high, long *value) {
  char *end;
  long v = strtol(word, &end, 0);
  if (end == word || *end || v < low || v > high) return 0;
  *value = v;
  return 1;
}

static int real(const char *word, float *value) {
  char *end;
  double v = strtod(word, &end);
  if (end == word || *end || !isfinite(v)) return 0;
  *value = (float)v;
  return 1;
}

static int take_expression(const SpSpec *spec, const char *word, SpExpr *out) {
  if (strlen(word) >= SP_EXPR_CHARS || !evaluate(0, spec, 0, word, 0, 0)) return 0;
  snprintf(out->text, sizeof out->text, "%s", word);
  return 1;
}

// Whether an expression names `arg` (r3 at the hook): the side rule and the place retry run with none.
static int names_arg(const char *text) {
  for (const char *c = text; *c;) {
    if (isalpha((unsigned char)*c) || *c == '_') {
      const char *start = c;
      while (isalnum((unsigned char)*c) || *c == '_') c++;
      if (c - start == 3 && !strncmp(start, "arg", 3)) return 1;
    } else if (isdigit((unsigned char)*c)) {
      while (isalnum((unsigned char)*c)) c++;  // 0x80000108: no name inside a number
    } else {
      c++;
    }
  }
  return 0;
}

static int add_name(SpSpec *spec, const char *word) {
  size_t length = strlen(word);
  if (!length || length >= SP_NAME_CHARS || spec->name_count >= SP_NAMES || !(isalpha((unsigned char)word[0]) || word[0] == '_')) return -1;
  for (size_t i = 0; i < length; i++) {
    if (!isalnum((unsigned char)word[i]) && word[i] != '_') return -1;
  }
  int index = name_index(spec, word, length);
  if (index >= 0) return index < FIRST_FREE_NAME ? -1 : index;
  memcpy(spec->names[spec->name_count], word, length + 1);
  return spec->name_count++;
}

static int take_op(const char *word, SpOp *op) {
  static const char *const words[] = {"==", "!=", "<", ">", "<=", ">="};
  for (int i = 0; i < 6; i++) {
    if (!strcmp(word, words[i])) return *op = (SpOp)i, 1;
  }
  return 0;
}

static int take_condition(const SpSpec *spec, char **words, SpCondition *c) {
  return take_expression(spec, words[0], &c->a) && take_op(words[1], &c->op) && take_expression(spec, words[2], &c->b);
}

static int take_width(const char *word, int *width) {
  if (!strcmp(word, "b")) return *width = 1, 1;
  if (!strcmp(word, "h")) return *width = 2, 1;
  if (!strcmp(word, "w")) return *width = 4, 1;
  return 0;
}

static int take_step(SpSpec *spec, SpList list, char **words, int count, char *why, size_t size) {
  if (spec->step_count >= SP_STEPS) return fail(why, size, "too many steps%s", "");
  SpStep *step = &spec->steps[spec->step_count];
  memset(step, 0, sizeof *step);
  step->list = list;
  step->result = -1;
  if (count >= 5 && !strcmp(words[0], "if")) {
    if (!take_condition(spec, words + 1, &step->guard)) return fail(why, size, "step: bad `if A OP B`: %s", words[1]);
    step->guarded = 1;
    words += 4, count -= 4;
  }
  if (count < 2) return fail(why, size, "step: nothing to do%s", "");
  const char *kind = words[0];
  words++, count--;
  if (!strcmp(kind, "set")) {
    if (count != 4 || !take_width(words[0], &step->width) || strcmp(words[2], "=") || !take_expression(spec, words[1], &step->target) ||
        !take_expression(spec, words[3], &step->value))
      return fail(why, size, "step: want `set b|h|w ADDR = VALUE`: %s", words[0]);
    step->kind = SP_STEP_SET;
  } else if (!strcmp(kind, "call") || !strcmp(kind, "vcall")) {
    step->kind = !strcmp(kind, "call") ? SP_STEP_CALL : SP_STEP_VCALL;
    const char *result = 0;
    if (count >= 3 && !strcmp(words[1], "=")) result = words[0], words += 2, count -= 2;
    int fixed = step->kind == SP_STEP_CALL ? 1 : 2;
    if (count < fixed || count - fixed > SP_ARGUMENTS - (step->kind == SP_STEP_VCALL)) return fail(why, size, "step: %s: wrong number of words", kind);
    if (!take_expression(spec, words[0], &step->target)) return fail(why, size, "step: bad expression %s", words[0]);
    if (step->kind == SP_STEP_VCALL && !take_expression(spec, words[1], &step->value)) return fail(why, size, "step: bad slot %s", words[1]);
    for (int i = fixed; i < count; i++) {
      if (!take_expression(spec, words[i], &step->arguments[step->count++])) return fail(why, size, "step: bad argument %s", words[i]);
    }
    // The result's name exists from here on, not inside this step's own words.
    if (result && (step->result = add_name(spec, result)) < 0) return fail(why, size, "step: bad result name %s", result);
  } else if (!strcmp(kind, "place")) {
    if (count != 2 || !take_expression(spec, words[0], &step->target) || !take_expression(spec, words[1], &step->value) ||
        names_arg(words[0]) || names_arg(words[1]))
      return fail(why, size, "step: want `place FUNCTION OBJECT` (no `arg`: a retry has none)%s", "");
    if (list != SP_LIST_SPAWN && list != SP_LIST_LEASH && list != SP_LIST_UPDATE)
      return fail(why, size, "step: place only in the spawn, leash or update list%s", "");
    step->kind = SP_STEP_PLACE;
  } else {
    return fail(why, size, "step: unknown kind %s", kind);
  }
  spec->step_count++;
  return 1;
}

static int take_hook(SpSpec *spec, const char *kind, const char *address_word, const char *role, char *why, size_t size) {
  char *end;
  unsigned long address = strtoul(address_word, &end, 16);
  if (*end || !address || (address & 3) || address > 0xfffffffful) return fail(why, size, "bad address for %s", role);
  int skip = !strcmp(kind, "skip");
  uint32_t *slot = 0;
  if (!strcmp(role, "sp_frame") && !skip) slot = &spec->frame;
  else if (!strcmp(role, "sp_tick") && !skip) slot = &spec->tick;
  else if (!strcmp(role, "sp_end") && !skip) slot = &spec->end;
  else if (!strcmp(role, "sp_obj_new") && !skip) slot = &spec->obj_new;
  else if (!strcmp(role, "sp_obj_del") && !skip) slot = &spec->obj_del;
  else if (!strcmp(role, "sp_update") && skip) slot = &spec->update;
  else if (!strcmp(role, "sp_ride") && skip) slot = &spec->ride;
  else if ((!strncmp(role, "sp_draw", 7) || !strncmp(role, "sp_paint", 8)) && skip) {
    if (spec->draws >= SP_DRAWS) return fail(why, size, "too many %s lines", "sp_draw and sp_paint");
    spec->draw_any_pass[spec->draws] = role[3] == 'p';
    slot = &spec->draw[spec->draws++];
  } else if (!strncmp(role, "sp_", 3)) {
    return fail(why, size, "role %s: unknown, or the wrong one of hook and skip", role);
  } else {
    return 1;  // another module's line
  }
  if (*slot) return fail(why, size, "role %s named twice", role);
  *slot = (uint32_t)address;
  return 1;
}

// Whether an expression's text has this name in it, as a whole word.
static int names_word(const char *text, const char *name) {
  size_t length = strlen(name);
  for (const char *at = text; (at = strstr(at, name)); at += length) {
    int starts = at == text || !(isalnum((unsigned char)at[-1]) || at[-1] == '_');
    int ends = !(isalnum((unsigned char)at[length]) || at[length] == '_');
    if (starts && ends) return 1;
  }
  return 0;
}

int sp_spec_parse(const char *text, SpSpec *spec, char *why, size_t size) {
  memset(spec, 0, sizeof *spec);
  if (size) why[0] = 0;
  if (!text) return fail(why, size, "no profile in this build%s", "");
  spec->sda = 13;
  spec->delay = 60;
  spec->owner = spec->body = -1;
  snprintf(spec->names[NAME_SDA], SP_NAME_CHARS, "sda");
  snprintf(spec->names[NAME_ARG], SP_NAME_CHARS, "arg");
  spec->name_count = FIRST_FREE_NAME;
  const char *body_name = "body";
  static char body_word[SP_NAME_CHARS];
  char line[400];
  int lines = 0;
  while (*text) {
    size_t n = strcspn(text, "\n");
    size_t keep = n < sizeof line - 1 ? n : sizeof line - 1;
    memcpy(line, text, keep);
    line[keep] = 0;
    text += n + (text[n] == '\n');
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    char *words[24];
    int count = 0;
    for (char *w = strtok(line, " \t\r"); w && count < 24; w = strtok(0, " \t\r")) words[count++] = w;
    if (!count) continue;
    long v;
    if (!strcmp(words[0], "hook") || !strcmp(words[0], "skip")) {
      if (count < 3) return fail(why, size, "%s: want ADDR ROLE", words[0]);
      if (!take_hook(spec, words[0], words[1], words[2], why, size)) return 0;
      lines += !strncmp(words[2], "sp_", 3);
      continue;
    }
    if (strcmp(words[0], "sp")) continue;  // another module's line
    lines++;
    if (count < 2) return fail(why, size, "sp: nothing after it%s", "");
    const char *what = words[1];
    char **rest = words + 2;
    int left = count - 2;
    if (!strcmp(what, "sda")) {
      if (left != 1 || !number(rest[0], 0, 31, &v)) return fail(why, size, "sda: want a register 0..31%s", "");
      spec->sda = (int)v;
    } else if (!strcmp(what, "let")) {
      if (left != 3 || strcmp(rest[1], "=") || spec->let_count >= SP_NAMES) return fail(why, size, "let: want `let NAME = EXPR`%s", "");
      if (!take_expression(spec, rest[2], &spec->lets[spec->let_count])) return fail(why, size, "let: bad expression %s", rest[2]);
      int index = add_name(spec, rest[0]);
      if (index < 0) return fail(why, size, "let: bad name %s", rest[0]);
      spec->let_name[spec->let_count++] = index;
    } else if (!strcmp(what, "owner")) {
      if (left != 1 || (spec->owner = name_index(spec, rest[0], strlen(rest[0]))) < FIRST_FREE_NAME) return fail(why, size, "owner: want a name defined above%s", "");
    } else if (!strcmp(what, "body")) {
      if (left != 1 || strlen(rest[0]) >= SP_NAME_CHARS) return fail(why, size, "body: want a name%s", "");
      snprintf(body_word, sizeof body_word, "%s", rest[0]);
      body_name = body_word;
    } else if (!strcmp(what, "when") || !strcmp(what, "keep")) {
      int *n_conditions = !strcmp(what, "when") ? &spec->when_count : &spec->keep_count;
      SpCondition *list = !strcmp(what, "when") ? spec->when : spec->keep;
      if (left != 3 || *n_conditions >= SP_CONDITIONS || !take_condition(spec, rest, &list[*n_conditions])) return fail(why, size, "%s: want `A OP B`", what);
      (*n_conditions)++;
    } else if (!strcmp(what, "delay")) {
      if (left != 1 || !number(rest[0], 1, 100000, &v)) return fail(why, size, "delay: want frames 1..100000%s", "");
      spec->delay = (int)v;
    } else if (!strcmp(what, "poke")) {
      if (left != 4 || spec->poke_count >= SP_POKES || !take_width(rest[0], &spec->pokes[spec->poke_count].width) || strcmp(rest[2], "=") ||
          !take_expression(spec, rest[1], &spec->pokes[spec->poke_count].address) || !take_expression(spec, rest[3], &spec->pokes[spec->poke_count].value))
        return fail(why, size, "poke: want `poke b|h|w ADDR = VALUE`%s", "");
      spec->poke_count++;
    } else if (!strcmp(what, "alias")) {
      if (left != 3 || spec->alias_count >= SP_ALIASES || !take_expression(spec, rest[0], &spec->aliases[spec->alias_count].a) ||
          !take_expression(spec, rest[1], &spec->aliases[spec->alias_count].b) || !number(rest[2], 1, 4096, &v))
        return fail(why, size, "alias: want `alias A B BYTES` (1..4096)%s", "");
      // The exchange is worked out at the shadow's update, where there is no hook argument to speak of.
      if (names_word(rest[0], "arg") || names_word(rest[1], "arg")) return fail(why, size, "alias: `arg` has no meaning here%s", "");
      spec->aliases[spec->alias_count++].bytes = (uint32_t)v;
    } else if (!strcmp(what, "hide_texture")) {
      char *end = "";
      unsigned long long key = left >= 1 ? strtoull(rest[0], &end, 16) : 0;
      int nth = 0, bad = left < 1 || (left - 1) % 2 || *end || !key || strlen(rest[0]) > 18 || spec->hide_count >= SP_HIDES;
      float near = 0;
      for (int i = 1; !bad && i < left; i += 2) {
        char *stop;
        if (!strcmp(rest[i], "nth") && !nth) {
          long n = strtol(rest[i + 1], &stop, 10);
          bad = *stop || n < 1 || n > 8, nth = (int)n;
        } else if (!strcmp(rest[i], "near") && !near) {
          float d = strtof(rest[i + 1], &stop);
          bad = *stop || !(d > 0) || !(d <= 100), near = d;
        } else bad = 1;
      }
      if (bad) return fail(why, size, "hide_texture: want a key in hex, then nth 1..8 and/or near 0..100, at most 4 lines%s", "");
      spec->hide_nth[spec->hide_count] = nth, spec->hide_near[spec->hide_count] = near;
      spec->hides[spec->hide_count++] = (uint64_t)key;
    } else if (!strcmp(what, "side")) {
      if (left != 7 || !take_expression(spec, rest[0], &spec->side_self) || !take_expression(spec, rest[1], &spec->side_a) ||
          !take_expression(spec, rest[2], &spec->side_b) || !real(rest[3], &spec->side_gap) || !real(rest[4], &spec->side_most) ||
          !real(rest[5], &spec->side_rx) || !real(rest[6], &spec->side_ry) || spec->side_rx <= 0 || spec->side_ry <= 0 ||
          spec->side_gap < spec->side_rx || spec->side_most < spec->side_gap || spec->side_most > 100 || names_arg(rest[0]) ||
          names_arg(rest[1]) || names_arg(rest[2]))
        return fail(why, size, "side: want `side SELF A B GAP MOST RX RY` (RX <= GAP <= MOST <= 100)%s", "");
      spec->has_side = 1;
    } else if (!strcmp(what, "side_check")) {
      if (left != 3 || !number(rest[0], 1, 600, &v) || !real(rest[1], &spec->side_tol) || !real(rest[2], &spec->side_drop) || spec->side_tol <= 0 ||
          spec->side_drop <= 0)
        return fail(why, size, "side_check: want `side_check SETTLE TOL DROP` (1..600 frames)%s", "");
      spec->side_settle = (int)v;
    } else if (!strcmp(what, "apart")) {
      if (left != 2 || !real(rest[0], &spec->apart_step) || spec->apart_step <= 0 || spec->apart_step > 1 || !number(rest[1], 1, 600, &v))
        return fail(why, size, "apart: want `apart STEP FRAMES` (0 < STEP <= 1, 1..600 frames)%s", "");
      spec->has_apart = 1, spec->apart_frames = (int)v;
    } else if (!strcmp(what, "spawn") || !strcmp(what, "end") || !strcmp(what, "live") || !strcmp(what, "update") || !strcmp(what, "leash")) {
      // `leash` is both a list and, with six plain words, the leash's own line.
      float dx, dy;
      long frames, every;
      if (!strcmp(what, "leash") && left == 6 && strcmp(rest[0], "if") && strcmp(rest[0], "call") && strcmp(rest[0], "vcall") && strcmp(rest[0], "set")) {
        if (!take_expression(spec, rest[0], &spec->leash_a) || !take_expression(spec, rest[1], &spec->leash_b) || !real(rest[2], &dx) || !real(rest[3], &dy) ||
            dx <= 0 || dy <= 0 || !number(rest[4], 1, 100000, &frames) || !number(rest[5], 1, 100000, &every))
          return fail(why, size, "leash: want `leash A B DX DY FRAMES EVERY`%s", "");
        spec->has_leash = 1, spec->leash_dx = dx, spec->leash_dy = dy, spec->leash_frames = (int)frames, spec->leash_every = (int)every;
        continue;
      }
      SpList list = !strcmp(what, "spawn") ? SP_LIST_SPAWN : !strcmp(what, "end") ? SP_LIST_END : !strcmp(what, "live") ? SP_LIST_LIVE
                    : !strcmp(what, "update") ? SP_LIST_UPDATE : SP_LIST_LEASH;
      if (!take_step(spec, list, rest, left, why, size)) return 0;
    } else if (!strcmp(what, "leash_span")) {
      if (left != 1 || spec->has_leash_span || !take_expression(spec, rest[0], &spec->leash_c)) return fail(why, size, "leash_span: want one address, once%s", "");
      spec->has_leash_span = 1;
    } else if (!strcmp(what, "show")) {
      if (left != 1 || spec->show_count >= SP_SHOWS || !take_expression(spec, rest[0], &spec->shows[spec->show_count])) return fail(why, size, "show: want one expression%s", "");
      spec->show_count++;
    } else if (!strcmp(what, "unride")) {
      if (left < 1 || left > SP_UNRIDE - spec->unride_count) return fail(why, size, "unride: want 1..4 expressions in all%s", "");
      for (int i = 0; i < left; i++) {
        if (!take_expression(spec, rest[i], &spec->unride[spec->unride_count]) || names_arg(rest[i])) return fail(why, size, "unride: bad expression %s", rest[i]);
        spec->unride_count++;
      }
    } else if (!strcmp(what, "draw_pass")) {
      if (left < 1 || left > SP_PASSES - spec->pass_count) return fail(why, size, "draw_pass: want 1..4 numbers in all%s", "");
      for (int i = 0; i < left; i++) {
        if (!number(rest[i], 0, 0x7fffffff, &v)) return fail(why, size, "draw_pass: bad number %s", rest[i]);
        spec->passes[spec->pass_count++] = (uint32_t)v;
      }
    } else if (!strcmp(what, "tint")) {
      if (left != 6 || strcmp(rest[0], "hue") || !real(rest[1], &spec->hue_low) || !real(rest[2], &spec->hue_high) || !real(rest[3], &spec->hue_to) ||
          !real(rest[4], &spec->tint_value) || !real(rest[5], &spec->tint_saturation) || spec->hue_low < 0 || spec->hue_high > 360 ||
          spec->hue_low >= spec->hue_high || spec->hue_to < 0 || spec->hue_to >= 360 || spec->tint_value <= 0 || spec->tint_value > 4 ||
          spec->tint_saturation < 0 || spec->tint_saturation > 4)
        return fail(why, size, "tint: want `tint hue LO HI TO VALUE SATURATION`%s", "");
      spec->has_tint = 1;
    } else {
      return fail(why, size, "line not understood: sp %s", what);
    }
  }
  if (!lines) return fail(why, size, "no shadow player lines in the profile%s", "");
  spec->body = name_index(spec, body_name, strlen(body_name));
  if (!spec->tick) return fail(why, size, "no `hook ADDR sp_tick`%s", "");
  if (spec->owner < FIRST_FREE_NAME) return fail(why, size, "no `sp owner NAME`%s", "");
  if (spec->body < FIRST_FREE_NAME) return fail(why, size, "no spawn step leaves a `%s`", body_name);
  int body_made = 0, end_steps = 0;
  for (int i = 0; i < spec->step_count; i++) {
    body_made |= spec->steps[i].list == SP_LIST_SPAWN && spec->steps[i].result == spec->body;
    end_steps += spec->steps[i].list == SP_LIST_END;
  }
  if (!body_made) return fail(why, size, "no spawn step leaves a `%s`", body_name);
  if (!end_steps) return fail(why, size, "no end step: the shadow could never be removed%s", "");
  if (spec->alias_count && !spec->update) return fail(why, size, "alias without `skip ADDR sp_update`%s", "");
  int by_pass = 0;
  for (int i = 0; i < spec->draws; i++) by_pass += !spec->draw_any_pass[i];
  if (spec->has_tint && (!spec->draws || !spec->obj_new || !spec->obj_del || (by_pass && !spec->pass_count)))
    return fail(why, size, "tint without sp_draw (or sp_paint), sp_obj_new, sp_obj_del and draw_pass lines%s", "");
  if (!!spec->unride_count != !!spec->ride) return fail(why, size, "unride and `skip ADDR sp_ride` go together%s", "");
  if (spec->has_leash_span && !spec->has_leash) return fail(why, size, "leash_span without a leash%s", "");
  if (spec->hide_count && !spec->has_tint) return fail(why, size, "hide_texture without a tint (the hidden draws are the tinted ones)%s", "");
  int places = 0;
  for (int i = 0; i < spec->step_count; i++) places += spec->steps[i].kind == SP_STEP_PLACE;
  if ((places || spec->has_apart || spec->side_settle) && !spec->has_side) return fail(why, size, "place, apart or side_check without a `side` line%s", "");
  if (spec->side_settle && !places) return fail(why, size, "side_check without a place step%s", "");
  if ((spec->has_apart || spec->side_settle) && !spec->update) return fail(why, size, "apart or side_check without `skip ADDR sp_update`%s", "");
  if (spec->has_leash) {
    int leash_steps = 0;
    for (int i = 0; i < spec->step_count; i++) leash_steps += spec->steps[i].list == SP_LIST_LEASH;
    if (!leash_steps) return fail(why, size, "leash without a leash step%s", "");
  }
  return 1;
}

// ---- running ----

void sp_state_init(SpState *state) {
  memset(state, 0, sizeof *state);
  state->backoff = 1;
}

static void say(const SpMachine *machine, const char *format, uint32_t a, uint32_t b) {
  if (!machine->say) return;
  char line[160];
  snprintf(line, sizeof line, format, a, b);
  machine->say(machine->context, line);
}

// The lets, in order. One that can't be read stays unknown, with every name that needs it.
static void work_out_lets(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg) {
  for (int i = 0; i < spec->let_count; i++) {
    int index = spec->let_name[i];
    uint32_t value;
    state->known[index] = 0;
    if (evaluate(state, spec, machine, spec->lets[i].text, arg, &value)) state->values[index] = value, state->known[index] = 1;
  }
}

static float as_float(uint32_t bits);
static uint32_t as_bits(float f) {
  uint32_t bits;
  memcpy(&bits, &f, 4);
  return bits;
}

// Three floats at the address an expression gives.
static int read_vec(const SpState *state, const SpSpec *spec, const SpMachine *machine, const SpExpr *at, uint32_t arg, float out[3], uint32_t *address) {
  uint32_t a, v[3];
  if (!evaluate(state, spec, machine, at->text, arg, &a)) return 0;
  for (int i = 0; i < 3; i++) {
    if (!machine->read(machine->context, a + 4 * (uint32_t)i, 4, &v[i])) return 0;
    out[i] = as_float(v[i]);
  }
  if (address) *address = a;
  return 1;
}

int sp_side_overlaps(const SpSpec *spec, float x, float y, const float p[3]) {
  return fabsf(x - p[0]) < spec->side_rx && fabsf(y - p[1]) < spec->side_ry;
}

// One stands on the other's head (the game's ride): one above the other and centred on it (rides are exact in x).
static int riding(const float self[3], const float other[3]) {
  return fabsf(other[1] - self[1]) > SP_RIDER_RISE && fabsf(other[0] - self[0]) < SP_RIDER_ACROSS;
}

void sp_side_spot(const SpSpec *spec, const float a[3], const float b[3], int b_known, int which, float out[3]) {
  // The game's own offset from the first player to the second, in x, at least GAP and at most MOST (rightwards when
  // the two are level); with one player, GAP to its right.
  float d = b_known ? b[0] - a[0] : 0;
  if (!(d == d)) d = 0;
  if (b_known && (fabsf(d) > spec->side_most || fabsf(b[1] - a[1]) > spec->side_most)) {
    // The two far apart: beside the first (towards the second, then away), then beside the second likewise.
    const float *p = which < 2 ? a : b;
    float toward = (which < 2 ? d : -d) < 0 ? -1.0f : 1.0f;
    out[0] = p[0] + ((which & 1) ? -toward : toward) * spec->side_gap, out[1] = p[1], out[2] = p[2];
    return;
  }
  float size = fabsf(d) < spec->side_gap ? spec->side_gap : fabsf(d) > spec->side_most ? spec->side_most : fabsf(d);
  d = d < 0 ? -size : size;
  float far = which >= 2 ? 2.0f : 1.0f;
  // Even tries: past the second player, away from the first; odd: past the first, on the other side.
  const float *near = (which & 1) || !b_known ? a : b;
  float step = (which & 1) ? -d : d;
  out[0] = near[0] + step * far, out[1] = near[1], out[2] = near[2];
}

// Places the shadow at spot state->place_try: x,y,z written at SELF, then FUNCTION(OBJECT, SELF) (the game's warp).
static int place(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg, uint32_t function, uint32_t object) {
  float a[3], b[3], spot[3];
  uint32_t self;
  float self_now[3];
  if (!read_vec(state, spec, machine, &spec->side_a, arg, a, 0) || !read_vec(state, spec, machine, &spec->side_self, arg, self_now, &self)) return 0;
  int b_known = read_vec(state, spec, machine, &spec->side_b, arg, b, 0);
  // Every spot is on nobody by construction: at least GAP (>= RX) from the player it is measured from and twice that
  // from the other. Whether the game keeps it is sp_after_update's check.
  int which = state->place_try;
  sp_side_spot(spec, a, b, b_known, which, spot);
  for (int i = 0; i < 3; i++) {
    if (!machine->write(machine->context, self + 4 * (uint32_t)i, 4, as_bits(spot[i]))) return 0;
  }
  uint32_t arguments[2] = {object, self}, result;
  if (!machine->call(machine->context, function, arguments, 2, &result)) {
    for (int i = 0; i < 3; i++) machine->write(machine->context, self + 4 * (uint32_t)i, 4, as_bits(self_now[i]));  // as it was
    return state->faults++, 0;
  }
  state->place_try = which;
  state->place_x = spot[0], state->place_y = spot[1];
  state->place_wait = spec->side_settle;
  state->places++;
  state->stacked = 0;
  if (machine->say) {
    char line[120];
    snprintf(line, sizeof line, "placed beside the players (spot %d) at %.2f %.2f", which, spot[0], spot[1]);
    machine->say(machine->context, line);
  }
  return 1;
}

// 1 when every step ran (a guard that doesn't hold skips its step; one that can't be read stops the list).
static int run_list(SpState *state, const SpSpec *spec, const SpMachine *machine, SpList list, uint32_t arg) {
  for (int i = 0; i < spec->step_count; i++) {
    const SpStep *step = &spec->steps[i];
    if (step->list != list) continue;
    int ok = 1;
    if (step->guarded && !holds(state, spec, machine, &step->guard, arg, &ok)) {
      if (!ok) return say(machine, "step %u: its guard can't be read", (uint32_t)i, 0), 0;
      continue;
    }
    uint32_t target, value = 0, arguments[SP_ARGUMENTS], result = 0;
    if (!evaluate(state, spec, machine, step->target.text, arg, &target)) return say(machine, "step %u: its target can't be read", (uint32_t)i, 0), 0;
    if (step->kind == SP_STEP_PLACE) {
      uint32_t object;
      if (!evaluate(state, spec, machine, step->value.text, arg, &object)) return say(machine, "step %u: its object can't be read", (uint32_t)i, 0), 0;
      state->place_try = 0;
      if (!place(state, spec, machine, arg, target, object)) return say(machine, "step %u: the side spot can't be placed", (uint32_t)i, 0), 0;
      continue;
    }
    if (step->kind == SP_STEP_SET) {
      if (!evaluate(state, spec, machine, step->value.text, arg, &value) || !machine->write(machine->context, target, step->width, value))
        return say(machine, "step %u: set at %08x failed", (uint32_t)i, target), 0;
      continue;
    }
    int count = 0;
    uint32_t function = target;
    if (step->kind == SP_STEP_VCALL) {
      uint32_t slot, table;
      if (!target || !evaluate(state, spec, machine, step->value.text, arg, &slot) || !machine->read(machine->context, target, 4, &table) || !table ||
          !machine->read(machine->context, table + slot, 4, &function))
        return say(machine, "step %u: no function table at object %08x", (uint32_t)i, target), 0;
      arguments[count++] = target;
    }
    for (int k = 0; k < step->count; k++) {
      if (!evaluate(state, spec, machine, step->arguments[k].text, arg, &arguments[count++])) return say(machine, "step %u: argument %u can't be read", (uint32_t)i, (uint32_t)k), 0;
    }
    if (!function || !machine->call(machine->context, function, arguments, count, &result)) {
      state->faults++;
      return say(machine, "step %u: the call to %08x failed", (uint32_t)i, function), 0;
    }
    if (step->result >= 0) state->values[step->result] = result, state->known[step->result] = 1;
    // The builder gave nothing (no memory, say): the steps after it have no body to work on.
    if (step->result == spec->body && !result) return say(machine, "step %u: %08x made no body", (uint32_t)i, function), 0;
  }
  return 1;
}

static void drop_body(SpState *state, const SpSpec *spec) {
  state->body = 0;
  state->known[spec->body] = 0;
  state->apart = state->since_leash = 0;
  state->place_wait = state->stacked = state->push_dir = state->stuck = state->flips = state->warped = state->carried = 0;  // warp_wait is a rate: kept
  memset(state->owned, 0, sizeof state->owned);
  state->owned_count = state->owned_graves = 0;
}

// The place step that placed last: the first one in the spawn or leash list (both name the same warp).
static const SpStep *place_step(const SpSpec *spec) {
  for (int i = 0; i < spec->step_count; i++) {
    if (spec->steps[i].kind == SP_STEP_PLACE) return &spec->steps[i];
  }
  return 0;
}

void sp_after_update(SpState *state, const SpSpec *spec, const SpMachine *machine) {
  if (!state->body) return;
  work_out_lets(state, spec, machine, 0);
  state->known[spec->body] = 1, state->values[spec->body] = state->body;
  run_list(state, spec, machine, SP_LIST_UPDATE, 0);
  if (!spec->has_side) return;
  if (state->warp_wait > 0) state->warp_wait--;
  float self[3], a[3], b[3];
  uint32_t self_at;
  if (!read_vec(state, spec, machine, &spec->side_self, 0, self, &self_at) || !read_vec(state, spec, machine, &spec->side_a, 0, a, 0)) return;
  int b_known = read_vec(state, spec, machine, &spec->side_b, 0, b, 0);
  int on_a = sp_side_overlaps(spec, self[0], self[1], a), on_b = b_known && sp_side_overlaps(spec, self[0], self[1], b);
  // A spot to check: kept, or the next one.
  if (state->place_wait > 0 && --state->place_wait == 0) {
    int kept = fabsf(self[0] - state->place_x) <= spec->side_tol && !(self[1] < state->place_y - spec->side_drop) && !on_a && !on_b;
    if (!kept && !spec->unride_count && ((on_a && riding(self, a)) || (on_b && riding(self, b)))) {
      // Placed, and on a player again a moment later: the game's head ride (one stands on the other's head; a
      // placement, a push or a warp takes the rider along). Left alone until they are apart, at most SP_WARP_WAIT.
      state->warped = 0, state->carried = 1, state->place_misses++, state->warp_wait = SP_WARP_WAIT;
      say(machine, "a head ride: left as the game has it", 0, 0);
      return;
    }
    state->warped = 0;
    const SpStep *step = place_step(spec);
    uint32_t function, object;
    if (!kept && state->place_try + 1 < SP_SPOTS && step && evaluate(state, spec, machine, step->target.text, 0, &function) &&
        evaluate(state, spec, machine, step->value.text, 0, &object)) {
      state->place_misses++;
      state->place_try++;
      say(machine, "the spot wasn't kept (try %u): the next one", (uint32_t)state->place_try, 0);
      place(state, spec, machine, 0, function, object);
      return;
    }
    if (!kept) state->place_misses++;
  }
  if (!spec->has_apart || state->place_wait > 0) return;
  if (!on_a && !on_b) {  // the episode is over: the next one starts without a direction
    state->stacked = 0, state->stuck = 0, state->push_dir = 0, state->flips = 0, state->carried = 0;
    return;
  }
  if (state->carried && state->warp_wait > 0) return;  // at most until the next warp is allowed
  state->carried = 0;
  if (++state->stacked < spec->apart_frames) return;
  // Away from the player it is on (the nearer in x when on both); the other way after a few frames that didn't move it.
  const float *from = on_a && on_b ? (fabsf(self[0] - a[0]) <= fabsf(self[0] - b[0]) ? a : b) : on_a ? a : b;
  if (!spec->unride_count && from[1] > self[1] && riding(self, from)) {
    // A player stands on its head: the game's ride takes the rider along with any push or placement (a run on 01-01 showed it),
    // so the pair is left as it is (the players part it by jumping). On another's head, it is pushed off.
    if (!state->carried) say(machine, "a head ride: left as the game has it", 0, 0);
    state->carried = 1, state->warp_wait = SP_WARP_WAIT;
    return;
  }
  int dir = self[0] > from[0] ? 1 : self[0] < from[0] ? -1 : (state->push_dir ? state->push_dir : 1);
  if (state->push_dir && state->stacked > spec->apart_frames) {
    // Last frame's push didn't hold (a wall put it back): after 8 of those, the other way.
    if (fabsf(self[0] - state->push_from) > spec->apart_step * 0.75f) {
      if (++state->stuck >= 8) state->push_dir = -state->push_dir, state->stuck = 0, state->flips++;
      // Neither way holds (it rides on the other player, who carries it back): the game's warp, beside them.
      const SpStep *step = place_step(spec);
      uint32_t function, object;
      if (state->flips >= 2 && state->warp_wait == 0 && step && evaluate(state, spec, machine, step->target.text, 0, &function) &&
          evaluate(state, spec, machine, step->value.text, 0, &object)) {
        state->flips = 0, state->stuck = 0, state->push_dir = 0, state->place_try = 0, state->warp_wait = SP_WARP_WAIT;  // a failed one waits too
        say(machine, "pushes don't hold: put beside the players", 0, 0);
        if (place(state, spec, machine, 0, function, object)) state->warped = 1, state->warps++;
        return;
      }
    } else {
      state->stuck = 0;
    }
    dir = state->push_dir;
  }
  state->push_dir = dir;
  float x = self[0] + (float)dir * spec->apart_step;
  state->push_from = x;
  if (machine->write(machine->context, self_at, 4, as_bits(x))) state->pushes++;
}

int sp_ride_broken(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t rider, uint32_t mount) {
  if (!state->body || !spec->unride_count || rider == mount || (rider != state->body && mount != state->body)) return 0;
  uint32_t other = rider == state->body ? mount : rider;
  state->known[spec->body] = 1, state->values[spec->body] = state->body;
  for (int i = 0; i < spec->unride_count; i++) {
    uint32_t actor;
    if (evaluate(state, spec, machine, spec->unride[i].text, 0, &actor) && actor && actor == other) {
      state->rides_broken++;
      return 1;
    }
  }
  return 0;
}

void sp_frame(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg) {
  if (!spec->poke_count) return;
  work_out_lets(state, spec, machine, arg);
  for (int i = 0; i < spec->poke_count; i++) {
    uint32_t address, value;
    if (evaluate(state, spec, machine, spec->pokes[i].address.text, arg, &address) && evaluate(state, spec, machine, spec->pokes[i].value.text, arg, &value))
      machine->write(machine->context, address, spec->pokes[i].width, value);
  }
}

static float as_float(uint32_t bits) {
  float f;
  memcpy(&f, &bits, 4);
  return f;
}

// How far a value is outside low..high: 0 inside, not a number if any of the three isn't one.
static float outside(float at, float low, float high) {
  if (!(at == at) || !(low == low) || !(high == high)) return NAN;
  return at < low ? low - at : at > high ? at - high : 0;
}

static SpEvent check_leash(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg) {
  if (!spec->has_leash) return SP_NOTHING;
  if (state->since_leash < spec->leash_every) state->since_leash++;
  uint32_t a, b, ax, ay, bx, by;
  if (!evaluate(state, spec, machine, spec->leash_a.text, arg, &a) || !evaluate(state, spec, machine, spec->leash_b.text, arg, &b) ||
      !machine->read(machine->context, a, 4, &ax) || !machine->read(machine->context, a + 4, 4, &ay) || !machine->read(machine->context, b, 4, &bx) ||
      !machine->read(machine->context, b + 4, 4, &by))
    return SP_NOTHING;
  float low_x = as_float(bx), high_x = low_x, low_y = as_float(by), high_y = low_y;
  uint32_t c, cx, cy;
  // The span's other end, when it can be read: without it the box is the one point.
  if (spec->has_leash_span && evaluate(state, spec, machine, spec->leash_c.text, arg, &c) && machine->read(machine->context, c, 4, &cx) &&
      machine->read(machine->context, c + 4, 4, &cy)) {
    float x = as_float(cx), y = as_float(cy);
    if (x < low_x) low_x = x;
    if (x > high_x) high_x = x;
    if (y < low_y) low_y = y;
    if (y > high_y) high_y = y;
  }
  float dx = outside(as_float(ax), low_x, high_x), dy = outside(as_float(ay), low_y, high_y);
  // A position that isn't a number counts as far away: the leash is what brings the body back.
  int far = !(dx <= spec->leash_dx) || !(dy <= spec->leash_dy);
  state->apart = far ? state->apart + 1 : 0;
  if (state->apart < spec->leash_frames || state->since_leash < spec->leash_every) return SP_NOTHING;
  state->apart = state->since_leash = 0;
  state->leashes++;
  run_list(state, spec, machine, SP_LIST_LEASH, arg);
  return SP_LEASHED;
}

SpEvent sp_tick(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg) {
  state->ticks++;
  work_out_lets(state, spec, machine, arg);
  uint32_t owner = state->known[spec->owner] ? state->values[spec->owner] : 0;
  if (state->body) {
    state->known[spec->body] = 1, state->values[spec->body] = state->body;
    if (owner != state->owner) {
      // The owner went without its destructor being seen: the body went with it, so nothing of it is touched.
      say(machine, "the owner changed (%08x -> %08x): the shadow is forgotten", state->owner, owner);
      drop_body(state, spec);
      state->forgotten++;
      return SP_FORGOTTEN;
    }
    for (int i = 0; i < spec->keep_count; i++) {
      int ok = 1;
      if (holds(state, spec, machine, &spec->keep[i], arg, &ok) || !ok) continue;
      say(machine, "keep %u no longer holds: the shadow %08x is removed", (uint32_t)i, state->body);
      run_list(state, spec, machine, SP_LIST_END, arg);
      drop_body(state, spec);
      state->ends++;
      state->held = 0;
      return SP_ENDED;
    }
    run_list(state, spec, machine, SP_LIST_LIVE, arg);
    return check_leash(state, spec, machine, arg);
  }
  if (state->gave_up && owner == state->owner) return SP_NOTHING;
  if (owner != state->owner) state->gave_up = 0, state->failures = 0, state->backoff = 1, state->owner = owner, state->held = 0;
  if (!owner) return SP_NOTHING;
  for (int i = 0; i < spec->when_count; i++) {
    int ok = 1;
    if (!holds(state, spec, machine, &spec->when[i], arg, &ok)) return state->held = 0, SP_NOTHING;
  }
  if (++state->held < spec->delay * state->backoff) return SP_NOTHING;
  state->held = 0;
  state->known[spec->body] = 0;
  state->owning++;
  int ran = run_list(state, spec, machine, SP_LIST_SPAWN, arg);
  state->owning--;
  uint32_t body = state->known[spec->body] ? state->values[spec->body] : 0, probe;
  if (ran && body && machine->read(machine->context, body, 4, &probe)) {
    state->body = body;
    state->spawns++;
    state->failures = 0, state->backoff = 1;
    say(machine, "the shadow is %08x (owner %08x)", body, owner);
    return SP_SPAWNED;
  }
  // A body that was made but not finished is removed the game's way; one that wasn't made leaves nothing.
  if (body && machine->read(machine->context, body, 4, &probe)) {
    state->body = body;
    run_list(state, spec, machine, SP_LIST_END, arg);
  }
  drop_body(state, spec);
  state->backoff = state->backoff * 2 > SP_BACKOFF_MOST ? SP_BACKOFF_MOST : state->backoff * 2;
  if (++state->failures >= SP_GIVE_UP) {
    state->gave_up = 1;
    say(machine, "the shadow could not be made %u times: no more tries for owner %08x", (uint32_t)state->failures, owner);
  }
  return SP_FAILED;
}

SpEvent sp_end(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg) {
  if (arg != state->owner) return SP_NOTHING;
  if (!state->body) {
    // No shadow to remove, but the next owner may live at the same address: what this one's failures taught is forgotten.
    if (arg) state->gave_up = 0, state->failures = 0, state->backoff = 1, state->owner = 0, state->held = 0;
    return SP_NOTHING;
  }
  work_out_lets(state, spec, machine, arg);
  state->known[spec->body] = 1, state->values[spec->body] = state->body;
  say(machine, "the owner %08x ends: the shadow %08x is removed first", arg, state->body);
  run_list(state, spec, machine, SP_LIST_END, arg);
  drop_body(state, spec);
  state->ends++;
  state->owner = 0;
  state->held = 0;
  return SP_ENDED;
}

int sp_aliases(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t a[SP_ALIASES], uint32_t b[SP_ALIASES], uint32_t bytes[SP_ALIASES]) {
  work_out_lets(state, spec, machine, 0);
  for (int i = 0; i < spec->alias_count; i++) {
    if (!evaluate(state, spec, machine, spec->aliases[i].a.text, 0, &a[i]) || !evaluate(state, spec, machine, spec->aliases[i].b.text, 0, &b[i])) return 0;
    bytes[i] = spec->aliases[i].bytes;
    // Two ranges that overlap can't be exchanged.
    if (a[i] < b[i] ? b[i] - a[i] < bytes[i] : a[i] - b[i] < bytes[i]) return 0;
  }
  return spec->alias_count;
}

// Entering goes first to last and leaving last to first, so pairs that share a range come back as they were.
static void exchange(const SpState *state, const SpMachine *machine, int leaving) {
  for (int n = 0; n < state->swapped; n++) {
    int i = leaving ? state->swapped - 1 - n : n;
    uint8_t *a = machine->span(machine->context, state->swapped_a[i], state->swapped_bytes[i]);
    uint8_t *b = machine->span(machine->context, state->swapped_b[i], state->swapped_bytes[i]);
    for (uint32_t k = 0; k < state->swapped_bytes[i]; k++) {
      uint8_t spare = a[k];
      a[k] = b[k], b[k] = spare;
    }
  }
}

int sp_alias_enter(SpState *state, const SpSpec *spec, const SpMachine *machine) {
  if (state->swapped || !machine->span) return 0;
  int count = sp_aliases(state, spec, machine, state->swapped_a, state->swapped_b, state->swapped_bytes);
  for (int i = 0; i < count; i++) {
    if (!machine->span(machine->context, state->swapped_a[i], state->swapped_bytes[i]) ||
        !machine->span(machine->context, state->swapped_b[i], state->swapped_bytes[i]))
      return 0;
  }
  state->swapped = count;
  exchange(state, machine, 0);
  return count;
}

void sp_alias_leave(SpState *state, const SpMachine *machine) {
  exchange(state, machine, 1);
  state->swapped = 0;
}

int sp_draw_pass(const SpSpec *spec, uint32_t pass) {
  for (int i = 0; i < spec->pass_count; i++) {
    if (spec->passes[i] == pass) return 1;
  }
  return 0;
}

// ---- the shadow's drawables: a small open-addressing set ----

enum { FREE = 0, GRAVE = 1 };

static uint32_t first_slot(uint32_t object) { return (object * 2654435761u) >> 20; }  // 12 bits: SP_OWNED

void sp_own_add(SpState *state, uint32_t object) {
  if (object <= GRAVE) return;
  if (state->owned_count + state->owned_graves >= SP_OWNED * 3 / 4) {
    if (state->owned_count >= SP_OWNED * 3 / 4) return;  // full: the newest go untinted
    // Graves fill it: the live ones are put in again.
    static uint32_t kept[SP_OWNED];
    int n = 0;
    for (int i = 0; i < SP_OWNED; i++) {
      if (state->owned[i] > GRAVE) kept[n++] = state->owned[i];
    }
    memset(state->owned, 0, sizeof state->owned);
    state->owned_count = state->owned_graves = 0;
    for (int i = 0; i < n; i++) sp_own_add(state, kept[i]);
  }
  int grave = -1;
  for (uint32_t step = 0, slot = first_slot(object); step < SP_OWNED; step++, slot = (slot + 1) % SP_OWNED) {
    if (state->owned[slot] == object) return;
    if (state->owned[slot] == GRAVE && grave < 0) grave = (int)slot;
    if (state->owned[slot] == FREE) {
      if (grave >= 0) slot = (uint32_t)grave, state->owned_graves--;
      state->owned[slot] = object;
      state->owned_count++;
      return;
    }
  }
}

void sp_own_remove(SpState *state, uint32_t object) {
  if (object <= GRAVE || !state->owned_count) return;
  for (uint32_t step = 0, slot = first_slot(object); step < SP_OWNED; step++, slot = (slot + 1) % SP_OWNED) {
    if (state->owned[slot] == FREE) return;
    if (state->owned[slot] == object) {
      state->owned[slot] = GRAVE;
      state->owned_count--;
      state->owned_graves++;
      return;
    }
  }
}

int sp_own_has(const SpState *state, uint32_t object) {
  if (object <= GRAVE || !state->owned_count) return 0;
  for (uint32_t step = 0, slot = first_slot(object); step < SP_OWNED; step++, slot = (slot + 1) % SP_OWNED) {
    if (state->owned[slot] == FREE) return 0;
    if (state->owned[slot] == object) return 1;
  }
  return 0;
}
