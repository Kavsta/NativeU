// kirby3p: the shadow player's glue (runtime/shadow_player.c) run against a made-up game: the entry hooks it takes,
// the guest calls it makes from them, the wrapped update and draws. The real logic and tint beside it; the guest's
// memory window, with the processor, the dispatcher and the command pipe stood in for. Synthetic data only.
// One process per case (argv[1]): shadow_player_start takes the title's pointers once.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "gx_tint.h"
#include "shadow_player.h"
#include "title.h"

static int failures;
#define CHECK(what) do { if (!(what)) { printf("FAIL line %d: %s\n", __LINE__, #what); failures++; } } while (0)

Cpu cpu;
uint8_t *mem1, *mem2;

enum { MGR = 0x80001000u, P1 = 0x80002000u, BODY = 0x80003000u, ALIAS_A = 0x80004000u, ALIAS_B = 0x80004100u, SWITCH = 0x80005000u,
       STACK = 0x80200000u,
       F_BUILD = 0x80100100u, F_END = 0x80100104u, F_LIVE = 0x80100108u,
       TICK = 0x80110000u, END = 0x80110004u, FRAME = 0x80110008u, UPDATE = 0x8011000cu, NEW = 0x80110010u, DEL = 0x80110014u,
       DRAW = 0x80110018u, PAINT = 0x8011001cu,
       PART = 0x80300000u, PART2 = 0x80300040u, OTHER = 0x80300080u };

static const char *const PROFILE =
    "hook 80110000 sp_tick\nhook 80110004 sp_end\nhook 80110008 sp_frame\nskip 8011000c sp_update\n"
    "hook 80110010 sp_obj_new\nhook 80110014 sp_obj_del\nskip 80110018 sp_draw0\nskip 8011001c sp_paint0\n"
    "sp let mgr = [0x80005000]\nsp owner mgr\nsp delay 1\nsp alias 0x80004000 0x80004100 4\n"
    "sp spawn call body = 0x80100100 mgr 7\nsp end call 0x80100104 body\nsp live call 0x80100108 body\n"
    "sp draw_pass 6\nsp tint hue 170 280 135 0.55 1.0\n";

static void (*watch_pointer)(Cpu *, uint32_t);
static int (*skip_pointer)(Cpu *, uint32_t);
static const char *profile_text;
static int symbols_asked;

void *title_symbol(const char *name) {
  symbols_asked++;
  if (!strcmp(name, "wii_entry_watch")) return &watch_pointer;
  if (!strcmp(name, "wii_entry_skip")) return &skip_pointer;
  if (!strcmp(name, "wii_entry_extra_profile")) return (void *)profile_text;
  return 0;
}

// ---- what happened, in order ----
static char trail[512];
static void note(const char *what) { strncat(trail, what, sizeof trail - strlen(trail) - 2), strcat(trail, " "); }

void hw_write(uint32_t address, uint32_t value, int bytes) {
  if (address != 0xcc008000u) note("stray");
  else if (bytes == 1) note(value == 0x61 ? "bp" : "stray");
  else if (value == gx_tint_mark_word(1)) note("on");
  else note(value == gx_tint_mark_word(0) ? "off" : "stray");
}

static void nothing(void) {}
static uint32_t missing;  // A function said not to be translated.
GuestFunction translated_at(uint32_t address) { return address == missing ? 0 : nothing; }

static void clobber(Cpu *c) {
  for (int i = 0; i < 32; i++) c->r[i] = 0xbad00000u + (uint32_t)i, c->f[i] = -1.0, c->p[i] = -2.0;
  memset(c->cr, 0x0f, sizeof c->cr), memset(c->crb, 1, sizeof c->crb);
  c->lr = c->ctr = c->ca = c->so = c->ov = c->xer_string = 0x55;
}

static uint32_t build_arguments[2];
static int builds, ends, lives, updates, draws, built_cr0;
static uint8_t alias_seen[2];

// The guest's functions. A wrapped one (update, draw) asks the skip pointer again at its own entry, as translated code does.
void dispatch(uint32_t address) {
  Cpu *c = &cpu;
  if (address == F_BUILD) {
    builds++;
    build_arguments[0] = c->r[3], build_arguments[1] = c->r[4];
    built_cr0 = c->cr[0];
    watch_pointer(c, NEW + 0);  // the constructor of the body's first part, inside the spawn
    c->r[3] = PART2;
    watch_pointer(c, NEW);
    clobber(c);
    c->r[3] = BODY;
  } else if (address == F_END) {
    ends++;
    note("end");
    clobber(c);
  } else if (address == F_LIVE) {
    lives++;
    clobber(c);
  } else if (address == UPDATE || address == DRAW || address == PAINT) {
    CHECK(skip_pointer(c, address) == 0);  // its own entry lets the wrapped call through
    if (address == UPDATE) {
      updates++;
      alias_seen[0] = *host(ALIAS_A), alias_seen[1] = *host(ALIAS_B);
      c->r[3] = PART;
      watch_pointer(c, NEW);  // a drawable made in the shadow's update is the shadow's
      note("update");
    } else {
      draws++;
      note("draw");
    }
    c->crb[8] ^= 1;  // a callee may use these fields
    c->r[3] = 0;
  } else {
    CHECK(!"a call nothing asked for");
  }
}

static void put(uint32_t address, uint32_t value) { wr32(address, value); }

static void fill(Cpu *c) {
  for (int i = 0; i < 32; i++) c->r[i] = 0x1000u + (uint32_t)i, c->f[i] = i + 0.5, c->p[i] = i + 0.25;
  c->r[1] = STACK;
  c->r[13] = 0x80400000u;
  for (int i = 0; i < 32; i++) c->crb[i] = (uint8_t)(i % 3 == 0);
  memset(c->cr, 0, sizeof c->cr);
  c->lr = 11, c->ctr = 12, c->ca = 1, c->so = 1, c->ov = 1, c->xer_string = 5;
}

static void check_kept(const Cpu *c, const Cpu *was) {
  CHECK(!memcmp(c->r, was->r, sizeof c->r));
  CHECK(!memcmp(c->f, was->f, sizeof c->f) && !memcmp(c->p, was->p, sizeof c->p));
  CHECK(!memcmp(c->crb, was->crb, sizeof c->crb));
  CHECK(c->lr == was->lr && c->ctr == was->ctr && c->ca == was->ca && c->so == was->so && c->ov == was->ov && c->xer_string == was->xer_string);
}

static void hook(uint32_t address, uint32_t r3) {
  fill(&cpu);
  cpu.r[3] = r3;
  Cpu was = cpu;
  watch_pointer(&cpu, address);
  check_kept(&cpu, &was);
}

static int skips(uint32_t address, uint32_t r3, uint32_t r4) {
  fill(&cpu);
  cpu.r[3] = r3, cpu.r[4] = r4;
  uint8_t fields[12];
  memcpy(fields, cpu.crb + 8, sizeof fields);
  trail[0] = 0;
  int left = skip_pointer(&cpu, address);
  CHECK(!memcmp(fields, cpu.crb + 8, sizeof fields));
  return left;
}

static int earlier_watched, earlier_skip_says, earlier_skipped;
static void earlier_watch(Cpu *c, uint32_t address) { (void)c, (void)address, earlier_watched++; }
static int earlier_skip(Cpu *c, uint32_t address) { (void)c, (void)address, earlier_skipped++; return earlier_skip_says; }

static void game(void) {
  guest_memory_reserve();
  put(SWITCH, MGR);
  put(BODY, 1);  // a body that reads
  put(ALIAS_A, 0x11111111u), put(ALIAS_B, 0x22222222u);
  watch_pointer = earlier_watch, skip_pointer = earlier_skip;
  profile_text = PROFILE;
}

static void start_on(void) {
  setenv("WII_RECOMP_SHADOW_PLAYERS", "1", 1);
  CHECK(shadow_player_start() == 1);
  CHECK(watch_pointer != earlier_watch && skip_pointer != earlier_skip);
}

static void life(void) {
  start_on();
  // Before there is a shadow nothing is wrapped, and the earlier users are asked first.
  CHECK(!skips(UPDATE, BODY, 0) && !skips(DRAW, PART, 6) && !skips(PAINT, PART, 0));
  CHECK(!trail[0] && earlier_skipped == 3);
  hook(FRAME, 0);
  CHECK(earlier_watched == 1);

  // The tick makes it: the step's arguments, the caller's condition register handed on, every register given back.
  fill(&cpu);
  cpu.crb[0] = 0, cpu.crb[1] = 1, cpu.crb[2] = 1, cpu.crb[3] = 0;
  cpu.r[3] = MGR;
  Cpu was = cpu;
  watch_pointer(&cpu, TICK);
  CHECK(builds == 1 && build_arguments[0] == MGR && build_arguments[1] == 7);
  CHECK(built_cr0 == 6);
  check_kept(&cpu, &was);

  // Its update runs with the two ranges exchanged, once, and they come back; another actor's is left alone.
  CHECK(skips(UPDATE, BODY, 0) == 1);
  CHECK(updates == 1 && alias_seen[0] == 0x22 && alias_seen[1] == 0x11);
  CHECK(rd32(ALIAS_A) == 0x11111111u && rd32(ALIAS_B) == 0x22222222u);
  CHECK(!skips(UPDATE, BODY + 4, 0) && updates == 1);

  // What it draws is bracketed by the tint's marks: parts made in the spawn and in its update.
  CHECK(skips(DRAW, PART, 6) == 1 && !strcmp(trail, "bp on draw bp off "));
  CHECK(skips(DRAW, PART2, 6) == 1);
  CHECK(!skips(DRAW, PART, 5) && !trail[0]);            // not a drawing pass
  CHECK(!skips(DRAW, OTHER, 6) && !trail[0]);           // not the shadow's
  CHECK(skips(PAINT, PART, 0) == 1 && !strcmp(trail, "bp on draw bp off "));  // a painter draws in any pass
  CHECK(draws == 3);
  // A part destroyed is no longer tinted, one made outside the shadow's own work never was.
  hook(DEL, PART);
  CHECK(!skips(DRAW, PART, 6));
  hook(NEW, OTHER);
  CHECK(!skips(DRAW, OTHER, 6));

  // An earlier user that leaves an entry wins over the shadow's wrapping.
  earlier_skip_says = 1;
  CHECK(skips(UPDATE, BODY, 0) == 1 && updates == 1 && skips(DRAW, PART2, 6) == 1 && !trail[0]);
  earlier_skip_says = 0;

  hook(TICK, MGR);
  CHECK(lives == 1 && builds == 1);
  // The owner's destructor: the body's end step, then nothing of it is wrapped or tinted.
  trail[0] = 0;
  hook(END, MGR);
  CHECK(ends == 1);
  CHECK(!skips(UPDATE, BODY, 0) && !skips(DRAW, PART2, 6) && !trail[0]);
}

// A step the game can't take: nothing is called, nothing is left half made, the registers are the caller's.
static void refused_calls(void) {
  start_on();
  missing = F_BUILD;
  hook(TICK, MGR);
  CHECK(!builds && !skips(UPDATE, BODY, 0));
}

static void bad_stack(void) {
  start_on();
  fill(&cpu);
  cpu.r[1] = 0x100;  // no memory below it
  cpu.r[3] = MGR;
  Cpu was = cpu;
  watch_pointer(&cpu, TICK);
  check_kept(&cpu, &was);
  CHECK(!builds);
}

// The same word by its physical address is not one a profile may name: the owner is not read, nothing is built.
static void unaddressable_owner(void) {
  static char other[2048];
  snprintf(other, sizeof other, "%s", PROFILE);
  char *at = strstr(other, "[0x80005000]");
  memcpy(at, "[0x00005000]", 12);
  profile_text = other;
  start_on();
  hook(TICK, MGR);
  CHECK(!builds);
}

static void left_alone(int result) {
  CHECK(result == 0);
  CHECK(watch_pointer == earlier_watch && skip_pointer == earlier_skip);
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  unsetenv("WII_RECOMP_SHADOW_PLAYERS"), unsetenv("NX_WII_SHADOW_PLAYERS");
  game();
  if (!strcmp(which, "off")) {
    left_alone(shadow_player_start());
    setenv("WII_RECOMP_SHADOW_PLAYERS", "0", 1);
    left_alone(shadow_player_start());
    setenv("WII_RECOMP_SHADOW_PLAYERS", "yes", 1);
    left_alone(shadow_player_start());
    CHECK(!symbols_asked);
  } else if (!strcmp(which, "no_profile")) {
    setenv("WII_RECOMP_SHADOW_PLAYERS", "1", 1);
    profile_text = 0;
    left_alone(shadow_player_start());
    profile_text = "hook 80110000 sp_tick\n";
    left_alone(shadow_player_start());
  } else if (!strcmp(which, "console_word")) {  // NX_WII_ wins over WII_RECOMP_
    setenv("WII_RECOMP_SHADOW_PLAYERS", "0", 1);
    setenv("NX_WII_SHADOW_PLAYERS", "1", 1);
    CHECK(shadow_player_start() == 1 && watch_pointer != earlier_watch);
  } else if (!strcmp(which, "life")) {
    life();
  } else if (!strcmp(which, "refused_calls")) {
    refused_calls();
  } else if (!strcmp(which, "bad_stack")) {
    bad_stack();
  } else if (!strcmp(which, "no_owner")) {
    unaddressable_owner();
  } else {
    printf("unknown case\n");
    return 2;
  }
  if (!failures) printf("ok %s\n", which);
  return failures != 0;
}
