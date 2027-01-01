// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A shadow player in the running game (kirby3p, 2026-12-31): see shadow_player_logic.h for the idea and the profile.
// WII_RECOMP_SHADOW_PLAYERS=1 (or NX_WII_SHADOW_PLAYERS=1) turns it on; default off, and off the game runs exactly as
// before (no pointer is set, no memory is touched). It needs a title translated with the players' profile
// (--entry-hooks-extra configs/<title>/players3.txt): without one it says so and stays off.
// WII_RECOMP_SHADOW_PLAYER_SCAN=1 (test, with LOG=2): links between the shadow and players 1/2 in their bodies;
// =2 every word in guest memory holding the shadow's or player 1's address or handle.
// WII_RECOMP_SHADOW_PLAYER_LOG=1 adds a line every few seconds (body, tinted draws, drawables); =2 the positions (`show`) twice a second too.
// WII_RECOMP_SHADOW_PLAYER_PROFILE=<file> reads the `sp` lines from a file (trying values without a new translation);
// WII_RECOMP_SHADOW_PLAYER_TINT_ALL=1 tints every draw of the frame (a test of the tint alone).
//
// How it reaches the game, all at the entries the profile names:
//   - the title's two entry pointers (swhd_ppc.h: the watcher's and the skip's) are taken after their other users
//     (smooth.c), which are called first, so both keep working;
//   - a guest function is called from an entry by dispatch(), with the register file saved round it: the entry is
//     the hooked function's first line, so nothing of the caller is in flight but its saved registers, which the
//     callee keeps as any function does;
//   - a function is wrapped (the shadow's update, a drawable's draw) by leaving its entry (`skip`) after running it
//     from here: dispatch() comes back to the same entry, which this time lets it through.
#include "shadow_player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "gx_tint.h"
#include "shadow_player_logic.h"
#include "title.h"

enum { PIPE = 0xcc008000u, COMMAND_BP = 0x61, TINT_NUMBER = 1 };

static SpSpec spec;
static SpState state;
static SpMachine machine;
static void (*before_watch)(Cpu *, uint32_t);
static int (*before_skip)(Cpu *, uint32_t);
static int log_on, in_update, in_draw, running;
static uint32_t pass_address, pass_object;  // The wrapped call on its way back to its own entry.
static int pass_armed;
static unsigned long long tinted_draws, shadow_updates, frames, draws_by[SP_DRAWS];
static int machine_read(void *context, uint32_t address, int bytes, uint32_t *value);

// Test words. tint_all 1: every draw of the frame is tinted (does the tint reach this game's colours at all?);
// 2: every object's draw through the profile's draw entries is, the shadow's or not (do the entries cover the body?).
static int tint_all;
static struct { uint32_t table; unsigned long long draws; } kinds[24];  // What was tinted, by the object's function table.

static void note_kind(uint32_t object) {
  uint32_t table = 0;
  machine_read(0, object, 4, &table);
  for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) {
    if (kinds[i].table == table || !kinds[i].draws) {
      kinds[i].table = table, kinds[i].draws++;
      return;
    }
  }
}

static const char *word(const char *name) {
  char full[64];
  snprintf(full, sizeof full, "NX_WII_%s", name);
  const char *value = getenv(full);
  if (!value || !*value) {
    snprintf(full, sizeof full, "WII_RECOMP_%s", name);
    value = getenv(full);
  }
  return value && *value ? value : 0;
}

// Guest memory a profile may name: the two main memories by their usual addresses. Anything else (0, a register's
// address, a pointer not yet set) is refused, so a step stops instead of touching what it shouldn't.
static uint8_t *memory(uint32_t address, uint32_t bytes) {
  if (!bytes || address + bytes < address) return 0;
  uint32_t top = address >> 28;
  if (top != 8 && top != 9) return 0;
  uint8_t *first = host(address);
  return first && host(address + bytes - 1) ? first : 0;
}

static uint32_t machine_reg(void *context, int number) { return ((Cpu *)context)->r[number & 31]; }

static int machine_read(void *context, uint32_t address, int bytes, uint32_t *value) {
  (void)context;
  uint8_t *at = memory(address, (uint32_t)bytes);
  if (!at) return 0;
  *value = bytes == 1 ? at[0] : bytes == 2 ? (uint32_t)(at[0] << 8 | at[1]) : (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
  return 1;
}

static int machine_write(void *context, uint32_t address, int bytes, uint32_t value) {
  (void)context;
  uint8_t *at = memory(address, (uint32_t)bytes);
  if (!at) return 0;
  for (int i = 0; i < bytes; i++) at[i] = (uint8_t)(value >> (8 * (bytes - 1 - i)));
  return 1;
}

// The condition register as the rest of the runtime keeps it, from the translated code's byte-a-bit form: dispatch()
// moves it the other way on the way in, so the callee starts with the caller's.
static void condition_out(Cpu *c) {
  for (int f = 0; f < 8; f++)
    c->cr[f] = (uint8_t)((c->crb[4 * f] & 1) << 3 | (c->crb[4 * f + 1] & 1) << 2 | (c->crb[4 * f + 2] & 1) << 1 | (c->crb[4 * f + 3] & 1));
}

typedef struct {
  uint32_t r[32], lr, ctr, ca, so, ov, xer_string;
  double f[32], p[32];
  uint8_t cr[8], crb[32];
} Saved;

static void save(const Cpu *c, Saved *s) {
  memcpy(s->r, c->r, sizeof s->r), memcpy(s->f, c->f, sizeof s->f), memcpy(s->p, c->p, sizeof s->p);
  memcpy(s->cr, c->cr, sizeof s->cr), memcpy(s->crb, c->crb, sizeof s->crb);
  s->lr = c->lr, s->ctr = c->ctr, s->ca = c->ca, s->so = c->so, s->ov = c->ov, s->xer_string = c->xer_string;
}

static void restore(Cpu *c, const Saved *s) {
  memcpy(c->r, s->r, sizeof s->r), memcpy(c->f, s->f, sizeof s->f), memcpy(c->p, s->p, sizeof s->p);
  memcpy(c->cr, s->cr, sizeof s->cr), memcpy(c->crb, s->crb, sizeof s->crb);
  c->lr = s->lr, c->ctr = s->ctr, c->ca = s->ca, c->so = s->so, c->ov = s->ov, c->xer_string = s->xer_string;
}

static int machine_call(void *context, uint32_t function, const uint32_t *arguments, int count, uint32_t *result) {
  Cpu *c = context;
  if ((function & 3) || !memory(function, 4) || !translated_at(function)) return 0;
  // A stack pointer that isn't one would take the callee's frame anywhere.
  if (!memory(c->r[1] - 0x4000, 0x4000)) return 0;
  static Saved saved[4];
  static int depth;
  if (depth >= 4) return 0;
  Saved *s = &saved[depth++];
  save(c, s);
  for (int i = 0; i < count; i++) c->r[3 + i] = arguments[i];
  condition_out(c);
  dispatch(function);
  *result = c->r[3];
  restore(c, s);
  depth--;
  return 1;
}

static uint8_t *machine_span(void *context, uint32_t address, uint32_t bytes) {
  (void)context;
  return memory(address, bytes);
}

static void machine_say(void *context, const char *line) {
  (void)context;
  fprintf(stderr, "shadow: %s\n", line);
}

// The function whose entry this is, run from here: its own entry lets this one call through.
static void run_wrapped(Cpu *c, uint32_t address) {
  pass_address = address, pass_object = c->r[3], pass_armed = 1;
  uint8_t kept[12];
  memcpy(kept, c->crb + 8, sizeof kept);  // Fields 2 to 4 are the caller's to keep; the callee keeps them too.
  condition_out(c);
  dispatch(address);
  memcpy(c->crb + 8, kept, sizeof kept);
  pass_armed = 0;
}

static void mark(int tint) {
  hw_write(PIPE, COMMAND_BP, 1);
  hw_write(PIPE, gx_tint_mark_word(tint), 4);
}

static void log_line(void) {
  uint32_t x = 0, y = 0;
  float fx = 0, fy = 0;
  if (state.body && spec.has_leash && sp_evaluate(&state, &spec, &machine, spec.leash_a.text, 0, &x) && machine_read(0, x + 4, 4, &y) && machine_read(0, x, 4, &x))
    memcpy(&fx, &x, 4), memcpy(&fy, &y, 4);
  fprintf(stderr, "shadow: body %08x owner %08x at %.2f %.2f updates %llu tinted draws %llu (by entry %llu %llu %llu %llu %llu) drawables %d spawns %llu ends %llu leashes %llu held %d rides broken %llu; tint: %llu textures, %llu colour sets, %llu changes\n",
          state.body, state.owner, fx, fy, shadow_updates, tinted_draws, draws_by[0], draws_by[1], draws_by[2], draws_by[3], draws_by[4], state.owned_count,
          (unsigned long long)state.spawns, (unsigned long long)state.ends, (unsigned long long)state.leashes, state.held, (unsigned long long)state.rides_broken, gx_tint_stats.textures,
          gx_tint_stats.colors, gx_tint_stats.changes);
  char kind_text[600];
  int kind_at = 0;
  for (size_t i = 0; i < sizeof kinds / sizeof kinds[0] && kinds[i].draws && kind_at < (int)sizeof kind_text - 40; i++)
    kind_at += snprintf(kind_text + kind_at, sizeof kind_text - (size_t)kind_at, " %08x:%llu", kinds[i].table, kinds[i].draws);
  if (kind_at) fprintf(stderr, "shadow: tinted by table:%s; binds %llu, copies %llu, vertex draws %llu\n", kind_text, gx_tint_stats.binds, gx_tint_stats.copies,
                       gx_tint_stats.vertices);
  if (spec.show_count) {
    char shown[500];
    int at = 0;
    for (int i = 0; i < spec.show_count && at < (int)sizeof shown - 80; i++) {
      uint32_t v = 0;
      float f = 0;
      if (!sp_evaluate(&state, &spec, &machine, spec.shows[i].text, 0, &v)) at += snprintf(shown + at, sizeof shown - (size_t)at, " %s=?", spec.shows[i].text);
      else memcpy(&f, &v, 4), at += snprintf(shown + at, sizeof shown - (size_t)at, " %s=%x(%.2f)", spec.shows[i].text, v, f);
    }
    fprintf(stderr, "shadow: show:%s\n", shown);
  }
  if (state.body) return;
  // No shadow: what each `when` line reads now, so the log says which one it waits for.
  char line[400] = "";
  int used = 0;
  for (int i = 0; i < spec.when_count && used < (int)sizeof line - 60; i++) {
    uint32_t a = 0, b = 0;
    int known = sp_evaluate(&state, &spec, &machine, spec.when[i].a.text, 0, &a) && sp_evaluate(&state, &spec, &machine, spec.when[i].b.text, 0, &b);
    used += snprintf(line + used, sizeof line - (size_t)used, known ? " [%s = %x]" : " [%s can't be read]", spec.when[i].a.text, a);
  }
  fprintf(stderr, "shadow: waiting:%s\n", line);
}

// SHADOW_PLAYER_LOG=2: the `show` values twice a second as well (positions over time), with the side counters.
static void log_positions(void) {
  char shown[400];
  int at = 0;
  for (int i = 0; i < spec.show_count && at < (int)sizeof shown - 40; i++) {
    uint32_t v = 0;
    float f = 0;
    if (sp_evaluate(&state, &spec, &machine, spec.shows[i].text, 0, &v)) memcpy(&f, &v, 4), at += snprintf(shown + at, sizeof shown - (size_t)at, " %.2f", f);
    else at += snprintf(shown + at, sizeof shown - (size_t)at, " ?");
  }
  fprintf(stderr, "shadow: pos %llu body %08x places %llu misses %llu pushes %llu leashes %llu rides %llu:%s\n", frames, state.body, (unsigned long long)state.places,
          (unsigned long long)state.place_misses, (unsigned long long)state.pushes, (unsigned long long)state.leashes, (unsigned long long)state.rides_broken, shown);
}

// A test word (SHADOW_PLAYER_SCAN=1, with LOG=2): where in the shadow's body (its first 0x1400 bytes) a word holds
// player 1's or player 2's address or points into their bodies, and the reverse in theirs (a link the game keeps, a
// ride, say), once a second.
static int scan_on;
static void scan_body(void) {
  uint32_t p[2] = {0, 0};
  if (!state.body || !sp_evaluate(&state, &spec, &machine, "p1", 0, &p[0]) || !sp_evaluate(&state, &spec, &machine, "p2", 0, &p[1])) return;
  char line[600];
  int at = 0;
  for (uint32_t off = 0; off < 0x1400 && at < (int)sizeof line - 24; off += 4) {
    uint32_t v;
    if (!machine.read(machine.context, state.body + off, 4, &v)) break;
    for (int w = 0; w < 2; w++)
      if (p[w] && v >= p[w] && v < p[w] + 0x1400) at += snprintf(line + at, sizeof line - (size_t)at, " +%x=p%d+%x", off, w + 1, v - p[w]);
  }
  // And the other way: in players 1 and 2, words pointing into the shadow's body.
  for (int w = 0; w < 2; w++)
    for (uint32_t off = 0; p[w] && off < 0x1400 && at < (int)sizeof line - 24; off += 4) {
      uint32_t v;
      if (!machine.read(machine.context, p[w] + off, 4, &v)) break;
      if (v >= state.body && v < state.body + 0x1400) at += snprintf(line + at, sizeof line - (size_t)at, " p%d+%x=self+%x", w + 1, off, v - state.body);
    }
  fprintf(stderr, "shadow: scan %llu:%s\n", frames, at ? line : " none");
}

// SHADOW_PLAYER_SCAN=2 (test): every word in guest memory that holds player 1's, player 2's or the shadow's address,
// or their handle (the game's FlfHandleObj reference: the handle table slot at +4 followed by the serial at +8), once
// a second, as what came and went since the last look (the first look in full); with SHADOW_PLAYER_SCAN_DUMP=<file>
// the three bodies' bytes (0xF68 each) are appended there too (frame, then p1, p2, self). Diffing a second on a head
// with one beside shows where a ride lives.
enum { SCAN_MOST = 2048, SCAN_BODY = 0xF68 };
static uint32_t scan_seen[6][SCAN_MOST];
static int scan_count[6], scan_first = 1;
static FILE *scan_dump;

static void scan_where(char *line, int *at, int size, uint32_t address, const uint32_t bodies[3]) {
  static const char *names[3] = {"p1", "p2", "self"};
  if (*at > size - 24) return;
  for (int w = 0; w < 3; w++)
    if (bodies[w] && address >= bodies[w] && address < bodies[w] + SCAN_BODY) {
      *at += snprintf(line + *at, (size_t)(size - *at), " %s+%x", names[w], address - bodies[w]);
      return;
    }
  *at += snprintf(line + *at, (size_t)(size - *at), " %08x", address);
}

static int scan_has(const uint32_t *list, int count, uint32_t address) {
  for (int i = 0; i < count; i++)
    if (list[i] == address) return 1;
  return 0;
}

static void scan_memory(void) {
  uint32_t b[3] = {0, 0, state.body};
  if (!state.body || !sp_evaluate(&state, &spec, &machine, "p1", 0, &b[0]) || !sp_evaluate(&state, &spec, &machine, "p2", 0, &b[1])) return;
  static const struct { uint32_t base, size; } spans[2] = {{0x80000000u, 0x01800000u}, {0x90000000u, 0x04000000u}};
  static const char *names[3] = {"p1", "p2", "self"};
  static uint32_t now[6][SCAN_MOST];
  int count[6] = {0};
  uint32_t slot[3] = {0}, serial[3] = {0};
  int handle_came = 0;
  for (int w = 0; w < 3; w++)
    if (!b[w] || !machine_read(0, b[w] + 4, 4, &slot[w]) || !machine_read(0, b[w] + 8, 4, &serial[w])) slot[w] = 0;
  for (int s = 0; s < 2; s++) {
    uint8_t *m = memory(spans[s].base, spans[s].size);
    if (!m) continue;
    for (uint32_t off = 0; off + 8 <= spans[s].size; off += 4) {
      uint32_t v = (uint32_t)m[off] << 24 | (uint32_t)m[off + 1] << 16 | (uint32_t)m[off + 2] << 8 | m[off + 3];
      for (int w = 0; w < 3; w++) {
        if (b[w] && v == b[w] && count[w] < SCAN_MOST) now[w][count[w]++] = spans[s].base + off;
        if (slot[w] && v == slot[w]) {
          uint32_t next = (uint32_t)m[off + 4] << 24 | (uint32_t)m[off + 5] << 16 | (uint32_t)m[off + 6] << 8 | m[off + 7];
          if (next == serial[w] && count[3 + w] < SCAN_MOST) now[3 + w][count[3 + w]++] = spans[s].base + off;
        }
      }
    }
  }
  for (int k = 0; k < 6; k++) {
    char line[1200];
    int at = 0;
    for (int i = 0; i < count[k]; i++)
      if (scan_first || !scan_has(scan_seen[k], scan_count[k], now[k][i])) {
        if (!scan_first && at < (int)sizeof line - 24) at += snprintf(line + at, sizeof line - (size_t)at, " +");
        scan_where(line, &at, sizeof line, now[k][i], b);
      }
    for (int i = 0; !scan_first && i < scan_count[k]; i++)
      if (!scan_has(now[k], count[k], scan_seen[k][i])) {
        if (at < (int)sizeof line - 24) at += snprintf(line + at, sizeof line - (size_t)at, " -");
        scan_where(line, &at, sizeof line, scan_seen[k][i], b);
      }
    if (scan_first || at)
      fprintf(stderr, "shadow: scan2 %llu %s %s %d:%s\n", frames, names[k % 3], k < 3 ? "refs" : "handle", count[k], at ? line : " none");
    if (!scan_first && k >= 3 && count[k] > scan_count[k]) handle_came = 1;
    memcpy(scan_seen[k], now[k], sizeof(uint32_t) * (size_t)count[k]);
    scan_count[k] = count[k];
  }
  scan_first = 0;
  // SHADOW_PLAYER_SCAN_MEM=<prefix>: the whole of MEM1 into <prefix>.N.bin when a handle turns up somewhere new (a
  // ride list taking a rider, say), at most 3 times, at least 5 s apart.
  static int mem_dumps;
  static unsigned long long mem_at;
  const char *mem = word("SHADOW_PLAYER_SCAN_MEM");
  if (mem && handle_came && mem_dumps < 3 && (!mem_at || frames >= mem_at + 300)) {
    char name[400];
    snprintf(name, sizeof name, "%s.%d.bin", mem, mem_dumps);
    FILE *out = fopen(name, "wb");
    uint8_t *m = memory(0x80000000u, 0x01800000u);
    if (out && m) fwrite(m, 1, 0x01800000u, out), fprintf(stderr, "shadow: scan2 %llu mem dump %s (p1 %08x p2 %08x self %08x)\n", frames, name, b[0], b[1], b[2]);
    if (out) fclose(out);
    mem_dumps++, mem_at = frames;
  }
  const char *file = word("SHADOW_PLAYER_SCAN_DUMP");
  if (file && !scan_dump) scan_dump = fopen(file, "wb");
  if (scan_dump) {
    uint32_t f = (uint32_t)frames;
    fwrite(&f, 4, 1, scan_dump);
    for (int w = 0; w < 3; w++) {
      uint8_t *m = memory(b[w], SCAN_BODY);
      static const uint8_t zero[SCAN_BODY];
      fwrite(m ? m : zero, 1, SCAN_BODY, scan_dump);
    }
    fflush(scan_dump);
  }
}

// A test word (SHADOW_PLAYER_TRACE=1): who makes drawables, as the guest's return addresses, for a while from just
// before the shadow is made. Tells which of the game's entries build the body's parts.
static int trace_on, trace_left, draw_trace, window_open;
static uint32_t trace_seq;

static void trace_new(Cpu *c) {
  if (!trace_on || trace_left <= 0 || !(state.body || state.owning)) return;
  trace_left--;
  char text[200] = "";
  int at = 0;
  uint32_t frame = c->r[1];
  for (int depth = 0; depth < 10; depth++) {
    uint32_t next = 0, back = 0;
    if (!machine_read(0, frame, 4, &next) || !machine_read(0, next + 4, 4, &back)) break;
    at += snprintf(text + at, sizeof text - (size_t)at, " %08x", back);
    frame = next;
  }
  fprintf(stderr, "shadow: new drawable %08x %s lr %08x from%s\n", c->r[3], state.owning ? "(the shadow's)" : "(not taken)", c->lr, text);
}

static void watch_hook(Cpu *c, uint32_t address) {
  if (before_watch) before_watch(c, address);
  if (running) {  // One of this module's own calls reached an entry: only the drawables are followed.
    if (address == spec.obj_new) {
      trace_new(c);
      if (state.owning) sp_own_add(&state, c->r[3]);
    } else if (address == spec.obj_del) sp_own_remove(&state, c->r[3]);
    return;
  }
  machine.context = c;
  if (address == spec.obj_new) {
    trace_new(c);
    if (state.owning) sp_own_add(&state, c->r[3]);
  } else if (address == spec.obj_del) {
    sp_own_remove(&state, c->r[3]);
  } else if (address == spec.frame) {
    if (window_open) {  // a new frame: nothing carries over
      hw_write(PIPE, COMMAND_BP, 1);
      hw_write(PIPE, gx_tint_hide_mark_word(0), 4);
      window_open = 0;
    }
    sp_frame(&state, &spec, &machine, c->r[3]);
    if (tint_all == 1) mark(TINT_NUMBER);
    if (log_on && ++frames % 300 == 0) log_line();
    else if (log_on == 2 && frames % 30 == 0) {
      log_positions();
      if (scan_on == 1 && frames % 60 == 0) scan_body();
      if (scan_on == 2 && frames % 60 == 0) scan_memory();
    }
  } else if (address == spec.tick) {
    running = 1;
    SpEvent event = sp_tick(&state, &spec, &machine, c->r[3]);
    running = 0;
    if (event == SP_SPAWNED) fprintf(stderr, "shadow: spawn #%llu: body %08x, %d drawables\n", (unsigned long long)state.spawns, state.body, state.owned_count);
    else if (event == SP_FAILED) fprintf(stderr, "shadow: the spawn failed (try %d, next after %d frames)\n", state.failures, spec.delay * state.backoff);
  } else if (address == spec.end) {
    running = 1;
    sp_end(&state, &spec, &machine, c->r[3]);
    running = 0;
  }
}

static int alias_said;

static int skip_hook(Cpu *c, uint32_t address) {
  if (before_skip && before_skip(c, address)) return 1;
  if (pass_armed && address == pass_address && c->r[3] == pass_object) {
    pass_armed = 0;
    return 0;
  }
  if (address == spec.ride) {  // the game moving a rider by what it stands on: not between the shadow and a player
    machine.context = c;
    if (!sp_ride_broken(&state, &spec, &machine, c->r[3], c->r[4])) return 0;
    static const uint8_t none[12];  // the move it didn't make, where the caller wants it back
    uint8_t *out = c->r[6] ? memory(c->r[6], sizeof none) : 0;
    if (out) memcpy(out, none, sizeof none);
    return 1;
  }
  if (address == spec.update) {
    if (!state.body || c->r[3] != state.body || in_update) return 0;
    machine.context = c;
    if (!sp_alias_enter(&state, &spec, &machine) && spec.alias_count && !alias_said) {
      alias_said = 1;  // Once: the shadow then reads the controller its original does.
      fprintf(stderr, "shadow: the controller ranges can't be exchanged (an address that can't be read, or two that overlap)\n");
    }
    in_update = 1, state.owning++;
    run_wrapped(c, address);
    in_update = 0, state.owning--;
    sp_alias_leave(&state, &machine);
    shadow_updates++;
    // Its own update done, before anything is drawn: the `update` list, the side check, the push apart. Its calls
    // reach entries as the tick's do (running: only the drawables are followed).
    running = 1, state.owning++;
    sp_after_update(&state, &spec, &machine);
    running = 0, state.owning--;
    return 1;
  }
  if (window_open && !in_draw) {  // the next draw entry, whoever's: the shadow's hide window closes
    for (int i = 0; i < spec.draws; i++) {
      if (address != spec.draw[i]) continue;
      hw_write(PIPE, COMMAND_BP, 1);
      hw_write(PIPE, gx_tint_hide_mark_word(0), 4);
      window_open = 0;
      break;
    }
  }
  if (draw_trace && !in_draw) {  // the test word's trace: every draw entry, every object, marked in and out
    for (int i = 0; i < spec.draws; i++) {
      if (address != spec.draw[i]) continue;
      uint32_t seq = (++trace_seq & 0x7fffff) ? trace_seq & 0x7fffff : (++trace_seq & 0x7fffff), table = 0;
      machine_read(0, c->r[3], 4, &table);
      gx_trace_notes[seq & (GX_TRACE_RING - 1)] = (GxTraceNote){c->r[3], table, (uint32_t)i, c->r[4], (uint32_t)(state.owned_count && sp_own_has(&state, c->r[3]))};
      hw_write(PIPE, COMMAND_BP, 1);
      hw_write(PIPE, (uint32_t)GX_TRACE_REGISTER << 24 | seq, 4);
      int tint = !tint_all && gx_trace_notes[seq & (GX_TRACE_RING - 1)].owned && (spec.draw_any_pass[i] || sp_draw_pass(&spec, c->r[4]));
      in_draw = 1;
      if (tint) mark(TINT_NUMBER);
      run_wrapped(c, address);
      if (tint) mark(0);
      in_draw = 0;
      hw_write(PIPE, COMMAND_BP, 1);
      hw_write(PIPE, (uint32_t)GX_TRACE_REGISTER << 24 | seq | 0x800000, 4);
      return 1;
    }
  }
  if (in_draw || tint_all == 1) return 0;
  if (tint_all != 2 && (!state.owned_count || !sp_own_has(&state, c->r[3]))) return 0;
  for (int i = 0; i < spec.draws; i++) {
    if (address != spec.draw[i]) continue;
    if (!spec.draw_any_pass[i] && !sp_draw_pass(&spec, c->r[4])) return 0;
    uint32_t object = c->r[3];  // The draw leaves something else there.
    in_draw = 1;
    mark(TINT_NUMBER);
    run_wrapped(c, address);
    mark(0);
    in_draw = 0;
    if (spec.hide_count) {  // what the game draws for it straight after, outside the entry (gx_tint.h's hide window)
      hw_write(PIPE, COMMAND_BP, 1);
      hw_write(PIPE, gx_tint_hide_mark_word(TINT_NUMBER), 4);
      window_open = 1;
    }
    tinted_draws++, draws_by[i]++;
    if (log_on) note_kind(object);
    return 1;
  }
  return 0;
}

int shadow_player_start(void) {
  const char *on = word("SHADOW_PLAYERS");
  if (!on || strcmp(on, "1")) {
    if (on && strcmp(on, "0")) fprintf(stderr, "shadow: refused: SHADOW_PLAYERS=%s (want 0 or 1)\n", on);
    return 0;
  }
  void (*volatile *watch_at)(Cpu *, uint32_t) = title_symbol("wii_entry_watch");
  int (*volatile *skip_at)(Cpu *, uint32_t) = title_symbol("wii_entry_skip");
  const char *text = title_symbol("wii_entry_extra_profile");
  char why[160];
  // A profile from a file, for trying `sp` lines without a new translation: its hook and skip lines must still be
  // the title's (an entry the title wasn't translated with never calls in).
  const char *file = word("SHADOW_PLAYER_PROFILE");
  static char from_file[32768];
  if (text && file) {
    FILE *in = fopen(file, "r");
    size_t got = in ? fread(from_file, 1, sizeof from_file - 1, in) : 0;
    if (in) fclose(in);
    if (!got) {
      fprintf(stderr, "shadow: refused: SHADOW_PLAYER_PROFILE=%s can't be read\n", file);
      return 0;
    }
    from_file[got] = 0;
    text = from_file;
    fprintf(stderr, "shadow: the profile is read from %s\n", file);
  }
  if (!text || !watch_at || !skip_at || !sp_spec_parse(text, &spec, why, sizeof why)) {
    fprintf(stderr, "shadow: refused: %s\n", !text || !watch_at || !skip_at ? "this title was translated without a players' profile (--entry-hooks-extra)" : why);
    return 0;
  }
  if (spec.has_tint) {
    GxTint tint = {spec.hue_low, spec.hue_high, spec.hue_to, spec.tint_value, spec.tint_saturation};
    if (!gx_tint_define(TINT_NUMBER, &tint)) {
      fprintf(stderr, "shadow: refused: the tint is out of range\n");
      return 0;
    }
    gx_tint_hides_clear(TINT_NUMBER);
    for (int i = 0; i < spec.hide_count; i++) gx_tint_hide_rule(TINT_NUMBER, spec.hides[i], spec.hide_nth[i], spec.hide_near[i]);
  }
  sp_state_init(&state);
  machine = (SpMachine){0, machine_reg, machine_read, machine_write, machine_call, machine_say, machine_span};
  scan_on = word("SHADOW_PLAYER_SCAN") ? atoi(word("SHADOW_PLAYER_SCAN")) : 0;
  log_on = word("SHADOW_PLAYER_LOG") ? (atoi(word("SHADOW_PLAYER_LOG")) == 2 ? 2 : 1) : 0;
  trace_on = word("SHADOW_PLAYER_TRACE") != 0, trace_left = 400, draw_trace = word("SHADOW_PLAYER_DRAW_TRACE") != 0;
  tint_all = spec.has_tint && word("SHADOW_PLAYER_TINT_ALL") ? atoi(word("SHADOW_PLAYER_TINT_ALL")) : 0;
  before_watch = *watch_at, before_skip = *skip_at;
  *watch_at = watch_hook, *skip_at = skip_hook;
  fprintf(stderr, "shadow: on: tick %08x end %08x update %08x frame %08x, %d steps, %d aliases, %d draw entries, tint %s, leash %s, side %s, %d hidden parts, ride %08x (%d unride)\n",
          spec.tick, spec.end, spec.update, spec.frame, spec.step_count, spec.alias_count, spec.draws, spec.has_tint ? "on" : "none", spec.has_leash ? "on" : "none",
          spec.has_side ? (spec.has_apart ? "on, apart" : "on") : "none", spec.hide_count, spec.ride, spec.unride_count);
  return 1;
}
