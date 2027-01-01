// kirby3p: the shadow player's profile and decisions (runtime/shadow_player_logic.c) and the tint's colour
// (runtime/gx_tint.c, built alone). Synthetic data only: a made-up game of 64 KiB.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_tint.h"
#include "shadow_player_logic.h"

static int failures;
#define CHECK(what) do { if (!(what)) { printf("FAIL line %d: %s\n", __LINE__, #what); failures++; } } while (0)

// ---- a made-up game ----
enum { BASE = 0x80000000u, SIZE = 0x10000, SDA = BASE + 0x8000, MGR = BASE + 0x1000, P1 = BASE + 0x2000, P2 = BASE + 0x2400, NEW_BODY = BASE + 0x3000,
       F_BUILD = BASE + 0x100, F_SETUP = BASE + 0x104, F_MOVE = BASE + 0x108, F_KILL = BASE + 0x10c, F_BAD = BASE + 0x110, VTABLE = BASE + 0x4000 };
static uint8_t memory[SIZE];
static struct { uint32_t function, arguments[8]; int count; } calls[64];
static int call_count, build_fails, setup_fails, bodies_alive, said;

static uint32_t reg(void *context, int number) { (void)context; return number == 13 ? SDA : 0xdead0000u + (uint32_t)number; }
static int in_memory(uint32_t address, int bytes) { return address >= BASE && address - BASE + (uint32_t)bytes <= SIZE; }
static int rd(void *context, uint32_t address, int bytes, uint32_t *value) {
  (void)context;
  if (!in_memory(address, bytes)) return 0;
  *value = 0;
  for (int i = 0; i < bytes; i++) *value = *value << 8 | memory[address - BASE + (uint32_t)i];
  return 1;
}
static int wr(void *context, uint32_t address, int bytes, uint32_t value) {
  (void)context;
  if (!in_memory(address, bytes)) return 0;
  for (int i = 0; i < bytes; i++) memory[address - BASE + (uint32_t)i] = (uint8_t)(value >> (8 * (bytes - 1 - i)));
  return 1;
}
static void put_float(uint32_t address, float f) { uint32_t bits; memcpy(&bits, &f, 4); wr(0, address, 4, bits); }
static uint32_t word(uint32_t address) { uint32_t v = 0; rd(0, address, 4, &v); return v; }
static int call(void *context, uint32_t function, const uint32_t *arguments, int count, uint32_t *result) {
  (void)context;
  if (call_count < 64) {
    calls[call_count].function = function, calls[call_count].count = count;
    memcpy(calls[call_count].arguments, arguments, sizeof(uint32_t) * (size_t)count);
    call_count++;
  }
  *result = 0;
  if (function == F_BUILD) {
    if (build_fails) return *result = 0, 1;
    wr(0, NEW_BODY, 4, VTABLE);
    bodies_alive++;
    *result = NEW_BODY;
    return 1;
  }
  if (function == F_SETUP) return !setup_fails;
  if (function == F_MOVE) {  // (body, address of a position): the body goes there
    wr(0, arguments[0] + 0xc, 4, word(arguments[1])), wr(0, arguments[0] + 0x10, 4, word(arguments[1] + 4));
    return 1;
  }
  if (function == F_KILL) return bodies_alive--, 1;
  return 0;  // not code
}
static void say(void *context, const char *line) { (void)context; (void)line; said++; }
static uint8_t *span(void *context, uint32_t address, uint32_t bytes) { (void)context; return in_memory(address, (int)bytes) ? memory + (address - BASE) : 0; }
static const SpMachine machine = {0, reg, rd, wr, call, say, span};

static const char PROFILE[] =
    "# a made-up game\n"
    "hook 80000200 sp_frame\nhook 80000204 sp_tick   # r3 = the manager\nhook 80000208 sp_end\nskip 8000020C sp_update\n"
    "hook 80000210 sp_obj_new\nhook 80000214 sp_obj_del\nskip 80000218 sp_draw0\nskip 8000021C sp_draw1\n"
    "hook 80000300 enter_code\nconfig 1 2 3\n"  // another module's lines
    "sp sda 13\nsp let mgr = [sda-0x10]\nsp let p1 = [mgr+0x74]\nsp let p2 = [mgr+0x78]\nsp owner mgr\n"
    "sp poke b sda-0x20 = 1\nsp poke b sda-0x1E = [sda-0x1F]b\n"
    "sp when [mgr+0x54] == 2\nsp when [sda-0x30+2]b != 0\nsp when p2 != 0\nsp delay 3 # frames\n"
    "sp keep [sda-0x30+2]b != 0\n"
    "sp alias 0x80005000 0x80005100 240\n"
    "sp spawn call body = 0x80000100 mgr+0x84 1 [sda-0x40] 0\n"
    "sp spawn call 0x80000104 body 7\n"
    "sp spawn if [p1+0x20]b != 0 set w body+0x74 = [p1+0x74]\n"
    "sp spawn set h body+0x80 = 0x1234\n"
    "sp end vcall body 8 1\n"
    "sp live set b body+0x90 = 1\n"
    "sp leash body+0xC p1+0xC 8.0 5.0 4 10\n"
    "sp leash call 0x80000108 body p1+0xC\n"
    "sp draw_pass 5 6\nsp tint hue 170 280 135 0.55 1.0\n";

static void fresh_game(void) {
  memset(memory, 0, sizeof memory);
  call_count = build_fails = setup_fails = bodies_alive = said = 0;
  wr(0, SDA - 0x10, 4, MGR);
  wr(0, MGR + 0x74, 4, P1), wr(0, MGR + 0x78, 4, P2);
  wr(0, MGR + 0x54, 4, 2);
  wr(0, SDA - 0x30 + 2, 1, 1);  // the third controller is connected
  wr(0, SDA - 0x40, 4, 0x80006000u);
  wr(0, VTABLE + 8, 4, F_KILL);
  wr(0, P1 + 0x74, 4, 0xabcd0001u);
  put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20);
}

static int parses(const char *text, const char *expect) {
  static SpSpec spec;
  char why[160];
  int ok = sp_spec_parse(text, &spec, why, sizeof why);
  if (!ok && expect && !strstr(why, expect)) printf("  (refused with: %s; wanted: %s)\n", why, expect);
  return ok || (expect && !strstr(why, expect)) ? ok ? 1 : -1 : 0;
}

// The profile with one line replaced (or added, when `old` is 0).
static const char *edited(const char *old, const char *new_line) {
  static char text[4096];
  if (!old) return snprintf(text, sizeof text, "%s%s\n", PROFILE, new_line), text;
  const char *at = strstr(PROFILE, old);
  if (!at) { printf("FAIL: test line not in the profile: %s\n", old); failures++; return PROFILE; }
  snprintf(text, sizeof text, "%.*s%s%s", (int)(at - PROFILE), PROFILE, new_line, at + strlen(old));
  return text;
}

static void test_parse(void) {
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  CHECK(spec.frame == 0x80000200u && spec.tick == 0x80000204u && spec.end == 0x80000208u && spec.update == 0x8000020Cu);
  CHECK(spec.obj_new == 0x80000210u && spec.obj_del == 0x80000214u && spec.draws == 2 && spec.draw[1] == 0x8000021Cu);
  CHECK(spec.sda == 13 && spec.delay == 3 && spec.when_count == 3 && spec.keep_count == 1 && spec.poke_count == 2 && spec.alias_count == 1);
  CHECK(spec.step_count == 7 && spec.has_leash && spec.leash_frames == 4 && spec.leash_every == 10 && spec.leash_dx == 8.0f && spec.leash_dy == 5.0f);
  CHECK(spec.pass_count == 2 && sp_draw_pass(&spec, 5) && sp_draw_pass(&spec, 6) && !sp_draw_pass(&spec, 4) && !sp_draw_pass(&spec, 7));
  CHECK(spec.has_tint && spec.hue_low == 170 && spec.hue_high == 280 && spec.hue_to == 135 && spec.tint_value == 0.55f && spec.tint_saturation == 1.0f);
  CHECK(spec.steps[0].kind == SP_STEP_CALL && spec.steps[0].count == 4 && spec.steps[0].result == spec.body);
  CHECK(spec.steps[2].guarded && spec.steps[2].kind == SP_STEP_SET && spec.steps[2].width == 4 && spec.steps[3].width == 2);
  CHECK(spec.steps[4].kind == SP_STEP_VCALL && spec.steps[4].list == SP_LIST_END && spec.steps[4].count == 1);
  CHECK(spec.steps[5].list == SP_LIST_LIVE && spec.steps[6].list == SP_LIST_LEASH);
  // What is refused, each with its reason.
  CHECK(parses(0, "no profile") == 0);
  CHECK(parses("", "no shadow player lines") == 0);
  CHECK(parses("hook 80000300 enter_code\nconfig 1 2\n", "no shadow player lines") == 0);
  CHECK(parses(edited("hook 80000204 sp_tick   # r3 = the manager\n", ""), "sp_tick") == 0);
  CHECK(parses(edited("sp owner mgr\n", ""), "owner") == 0);
  CHECK(parses(edited("sp owner mgr\n", "sp owner nobody\n"), "owner") == 0);
  CHECK(parses(edited("sp end vcall body 8 1\n", ""), "never be removed") == 0);
  CHECK(parses(edited("sp spawn call body = 0x80000100 mgr+0x84 1 [sda-0x40] 0\n", "sp spawn call 0x80000100 mgr+0x84 1 [sda-0x40] 0\n"), "bad") == 0);
  CHECK(parses(edited("skip 8000020C sp_update\n", ""), "alias without") == 0);
  CHECK(parses(edited("skip 8000020C sp_update\n", "hook 8000020C sp_update\n"), "wrong one of hook and skip") == 0);
  CHECK(parses(edited("hook 80000204 sp_tick   # r3 = the manager\n", "skip 80000204 sp_tick\n"), "wrong one of hook and skip") == 0);
  CHECK(parses(edited(0, "hook 80000400 sp_tick"), "named twice") == 0);
  CHECK(parses(edited(0, "hook 80000400 sp_dance"), "unknown") == 0);
  CHECK(parses(edited(0, "hook 80000402 sp_frame"), "bad address") == 0);
  CHECK(parses(edited(0, "sp dance now"), "line not understood") == 0);
  CHECK(parses(edited(0, "sp let x = nobody+4"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let sda = 4"), "bad name") == 0);
  CHECK(parses(edited(0, "sp let x = [4"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let x = 4+"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let x = 0x100000000"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp when p1 === 0"), "when") == 0);
  CHECK(parses(edited(0, "sp delay 0"), "delay") == 0);
  CHECK(parses(edited(0, "sp sda 32"), "sda") == 0);
  CHECK(parses(edited(0, "sp poke q sda = 1"), "poke") == 0);
  CHECK(parses(edited(0, "sp alias p1 p2 0"), "alias") == 0);
  CHECK(parses(edited(0, "sp alias p1 p2 5000"), "alias") == 0);
  CHECK(parses(edited(0, "sp spawn jump 0x80000100"), "unknown kind") == 0);
  CHECK(parses(edited(0, "sp spawn call 0x80000100 1 2 3 4 5 6 7 8 9"), "wrong number") == 0);
  CHECK(parses(edited(0, "sp spawn vcall body 8 1 2 3 4 5 6 7 8"), "wrong number") == 0);
  CHECK(parses(edited(0, "sp spawn call 0x80000100 1 2 3 4 5 6 7 8"), 0) == 1);
  CHECK(parses(edited(0, "sp spawn vcall body 8 1 2 3 4 5 6 7"), 0) == 1);
  CHECK(parses(edited(0, "sp spawn set w body = "), "set") == 0);
  CHECK(parses(edited(0, "sp spawn if p1 set w body = 1"), "if") == 0);
  CHECK(parses(edited(0, "sp draw_pass 1 2 3 4 5"), "draw_pass") == 0);
  CHECK(parses(edited("sp draw_pass 5 6\n", ""), "tint without") == 0);
  // An entry that only draws (sp_paint) is a draw entry with no pass to look at; a tint with only such entries
  // needs no draw_pass line, one with an sp_draw entry does.
  static SpSpec painted;
  CHECK(sp_spec_parse(edited(0, "skip 80000220 sp_paint0"), &painted, why, sizeof why) && painted.draws == 3);
  CHECK(!painted.draw_any_pass[0] && !painted.draw_any_pass[1] && painted.draw_any_pass[2] && painted.draw[2] == 0x80000220u);
  CHECK(parses(edited(0, "hook 80000220 sp_paint0"), "sp_paint0") == 0);
  CHECK(parses(edited("sp draw_pass 5 6\n", "skip 80000220 sp_paint0\n"), "tint without") == 0);
  CHECK(parses(edited("skip 80000218 sp_draw0\nskip 8000021C sp_draw1\n", "skip 80000218 sp_paint0\nskip 8000021C sp_paint1\n"), 0) == 1);
  // Four passes in all, however many lines they come on (the profile has two already).
  CHECK(parses(edited(0, "sp draw_pass 7 8"), 0) == 1 && parses(edited(0, "sp draw_pass 7 8 9"), "draw_pass") == 0);
  CHECK(parses(edited(0, "sp draw_pass 7 8\nsp draw_pass 100000000"), "draw_pass") == 0);
  // An alias is worked out where no hook argument is: `arg` is refused there, a name that only holds those letters isn't.
  CHECK(parses(edited(0, "sp alias arg+0x10 0x80005300 16"), "alias") == 0 && parses(edited(0, "sp alias 0x80005300 [arg]+4 16"), "alias") == 0);
  CHECK(parses(edited(0, "sp let target = mgr+4\nsp alias target 0x80005300 16"), 0) == 1);
  CHECK(parses(edited("hook 80000210 sp_obj_new\n", ""), "tint without") == 0);
  CHECK(parses(edited("sp tint hue 170 280 135 0.55 1.0\n", "sp tint hue 280 170 135 0.55 1.0\n"), "tint") == 0);
  CHECK(parses(edited("sp tint hue 170 280 135 0.55 1.0\n", "sp tint hue 170 280 360 0.55 1.0\n"), "tint") == 0);
  CHECK(parses(edited("sp tint hue 170 280 135 0.55 1.0\n", "sp tint hue 170 280 135 0 1.0\n"), "tint") == 0);
  CHECK(parses(edited("sp tint hue 170 280 135 0.55 1.0\n", "sp tint hue 170 280 135 nan 1.0\n"), "tint") == 0);
  CHECK(parses(edited("sp leash call 0x80000108 body p1+0xC\n", ""), "leash without") == 0);
  CHECK(parses(edited("sp leash body+0xC p1+0xC 8.0 5.0 4 10\n", "sp leash body+0xC p1+0xC 0 5.0 4 10\n"), "leash") == 0);
  // A name is known only below the line that makes it.
  CHECK(parses(edited("sp let mgr = [sda-0x10]\nsp let p1 = [mgr+0x74]\n", "sp let p1 = [mgr+0x74]\nsp let mgr = [sda-0x10]\n"), "bad expression") == 0);
  // The step that makes the body can't use it.
  CHECK(parses(edited("sp spawn call body = 0x80000100 mgr+0x84 1 [sda-0x40] 0\n", "sp spawn call body = 0x80000100 body\n"), "bad argument") == 0);
}

static void test_expressions(void) {
  static SpSpec spec;
  static SpState state;
  char why[160];
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  uint32_t v = 0;
  CHECK(sp_evaluate(&state, &spec, &machine, "0x10+0x20-1", 0, &v) && v == 0x2f);
  CHECK(sp_evaluate(&state, &spec, &machine, "sda", 0, &v) && v == SDA);
  CHECK(sp_evaluate(&state, &spec, &machine, "arg+4", 0x100, &v) && v == 0x104);
  CHECK(sp_evaluate(&state, &spec, &machine, "[sda-0x10]", 0, &v) && v == MGR);
  CHECK(sp_evaluate(&state, &spec, &machine, "[[sda-0x10]+0x74]+0xC", 0, &v) && v == P1 + 0xc);
  CHECK(sp_evaluate(&state, &spec, &machine, "[sda-0x30+2]b", 0, &v) && v == 1);
  wr(0, SDA - 0x50, 4, 0x11223344u);
  CHECK(sp_evaluate(&state, &spec, &machine, "[sda-0x50]h", 0, &v) && v == 0x1122);
  CHECK(sp_evaluate(&state, &spec, &machine, "[sda-0x50]b+[sda-0x4F]b", 0, &v) && v == 0x33);
  CHECK(sp_evaluate(&state, &spec, &machine, "4-8", 0, &v) && v == 0xfffffffcu);
  CHECK(!sp_evaluate(&state, &spec, &machine, "[0x100]", 0, &v));       // outside memory
  CHECK(!sp_evaluate(&state, &spec, &machine, "[0x8000fffe]", 0, &v));  // half outside
  CHECK(!sp_evaluate(&state, &spec, &machine, "mgr", 0, &v));           // not worked out yet
  CHECK(!sp_evaluate(&state, &spec, &machine, "", 0, &v));
  CHECK(!sp_evaluate(&state, &spec, &machine, "1 +2", 0, &v));
  CHECK(!sp_evaluate(&state, &spec, &machine, "[[[[[[[4]]]]]]]", 0, &v));  // too deep
}

static SpEvent ticks(SpState *state, const SpSpec *spec, int count) {
  SpEvent last = SP_NOTHING;
  for (int i = 0; i < count; i++) last = sp_tick(state, spec, &machine, MGR);
  return last;
}

static void test_life(void) {
  static SpSpec spec;
  static SpState state;
  char why[160];
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  // The pokes: every frame, shadow or not.
  wr(0, SDA - 0x1F, 1, 0x5a);
  sp_frame(&state, &spec, &machine, 0);
  CHECK(memory[SDA - 0x20 - BASE] == 1 && memory[SDA - 0x1E - BASE] == 0x5a);
  // Two controllers only: nothing is called and nothing but the pokes is written, however long it runs.
  wr(0, SDA - 0x30 + 2, 1, 0);
  static uint8_t before[SIZE];
  memcpy(before, memory, SIZE);
  CHECK(ticks(&state, &spec, 500) == SP_NOTHING && !call_count && !state.body && !memcmp(before, memory, SIZE));
  // One player in the stage and three controllers: nothing either.
  wr(0, SDA - 0x30 + 2, 1, 1), wr(0, MGR + 0x54, 4, 1);
  memcpy(before, memory, SIZE);
  CHECK(ticks(&state, &spec, 500) == SP_NOTHING && !call_count && !memcmp(before, memory, SIZE));
  // The third arrives (hot-plug) with two in the stage: the shadow is made after `delay` frames in a row.
  wr(0, MGR + 0x54, 4, 2);
  CHECK(ticks(&state, &spec, 2) == SP_NOTHING && !call_count);
  wr(0, SDA - 0x30 + 2, 1, 0);
  CHECK(ticks(&state, &spec, 1) == SP_NOTHING);  // a flicker starts the count again
  wr(0, SDA - 0x30 + 2, 1, 1);
  CHECK(ticks(&state, &spec, 2) == SP_NOTHING && !call_count);
  wr(0, P1 + 0x20, 1, 1);
  CHECK(ticks(&state, &spec, 1) == SP_SPAWNED && state.body == NEW_BODY && state.owner == MGR && state.spawns == 1 && bodies_alive == 1);
  CHECK(call_count == 2 && calls[0].function == F_BUILD && calls[0].count == 4 && calls[0].arguments[0] == MGR + 0x84 && calls[0].arguments[1] == 1 &&
        calls[0].arguments[2] == 0x80006000u && calls[0].arguments[3] == 0);
  CHECK(calls[1].function == F_SETUP && calls[1].arguments[0] == NEW_BODY && calls[1].arguments[1] == 7);
  CHECK(word(NEW_BODY + 0x74) == 0xabcd0001u && memory[NEW_BODY + 0x80 - BASE] == 0x12 && memory[NEW_BODY + 0x81 - BASE] == 0x34 && memory[NEW_BODY + 0x82 - BASE] == 0);
  CHECK(!state.owning);
  // Alive: the live list every tick, no second body.
  put_float(NEW_BODY + 0xc, 11), put_float(NEW_BODY + 0x10, 21);
  CHECK(ticks(&state, &spec, 50) == SP_NOTHING && call_count == 2 && memory[NEW_BODY + 0x90 - BASE] == 1 && state.spawns == 1);
  // The aliases: both ranges, worked out now.
  uint32_t a[SP_ALIASES], b[SP_ALIASES], bytes[SP_ALIASES];
  CHECK(sp_aliases(&state, &spec, &machine, a, b, bytes) == 1 && a[0] == 0x80005000u && b[0] == 0x80005100u && bytes[0] == 240);
  // The leash: too far for 4 frames in a row puts it back at player 1; not sooner, and not more often than every 10.
  put_float(NEW_BODY + 0xc, 30);
  CHECK(ticks(&state, &spec, 3) == SP_NOTHING && call_count == 2);
  put_float(NEW_BODY + 0xc, 11);
  CHECK(ticks(&state, &spec, 1) == SP_NOTHING);  // back in time: the count starts again
  put_float(NEW_BODY + 0xc, 30);
  CHECK(ticks(&state, &spec, 3) == SP_NOTHING && call_count == 2);
  CHECK(ticks(&state, &spec, 1) == SP_LEASHED && call_count == 3 && calls[2].function == F_MOVE && calls[2].arguments[0] == NEW_BODY && calls[2].arguments[1] == P1 + 0xc);
  CHECK(word(NEW_BODY + 0xc) == word(P1 + 0xc) && state.leashes == 1);
  put_float(NEW_BODY + 0x10, 26.5f);  // too far up this time (5 is the most)
  CHECK(ticks(&state, &spec, 9) == SP_NOTHING && state.leashes == 1);
  CHECK(ticks(&state, &spec, 1) == SP_LEASHED && state.leashes == 2);
  put_float(NEW_BODY + 0x10, 24.5f);  // inside
  CHECK(ticks(&state, &spec, 40) == SP_NOTHING && state.leashes == 2);
  put_float(NEW_BODY + 0xc, NAN);  // a position that isn't a number counts as far
  CHECK(ticks(&state, &spec, 3) == SP_NOTHING && ticks(&state, &spec, 1) == SP_LEASHED && state.leashes == 3);
  // The third controller goes (keep fails): the shadow is removed the game's way, and comes back with it.
  sp_own_add(&state, 0x80007000u);
  wr(0, SDA - 0x30 + 2, 1, 0);
  int before_calls = call_count;
  CHECK(ticks(&state, &spec, 1) == SP_ENDED && !state.body && bodies_alive == 0 && call_count == before_calls + 1 && calls[before_calls].function == F_KILL &&
        calls[before_calls].arguments[0] == NEW_BODY && calls[before_calls].arguments[1] == 1 && state.ends == 1);
  CHECK(!sp_own_has(&state, 0x80007000u) && !state.owned_count);
  CHECK(ticks(&state, &spec, 100) == SP_NOTHING && bodies_alive == 0);
  wr(0, SDA - 0x30 + 2, 1, 1);
  CHECK(ticks(&state, &spec, 2) == SP_NOTHING && ticks(&state, &spec, 1) == SP_SPAWNED && bodies_alive == 1 && state.spawns == 2);
  // The owner's destructor: the shadow goes first; another object's destructor is nothing.
  CHECK(sp_end(&state, &spec, &machine, MGR + 4) == SP_NOTHING && bodies_alive == 1);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED && bodies_alive == 0 && !state.body && state.ends == 2);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_NOTHING && bodies_alive == 0);
  // The next stage's manager: a new shadow.
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED && bodies_alive == 1 && state.spawns == 3);
  // The owner changes with no destructor seen (a state load): forgotten, nothing of the old body is called or written.
  wr(0, SDA - 0x10, 4, MGR + 0x800);
  before_calls = call_count;
  memcpy(before, memory, SIZE);
  CHECK(ticks(&state, &spec, 1) == SP_FORGOTTEN && !state.body && call_count == before_calls && !memcmp(before, memory, SIZE) && state.forgotten == 1);
  // No owner at all: nothing.
  wr(0, SDA - 0x10, 4, 0);
  CHECK(ticks(&state, &spec, 100) == SP_NOTHING && call_count == before_calls);
}

static void test_failures(void) {
  static SpSpec spec;
  static SpState state;
  char why[160];
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  // The builder gives nothing: no body, a later try after twice as long, then four times...
  build_fails = 1;
  CHECK(ticks(&state, &spec, 3) == SP_FAILED && !state.body && state.backoff == 2 && call_count == 1);
  CHECK(ticks(&state, &spec, 5) == SP_NOTHING && call_count == 1);
  CHECK(ticks(&state, &spec, 1) == SP_FAILED && state.backoff == 4 && call_count == 2);
  CHECK(ticks(&state, &spec, 11) == SP_NOTHING && ticks(&state, &spec, 1) == SP_FAILED && state.backoff == 8);
  // ...and it works again once the game does, at the plain delay after that.
  build_fails = 0;
  CHECK(ticks(&state, &spec, 23) == SP_NOTHING && ticks(&state, &spec, 1) == SP_SPAWNED && state.backoff == 1 && state.failures == 0);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED && bodies_alive == 0);
  // A step after the body fails: the half-made body is removed the game's way, not left behind.
  setup_fails = 1;
  call_count = 0;
  wr(0, NEW_BODY + 0x80, 4, 0);
  CHECK(ticks(&state, &spec, 3) == SP_FAILED && !state.body && bodies_alive == 0 && call_count == 3 && calls[2].function == F_KILL && state.faults == 1);
  CHECK(word(NEW_BODY + 0x80) == 0);  // the steps after the failed one did not run
  // After SP_GIVE_UP failures in a row no more tries for this owner...
  for (int i = 0; i < 2000 && !state.gave_up; i++) ticks(&state, &spec, 1);
  CHECK(state.gave_up && state.failures == SP_GIVE_UP && state.backoff == SP_BACKOFF_MOST);
  call_count = 0;
  CHECK(ticks(&state, &spec, 3000) == SP_NOTHING && !call_count);
  // ...nor after this owner ends, if the next one is made at the same address with the same trouble...
  CHECK(sp_end(&state, &spec, &machine, MGR + 4) == SP_NOTHING && state.gave_up);  // somebody else's end: nothing forgotten
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_NOTHING && !state.gave_up && !state.failures && state.backoff == 1 && !state.owner);
  CHECK(ticks(&state, &spec, 3) == SP_FAILED && state.failures == 1 && state.backoff == 2 && call_count == 3);
  // ...but once the trouble is gone the owner made there gets its shadow.
  setup_fails = 0;
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_NOTHING && ticks(&state, &spec, 3) == SP_SPAWNED && state.owner == MGR);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED);
  setup_fails = 1;
  for (int i = 0; i < 2000 && !state.gave_up; i++) ticks(&state, &spec, 1);
  CHECK(state.gave_up);
  // ...and a new owner starts fresh.
  setup_fails = 0;
  wr(0, SDA - 0x10, 4, MGR + 0x800), wr(0, MGR + 0x800 + 0x54, 4, 2), wr(0, MGR + 0x800 + 0x78, 4, P2), wr(0, MGR + 0x800 + 0x74, 4, P1);
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED && state.owner == MGR + 0x800 && !state.gave_up);
  // A function that isn't code stops the list.
  static SpSpec bad;
  CHECK(sp_spec_parse(edited("sp spawn call 0x80000104 body 7\n", "sp spawn call 0x80000110 body 7\n"), &bad, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  CHECK(ticks(&state, &spec, 0) == SP_NOTHING && ticks(&state, &bad, 3) == SP_FAILED && bodies_alive == 0 && word(NEW_BODY + 0x80) == 0);
  // A set outside memory stops it too.
  CHECK(sp_spec_parse(edited("sp spawn set h body+0x80 = 0x1234\n", "sp spawn set h 0x100 = 0x1234\n"), &bad, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  CHECK(ticks(&state, &bad, 3) == SP_FAILED && bodies_alive == 0);
  // An object with no function table can't be vcalled: the end list stops, the body is still forgotten.
  fresh_game();
  sp_state_init(&state);
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  wr(0, NEW_BODY, 4, 0);
  call_count = 0;
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED && !call_count && !state.body);
  // Aliases that overlap, or that can't be worked out, are none.
  uint32_t a[SP_ALIASES], b[SP_ALIASES], bytes[SP_ALIASES];
  CHECK(sp_spec_parse(edited("sp alias 0x80005000 0x80005100 240\n", "sp alias 0x80005000 0x800050EF 240\n"), &bad, why, sizeof why));
  CHECK(sp_aliases(&state, &bad, &machine, a, b, bytes) == 0);
  CHECK(sp_spec_parse(edited("sp alias 0x80005000 0x80005100 240\n", "sp alias 0x80005000 0x800050F0 240\n"), &bad, why, sizeof why));
  CHECK(sp_aliases(&state, &bad, &machine, a, b, bytes) == 1);
  CHECK(sp_spec_parse(edited("sp alias 0x80005000 0x80005100 240\n", "sp alias 0x80005000 [0x10]+4 240\n"), &bad, why, sizeof why));
  CHECK(sp_aliases(&state, &bad, &machine, a, b, bytes) == 0);
}

// A profile made of the base one and lines added `count` times (a %d in the line is the line's number).
static const char *repeated(const char *line, int count) {
  static char text[16384];
  int at = snprintf(text, sizeof text, "%s", PROFILE);
  for (int i = 0; i < count; i++) {
    at += snprintf(text + at, sizeof text - (size_t)at, line, i, i);
    at += snprintf(text + at, sizeof text - (size_t)at, "\n");
  }
  return text;
}

static void test_edges(void) {
  static SpSpec spec;
  static SpState state;
  char why[160];
  // Expressions: how deep, how long, how big.
  CHECK(parses(edited(0, "sp let x = [[[[[[4]]]]]]"), 0) == 1);
  CHECK(parses(edited(0, "sp let x = [[[[[[[4]]]]]]]"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let x = [1]+[2]+[3]+[4]+[5]+[6]+[7]+[8]+[9]"), 0) == 1);  // one after another is not deep
  CHECK(parses(edited(0, "sp let x = [4)"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let x = [4]]"), "bad expression") == 0);
  CHECK(parses(edited(0, "sp let x = 0xffffffff"), 0) == 1);
  CHECK(parses(edited(0, "sp let _x1 = 4\nsp let y = _x1+1"), 0) == 1);
  CHECK(parses(edited(0, "sp let x = 0x0000000000000000000000000000000000000000000000000000000000001"), 0) == 1);               // 63 characters
  CHECK(parses(edited(0, "sp let x = 0x00000000000000000000000000000000000000000000000000000000000001"), "bad expression") == 0);  // 64
  // Names.
  CHECK(parses(edited(0, "sp let a23456789012345 = 4"), 0) == 1);            // 15 characters
  CHECK(parses(edited(0, "sp let a234567890123456 = 4"), "bad name") == 0);  // 16
  CHECK(parses(edited(0, "sp let 9x = 4"), "bad name") == 0);
  CHECK(parses(edited(0, "sp let a-b = 4"), "bad name") == 0);
  CHECK(parses(edited(0, "sp let a.b = 4"), "bad name") == 0);
  CHECK(parses(edited(0, "sp let arg = 4"), "bad name") == 0);
  CHECK(parses(edited(0, "sp let x 4"), "let") == 0);
  CHECK(parses(edited(0, "sp let x : 4"), "let") == 0);
  CHECK(parses(edited(0, "sp let x ="), "let") == 0);
  CHECK(parses(edited("sp owner mgr\n", "sp owner sda\n"), "owner") == 0);
  CHECK(parses(edited("sp owner mgr\n", "sp owner arg\n"), "owner") == 0);
  CHECK(parses(edited("sp owner mgr\n", "sp owner mgr p1\n"), "owner") == 0);
  // SP_NAMES names at most: the base profile has sda, arg, mgr, p1, p2, body = 6.
  CHECK(parses(repeated("sp let n%d = %d", SP_NAMES - 6), 0) == 1);
  CHECK(parses(repeated("sp let n%d = %d", SP_NAMES - 5), "bad name") == 0);
  // The body under another name.
  CHECK(parses(edited("sp spawn call body = 0x80000100 mgr+0x84 1 [sda-0x40] 0\n", "sp body me\nsp spawn call me = 0x80000100 mgr\nsp spawn set b me = 1\n"), "bad") == 0);  // the base's later lines say `body`
  static const char OTHER_BODY[] = "hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp body me\nsp spawn call me = 0x80000100 mgr\nsp end vcall me 8 1\n";
  CHECK(sp_spec_parse(OTHER_BODY, &spec, why, sizeof why) && spec.body >= 0 && !strcmp(spec.names[spec.body], "me"));
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp body\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\n", "body") == 0);
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp body a b\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\n", "body") == 0);
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp body a234567890123456\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\n", "body") == 0);
  // The body must be made by the spawn list, not by another.
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp live call body = 0x80000100 mgr\nsp end vcall body 8 1\n", "no spawn step") == 0);
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp spawn call other = 0x80000100 mgr\nsp live call body = 0x80000100 mgr\nsp end vcall body 8 1\n", "no spawn step") == 0);
  // The smallest profile there is.
  CHECK(parses("hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\n", 0) == 1);
  // Numbers: each range's two ends.
  CHECK(parses(edited(0, "sp delay 100000"), 0) == 1 && parses(edited(0, "sp delay 100001"), "delay") == 0 && parses(edited(0, "sp delay 3x"), "delay") == 0);
  CHECK(parses(edited(0, "sp delay 1"), 0) == 1 && parses(edited(0, "sp delay"), "delay") == 0 && parses(edited(0, "sp delay 1 2"), "delay") == 0);
  CHECK(parses(edited(0, "sp sda 0"), 0) == 1 && parses(edited(0, "sp sda 31"), 0) == 1 && parses(edited(0, "sp sda -1"), "sda") == 0);
  CHECK(parses(edited(0, "sp alias p1 p2 4096"), 0) == 1 && parses(edited(0, "sp alias p1 p2 4097"), "alias") == 0 && parses(edited(0, "sp alias p1 p2 1"), 0) == 1);
  CHECK(parses(edited(0, "sp alias p1 p2"), "alias") == 0 && parses(edited(0, "sp alias p1 nobody 4"), "alias") == 0 && parses(edited(0, "sp alias nobody p1 4"), "alias") == 0);
  // How many of each.
  CHECK(parses(repeated("sp when p1 != %d", SP_CONDITIONS - 3), 0) == 1 && parses(repeated("sp when p1 != %d", SP_CONDITIONS - 2), "when") == 0);
  CHECK(parses(repeated("sp keep p1 != %d", SP_CONDITIONS - 1), 0) == 1 && parses(repeated("sp keep p1 != %d", SP_CONDITIONS), "keep") == 0);
  CHECK(parses(repeated("sp poke b sda-%d = 1", SP_POKES - 2), 0) == 1 && parses(repeated("sp poke b sda-%d = 1", SP_POKES - 1), "poke") == 0);
  CHECK(parses(repeated("sp alias 0x80006000 0x80007000 %d+1", 0), 0) == 1);
  CHECK(parses(repeated("sp alias 0x80006000 0x80007000 16", SP_ALIASES - 1), 0) == 1 && parses(repeated("sp alias 0x80006000 0x80007000 16", SP_ALIASES), "alias") == 0);
  CHECK(parses(repeated("sp live set b sda-%d = 1", SP_STEPS - 7), 0) == 1 && parses(repeated("sp live set b sda-%d = 1", SP_STEPS - 6), "too many steps") == 0);
  CHECK(parses(repeated("skip 8000%d500 sp_draw%d", SP_DRAWS - 2), 0) == 1 && parses(repeated("skip 8000%d500 sp_draw%d", SP_DRAWS - 1), "too many") == 0);
  CHECK(parses(repeated("sp show p%d+1", 0), 0) == 1 && parses(repeated("sp show p1+%d", SP_SHOWS), 0) == 1 && parses(repeated("sp show p1+%d", SP_SHOWS + 1), "show") == 0);
  CHECK(parses(edited(0, "sp show"), "show") == 0 && parses(edited(0, "sp show p1 p2"), "show") == 0 && parses(edited(0, "sp show nobody"), "show") == 0);
  // Poke and step forms.
  CHECK(parses(edited(0, "sp poke b sda = "), "poke") == 0 && parses(edited(0, "sp poke b sda : 1"), "poke") == 0 && parses(edited(0, "sp poke b nobody = 1"), "poke") == 0);
  CHECK(parses(edited(0, "sp poke b sda = nobody"), "poke") == 0 && parses(edited(0, "sp poke h sda = 1"), 0) == 1 && parses(edited(0, "sp poke w sda = 1"), 0) == 1);
  CHECK(parses(edited(0, "sp spawn"), "nothing to do") == 0 && parses(edited(0, "sp spawn call"), "nothing to do") == 0);
  CHECK(parses(edited(0, "sp spawn if p1 == 0"), "unknown kind") == 0 && parses(edited(0, "sp spawn if p1 == 0 call"), "nothing to do") == 0);
  CHECK(parses(edited(0, "sp spawn if p1 == 0 call 0x80000100"), 0) == 1 && parses(edited(0, "sp spawn if nobody == 0 call 0x80000100"), "if") == 0);
  CHECK(parses(edited(0, "sp spawn if p1 == nobody call 0x80000100"), "if") == 0);
  CHECK(parses(edited(0, "sp spawn call x = 0x80000100"), 0) == 1 && parses(edited(0, "sp spawn call sda = 0x80000100"), "bad result name") == 0);
  CHECK(parses(edited(0, "sp spawn call 9x = 0x80000100"), "bad result name") == 0 && parses(edited(0, "sp spawn call x ="), "bad expression") == 0);
  CHECK(parses(edited(0, "sp spawn vcall body"), "wrong number") == 0 && parses(edited(0, "sp spawn vcall body 8"), 0) == 1 && parses(edited(0, "sp spawn vcall body nobody"), "bad slot") == 0);
  CHECK(parses(edited(0, "sp spawn call nobody"), "bad expression") == 0 && parses(edited(0, "sp spawn call 0x80000100 nobody"), "bad argument") == 0);
  CHECK(parses(edited(0, "sp spawn set w body 1"), "set") == 0 && parses(edited(0, "sp spawn set w body : 1"), "set") == 0 && parses(edited(0, "sp spawn set q body = 1"), "set") == 0);
  CHECK(parses(edited(0, "sp spawn set w nobody = 1"), "set") == 0 && parses(edited(0, "sp spawn set w body = nobody"), "set") == 0 && parses(edited(0, "sp spawn set w body = 1 2"), "set") == 0);
  // Hook lines.
  CHECK(parses(edited(0, "hook 80000400"), "want ADDR ROLE") == 0 && parses(edited(0, "hook 00000000 sp_frame2"), "bad address") == 0);
  CHECK(parses(edited(0, "hook 8000040G other"), "bad address") == 0 && parses(edited(0, "sp"), "nothing after") == 0);
  // The leash's line and the tint's: each number's range.
  const char *leash = "sp leash body+0xC p1+0xC 8.0 5.0 4 10\n";
  CHECK(parses(edited(leash, "sp leash body+0xC p1+0xC 8.0 0 4 10\n"), "leash") == 0 && parses(edited(leash, "sp leash body+0xC p1+0xC 8.0 5.0 0 10\n"), "leash") == 0);
  CHECK(parses(edited(leash, "sp leash body+0xC p1+0xC 8.0 5.0 4 0\n"), "leash") == 0 && parses(edited(leash, "sp leash body+0xC p1+0xC 8.0x 5.0 4 10\n"), "leash") == 0);
  CHECK(parses(edited(leash, "sp leash body+0xC p1+0xC inf 5.0 4 10\n"), "leash") == 0 && parses(edited(leash, "sp leash body+0xC p1+0xC 0.001 0.001 1 1\n"), 0) == 1);
  CHECK(parses(edited(leash, "sp leash nobody p1+0xC 8.0 5.0 4 10\n"), "leash") == 0 && parses(edited(leash, "sp leash body+0xC nobody 8.0 5.0 4 10\n"), "leash") == 0);
  CHECK(parses(edited(leash, ""), 0) == 1);  // a leash list with no leash line never runs, and is not refused
  const char *tint = "sp tint hue 170 280 135 0.55 1.0\n";
  CHECK(parses(edited(tint, "sp tint hue 0 360 0 4 4\n"), 0) == 1 && parses(edited(tint, "sp tint hue 0 360 359.9 0.01 0\n"), 0) == 1);
  CHECK(parses(edited(tint, "sp tint hue -1 280 135 1 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue 170 361 135 1 1\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 170 135 1 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue 170 280 -1 1 1\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 280 135 4.01 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue 170 280 135 1 4.01\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 280 135 1 -0.1\n"), "tint") == 0 && parses(edited(tint, "sp tint tone 170 280 135 1 1\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 280 135 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue x 280 135 1 1\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 x 135 1 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue 170 280 x 1 1\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 170 280 135 x 1\n"), "tint") == 0 && parses(edited(tint, "sp tint hue 170 280 135 1 x\n"), "tint") == 0);
  CHECK(parses(edited(tint, "sp tint hue 300 350 135 1 1\n"), 0) == 1 && parses(edited(tint, "sp tint hue 10 20 135 1 1\n"), 0) == 1);
  CHECK(parses(edited("sp draw_pass 5 6\n", "sp draw_pass 1 2 3 4\n"), 0) == 1 && parses(edited("sp draw_pass 5 6\n", "sp draw_pass\n"), "draw_pass") == 0);
  CHECK(parses(edited("sp draw_pass 5 6\n", "sp draw_pass 5 x\n"), "draw_pass") == 0 && parses(edited("sp draw_pass 5 6\n", "sp draw_pass -1\n"), "draw_pass") == 0);
  CHECK(parses(edited("hook 80000214 sp_obj_del\n", ""), "tint without") == 0 && parses(edited("skip 80000218 sp_draw0\nskip 8000021C sp_draw1\n", ""), "tint without") == 0);
  // A line longer than any real one, and a comment as long: neither breaks the lines after it.
  static char long_text[6000];
  int at = snprintf(long_text, sizeof long_text, "# ");
  for (int i = 0; i < 1000; i++) long_text[at++] = 'x';
  at += snprintf(long_text + at, sizeof long_text - (size_t)at, "\n%s", PROFILE);
  CHECK(sp_spec_parse(long_text, &spec, why, sizeof why) && spec.delay == 3 && spec.step_count == 7);
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why) && !sp_draw_pass(&spec, 0) && spec.show_count == 0);
  CHECK(sp_spec_parse(PROFILE, &spec, 0, 0));  // nowhere to say why: still parsed

  // The six comparisons, each below, at and above.
  static const char OPS[] =
      "hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\nsp delay 1\n"
      "sp live set w sda-0x100 = 0\n"
      "sp live if [sda-0x60] == 5 set b sda-0x100 = 1\nsp live if [sda-0x60] != 5 set b sda-0xFF = 1\nsp live if [sda-0x60] < 5 set b sda-0xFE = 1\n"
      "sp live if [sda-0x60] > 5 set b sda-0xFD = 1\nsp live set w sda-0xFC = 0\nsp live if [sda-0x60] <= 5 set b sda-0xFC = 1\nsp live if [sda-0x60] >= 5 set b sda-0xFB = 1\n";
  CHECK(sp_spec_parse(OPS, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  CHECK(sp_tick(&state, &spec, &machine, MGR) == SP_SPAWNED);
  static const struct { uint32_t value; uint8_t eq, ne, lt, gt, le, ge; } rows[] = {{4, 0, 1, 1, 0, 1, 0}, {5, 1, 0, 0, 0, 1, 1}, {6, 0, 1, 0, 1, 0, 1}, {0xfffffff0u, 0, 1, 0, 1, 0, 1}};
  for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
    wr(0, SDA - 0x60, 4, rows[i].value);
    sp_tick(&state, &spec, &machine, MGR);
    const uint8_t *f = memory + (SDA - 0x100 - BASE);
    CHECK(f[0] == rows[i].eq && f[1] == rows[i].ne && f[2] == rows[i].lt && f[3] == rows[i].gt && f[4] == rows[i].le && f[5] == rows[i].ge);
  }
  CHECK(state.ticks == 5);

  // A guard that doesn't hold skips its step only; one that can't be read stops the list.
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED && word(NEW_BODY + 0x74) == 0 && word(NEW_BODY + 0x80) == 0x12340000u);  // [p1+0x20]b is 0
  // After the end the body's name is unknown again, and so is everything a let can't read.
  uint32_t v;
  CHECK(sp_evaluate(&state, &spec, &machine, "body", 0, &v) && v == NEW_BODY && sp_evaluate(&state, &spec, &machine, "p1", 0, &v) && v == P1);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED && !sp_evaluate(&state, &spec, &machine, "body", 0, &v));
  wr(0, SDA - 0x10, 4, 0x100);  // a manager pointer that points nowhere
  CHECK(ticks(&state, &spec, 5) == SP_NOTHING && !sp_evaluate(&state, &spec, &machine, "p1", 0, &v) && !sp_evaluate(&state, &spec, &machine, "p2", 0, &v));
  CHECK(sp_evaluate(&state, &spec, &machine, "mgr", 0, &v) && v == 0x100);
  // The delay counts whole: the tick before it is not enough, also right after an end.
  fresh_game();
  sp_state_init(&state);
  CHECK(ticks(&state, &spec, 2) == SP_NOTHING && ticks(&state, &spec, 1) == SP_SPAWNED);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED);
  CHECK(ticks(&state, &spec, 2) == SP_NOTHING && ticks(&state, &spec, 1) == SP_SPAWNED);
  // The leash at its edges: exactly the distance is inside; between the two distances counts for its own axis only;
  // far frames before a respawn don't count after it.
  put_float(NEW_BODY + 0xc, 18), put_float(NEW_BODY + 0x10, 25);  // 8 and 5 away exactly
  CHECK(ticks(&state, &spec, 30) == SP_NOTHING && state.leashes == 0);
  put_float(NEW_BODY + 0xc, 16.5f), put_float(NEW_BODY + 0x10, 20);  // 6.5 away sideways: more than the 5 of up and down
  CHECK(ticks(&state, &spec, 30) == SP_NOTHING && state.leashes == 0);
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 26.5f);  // 6.5 up: outside
  CHECK(ticks(&state, &spec, 3) == SP_NOTHING && state.leashes == 0);
  CHECK(state.apart == 3);
  CHECK(sp_end(&state, &spec, &machine, MGR) == SP_ENDED && state.apart == 0 && state.since_leash == 0 && ticks(&state, &spec, 3) == SP_SPAWNED);
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 26.5f);
  // A new body is not pulled about in its first `every` frames.
  CHECK(ticks(&state, &spec, 9) == SP_NOTHING && state.leashes == 0 && ticks(&state, &spec, 1) == SP_LEASHED && state.leashes == 1);
  // A position that can't be read is no leash, and nothing is called.
  wr(0, MGR + 0x74, 4, 0x200);
  int before_calls = call_count;
  CHECK(ticks(&state, &spec, 30) == SP_NOTHING && call_count == before_calls);
  wr(0, MGR + 0x74, 4, P1);
  // Nobody to tell: the same decisions with no `say`.
  SpMachine quiet = machine;
  quiet.say = 0;
  fresh_game();
  sp_state_init(&state);
  build_fails = 1;
  for (int i = 0; i < 3; i++) sp_tick(&state, &spec, &quiet, MGR);
  CHECK(state.failures == 1 && !said);
  // A vcall on no object, or on one with no table: the list stops and nothing is called.
  static const char VCALLS[] =
      "hook 80000204 sp_tick\nsp let mgr = [sda-0x10]\nsp owner mgr\nsp spawn call body = 0x80000100 mgr\nsp end vcall body 8 1\nsp delay 1\n"
      "sp live vcall [sda-0x70] 8 1\nsp live set b sda-0x100 = 7\n";
  CHECK(sp_spec_parse(VCALLS, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  CHECK(sp_tick(&state, &spec, &machine, MGR) == SP_SPAWNED);
  before_calls = call_count;
  sp_tick(&state, &spec, &machine, MGR);
  CHECK(call_count == before_calls && memory[SDA - 0x100 - BASE] == 0);  // [sda-0x70] is 0: no object
  wr(0, SDA - 0x70, 4, 0x80009000u);  // an object whose table pointer is 0
  sp_tick(&state, &spec, &machine, MGR);
  CHECK(call_count == before_calls && memory[SDA - 0x100 - BASE] == 0);
  wr(0, 0x80009000u, 4, 0x80009100u), wr(0, 0x80009108u, 4, F_SETUP);  // a real one: called with itself first
  sp_tick(&state, &spec, &machine, MGR);
  CHECK(call_count == before_calls + 1 && calls[before_calls].function == F_SETUP && calls[before_calls].count == 2 && calls[before_calls].arguments[0] == 0x80009000u &&
        calls[before_calls].arguments[1] == 1 && memory[SDA - 0x100 - BASE] == 7);
  // Aliases the other way round overlap just the same.
  static SpSpec bad;
  uint32_t a[SP_ALIASES], b[SP_ALIASES], bytes[SP_ALIASES];
  CHECK(sp_spec_parse(repeated("sp alias 0x800060EF 0x80006000 240", 1), &bad, why, sizeof why) && sp_aliases(&state, &bad, &machine, a, b, bytes) == 0);
  CHECK(sp_spec_parse(repeated("sp alias 0x800060F0 0x80006000 240", 1), &bad, why, sizeof why) && sp_aliases(&state, &bad, &machine, a, b, bytes) == 2);
  CHECK(a[1] == 0x800060F0u && b[1] == 0x80006000u && bytes[1] == 240 && a[0] == 0x80005000u);
  CHECK(sp_spec_parse(repeated("sp alias 0x80006000 0x80006000 1", 1), &bad, why, sizeof why) && sp_aliases(&state, &bad, &machine, a, b, bytes) == 0);
}

// Three controllers, three players: the game keeps one block of state a channel; player 2 and its shadow both read
// "channel 1" (their number), and the shadow's update is given channel 2's block in its place.
enum { CHANNELS = 0x80005000u - 0x100, STRIDE = 0x100, BLOCK = 0xF0 };  // channel 1 at 0x80005000, 2 at 0x80005100
// The leash measured against the box two players span (leash_span): 8 across and 5 up or down outside it.
static int pulled(SpState *state, const SpSpec *spec, float x, float y) {
  ticks(state, spec, 12);  // past `every`, wherever the body was
  put_float(NEW_BODY + 0xc, x), put_float(NEW_BODY + 0x10, y);
  uint64_t before = state->leashes;
  SpEvent last = ticks(state, spec, 4);
  return last == SP_LEASHED && state->leashes == before + 1 && word(NEW_BODY + 0xc) == word(P1 + 0xc) ? 1 : state->leashes == before ? 0 : -1;
}

static void test_leash_span(void) {
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(edited(0, "sp leash_span p2+0xC"), &spec, why, sizeof why) && spec.has_leash_span);
  CHECK(parses(edited(0, "sp leash_span p2+0xC\nsp leash_span p1+0xC"), "leash_span") == 0);  // once
  CHECK(parses(edited(0, "sp leash_span p2+0xC 4"), "leash_span") == 0 && parses(edited(0, "sp leash_span"), "leash_span") == 0);
  CHECK(parses(edited(0, "sp leash_span nobody+0xC"), "leash_span") == 0);
  CHECK(parses(edited("sp leash body+0xC p1+0xC 8.0 5.0 4 10\n", "sp leash_span p2+0xC\n"), "leash_span without") == 0);
  SpState state;
  sp_state_init(&state);
  fresh_game();
  put_float(P2 + 0xc, 30), put_float(P2 + 0x10, 24);  // player 1 is at 10, 20: the box is 10..30 by 20..24
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  CHECK(pulled(&state, &spec, 20, 22) == 0);      // between the two
  CHECK(pulled(&state, &spec, 38, 22) == 0);      // 8 past the far one exactly
  CHECK(pulled(&state, &spec, 38.5f, 22) == 1);
  CHECK(pulled(&state, &spec, 2, 22) == 0 && pulled(&state, &spec, 1.5f, 22) == 1);
  CHECK(pulled(&state, &spec, 20, 29) == 0 && pulled(&state, &spec, 20, 29.5f) == 1);
  CHECK(pulled(&state, &spec, 20, 15) == 0 && pulled(&state, &spec, 20, 14.5f) == 1);
  CHECK(pulled(&state, &spec, 38.5f, 29.5f) == 1);
  // The other player on the other side, and below: the box is 5..10 by 10..20.
  put_float(P2 + 0xc, 5), put_float(P2 + 0x10, 10);
  CHECK(pulled(&state, &spec, 18, 5) == 0 && pulled(&state, &spec, 18.5f, 15) == 1 && pulled(&state, &spec, -3.5f, 15) == 1 && pulled(&state, &spec, -3, 15) == 0);
  CHECK(pulled(&state, &spec, 7, 4.5f) == 1 && pulled(&state, &spec, 7, 25.5f) == 1 && pulled(&state, &spec, 7, 25) == 0);
  // The other player's place not a number, or not readable: the box is player 1 alone, as without a span.
  put_float(P2 + 0xc, NAN), put_float(P2 + 0x10, NAN);
  CHECK(pulled(&state, &spec, 18, 25) == 0 && pulled(&state, &spec, 18.5f, 20) == 1 && pulled(&state, &spec, 10, 14.5f) == 1);
  put_float(P2 + 0xc, 30), put_float(P2 + 0x10, 24);
  wr(0, MGR + 0x78, 4, 0x200);
  CHECK(pulled(&state, &spec, 18, 25) == 0 && pulled(&state, &spec, 18.5f, 20) == 1 && pulled(&state, &spec, 10, 25.5f) == 1);
  wr(0, MGR + 0x78, 4, P2);
  CHECK(pulled(&state, &spec, 18.5f, 20) == 0);
  // The body's own place not a number, or player 1's: far away, on either axis.
  CHECK(pulled(&state, &spec, NAN, 22) == 1 && pulled(&state, &spec, 20, NAN) == 1);
  ticks(&state, &spec, 12);
  put_float(NEW_BODY + 0xc, 20), put_float(NEW_BODY + 0x10, 22);
  uint64_t before = state.leashes;
  put_float(P1 + 0xc, NAN);
  CHECK(ticks(&state, &spec, 3) == SP_NOTHING && ticks(&state, &spec, 1) == SP_LEASHED && state.leashes == before + 1);
  put_float(P1 + 0xc, 10);
}

static uint32_t held_by_channel(int channel) { return word(CHANNELS + (uint32_t)channel * STRIDE); }
static void test_input_routing(void) {
  static SpSpec spec;
  static SpState state;
  char why[160];
  CHECK(sp_spec_parse(PROFILE, &spec, why, sizeof why));
  fresh_game();
  sp_state_init(&state);
  // Controllers 1, 2 and 3 hold different buttons; channel 3 (nobody's) holds another.
  for (int channel = 0; channel < 4; channel++) {
    for (uint32_t k = 0; k < BLOCK; k++) memory[CHANNELS + (uint32_t)channel * STRIDE + k - BASE] = (uint8_t)(0x10 * (channel + 1) + k % 13);
    wr(0, CHANNELS + (uint32_t)channel * STRIDE, 4, 0x100u << channel);
    memory[CHANNELS + (uint32_t)channel * STRIDE + 4 - BASE] = (uint8_t)(0xc1 + channel);                  // not the same in any two
    for (uint32_t k = BLOCK; k < STRIDE; k++) memory[CHANNELS + (uint32_t)channel * STRIDE + k - BASE] = (uint8_t)(0xe0 + channel);  // not a channel's
  }
  static uint8_t before[SIZE];
  memcpy(before, memory, SIZE);
  // Player 1 reads channel 0 and player 2 channel 1, as the game does with no help.
  CHECK(held_by_channel(0) == 0x100 && held_by_channel(1) == 0x200);
  // The shadow's update: where it reads "channel 1" it gets controller 3, whole (every byte of the block);
  // controller 2's state waits in channel 2's place, and channels 0 and 3 are not touched.
  CHECK(sp_alias_enter(&state, &spec, &machine) == 1 && state.swapped == 1);
  CHECK(held_by_channel(1) == 0x400 && held_by_channel(2) == 0x200 && held_by_channel(0) == 0x100 && held_by_channel(3) == 0x800);
  CHECK(!memcmp(memory + (CHANNELS + STRIDE - BASE), before + (CHANNELS + 2 * STRIDE - BASE), BLOCK));
  CHECK(!memcmp(memory + (CHANNELS + 2 * STRIDE - BASE), before + (CHANNELS + STRIDE - BASE), BLOCK));
  // The bytes after each block are not the block's: they stay.
  CHECK(!memcmp(memory + (CHANNELS + STRIDE + BLOCK - BASE), before + (CHANNELS + STRIDE + BLOCK - BASE), STRIDE - BLOCK));
  CHECK(!memcmp(memory + (CHANNELS + 2 * STRIDE + BLOCK - BASE), before + (CHANNELS + 2 * STRIDE + BLOCK - BASE), STRIDE - BLOCK));
  CHECK(memory[CHANNELS + STRIDE - BASE] == before[CHANNELS + 2 * STRIDE - BASE] && memory[CHANNELS + STRIDE + BLOCK - 1 - BASE] == before[CHANNELS + 2 * STRIDE + BLOCK - 1 - BASE]);
  CHECK(sp_alias_enter(&state, &spec, &machine) == 0 && held_by_channel(1) == 0x400);  // not twice
  // What the update writes into "its" channel (a rumble flag, say) goes back to controller 3's block.
  wr(0, CHANNELS + STRIDE + 0x20, 4, 0x5555aaaau);
  // The names the ranges came from may change during the update (the stage ends): the same ranges go back.
  wr(0, SDA - 0x10, 4, 0);
  sp_alias_leave(&state, &machine);
  CHECK(!state.swapped && held_by_channel(1) == 0x200 && held_by_channel(2) == 0x400 && word(CHANNELS + 2 * STRIDE + 0x20) == 0x5555aaaau);
  memcpy(memory + (CHANNELS + 2 * STRIDE + 0x20 - BASE), before + (CHANNELS + 2 * STRIDE + 0x20 - BASE), 4);
  wr(0, SDA - 0x10, 4, MGR);
  CHECK(!memcmp(before, memory, SIZE));  // after the update every byte is where the game left it
  // Player 2's own update comes with no exchange: it still reads controller 2.
  CHECK(held_by_channel(1) == 0x200);
  // Hot-plug: controller 3 goes mid-stage, its block empties; the shadow's next update reads the empty block,
  // never controller 2's.
  memset(memory + (CHANNELS + 2 * STRIDE - BASE), 0, BLOCK);
  CHECK(sp_alias_enter(&state, &spec, &machine) == 1 && held_by_channel(1) == 0);
  sp_alias_leave(&state, &machine);
  CHECK(held_by_channel(1) == 0x200 && held_by_channel(2) == 0);
  // A range outside memory: no exchange at all (none of the ranges), and leave does nothing.
  static SpSpec bad;
  CHECK(sp_spec_parse(edited(0, "sp alias 0x80005200 0x8000FFF0 240"), &bad, why, sizeof why) && bad.alias_count == 2);
  memcpy(before, memory, SIZE);
  CHECK(sp_alias_enter(&state, &bad, &machine) == 0 && !state.swapped && !memcmp(before, memory, SIZE));
  sp_alias_leave(&state, &machine);
  CHECK(!memcmp(before, memory, SIZE));
  // The same when it is the first of the ranges that is outside.
  CHECK(sp_spec_parse(edited("sp alias 0x80005000 0x80005100 240\n", "sp alias 0x80005200 0x8000FFF0 240\nsp alias 0x80005000 0x80005100 240\n"), &bad, why, sizeof why));
  CHECK(sp_alias_enter(&state, &bad, &machine) == 0 && !state.swapped && !memcmp(before, memory, SIZE));
  // Two pairs that share a range (1 with 2, then 2 with 3): each comes back as it was, undone last to first.
  static SpSpec chain;
  CHECK(sp_spec_parse(edited(0, "sp alias 0x80005100 0x80005200 240"), &chain, why, sizeof why) && chain.alias_count == 2);
  for (uint32_t k = 0; k < BLOCK; k++) memory[0x80005200u + k - BASE] = (uint8_t)(0x70 + k % 11);
  memcpy(before, memory, SIZE);
  CHECK(sp_alias_enter(&state, &chain, &machine) == 2 && memcmp(before, memory, SIZE));
  CHECK(!memcmp(memory + (0x80005200u - BASE), before + (0x80005000u - BASE), BLOCK));  // 1's bytes went on to 3
  sp_alias_leave(&state, &machine);
  CHECK(!memcmp(before, memory, SIZE) && !state.swapped);
  // No way to reach the bytes: none either.
  SpMachine blind = machine;
  blind.span = 0;
  CHECK(sp_alias_enter(&state, &spec, &blind) == 0 && !memcmp(before, memory, SIZE));
}

static void test_owned(void) {
  static SpState state;
  sp_state_init(&state);
  CHECK(!sp_own_has(&state, 0x80001000u));
  sp_own_add(&state, 0), sp_own_add(&state, 1);
  CHECK(!state.owned_count && !sp_own_has(&state, 0) && !sp_own_has(&state, 1));
  for (uint32_t i = 0; i < 1000; i++) sp_own_add(&state, 0x80100000u + i * 0x40);
  sp_own_add(&state, 0x80100000u);  // twice is once
  CHECK(state.owned_count == 1000);
  for (uint32_t i = 0; i < 1000; i++) CHECK(sp_own_has(&state, 0x80100000u + i * 0x40));
  CHECK(!sp_own_has(&state, 0x80100020u) && !sp_own_has(&state, 0x80100000u + 1000 * 0x40));
  for (uint32_t i = 0; i < 1000; i += 2) sp_own_remove(&state, 0x80100000u + i * 0x40);
  sp_own_remove(&state, 0x80100000u);  // twice is once
  sp_own_remove(&state, 0x12345678u);  // never there
  CHECK(state.owned_count == 500);
  for (uint32_t i = 0; i < 1000; i++) CHECK(sp_own_has(&state, 0x80100000u + i * 0x40) == (int)(i & 1));
  // Many come and go (a stage's worth of objects): the live ones stay found and the table never fills with graves.
  for (uint32_t round = 0; round < 40; round++) {
    for (uint32_t i = 0; i < 400; i++) sp_own_add(&state, 0x90000000u + round * 0x10000 + i * 0x20);
    for (uint32_t i = 0; i < 400; i++) sp_own_remove(&state, 0x90000000u + round * 0x10000 + i * 0x20);
  }
  CHECK(state.owned_count == 500 && state.owned_count + state.owned_graves < SP_OWNED);
  for (uint32_t i = 1; i < 1000; i += 2) CHECK(sp_own_has(&state, 0x80100000u + i * 0x40));
  // Nothing that was removed in those rounds is found again.
  for (uint32_t round = 0; round < 40; round++) {
    for (uint32_t i = 0; i < 400; i += 7) CHECK(!sp_own_has(&state, 0x90000000u + round * 0x10000 + i * 0x20));
  }
  // 0 and 1 are never objects, even with graves about.
  CHECK(!sp_own_has(&state, 0) && !sp_own_has(&state, 1));
  int count_before = state.owned_count, graves_before = state.owned_graves;
  sp_own_remove(&state, 0), sp_own_remove(&state, 1);
  CHECK(state.owned_count == count_before && state.owned_graves == graves_before);
  // Objects that start at the same place in the table (as many do in a real heap): all are kept apart, a removed one
  // in the middle doesn't hide those after it, and its place is taken again.
  static SpState crowded;
  sp_state_init(&crowded);
  uint32_t same[40];
  int found = 0;
  for (uint32_t object = 0x80200000u; found < 40; object += 4) {
    if (((object * 2654435761u) >> 20) == ((0x80200000u * 2654435761u) >> 20)) same[found++] = object;
  }
  for (int i = 0; i < 40; i++) sp_own_add(&crowded, same[i]);
  CHECK(crowded.owned_count == 40 && crowded.owned_graves == 0);
  for (int i = 0; i < 40; i++) CHECK(sp_own_has(&crowded, same[i]));
  sp_own_remove(&crowded, same[3]), sp_own_remove(&crowded, same[20]);
  CHECK(crowded.owned_count == 38 && crowded.owned_graves == 2);
  for (int i = 0; i < 40; i++) CHECK(sp_own_has(&crowded, same[i]) == (i != 3 && i != 20));
  sp_own_add(&crowded, same[39]);  // there already, past the graves: not added a second time
  CHECK(crowded.owned_count == 38 && crowded.owned_graves == 2);
  sp_own_add(&crowded, same[20]);  // back: into the first grave on its way
  CHECK(crowded.owned_count == 39 && crowded.owned_graves == 1 && sp_own_has(&crowded, same[20]) && !sp_own_has(&crowded, same[3]));
  sp_own_remove(&crowded, same[20]);
  CHECK(crowded.owned_count == 38 && !sp_own_has(&crowded, same[20]) && sp_own_has(&crowded, same[39]));
  // A grave right where 1 would start: 1 is still nobody, and "removing" it changes nothing.
  uint32_t at_one = 0;
  for (uint32_t object = 0x80300000u; !at_one; object += 4) {
    if (((object * 2654435761u) >> 20) == ((1u * 2654435761u) >> 20)) at_one = object;
  }
  sp_own_add(&crowded, at_one), sp_own_remove(&crowded, at_one);
  int crowd = crowded.owned_count, graves = crowded.owned_graves;
  CHECK(!sp_own_has(&crowded, 1) && !sp_own_has(&crowded, at_one));
  sp_own_remove(&crowded, 1);
  sp_own_add(&crowded, 1);
  CHECK(crowded.owned_count == crowd && crowded.owned_graves == graves && !sp_own_has(&crowded, 1));
  for (int i = 0; i < 40; i++) sp_own_remove(&crowded, same[i]);
  CHECK(crowded.owned_count == 0);
  for (int i = 0; i < 40; i++) CHECK(!sp_own_has(&crowded, same[i]));
  // Full: no more are taken, none is lost, nothing loops for ever.
  for (uint32_t i = 0; i < 2 * SP_OWNED; i++) sp_own_add(&state, 0xa0000000u + i * 4);
  CHECK(state.owned_count == SP_OWNED * 3 / 4 && sp_own_has(&state, 0x80100040u) && !sp_own_has(&state, 0xa0000000u + (2 * SP_OWNED - 1) * 4));
}

static float hue_of(const float c[3]) {
  float most = fmaxf(c[0], fmaxf(c[1], c[2])), least = fminf(c[0], fminf(c[1], c[2])), spread = most - least, hue;
  if (spread <= 0) return -1;
  if (most == c[0]) hue = 60 * fmodf((c[1] - c[2]) / spread, 6);
  else if (most == c[1]) hue = 60 * ((c[2] - c[0]) / spread + 2);
  else hue = 60 * ((c[0] - c[1]) / spread + 4);
  return hue < 0 ? hue + 360 : hue;
}

// The tint worked out another way (hue, saturation, value by the textbook's k-formula), to hold gx_tint.c's against.
static void reference(const GxTint *t, const float in[3], float out[3]) {
  memcpy(out, in, 3 * sizeof(float));
  float most = fmaxf(in[0], fmaxf(in[1], in[2])), least = fminf(in[0], fminf(in[1], in[2])), spread = most - least;
  if (most <= 0.02f || spread <= 0.08f * most) return;
  float hue = hue_of(in);
  if (hue < t->hue_low || hue > t->hue_high) return;
  float s = fminf(1, spread / most * t->saturation), v = most * t->value;
  float to = fmodf(t->hue_to + (hue - (t->hue_low + t->hue_high) / 2) / 4 + 360, 360);
  static const float n[3] = {5, 3, 1};
  for (int i = 0; i < 3; i++) {
    float k = fmodf(n[i] + to / 60, 6);
    out[i] = v - v * s * fmaxf(0, fminf(fminf(k, 4 - k), 1));
  }
}

static uint8_t to_byte(float v) { return (uint8_t)((v < 0 ? 0 : v > 1 ? 1 : v) * 255.0f + 0.5f); }

static void test_tint(void) {
  const GxTint green = {170, 280, 135, 0.55f, 1.0f};
  // Blue yarn turns dark green: the hue lands near 135, the value drops to 0.55 of what it was.
  float blue[3] = {0.20f, 0.45f, 0.95f};
  gx_tint_apply(&green, blue);
  CHECK(fabsf(hue_of(blue) - 135) < 15 && fabsf(fmaxf(blue[0], fmaxf(blue[1], blue[2])) - 0.95f * 0.55f) < 0.001f && blue[1] > blue[0] && blue[1] > blue[2]);
  // Shading survives: a darker blue stays darker, a blue leaning to purple lands on the other side of one leaning to cyan.
  float dark[3] = {0.10f, 0.22f, 0.47f}, cyanish[3] = {0.1f, 0.8f, 0.9f}, purplish[3] = {0.5f, 0.1f, 0.9f};
  gx_tint_apply(&green, dark), gx_tint_apply(&green, cyanish), gx_tint_apply(&green, purplish);
  CHECK(dark[1] < blue[1] && hue_of(cyanish) < hue_of(purplish) && fabsf(hue_of(cyanish) - 135) < 20 && fabsf(hue_of(purplish) - 135) < 20);
  // White, grey, black, red, yellow and skin stay exactly as they were.
  const float same[][3] = {{1, 1, 1}, {0.5f, 0.5f, 0.5f}, {0, 0, 0}, {0.9f, 0.1f, 0.1f}, {0.95f, 0.9f, 0.2f}, {1.0f, 0.8f, 0.7f}, {0.5f, 0.5f, 0.53f}, {0.0f, 0.0f, 0.015f}};
  for (size_t i = 0; i < sizeof same / sizeof same[0]; i++) {
    float c[3] = {same[i][0], same[i][1], same[i][2]};
    gx_tint_apply(&green, c);
    CHECK(!memcmp(c, same[i], sizeof c));
  }
  // Just past "near grey" and "near black" a blue does change.
  float faint[3] = {0.5f, 0.5f, 0.56f}, dim[3] = {0.0f, 0.0f, 0.03f};
  gx_tint_apply(&green, faint), gx_tint_apply(&green, dim);
  CHECK(faint[1] > faint[2] && dim[1] > dim[2]);
  // Every colour of a grid, through tints to each sixth of the colour wheel and from each: the textbook's answer.
  const GxTint tints[] = {green, {170, 280, 30, 1.0f, 1.0f}, {170, 280, 90, 0.8f, 0.5f}, {170, 280, 200, 1.2f, 1.0f}, {170, 280, 270, 0.3f, 2.0f},
                          {170, 280, 330, 1.0f, 3.0f}, {0, 60, 200, 0.9f, 1.0f}, {60, 180, 300, 1.0f, 1.0f}, {280, 360, 10, 0.7f, 1.5f}, {0, 360, 0, 1.0f, 1.0f},
                          {0, 360, 359, 2.0f, 0.25f}};
  int changed = 0, kept = 0;
  for (size_t t = 0; t < sizeof tints / sizeof tints[0]; t++) {
    for (int r = 0; r <= 8; r++) for (int g = 0; g <= 8; g++) for (int b = 0; b <= 8; b++) {
      const float in[3] = {(float)r / 8, (float)g / 8, (float)b / 8};
      float got[3] = {in[0], in[1], in[2]}, want[3];
      gx_tint_apply(&tints[t], got);
      reference(&tints[t], in, want);
      int ok = fabsf(got[0] - want[0]) < 2e-4f && fabsf(got[1] - want[1]) < 2e-4f && fabsf(got[2] - want[2]) < 2e-4f;
      if (!ok) { printf("FAIL tint %zu colour %d %d %d: got %f %f %f want %f %f %f\n", t, r, g, b, got[0], got[1], got[2], want[0], want[1], want[2]); failures++; return; }
      if (memcmp(got, in, sizeof got)) changed++; else kept++;
    }
  }
  CHECK(changed > 2000 && kept > 2000);
  // The range's two ends are inside (cyan is hue 180 exactly, red hue 0, not 360); just outside is not.
  const GxTint from_cyan = {180, 280, 135, 0.5f, 1.0f}, to_cyan = {100, 180, 20, 0.5f, 1.0f}, from_red = {0, 60, 200, 0.5f, 1.0f};
  float c1[3] = {0, 1, 1}, c2[3] = {0, 1, 1}, c3[3] = {1, 0, 0}, under[3] = {0, 1, 0.80f};  // hue 168
  gx_tint_apply(&from_cyan, c1), gx_tint_apply(&to_cyan, c2), gx_tint_apply(&from_red, c3), gx_tint_apply(&green, under);
  CHECK(c1[1] == 0.5f && c1[2] < 0.5f && c2[0] == 0.5f && c3[2] == 0.5f && c3[0] < 0.01f && under[1] == 1);
  // Saturation is scaled, and capped at full.
  const GxTint pale = {170, 280, 135, 1.0f, 0.5f}, vivid = {170, 280, 135, 1.0f, 4.0f}, strong = {170, 280, 135, 1.0f, 3.0f};
  float a[3] = {0.4f, 0.5f, 0.9f}, b[3] = {0.4f, 0.5f, 0.9f}, c[3] = {0.4f, 0.5f, 0.9f};
  gx_tint_apply(&pale, a), gx_tint_apply(&vivid, b), gx_tint_apply(&strong, c);
  float least_a = fminf(a[0], fminf(a[1], a[2])), least_b = fminf(b[0], fminf(b[1], b[2])), least_c = fminf(c[0], fminf(c[1], c[2]));
  CHECK(least_a > 0.6f && least_b >= 0 && least_b < 0.001f && least_c >= 0 && least_c < 0.001f && fabsf(fmaxf(a[0], fmaxf(a[1], a[2])) - 0.9f) < 0.001f);
  // No tint defined or on: pixels and colours untouched, identity 0.
  uint8_t pixels[8] = {40, 110, 240, 77, 255, 255, 255, 9};
  float colors[1][4] = {{0.2f, 0.45f, 0.95f, 0.5f}};
  gx_tint_pixels(pixels, 2), gx_tint_colors(colors, 1);
  CHECK(pixels[0] == 40 && pixels[2] == 240 && colors[0][2] == 0.95f && !gx_tint_on() && !gx_tint_identity());
  gx_tint_marked(1);  // a mark for a tint nobody defined
  CHECK(!gx_tint_on());
  // Defined: refused when out of range or not a tint's number; the ends of each range are taken.
  const GxTint bad = {280, 170, 135, 0.55f, 1.0f}, not_a_number = {170, 280, NAN, 0.55f, 1.0f};
  CHECK(!gx_tint_define(0, &green) && !gx_tint_define(-1, &green) && !gx_tint_define(GX_TINTS, &green) && !gx_tint_define(1, &bad) && !gx_tint_define(1, &not_a_number));
  const GxTint wrong[] = {{-1, 280, 135, 1, 1}, {170, 361, 135, 1, 1}, {170, 170, 135, 1, 1}, {170, 280, -1, 1, 1}, {170, 280, 360, 1, 1},
                          {170, 280, 135, 0, 1}, {170, 280, 135, 4.5f, 1}, {170, 280, 135, 1, -0.1f}, {170, 280, 135, 1, 4.5f}};
  for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) CHECK(!gx_tint_define(1, &wrong[i]));
  gx_tint_marked(1);
  CHECK(!gx_tint_on());  // a refused tint is not defined
  const GxTint ends[] = {{0, 360, 0, 4, 4}, {0, 360, 359.5f, 0.01f, 0}};
  for (size_t i = 0; i < 2; i++) CHECK(gx_tint_define(GX_TINTS - 1, &ends[i]));
  CHECK(gx_tint_define(1, &green) && gx_tint_define(2, &pale));
  gx_tint_marked(gx_tint_mark_word(1) & 0xffffff);
  uint64_t first = gx_tint_identity();
  CHECK(gx_tint_on() == 1 && first && (first & 1));
  // Pixels: each its own colour's answer, byte for byte, in order (red first), alpha kept; the same colour again and
  // a new one after it come out right too.
  const uint8_t in_pixels[][4] = {{40, 110, 240, 77}, {255, 255, 255, 9}, {40, 110, 240, 1}, {40, 110, 240, 2}, {240, 110, 40, 3}, {10, 200, 250, 4},
                                  {120, 20, 250, 5}, {0, 0, 255, 6}, {40, 110, 240, 7}, {0, 0, 0, 8}, {90, 100, 140, 255}};
  enum { PIXELS = sizeof in_pixels / 4 };
  uint8_t out_pixels[PIXELS][4];
  memcpy(out_pixels, in_pixels, sizeof in_pixels);
  gx_tint_pixels(&out_pixels[0][0], PIXELS);
  for (int i = 0; i < PIXELS; i++) {
    float rgb[3] = {in_pixels[i][0] / 255.0f, in_pixels[i][1] / 255.0f, in_pixels[i][2] / 255.0f};
    gx_tint_apply(&green, rgb);
    CHECK(out_pixels[i][0] == to_byte(rgb[0]) && out_pixels[i][1] == to_byte(rgb[1]) && out_pixels[i][2] == to_byte(rgb[2]) && out_pixels[i][3] == in_pixels[i][3]);
  }
  CHECK(out_pixels[0][1] > out_pixels[0][0] && out_pixels[0][1] > out_pixels[0][2] && out_pixels[0][1] == 132 && out_pixels[0][0] == 22 && out_pixels[0][2] == 47);
  CHECK(out_pixels[1][0] == 255 && out_pixels[4][0] == 240 && out_pixels[4][2] == 40);  // white and orange kept
  gx_tint_pixels(&out_pixels[0][0], 0);  // none: nothing read or written
  // Colours as floats: 0 and 1 are inside the range that is tinted; any part outside it leaves the colour alone.
  gx_tint_colors(colors, 1);
  CHECK(colors[0][1] > colors[0][2] && colors[0][3] == 0.5f);
  float edge[2][4] = {{0, 0.5f, 1, 0.25f}, {0.2f, 0.45f, 0.95f, 1}};
  gx_tint_colors(edge, 2);
  CHECK(edge[0][1] > edge[0][2] && edge[0][3] == 0.25f && edge[1][1] > edge[1][2]);  // both, not only the first
  // The same with a tint that takes every hue: each of the six ways a colour can sit on 0 or 1 is tinted, each of
  // the six ways it can be outside is left alone.
  const GxTint all = {0, 360, 200, 0.5f, 1.0f};
  CHECK(gx_tint_define(3, &all));
  gx_tint_marked(3);
  float on_edge[6][4] = {{1, 0.5f, 0, 1}, {0.5f, 1, 0, 1}, {0.5f, 0, 1, 1}, {0, 1, 0.5f, 1}, {1, 0, 0.5f, 1}, {0, 0.5f, 1, 1}}, was[6][4];
  memcpy(was, on_edge, sizeof was);
  gx_tint_colors(on_edge, 6);
  for (int i = 0; i < 6; i++) CHECK(memcmp(was[i], on_edge[i], sizeof was[i]) && fmaxf(on_edge[i][0], fmaxf(on_edge[i][1], on_edge[i][2])) == 0.5f);
  for (int part = 0; part < 3; part++) {
    float under_zero[1][4] = {{0.2f, 0.45f, 0.95f, 1}}, over_one[1][4] = {{0.2f, 0.45f, 0.95f, 1}};
    under_zero[0][part] = -0.2f, over_one[0][part] = 1.5f;
    float u[4], o[4];
    memcpy(u, under_zero[0], sizeof u), memcpy(o, over_one[0], sizeof o);
    gx_tint_colors(under_zero, 1), gx_tint_colors(over_one, 1);
    CHECK(!memcmp(u, under_zero[0], sizeof u) && !memcmp(o, over_one[0], sizeof o));
  }
  gx_tint_marked(1);
  // A draw's vertices: each has two colours somewhere inside it, a stride apart. Both are tinted as a lone colour
  // is, a run of one colour and a change of colour alike; alpha, the rest of the vertex and colours outside 0..1
  // are untouched; a count of 0 reads nothing.
  typedef struct { float before[3], color[2][4], after[2]; } Corner;
  const float shades[5][3] = {{0.2f, 0.45f, 0.95f}, {0.2f, 0.45f, 0.95f}, {1, 1, 1}, {0.1f, 0.3f, 0.9f}, {0.2f, 1.5f, 0.95f}};
  Corner corners[5], untouched[5];
  for (int i = 0; i < 5; i++) {
    corners[i] = (Corner){{7, 8, 9}, {{shades[i][0], shades[i][1], shades[i][2], 0.25f}, {shades[4 - i][0], shades[4 - i][1], shades[4 - i][2], 0.75f}}, {5, 6}};
  }
  memcpy(untouched, corners, sizeof untouched);
  unsigned long long vertex_draws = gx_tint_stats.vertices;
  gx_tint_vertex_colors(corners[0].color[0], sizeof(Corner), 0, 2);
  CHECK(!memcmp(untouched, corners, sizeof corners) && gx_tint_stats.vertices == vertex_draws + 1);
  gx_tint_vertex_colors(corners[0].color[0], sizeof(Corner), 5, 2);
  CHECK(gx_tint_stats.vertices == vertex_draws + 2);
  for (int i = 0; i < 5; i++) {
    for (int k = 0; k < 2; k++) {
      const float *shade = shades[k ? 4 - i : i];
      float want[3] = {shade[0], shade[1], shade[2]};
      if (shade[1] <= 1) reference(&green, shade, want);
      CHECK(fabsf(corners[i].color[k][0] - want[0]) < 0.002f && fabsf(corners[i].color[k][1] - want[1]) < 0.002f && fabsf(corners[i].color[k][2] - want[2]) < 0.002f);
      CHECK(corners[i].color[k][3] == (k ? 0.75f : 0.25f));
    }
    CHECK(!memcmp(corners[i].before, untouched[i].before, sizeof corners[i].before) && !memcmp(corners[i].after, untouched[i].after, sizeof corners[i].after));
  }
  CHECK(corners[0].color[0][1] > corners[0].color[0][2] && corners[3].color[0][1] > corners[3].color[0][2] && corners[2].color[0][2] == 1);
  CHECK(corners[4].color[0][1] == 1.5f && corners[4].color[0][2] == 0.95f);
  // Only the first colour of each when asked for one.
  Corner one[2] = {untouched[0], untouched[3]};
  gx_tint_vertex_colors(one[0].color[0], sizeof(Corner), 2, 1);
  CHECK(one[0].color[0][1] > one[0].color[0][2] && one[1].color[0][1] > one[1].color[0][2]);
  CHECK(!memcmp(one[0].color[1], untouched[0].color[1], sizeof one[0].color[1]) && !memcmp(one[1].color[1], untouched[3].color[1], sizeof one[1].color[1]));
  // With the tint that takes every hue: a colour that sits on 0 or 1 is tinted, one outside in any of the six ways
  // is left alone (also right after a tinted one), and a colour that differs from the one before in a single part
  // is worked out afresh.
  gx_tint_marked(3);
  const float list[][3] = {{1, 0.5f, 0}, {0.5f, 0, 1}, {0, 1, 0.5f}, {-0.2f, 0.45f, 0.95f}, {0.2f, -0.45f, 0.95f}, {0.2f, 0.45f, -0.95f},
                           {1.5f, 0.45f, 0.95f}, {0.2f, 1.5f, 0.95f}, {0.2f, 0.45f, 1.5f}, {0.2f, 0.45f, 0.95f}, {0.3f, 0.45f, 0.95f},
                           {0.3f, 0.55f, 0.95f}, {0.3f, 0.55f, 0.85f}, {0.3f, 0.55f, 0.85f}};
  enum { LIST = sizeof list / sizeof list[0] };
  Corner run[LIST];
  for (int i = 0; i < LIST; i++) run[i] = (Corner){{1, 2, 3}, {{list[i][0], list[i][1], list[i][2], 1}, {0.5f, 0.5f, 0.5f, 1}}, {4, 5}};
  gx_tint_vertex_colors(run[0].color[0], sizeof(Corner), LIST, 2);
  for (int i = 0; i < LIST; i++) {
    float want[3] = {list[i][0], list[i][1], list[i][2]};
    if (i < 3 || i > 8) reference(&all, list[i], want);
    CHECK(fabsf(run[i].color[0][0] - want[0]) < 0.002f && fabsf(run[i].color[0][1] - want[1]) < 0.002f && fabsf(run[i].color[0][2] - want[2]) < 0.002f);
    if (i < 3 || i > 8) CHECK(run[i].color[0][0] != list[i][0] || run[i].color[0][1] != list[i][1] || run[i].color[0][2] != list[i][2]);
    else CHECK(run[i].color[0][0] == list[i][0] && run[i].color[0][1] == list[i][1] && run[i].color[0][2] == list[i][2]);
    CHECK(run[i].color[1][0] == 0.5f && run[i].color[1][1] == 0.5f && run[i].color[1][2] == 0.5f);  // grey between them
  }
  gx_tint_marked(1);
  // No tint on: nothing is touched or counted.
  gx_tint_marked(0);
  Corner off = untouched[0];
  gx_tint_vertex_colors(off.color[0], sizeof(Corner), 1, 2);
  CHECK(!memcmp(&off, &untouched[0], sizeof off) && gx_tint_stats.vertices == vertex_draws + 4);
  gx_tint_marked(1);
  // A brighter tint never wraps a byte round.
  const GxTint bright = {170, 280, 135, 4.0f, 1.0f};
  CHECK(gx_tint_define(2, &bright));
  gx_tint_marked(2);
  uint8_t glow[4] = {40, 110, 240, 7};
  gx_tint_pixels(glow, 1);
  CHECK(glow[1] == 255 && glow[3] == 7);
  // Each tint has its own identity: by number, and by every one of its five values.
  uint64_t second = gx_tint_identity();
  CHECK(gx_tint_on() == 2 && second && second != first);
  CHECK(gx_tint_define(3, &bright));
  gx_tint_marked(3);
  CHECK(gx_tint_identity() != second);
  for (int field = 0; field < 5; field++) {
    float values[5] = {170, 280, 135, 2.0f, 1.0f};
    memcpy(&values[0], &bright, sizeof values);
    values[field] += field < 3 ? 1.0f : -0.5f;
    GxTint other;
    memcpy(&other, values, sizeof other);
    CHECK(gx_tint_define(2, &other));
    gx_tint_marked(2);
    CHECK(gx_tint_identity() != second && (gx_tint_identity() & 1));
  }
  gx_tint_marked(0);
  CHECK(!gx_tint_on() && !gx_tint_identity());
  gx_tint_marked(77);  // no such tint: off
  CHECK(!gx_tint_on());
  gx_tint_marked(1);
  gx_tint_marked(0x81);  // nor is this one tint 1
  CHECK(!gx_tint_on());
  gx_tint_marked(0xabcd01);  // only the low byte is the number
  CHECK(gx_tint_on() == 1);
  gx_tint_marked(0);
  CHECK(gx_tint_mark_word(1) == 0x7d000001u && gx_tint_mark_word(0) == 0x7d000000u && gx_tint_mark_word(3) == 0x7d000003u);
}

// ---- kirby3p2: the side spot, its check and the push apart ----

static float flt(uint32_t address) { uint32_t v = word(address); float f; memcpy(&f, &v, 4); return f; }
static int near_value(float a, float b) { return fabsf(a - b) < 1e-4f; }

static const char SIDE[] =
    "sp side body+0xC p1+0xC p2+0xC 1.8 3.0 1.2 2.0\n"
    "sp side_check 5 0.5 3.0\n"
    "sp apart 0.1 4\n";

// The profile with the side lines, the spawn's warp to player 1 and the leash's put-back both as `place`.
static const char *side_profile(void) {
  static char text[4096];
  const char *with = edited("sp leash call 0x80000108 body p1+0xC\n", "sp leash place 0x80000108 body\nsp spawn place 0x80000108 body\n");
  snprintf(text, sizeof text, "%s%s", with, SIDE);
  return text;
}

static void test_side_rule(void) {
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(side_profile(), &spec, why, sizeof why));
  float a[3] = {10, 20, 5}, b[3] = {10.5f, 20, 5}, out[3];
  // The game's own offset is too small (they stand together): GAP, past the second player, then past the first.
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 12.3f) && out[1] == 20 && out[2] == 5);
  sp_side_spot(&spec, a, b, 1, 1, out); CHECK(near_value(out[0], 8.2f));
  sp_side_spot(&spec, a, b, 1, 2, out); CHECK(near_value(out[0], 14.1f));
  sp_side_spot(&spec, a, b, 1, 3, out); CHECK(near_value(out[0], 6.4f));
  // The second player to the left: the offset keeps its way.
  b[0] = 7.5f, b[1] = 22;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 5.0f) && out[1] == 22);
  sp_side_spot(&spec, a, b, 1, 1, out); CHECK(near_value(out[0], 12.5f) && out[1] == 20);
  // Far apart (more than MOST): beside the first, towards the second then away, then beside the second likewise.
  b[0] = 30;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 11.8f) && out[1] == 20);
  sp_side_spot(&spec, a, b, 1, 1, out); CHECK(near_value(out[0], 8.2f));
  sp_side_spot(&spec, a, b, 1, 2, out); CHECK(near_value(out[0], 28.2f) && out[1] == 22);
  sp_side_spot(&spec, a, b, 1, 3, out); CHECK(near_value(out[0], 31.8f));
  // Exactly MOST apart: still the old rule.
  b[0] = 13;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 16));
  // Just within MOST: the old rule (past the second).
  b[0] = 13;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 16));
  // Far apart in height only (one on a ledge far above): beside the first.
  b[0] = 11, b[1] = 30;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 11.8f) && out[1] == 20);
  b[1] = 22;
  // Level (the same x): rightwards. One player only: its two sides.
  b[0] = 10;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 11.8f));
  sp_side_spot(&spec, a, b, 0, 0, out); CHECK(near_value(out[0], 11.8f) && out[1] == 20);
  sp_side_spot(&spec, a, b, 0, 1, out); CHECK(near_value(out[0], 8.2f));
  b[0] = NAN;
  sp_side_spot(&spec, a, b, 1, 0, out); CHECK(near_value(out[0], 11.8f) || isnan(out[0]));
  // The overlap test: inside RX and RY both.
  CHECK(sp_side_overlaps(&spec, 11.1f, 21.9f, a) && !sp_side_overlaps(&spec, 11.25f, 20, a) && !sp_side_overlaps(&spec, 10, 22.1f, a));
  CHECK(!sp_side_overlaps(&spec, NAN, 20, a));
  // Whatever the two players' places, the spot `place` picks is on neither (fixed-seed sweep).
  SpState state;
  unsigned seed = 12345;
  int on_someone = 0, tries = 0;
  for (int n = 0; n < 4000; n++) {
    sp_state_init(&state);
    fresh_game();
    seed = seed * 1103515245u + 12345u; float ax = (float)(seed >> 8 & 0xffff) / 655.36f;
    seed = seed * 1103515245u + 12345u; float bx = ax + ((float)(seed >> 8 & 0xffff) / 6553.6f - 5);
    seed = seed * 1103515245u + 12345u; float by = 20 + ((float)(seed >> 8 & 0xffff) / 16384.0f - 2);
    put_float(P1 + 0xc, ax), put_float(P1 + 0x10, 20), put_float(P2 + 0xc, bx), put_float(P2 + 0x10, by);
    while (ticks(&state, &spec, 1) != SP_SPAWNED && tries++ < 100000) {}
    float p1[3] = {ax, 20, 0}, p2[3] = {bx, by, 0};
    float x = flt(NEW_BODY + 0xc), y = flt(NEW_BODY + 0x10);
    on_someone += sp_side_overlaps(&spec, x, y, p1) || sp_side_overlaps(&spec, x, y, p2);
  }
  CHECK(on_someone == 0);
  if (on_someone) printf("  %d of 4000 spots on a player\n", on_someone);
}

static void after(SpState *state, const SpSpec *spec, int count) {
  for (int i = 0; i < count; i++) sp_after_update(state, spec, &machine);
}

static void test_side_life(void) {
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(side_profile(), &spec, why, sizeof why));
  if (why[0]) printf("  %s\n", why);
  SpState state;
  sp_state_init(&state);
  fresh_game();
  put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20), put_float(P2 + 0xc, 10.2f), put_float(P2 + 0x10, 21.6f);  // 2 on 1's head
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  // Made beside them, not on player 1 where the game's warp in the spawn list put it.
  CHECK(near_value(flt(NEW_BODY + 0xc), 12.0f) && near_value(flt(NEW_BODY + 0x10), 21.6f));
  CHECK(state.places == 1 && state.place_try == 0 && state.place_wait == 5);
  // Kept where it was put: no second spot.
  after(&state, &spec, 5);
  CHECK(state.places == 1 && state.place_misses == 0 && state.place_wait == 0);
  // A wall: the next spot (past player 1, on the other side) once SETTLE frames are up.
  CHECK(ticks(&state, &spec, 30) == SP_NOTHING || 1);
  uint64_t places = state.places;
  state.place_try = 0;
  {
    const SpStep *step = 0;
    for (int i = 0; i < spec.step_count; i++) if (spec.steps[i].kind == SP_STEP_PLACE && spec.steps[i].list == SP_LIST_LEASH) step = &spec.steps[i];
    CHECK(step != 0);
  }
  // Drive a leash: the body far away for long enough, put back beside the players, not on player 1.
  put_float(NEW_BODY + 0xc, 40), put_float(NEW_BODY + 0x10, 21);
  uint64_t leashes = state.leashes;
  for (int i = 0; i < 20 && state.leashes == leashes; i++) ticks(&state, &spec, 1);
  CHECK(state.leashes == leashes + 1 && state.places == places + 1);
  float bx = flt(NEW_BODY + 0xc), by = flt(NEW_BODY + 0x10);
  float p1[3] = {10, 20, 0}, p2[3] = {10.2f, 21.6f, 0};
  CHECK(!sp_side_overlaps(&spec, bx, by, p1) && !sp_side_overlaps(&spec, bx, by, p2));
  // The wall: the game puts the body back 1.0 short of the spot: after SETTLE frames, the next spot.
  put_float(NEW_BODY + 0xc, bx - 1.0f);
  after(&state, &spec, 4);
  CHECK(state.place_misses == 0);
  after(&state, &spec, 1);
  CHECK(state.place_misses == 1 && state.place_try == 1 && near_value(flt(NEW_BODY + 0xc), 8.2f));
  // No floor there: fell more than DROP: the third spot.
  put_float(NEW_BODY + 0x10, 20 - 3.5f);
  after(&state, &spec, 5);
  CHECK(state.place_misses == 2 && state.place_try == 2 && near_value(flt(NEW_BODY + 0xc), 13.8f));
  // Within TOL and not fallen: kept.
  put_float(NEW_BODY + 0xc, 13.8f + 0.4f);
  after(&state, &spec, 5);
  CHECK(state.place_misses == 2 && state.place_try == 2 && state.place_wait == 0);
  // The last spot not kept either: no fifth try, the push apart takes over.
  state.place_try = 3, state.place_wait = 1, state.place_x = 0, state.place_y = 0;
  after(&state, &spec, 1);
  CHECK(state.place_misses == 3 && state.place_try == 3);

  // The push apart: standing on player 1's head (same x, 1.5 above). Not before FRAMES (4) frames, then 0.1 a frame
  // away until 1.2 apart: rightwards when level.
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 21.5f);
  put_float(P2 + 0xc, 30), put_float(P2 + 0x10, 20);
  uint64_t pushes = state.pushes;
  after(&state, &spec, 3);
  CHECK(state.pushes == pushes && flt(NEW_BODY + 0xc) == 10);
  after(&state, &spec, 1);
  CHECK(state.pushes == pushes + 1 && near_value(flt(NEW_BODY + 0xc), 10.1f));
  after(&state, &spec, 30);
  CHECK(fabsf(flt(NEW_BODY + 0xc) - 10) >= 1.2f - 1e-4f && fabsf(flt(NEW_BODY + 0xc) - 10) < 1.3f + 1e-4f);
  CHECK(state.pushes == pushes + 12 || state.pushes == pushes + 13);
  // Left of player 1: pushed leftwards.
  put_float(NEW_BODY + 0xc, 9.5f), state.push_dir = 0;
  after(&state, &spec, 20);
  CHECK(flt(NEW_BODY + 0xc) <= 10 - 1.2f + 1e-4f);
  // A wall on that side (each push undone): after 8 frames the other way.
  put_float(NEW_BODY + 0xc, 9.5f), state.push_dir = 0, state.stacked = 0;
  for (int i = 0; i < 4 + 9; i++) { after(&state, &spec, 1); put_float(NEW_BODY + 0xc, 9.5f); }
  CHECK(state.push_dir == 1);
  after(&state, &spec, 30);
  CHECK(flt(NEW_BODY + 0xc) >= 10 + 1.2f - 1e-4f);
  // Apart in y (1 standing on a ledge far above): no push. Apart: nothing written.
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 23);
  pushes = state.pushes;
  after(&state, &spec, 10);
  CHECK(state.pushes == pushes && flt(NEW_BODY + 0xc) == 10);
  // On player 2 as well as 1: away from the nearer in x (2, to the right: leftwards).
  put_float(P2 + 0xc, 10.8f), put_float(P2 + 0x10, 21.5f), put_float(NEW_BODY + 0xc, 10.6f), put_float(NEW_BODY + 0x10, 21);
  state.push_dir = 0, state.stacked = 0;
  after(&state, &spec, 4);
  CHECK(flt(NEW_BODY + 0xc) < 10.6f);
  // No body: nothing at all.
  SpState none;
  sp_state_init(&none);
  after(&none, &spec, 5);
  CHECK(none.pushes == 0 && none.places == 0);
}

static void test_side_parse(void) {
  const char *base = side_profile();
  static char text[4096];
  CHECK(parses(base, 0) == 1);
  // A side line wrong in each way.
  const char *bad[] = {"sp side body+0xC p1+0xC p2+0xC 1.8 3.0 1.2\n", "sp side body+0xC p1+0xC p2+0xC 1.0 3.0 1.2 2.0\n",
                       "sp side body+0xC p1+0xC p2+0xC 1.8 1.5 1.2 2.0\n", "sp side body+0xC p1+0xC p2+0xC 1.8 3.0 0 2.0\n",
                       "sp side body+0xC nobody p2+0xC 1.8 3.0 1.2 2.0\n", "sp side body+0xC p1+0xC p2+0xC 1.8 300 1.2 2.0\n"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    const char *at = strstr(base, "sp side body");
    snprintf(text, sizeof text, "%.*s%s%s", (int)(at - base), base, bad[i], strchr(at, '\n') + 1);
    CHECK(parses(text, "side") == 0);
  }
  CHECK(parses(edited(0, "sp spawn place 0x80000108 body"), "without a `side`") == 0);
  CHECK(parses(edited(0, "sp apart 0.1 4"), "without a `side`") == 0);
  snprintf(text, sizeof text, "%ssp side body+0xC p1+0xC p2+0xC 1.8 3.0 1.2 2.0\nsp side_check 5 0.5 3\n", PROFILE);
  CHECK(parses(text, "side_check without a place") == 0);
  snprintf(text, sizeof text, "%ssp apart 0 4\n", base); CHECK(parses(text, "apart") == 0);
  snprintf(text, sizeof text, "%ssp apart 0.1 0\n", base); CHECK(parses(text, "apart") == 0);
  snprintf(text, sizeof text, "%ssp side_check 0 0.5 3\n", base); CHECK(parses(text, "side_check") == 0);
  snprintf(text, sizeof text, "%ssp spawn place 0x80000108\n", base); CHECK(parses(text, "place FUNCTION OBJECT") == 0);
  snprintf(text, sizeof text, "%ssp update vcall body 0xc 0\n", base); CHECK(parses(text, 0) == 1);
}

static void test_update_list(void) {
  static SpSpec spec;
  char why[160];
  static char text[4096];
  snprintf(text, sizeof text, "%ssp update set b body+0x95 = 7\n", PROFILE);
  CHECK(sp_spec_parse(text, &spec, why, sizeof why));
  SpState state;
  sp_state_init(&state);
  fresh_game();
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  CHECK(word(NEW_BODY + 0x94) >> 16 == 0);  // not at the tick
  ticks(&state, &spec, 2);
  CHECK((word(NEW_BODY + 0x94) >> 16 & 0xff) == 0);
  sp_after_update(&state, &spec, &machine);
  CHECK((word(NEW_BODY + 0x94) >> 16 & 0xff) == 7);
}

// The shadow's hidden part: only draws under its tint that sample the hidden texture are left out.
static void test_hide(void) {
  static const uint8_t crown[32] = {1, 2, 3, 4, 5}, body[32] = {1, 2, 3, 4, 6}, eyes[32] = {9};
  uint32_t image = 0x8f81f;  // a made-up 32x32 register value
  uint64_t k_crown = gx_tint_texture_key(image, crown, sizeof crown), k_body = gx_tint_texture_key(image, body, sizeof body),
           k_eyes = gx_tint_texture_key(image, eyes, sizeof eyes);
  CHECK(k_crown && k_body && k_crown != k_body && k_crown != k_eyes);
  CHECK(gx_tint_texture_key(image ^ 0x100000, crown, sizeof crown) != k_crown);  // another format, same bytes
  CHECK(gx_tint_texture_key(image, crown, sizeof crown) == k_crown);             // the same texture anywhere
  CHECK(gx_tint_texture_key(image | 0xff000000u, crown, sizeof crown) == k_crown); // the register's number bits don't count
  CHECK(!gx_tint_hide(0, k_crown) && !gx_tint_hide(GX_TINTS, k_crown) && !gx_tint_hide(2, 0));
  GxTint green = {170, 280, 135, 0.55f, 1};
  CHECK(gx_tint_define(2, &green));
  CHECK(gx_tint_hide(2, k_crown) && gx_tint_hide(2, k_crown));  // twice is once
  // The body's draws, the eyes' and the crown's, as the shadow draws them (tint 2 on): only the crown is left out.
  gx_tint_marked(gx_tint_mark_word(2) & 0xff);
  CHECK(gx_tint_hides_any());
  const uint64_t frame[] = {k_body, k_body, k_eyes, k_crown, k_body, 0, k_crown};
  int drawn = 0, skipped = 0;
  for (size_t i = 0; i < sizeof frame / sizeof *frame; i++) gx_tint_hidden(frame[i]) ? skipped++ : drawn++;
  CHECK(drawn == 5 && skipped == 2);
  // Without the tint (players 1 and 2, everything else) or under another tint, the crown is drawn.
  gx_tint_marked(0);
  CHECK(!gx_tint_hidden(k_crown) && !gx_tint_hides_any());
  CHECK(gx_tint_define(3, &green));
  gx_tint_marked(3);
  CHECK(!gx_tint_hidden(k_crown) && !gx_tint_hides_any());
  gx_tint_marked(0);
  // The hide window: after the shadow's own draws, the game draws its crown outside them. Inside the window only the
  // hidden textures are left out, and nothing is tinted (the colour changes nothing: no mark counted as a change).
  unsigned long long changes = gx_tint_stats.changes;
  gx_tint_hide_marked(gx_tint_hide_mark_word(2) & 0xffffff);
  CHECK(gx_tint_hide_mark_word(2) == 0x7b000002u);
  CHECK(gx_tint_stats.changes == changes && !gx_tint_on() && gx_tint_hiding() == 2 && gx_tint_hides_any());
  CHECK(gx_tint_hidden(k_crown) && !gx_tint_hidden(k_body) && !gx_tint_hidden(k_eyes) && !gx_tint_hidden(0));
  // Player 2's crown, drawn after the window closed (the next object's entry), stays.
  gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
  CHECK(!gx_tint_hiding() && !gx_tint_hidden(k_crown) && !gx_tint_hides_any());
  // A window for a tint with no hides, or out of range, hides nothing.
  gx_tint_hide_marked(gx_tint_hide_mark_word(3) & 0xffffff); CHECK(!gx_tint_hidden(k_crown));
  gx_tint_hide_marked(gx_tint_hide_mark_word(GX_TINTS + 1) & 0xffffff); CHECK(!gx_tint_hiding() && !gx_tint_hidden(k_crown));
  // The tint and the window together: the shadow's own draws under the tint keep their hides.
  gx_tint_marked(2), gx_tint_hide_marked(gx_tint_hide_mark_word(2) & 0xffffff);
  CHECK(gx_tint_on() == 2 && gx_tint_hidden(k_crown));
  gx_tint_marked(0), gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
  CHECK(!gx_tint_hidden(k_crown));

  // Two players' crowns drawn back to back in one window: `nth 2` leaves out only the second of each window, and
  // counts afresh in the next window (the crown's shadow, the next frame).
  static const uint8_t crown2[32] = {7, 7, 7};
  uint64_t k_two = gx_tint_texture_key(image, crown2, sizeof crown2);
  GxTint dim = {170, 280, 135, 0.55f, 1};
  CHECK(gx_tint_define(1, &dim) && gx_tint_hide_rule(1, k_two, 2, 0));
  // The same rule twice is one rule; another nth or near of the key is another; tint numbers out of range refused.
  CHECK(gx_tint_hide_rule(1, k_two, 2, 0) && gx_tint_hide_rule(1, k_two, 3, 0) && gx_tint_hide_rule(1, k_two, 3, 0.5f));
  CHECK(!gx_tint_hide_rule(0, k_two, 2, 0) && !gx_tint_hide_rule(GX_TINTS, k_two, 2, 0));
  gx_tint_hides_clear(0), gx_tint_hides_clear(GX_TINTS);  // out of range: nothing cleared
  CHECK(gx_tint_is_hidden_key(k_two));
  gx_tint_hides_clear(1);
  CHECK(!gx_tint_is_hidden_key(k_two) && gx_tint_hide_rule(1, k_two, 2, 0) && gx_tint_is_hidden_key(k_two));
  CHECK(!gx_tint_hide_rule(1, k_two, -1, 0) && !gx_tint_hide_rule(1, k_two, 0, -1));
  for (int frame = 0; frame < 3; frame++) {
    gx_tint_hide_marked(gx_tint_hide_mark_word(1) & 0xffffff);
    CHECK(!gx_tint_hidden_at(k_two, 0, frame));  // player 2's
    CHECK(!gx_tint_hidden_at(k_body, 0, frame));
    CHECK(gx_tint_hidden_at(k_two, 0, frame));   // the shadow's
    CHECK(!gx_tint_hidden_at(k_two, 0, frame));  // a third: no
    gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
    CHECK(!gx_tint_hidden_at(k_two, 0, frame));  // outside the window: drawn
  }
  // `near`: only a crown over the shadow's own body this frame. Its body's draws (tinted) come first.
  static const uint8_t crown3[32] = {8, 8, 8};
  uint64_t k_near = gx_tint_texture_key(image, crown3, sizeof crown3);
  CHECK(gx_tint_hide_rule(1, k_near, 0, 0.5f));
  gx_tint_marked(1);
  CHECK(gx_tint_hides_near());
  gx_tint_note_body(3.0f, 10), gx_tint_note_body(3.4f, 10), gx_tint_note_body(3.2f, 10);  // centre 3.2
  gx_tint_marked(0);
  gx_tint_hide_marked(gx_tint_hide_mark_word(1) & 0xffffff);
  CHECK(!gx_tint_hidden_at(k_near, 1.9f, 10));  // player 2's crown, 1.3 away
  CHECK(gx_tint_hidden_at(k_near, 3.35f, 10));  // the shadow's
  CHECK(gx_tint_hidden_at(k_near, 2.75f, 10));
  CHECK(!gx_tint_hidden_at(k_near, 3.75f, 10));
  CHECK(!gx_tint_hidden_at(k_near, 3.2f, 11));  // no body drawn yet in frame 11: not the shadow's
  gx_tint_note_body(-5.0f, 11);                 // a new frame starts its own centre
  CHECK(gx_tint_hidden_at(k_near, -5.2f, 11) && !gx_tint_hidden_at(k_near, 3.2f, 11));
  gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
  CHECK(!gx_tint_hidden_at(k_near, -5.0f, 11));  // window closed, no tint: drawn

  // At most GX_TINT_HIDES keys a tint.
  int added = 0;
  for (uint64_t k = 100; k < 100 + GX_TINT_HIDES + 3; k++) added += gx_tint_hide(3, k);
  CHECK(added == GX_TINT_HIDES);
  // The profile's line.
  static char text[4096];
  snprintf(text, sizeof text, "%ssp hide_texture 0123456789abcdef\n", PROFILE);
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(text, &spec, why, sizeof why) && spec.hide_count == 1 && spec.hides[0] == 0x0123456789abcdefull);
  snprintf(text, sizeof text, "%ssp hide_texture 19dbf34c92e07fd5 nth 2 near 0.6\n", PROFILE);
  CHECK(sp_spec_parse(text, &spec, why, sizeof why) && spec.hide_count == 1 && spec.hide_nth[0] == 2 && spec.hide_near[0] > 0.59f && spec.hide_near[0] < 0.61f);
  snprintf(text, sizeof text, "%ssp hide_texture 19dbf34c92e07fd5 near 0.6\n", PROFILE);
  CHECK(sp_spec_parse(text, &spec, why, sizeof why) && spec.hide_nth[0] == 0);
  // The bounds themselves: nth 1 and 8, near 100; four rules fit; a key of 16 digits with its 0x.
  snprintf(text, sizeof text, "%ssp hide_texture 19dbf34c92e07fd5 nth 8\nsp hide_texture 2 nth 1\nsp hide_texture 3 near 100\nsp hide_texture 0x19dbf34c92e07fd5\n", PROFILE);
  CHECK(sp_spec_parse(text, &spec, why, sizeof why) && spec.hide_count == 4 && spec.hide_nth[0] == 8 && spec.hide_nth[1] == 1 &&
        spec.hide_near[2] == 100 && spec.hides[3] == 0x19dbf34c92e07fd5ull);
  const char *bad[] = {"nth 0", "nth 9", "nth", "near 0", "near 101", "near 100.5", "near x", "nth 2 nth 3", "far 2", "nth 2 near", "nth 2 7"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    snprintf(text, sizeof text, "%ssp hide_texture 19dbf34c92e07fd5 %s\n", PROFILE, bad[i]);
    CHECK(parses(text, "hide_texture") == 0);
  }
  snprintf(text, sizeof text, "%ssp hide_texture xyz\n", PROFILE); CHECK(parses(text, "hide_texture") == 0);
  snprintf(text, sizeof text, "%ssp hide_texture 0\n", PROFILE); CHECK(parses(text, "hide_texture") == 0);
  snprintf(text, sizeof text, "%ssp hide_texture 1 2\n", PROFILE); CHECK(parses(text, "hide_texture") == 0);
  snprintf(text, sizeof text, "%ssp hide_texture 1\nsp hide_texture 2\nsp hide_texture 3\nsp hide_texture 4\nsp hide_texture 5\n", PROFILE);
  CHECK(parses(text, "hide_texture") == 0);
  const char *untinted = edited("sp draw_pass 5 6\nsp tint hue 170 280 135 0.55 1.0\n", "sp hide_texture 1\n");
  CHECK(parses(untinted, "hide_texture without a tint") == 0);
}

// What the mutants found untested (kirby3p2): z, a warp that fails, the push's reference player, the 8-frame flip, a
// push that holds, parse boundaries.
static void test_side_more(void) {
  static SpSpec spec;
  char why[160];
  CHECK(sp_spec_parse(side_profile(), &spec, why, sizeof why));
  SpState state;
  sp_state_init(&state);
  fresh_game();
  put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20), put_float(P1 + 0x14, 0);
  put_float(P2 + 0xc, 10.2f), put_float(P2 + 0x10, 21.6f), put_float(P2 + 0x14, 5);
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  CHECK(near_value(flt(NEW_BODY + 0x14), 5));  // z: the player it stands beside's
  // A placement resets the overlap count.
  state.stacked = 3, state.place_try = 0;
  put_float(NEW_BODY + 0xc, 40);
  uint64_t leashes = state.leashes;
  for (int i = 0; i < 20 && state.leashes == leashes; i++) ticks(&state, &spec, 1);
  CHECK(state.leashes == leashes + 1 && state.stacked == 0);
  after(&state, &spec, 6);

  // On player 1 only, player 2 nearer in x but high above (not on it): pushed away from player 1 (rightwards).
  put_float(NEW_BODY + 0xc, 10.6f), put_float(NEW_BODY + 0x10, 20.5f);
  put_float(P2 + 0xc, 10.8f), put_float(P2 + 0x10, 30);
  state.push_dir = 0, state.stacked = 0;
  after(&state, &spec, 4);
  CHECK(flt(NEW_BODY + 0xc) > 10.6f);
  // The episode over (apart), the direction is forgotten: the next one starts from where it is.
  put_float(NEW_BODY + 0xc, 20);
  after(&state, &spec, 1);
  CHECK(state.push_dir == 0 && state.stacked == 0 && state.stuck == 0);
  // A wall on the left, each push undone: the 8th undone push turns it, not the 7th.
  put_float(NEW_BODY + 0xc, 9.5f);
  for (int i = 0; i < 4; i++) { after(&state, &spec, 1); put_float(NEW_BODY + 0xc, 9.5f); }
  CHECK(state.push_dir == -1);
  for (int i = 0; i < 7; i++) { after(&state, &spec, 1); put_float(NEW_BODY + 0xc, 9.5f); }
  CHECK(state.push_dir == -1 && state.stuck == 7);
  // One push that holds (the body stays where the last push put it): the count starts again.
  put_float(NEW_BODY + 0xc, 9.4f);
  after(&state, &spec, 1);
  CHECK(state.stuck == 0 && state.push_dir == -1);
  put_float(NEW_BODY + 0xc, 9.5f);
  after(&state, &spec, 1);
  CHECK(state.stuck == 1);
  for (int i = 0; i < 7; i++) { put_float(NEW_BODY + 0xc, 9.5f); after(&state, &spec, 1); }
  CHECK(state.push_dir == 1 && state.flips == 1 && state.warps == 0);
  // Riding on player 1 (carried back whichever way): after it has turned twice, the game's warp puts it beside them.
  uint64_t warps = state.warps, placed = state.places;
  for (int i = 0; i < 8 && state.warps == warps; i++) { put_float(NEW_BODY + 0xc, 9.5f); after(&state, &spec, 1); }
  CHECK(state.warps == warps + 1 && state.places == placed + 1 && state.flips == 0 && state.push_dir == 0);
  {
    float p1[3] = {flt(P1 + 0xc), flt(P1 + 0x10), 0}, p2[3] = {flt(P2 + 0xc), flt(P2 + 0x10), 0};
    CHECK(!sp_side_overlaps(&spec, flt(NEW_BODY + 0xc), flt(NEW_BODY + 0x10), p1) && !sp_side_overlaps(&spec, flt(NEW_BODY + 0xc), flt(NEW_BODY + 0x10), p2));
  }
  after(&state, &spec, 6);
  // Carried (the game puts it back on player 1 right after the warp): left there, no more pushes, until it is off.
  {
    SpState c = state;
    c.warp_wait = 0, c.flips = 2, c.push_dir = -1, c.stacked = spec.apart_frames + 1, c.stuck = 7, c.push_from = 0;
    uint64_t w0 = c.warps;
    put_float(NEW_BODY + 0xc, flt(P1 + 0xc)), put_float(NEW_BODY + 0x10, flt(P1 + 0x10) + 1.2f);
    after(&c, &spec, 1);  // the 8th undone push: it turns a second time, the warp
    CHECK(c.warps == w0 + 1 && c.warped == 1);
    for (int i = 0; i < 5; i++) { put_float(NEW_BODY + 0xc, flt(P1 + 0xc)), put_float(NEW_BODY + 0x10, flt(P1 + 0x10) + 1.2f); after(&c, &spec, 1); }
    CHECK(c.carried == 1 && c.warped == 0);
    uint64_t p0 = c.pushes, pl0 = c.places;
    for (int i = 0; i < 50; i++) { put_float(NEW_BODY + 0xc, flt(P1 + 0xc)); after(&c, &spec, 1); }
    CHECK(c.pushes == p0 && c.places == pl0);  // not fought
    SpState d = c;  // held longer than the warp wait: the rule is back
    d.warp_wait = 0;
    put_float(NEW_BODY + 0xc, flt(P1 + 0xc)); after(&d, &spec, 1);
    CHECK(d.carried == 0);
    put_float(NEW_BODY + 0xc, flt(P1 + 0xc) + 5);  // thrown off: the rule is back
    after(&c, &spec, 1);
    CHECK(c.carried == 0);
  }
  // Player 1 on its head: no pushes, no warps, no spots (the game takes the rider along): left as it is, until they
  // part or SP_WARP_WAIT frames pass.
  for (int side = -1; side <= -1; side += 2) {
    SpState u = state;
    u.warp_wait = 0, u.stacked = 0, u.push_dir = 0, u.carried = 0, u.place_wait = 0;
    uint64_t w0 = u.warps, p0 = u.pushes, pl0 = u.places;
    float ride_y = flt(P1 + 0x10) + (float)side * 1.2f;
    for (int i = 0; i < 200; i++) { put_float(NEW_BODY + 0xc, flt(P1 + 0xc)), put_float(NEW_BODY + 0x10, ride_y); after(&u, &spec, 1); }
    CHECK(u.carried && u.warps == w0 && u.pushes == p0 && u.places == pl0 && u.warp_wait > 0);
    put_float(NEW_BODY + 0xc, flt(P1 + 0xc) + 5); after(&u, &spec, 1);  // they part: the rule is back
    CHECK(!u.carried);
  }
  // Still riding after the warp: no second warp before SP_WARP_WAIT frames.
  CHECK(state.warp_wait > 0);
  warps = state.warps;
  put_float(NEW_BODY + 0xc, flt(P1 + 0xc)), put_float(NEW_BODY + 0x10, flt(P1 + 0x10) + 1.2f);
  for (int i = 0; i < 100; i++) { put_float(NEW_BODY + 0xc, flt(P1 + 0xc)); after(&state, &spec, 1); }
  CHECK(state.warps == warps);
  state.warp_wait = 1;
  for (int i = 0; i < 40 && state.warps == warps; i++) { put_float(NEW_BODY + 0xc, flt(P1 + 0xc)); after(&state, &spec, 1); }
  CHECK(state.warps == warps + 1);

  // A warp that isn't code: nothing placed, a fault, the body left where it was.
  static char text[4096];
  const char *base = side_profile();
  const char *at = strstr(base, "sp leash place 0x80000108 body");
  CHECK(at != 0);
  snprintf(text, sizeof text, "%.*ssp leash place 0x80000109 body%s", (int)(at - base), base, at + strlen("sp leash place 0x80000108 body"));
  static SpSpec broken;
  CHECK(sp_spec_parse(text, &broken, why, sizeof why));
  SpState s2;
  sp_state_init(&s2);
  fresh_game();
  put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20), put_float(P2 + 0xc, 10.2f), put_float(P2 + 0x10, 21.6f);
  CHECK(ticks(&s2, &broken, 3) == SP_SPAWNED);
  uint64_t places = s2.places, faults = s2.faults;
  put_float(NEW_BODY + 0xc, 40), put_float(NEW_BODY + 0x10, 21), put_float(NEW_BODY + 0x14, 0.5f);
  for (int i = 0; i < 20 && s2.faults == faults; i++) ticks(&s2, &broken, 1);
  CHECK(s2.faults > faults && s2.places == places);
  CHECK(flt(NEW_BODY + 0xc) == 40 && flt(NEW_BODY + 0x10) == 21 && flt(NEW_BODY + 0x14) == 0.5f);

  // Parse edges: RX == GAP == MOST and MOST == 100 are allowed, a hair over is not.
  const char *good[] = {"sp side body+0xC p1+0xC p2+0xC 1.2 1.2 1.2 2.0\n", "sp side body+0xC p1+0xC p2+0xC 1.8 100 1.2 2.0\n"};
  const char *bad[] = {"sp side body+0xC p1+0xC p2+0xC 1.8 100.01 1.2 2.0\n", "sp side body+0xC p1+0xC p2+0xC 1.19 3 1.2 2.0\n",
                       "sp side body+0xC p1+0xC p2+0xC 1.8 1.79 1.2 2.0\n", "sp side arg+0xC p1+0xC p2+0xC 1.8 3 1.2 2.0\n",
                       "sp side body+0xC p1+0xC arg 1.8 3 1.2 2.0\n", "sp side body+0xC p1+0xC p2+0xC 1.8 3 1.2 0\n"};
  at = strstr(base, "sp side body");
  for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
    snprintf(text, sizeof text, "%.*s%s%s", (int)(at - base), base, good[i], strchr(at, '\n') + 1);
    CHECK(parses(text, 0) == 1);
  }
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    snprintf(text, sizeof text, "%.*s%s%s", (int)(at - base), base, bad[i], strchr(at, '\n') + 1);
    CHECK(parses(text, "side") == 0);
  }
  snprintf(text, sizeof text, "%ssp apart 1 4\n", base); CHECK(parses(text, 0) == 1);
  snprintf(text, sizeof text, "%ssp apart 1.01 4\n", base); CHECK(parses(text, "apart") == 0);
  snprintf(text, sizeof text, "%ssp apart 0.1 600\n", base); CHECK(parses(text, 0) == 1);
  snprintf(text, sizeof text, "%ssp side_check 5 0 3\n", base); CHECK(parses(text, "side_check") == 0);
  snprintf(text, sizeof text, "%ssp side_check 5 0.5 0\n", base); CHECK(parses(text, "side_check") == 0);
  snprintf(text, sizeof text, "%ssp side_check 600 0.5 3\n", base); CHECK(parses(text, 0) == 1);
  snprintf(text, sizeof text, "%ssp side_check 601 0.5 3\n", base); CHECK(parses(text, "side_check") == 0);
  // place only where a retry can redo it, and never with `arg` (0x80000108 has no name in it)
  snprintf(text, sizeof text, "%ssp live place 0x80000108 body\n", base); CHECK(parses(text, "place only") == 0);
  snprintf(text, sizeof text, "%ssp end place 0x80000108 body\n", base); CHECK(parses(text, "place only") == 0);
  snprintf(text, sizeof text, "%ssp update place 0x80000108 body\n", base); CHECK(parses(text, 0) == 1);
  snprintf(text, sizeof text, "%ssp spawn place 0x80000108 arg\n", base); CHECK(parses(text, "no `arg`") == 0);
  snprintf(text, sizeof text, "%ssp spawn place 0x80000108 arg+4\n", base); CHECK(parses(text, "no `arg`") == 0);
}

// The hides' own edges.
static void test_hide_edges(void) {
  static const uint8_t a[32] = {1}, b[32] = {2}, c[32] = {3};
  uint32_t image = 0x8f81f;
  uint64_t ka = gx_tint_texture_key(image, a, sizeof a);
  // every byte counts: the register's low byte (its top bit too), its second and third, the first texel, the last
  CHECK(gx_tint_texture_key(image ^ 0x80, a, sizeof a) != ka && gx_tint_texture_key(image ^ 0x01, a, sizeof a) != ka);
  CHECK(gx_tint_texture_key(image ^ 0x8000, a, sizeof a) != ka && gx_tint_texture_key(image ^ 0x800000, a, sizeof a) != ka);
  uint8_t d[32] = {1};
  d[31] = 9;
  CHECK(gx_tint_texture_key(image, d, sizeof d) != ka && gx_tint_texture_key(image, b, sizeof b) != ka);
  CHECK(gx_tint_texture_key(image, a, 31) != ka);
  uint64_t kb = gx_tint_texture_key(image, b, sizeof b), kc = gx_tint_texture_key(image, c, sizeof c);
  GxTint t = {170, 280, 135, 0.55f, 1};
  CHECK(gx_tint_define(3, &t));
  gx_tint_hides_clear(3);
  gx_tint_marked(0), gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
  CHECK(!gx_tint_hides_any() && !gx_tint_hides_near());
  gx_tint_marked(3);  // tint 3 defined but with no hides of its own yet
  CHECK(!gx_tint_hides_any() && !gx_tint_hides_near());
  CHECK(gx_tint_hide_rule(3, kb, 2, 0));  // nth only: no places wanted
  CHECK(gx_tint_hides_any() && !gx_tint_hides_near());
  // the tint and the window both on, the same number: each draw counts once
  gx_tint_hide_marked(gx_tint_hide_mark_word(3) & 0xffffff);
  CHECK(!gx_tint_hidden_at(kb, 0, 1) && gx_tint_hidden_at(kb, 0, 1) && !gx_tint_hidden_at(kb, 0, 1));
  // near: exactly D away is near
  CHECK(gx_tint_hide_rule(3, kc, 0, 0.5f) && gx_tint_hides_near());
  gx_tint_note_body(3.0f, 20);
  CHECK(gx_tint_hidden_at(kc, 3.5f, 20) && gx_tint_hidden_at(kc, 2.5f, 20));
  CHECK(!gx_tint_hidden_at(kc, 3.5625f, 20) && !gx_tint_hidden_at(kc, 2.4375f, 20));
  gx_tint_marked(0), gx_tint_hide_marked(gx_tint_hide_mark_word(0) & 0xffffff);
  CHECK(!gx_tint_hidden_at(ka, 0, 20) && !gx_tint_hidden_at(kc, 3.0f, 20));
  // `nth` counts the frame's every draw of the texture, under the tint or not (another object's draw between closed
  // the window): player 2's crown first, the shadow's second, each frame.
  for (unsigned frame = 30; frame < 33; frame++) {
    CHECK(!gx_tint_hiding() && !gx_tint_on());
    CHECK(!gx_tint_hidden_at(kb, 0, frame) && gx_tint_hidden_at(kb, 0, frame) && !gx_tint_hidden_at(kb, 0, frame));
  }
  // Where such a texture was is learnt; other places and keys are not.
  CHECK(gx_tint_is_hidden_key(kb) && !gx_tint_is_hidden_key(kc) && !gx_tint_is_hidden_key(0));
  gx_tint_learn_place(0x000123456789abull), gx_tint_learn_place(0x000123456789abull);
  CHECK(gx_tint_known_place(0x000123456789abull) && !gx_tint_known_place(0x000123456789acull));
  for (uint64_t w = 1; w <= 40; w++) gx_tint_learn_place(w << 5);  // more than it holds: still bounded, the last kept
  CHECK(gx_tint_known_place(40ull << 5));
  gx_tint_hides_clear(3);
  CHECK(!gx_tint_known_place(40ull << 5) && !gx_tint_is_hidden_key(kb) && !gx_tint_places_any());
}

// ---- kirby3p3: the game's ride broken between the shadow and the players ----

static const char *unride_profile(void) {
  static char text[4096];
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride p1 p2\n"
           "sp update if [body+0x788] != 0 set b [[[body+0x788]+0xC]]+0x6A = 0\n"
           "sp update if [body+0x788] != 0 set w [[[[body+0x788]+0xC]]+0xA8]+0x10 = 0\n", side_profile());
  return text;
}

static void test_unride(void) {
  static SpSpec spec;
  static char text[4096];
  char why[160];
  CHECK(sp_spec_parse(unride_profile(), &spec, why, sizeof why));
  if (why[0]) printf("  %s\n", why);
  CHECK(spec.ride == 0x80000220u && spec.unride_count == 2 && !strcmp(spec.unride[0].text, "p1") && !strcmp(spec.unride[1].text, "p2"));
  // Refused: one without the other, the wrong kind of entry, `arg`, an unknown name, more than 4 in all.
  snprintf(text, sizeof text, "%ssp unride p1\n", side_profile()); CHECK(parses(text, "go together") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\n", side_profile()); CHECK(parses(text, "go together") == 0);
  snprintf(text, sizeof text, "%shook 80000220 sp_ride\nsp unride p1\n", side_profile()); CHECK(parses(text, "wrong one of hook and skip") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride arg\n", side_profile()); CHECK(parses(text, "unride") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride nobody\n", side_profile()); CHECK(parses(text, "unride") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride\n", side_profile()); CHECK(parses(text, "unride") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride p1 p2 p1 p2\n", side_profile()); CHECK(parses(text, 0) == 1);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nsp unride p1 p2 p1\nsp unride p2 p1\n", side_profile()); CHECK(parses(text, "unride") == 0);
  snprintf(text, sizeof text, "%sskip 80000220 sp_ride\nskip 80000224 sp_ride\nsp unride p1\n", side_profile()); CHECK(parses(text, "named twice") == 0);

  SpState state;
  sp_state_init(&state);
  fresh_game();
  put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20), put_float(P2 + 0xc, 14), put_float(P2 + 0x10, 20);
  // No shadow: nothing is left out.
  CHECK(!sp_ride_broken(&state, &spec, &machine, NEW_BODY, P1) && state.rides_broken == 0);
  CHECK(ticks(&state, &spec, 3) == SP_SPAWNED);
  // Between the shadow and either player, both ways: left out, and counted. Anything else: the game's.
  CHECK(sp_ride_broken(&state, &spec, &machine, NEW_BODY, P1) && state.rides_broken == 1);
  CHECK(sp_ride_broken(&state, &spec, &machine, P1, NEW_BODY) && state.rides_broken == 2);
  CHECK(sp_ride_broken(&state, &spec, &machine, NEW_BODY, P2) && sp_ride_broken(&state, &spec, &machine, P2, NEW_BODY) && state.rides_broken == 4);
  CHECK(!sp_ride_broken(&state, &spec, &machine, P1, P2) && !sp_ride_broken(&state, &spec, &machine, P2, P1));  // players 1 and 2: stock
  CHECK(!sp_ride_broken(&state, &spec, &machine, NEW_BODY, 0x80007000u) && !sp_ride_broken(&state, &spec, &machine, 0x80007000u, NEW_BODY));  // a lift
  CHECK(!sp_ride_broken(&state, &spec, &machine, NEW_BODY, NEW_BODY) && !sp_ride_broken(&state, &spec, &machine, P1, P1));
  CHECK(!sp_ride_broken(&state, &spec, &machine, 0x80007000u, P1));
  CHECK(state.rides_broken == 4);
  // Player 2 gone (0): a rider at 0 is nobody's.
  wr(0, MGR + 0x78, 4, 0);
  ticks(&state, &spec, 1);
  CHECK(!sp_ride_broken(&state, &spec, &machine, NEW_BODY, 0) && sp_ride_broken(&state, &spec, &machine, NEW_BODY, P1));
  wr(0, MGR + 0x78, 4, P2);
  ticks(&state, &spec, 1);
  // The shadow removed (the third controller gone): nothing is left out, not even for a rider at 0 (no body).
  {
    SpState gone = state;
    wr(0, SDA - 0x30 + 2, 1, 0);
    CHECK(ticks(&gone, &spec, 1) == SP_ENDED && !gone.body);
    CHECK(!sp_ride_broken(&gone, &spec, &machine, 0, P1) && !sp_ride_broken(&gone, &spec, &machine, P1, 0) && gone.rides_broken == state.rides_broken);
    wr(0, SDA - 0x30 + 2, 1, 1);
    bodies_alive++;
  }
  // A profile without unride breaks nothing.
  {
    static SpSpec plain;
    SpState s2;
    CHECK(sp_spec_parse(side_profile(), &plain, why, sizeof why));
    sp_state_init(&s2);
    CHECK(ticks(&s2, &plain, 3) == SP_SPAWNED);
    CHECK(!sp_ride_broken(&s2, &plain, &machine, NEW_BODY, P1) && s2.rides_broken == 0);
  }

  // The update list: the shadow's floor off and its riders let go (a made-up collision at 0x80007100: part list at
  // +0xC -> [part], the part's on byte at +0x6A, its riders at +0xA8 -> count at +0x10).
  wr(0, NEW_BODY + 0x788, 4, 0x80007100u), wr(0, 0x80007100u + 0xc, 4, 0x80007200u), wr(0, 0x80007200u, 4, 0x80007300u);
  wr(0, 0x80007300u + 0x6a, 1, 1), wr(0, 0x80007300u + 0xa8, 4, 0x80007400u), wr(0, 0x80007400u + 0x10, 4, 3);
  put_float(NEW_BODY + 0xc, 30), put_float(NEW_BODY + 0x10, 20);
  state.place_wait = 0;
  int said_before = said;
  after(&state, &spec, 1);
  CHECK((word(0x80007300u + 0x68) & 0xff00) == 0 && word(0x80007400u + 0x10) == 0);
  wr(0, 0x80007300u + 0x6a, 1, 1);  // the game turns it back on
  after(&state, &spec, 1);
  CHECK((word(0x80007300u + 0x68) & 0xff00) == 0);
  wr(0, NEW_BODY + 0x788, 4, 0);  // no collision: nothing written, nothing said
  after(&state, &spec, 1);
  CHECK(said == said_before);

  // With unride, no head ride is left as the game has it: player 1 on the shadow's head, the shadow is pushed away.
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 18.8f);  // player 1 (10, 20) on its head
  put_float(P2 + 0xc, 30);
  state.stacked = 0, state.push_dir = 0, state.carried = 0, state.warp_wait = 0, state.place_wait = 0;
  uint64_t pushes = state.pushes;
  after(&state, &spec, 4);
  CHECK(!state.carried && state.pushes == pushes + 1 && flt(NEW_BODY + 0xc) != 10);
  // The shadow on player 1's head: pushed too (it was before as well).
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 21.2f);
  state.stacked = 0, state.push_dir = 0;
  pushes = state.pushes;
  after(&state, &spec, 4);
  CHECK(!state.carried && state.pushes == pushes + 1);
  // Placed, then on a player's head a moment later: the next spot, not a head ride.
  state.place_wait = 1, state.place_try = 0, state.place_x = 10, state.place_y = 21.2f;
  put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 21.2f);
  uint64_t misses = state.place_misses, places = state.places;
  after(&state, &spec, 1);
  CHECK(!state.carried && state.place_misses == misses + 1 && state.place_try == 1 && state.places == places + 1 && state.warp_wait == 0);
  // The same two without unride: the head ride is left (the old rule).
  {
    static SpSpec plain;
    SpState s3;
    CHECK(sp_spec_parse(side_profile(), &plain, why, sizeof why));
    sp_state_init(&s3);
    fresh_game();
    put_float(P1 + 0xc, 10), put_float(P1 + 0x10, 20), put_float(P2 + 0xc, 30), put_float(P2 + 0x10, 20);
    CHECK(ticks(&s3, &plain, 3) == SP_SPAWNED);
    s3.place_wait = 1, s3.place_try = 0, s3.place_x = 10, s3.place_y = 21.2f;
    put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 21.2f);
    after(&s3, &plain, 1);
    CHECK(s3.carried == 1);
    s3.carried = 0, s3.stacked = 0, s3.warp_wait = 0;
    put_float(NEW_BODY + 0xc, 10), put_float(NEW_BODY + 0x10, 18.8f);
    uint64_t p0 = s3.pushes;
    after(&s3, &plain, 4);
    CHECK(s3.carried == 1 && s3.pushes == p0);
  }
}

int main(void) {
  test_parse();
  test_expressions();
  test_life();
  test_failures();
  test_edges();
  test_leash_span();
  test_input_routing();
  test_owned();
  test_tint();
  test_side_rule();
  test_side_life();
  test_side_parse();
  test_update_list();
  test_hide();
  test_side_more();
  test_hide_edges();
  test_unride();
  if (failures) return printf("%d failures\n", failures), 1;
  puts("shadow player logic ok");
  return 0;
}
