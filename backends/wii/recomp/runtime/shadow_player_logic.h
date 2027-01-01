// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// A shadow player (kirby3p, 2026-12-31): one more body in a game made for fewer players. Default off.
//
// A two-player game keeps its players in two-slot tables, so a third player number has nowhere to live. A shadow is
// a second instance of an existing player's actor instead: it carries that player's number (its counters, its panel,
// its save data are that player's), is made and removed by the game's own functions, and differs in three things the
// runtime gives it: a controller of its own (the game's state for another channel stands in for its player's while
// its update runs), a tint (what it draws is recoloured), and a leash. The same idea as NativeU's shadow_player.h
// for Wii U titles; this is the C form for translated Wii and GameCube titles.
//
// Everything about the game is in the title's profile (configs/<title>/players3.txt, built in as
// wii_entry_extra_profile by translate/entryhooks.py --entry-hooks-extra): addresses, offsets and call recipes, no
// game code or data. This file reads the profile and decides; shadow_player.c connects it to the running game.
// No console, no game, no clock in this file: host-tested (test/c/test_shadow_player_logic.c).
//
// Profile lines (`#` starts a comment; words are separated by blanks, so an expression has none inside):
//   hook ADDR sp_frame          once a frame, any scene (the game's controller read): the pokes run here
//   hook ADDR sp_tick           once a frame while the owner lives: the shadow is made, watched and removed here
//   hook ADDR sp_end            the owner's destructor, r3 = the owner: the shadow goes first
//   skip ADDR sp_update         an actor's own per-frame update, r3 = the actor: the shadow's runs with its aliases
//   hook ADDR sp_obj_new        a drawable's base constructor, r3 = the object: made while the shadow is made or
//   hook ADDR sp_obj_del        updates = the shadow's; the destructor forgets it
//   skip ADDR sp_drawN          a drawable's draw entry, r3 = the object, r4 = the pass: the shadow's are tinted
//   skip ADDR sp_paintN         the same for an entry that only draws (r3 = the object, no pass to look at)
//   skip ADDR sp_ride           an actor moved by what it stands on (r3 = the rider, r4 = what carries it, r6 = 0 or
//                               where the move is written back): left out between the shadow and an `unride` player
//   sp sda REG                  the register NAME `sda` reads at a hook (13 on a Wii)
//   sp let NAME = EXPR          a name, worked out again at every hook, in file order
//   sp owner NAME               what the shadow's life is tied to: it is forgotten when this value changes
//   sp when A OP B              all must hold, for `delay` frames in a row, before the shadow is made
//   sp keep A OP B              any that fails while the shadow lives removes it (the `end` list)
//   sp delay FRAMES
//   sp poke b|h|w ADDR = VALUE  written at every sp_frame
//   sp alias A B BYTES          two ranges of guest memory exchanged while the shadow's update runs (no `arg` in A, B)
//   sp spawn|end|live|update|leash [if A OP B] STEP   the lists: made, removed, every tick while alive, right after
//                               the shadow's own update (before anything is drawn), leash tripped
//       STEP = call [NAME =] FUNCTION ARG...     r3.. = the arguments (at most 8), NAME = what r3 came back as
//            | vcall [NAME =] OBJECT SLOT ARG... the function at [[OBJECT]+SLOT], r3 = OBJECT, then the arguments
//            | set b|h|w ADDR = VALUE
//            | place FUNCTION OBJECT     the side spot (`side`) written into SELF's x,y,z, then FUNCTION(OBJECT, SELF)
//   sp side SELF A B GAP MOST RX RY   SELF, A, B = addresses of float x,y,z: the shadow's and the two players'. The
//                               shadow's spot is beside them, never on them: A->B's own offset in x (at least GAP, at
//                               most MOST) once more past B, else the same past A on the other side, then twice as far.
//                               Overlapping = less than RX apart in x and RY in y.
//   sp side_check SETTLE TOL DROP   SETTLE frames after a `place`, a spot the shadow didn't keep (more than TOL from it
//                               in x: a wall; more than DROP below: no floor; or on a player) gives way to the next
//   sp apart STEP FRAMES        overlapping a player for FRAMES frames in a row (standing on one, say): the shadow's x
//                               moves STEP a frame away from it until they are apart (the other way when it can't)
//   sp body NAME                the name the spawn list leaves the new actor in (default `body`)
//   sp leash A B DX DY FRAMES EVERY   A, B = addresses of two float x,y pairs: more than DX or DY apart for FRAMES
//                               frames runs the leash list, at most once in EVERY frames
//   sp leash_span C             a third x,y pair: A is then measured against the box that spans B and C (two players
//                               the game keeps on screen), so DX and DY are how far outside that box A may be
//   sp draw_pass N...           the r4 values of a draw entry that draw (others pass untouched)
//   sp tint hue LO HI TO VALUE SATURATION   hues LO..HI (degrees) become TO; value and saturation are multiplied
//   sp hide_texture KEY [nth N] [near D]
//                               a part the shadow doesn't draw: its draws that sample the texture with this key
//                               (gx_tint.h's gx_tint_texture_key, 16 hex digits; WII_RECOMP_TINT_DRAWS=1 lists them),
//                               in its draws and the hide window after them; nth: only the Nth such draw in a window
//                               (1..8); near: only one within D (0 < D <= 100) across of the shadow's own draws' centre
//   sp show EXPR                the word there, in the log's line (WII_RECOMP_SHADOW_PLAYER_LOG=1), as hex and as a float
//   sp unride EXPR...           (with sp_ride; 1..4 actors, the players) the game's ride between the shadow and these is
//                               broken both ways: neither carries the other along. The side rule then pushes the shadow
//                               off a player's head as any overlap (no head ride left as the game has it)
// EXPR = NUMBER | NAME | [EXPR] (the word there) | [EXPR]b | [EXPR]h | EXPR+EXPR | EXPR-EXPR, left to right.
// OP = == != < > <= >= (unsigned). Names: `sda`, `arg` (r3 at the hook), the lets, the lists' results.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
  SP_EXPR_CHARS = 64, SP_NAME_CHARS = 16, SP_NAMES = 24, SP_CONDITIONS = 8, SP_POKES = 8, SP_ALIASES = 4, SP_STEPS = 64,
  SP_ARGUMENTS = 8, SP_PASSES = 4, SP_HIDES = 4, SP_SHOWS = 8, SP_DRAWS = 8, SP_UNRIDE = 4, SP_OWNED = 4096, SP_GIVE_UP = 6, SP_BACKOFF_MOST = 32,
};

typedef enum { SP_LIST_SPAWN, SP_LIST_END, SP_LIST_LIVE, SP_LIST_LEASH, SP_LIST_UPDATE, SP_LISTS } SpList;
typedef enum { SP_STEP_CALL, SP_STEP_VCALL, SP_STEP_SET, SP_STEP_PLACE } SpStepKind;
typedef enum { SP_EQ, SP_NE, SP_LT, SP_GT, SP_LE, SP_GE } SpOp;

typedef struct { char text[SP_EXPR_CHARS]; } SpExpr;
typedef struct { SpExpr a, b; SpOp op; } SpCondition;
typedef struct {
  SpList list;
  SpStepKind kind;
  int guarded, result, width, count;  // result: a name's index or -1; width: 1, 2 or 4 (set)
  SpCondition guard;
  SpExpr target, value;  // call: the function; vcall: the object (value = the slot); set: the address and the value
  SpExpr arguments[SP_ARGUMENTS];
} SpStep;

typedef struct {
  // hooks (0 = not named)
  uint32_t frame, tick, end, update, obj_new, obj_del, ride, draw[SP_DRAWS];
  uint8_t draw_any_pass[SP_DRAWS];  // an sp_paint entry: it only ever draws
  int draws;
  int sda;
  char names[SP_NAMES][SP_NAME_CHARS];
  int name_count, let_count, owner, body;  // lets are the names from FIRST_LET on, in order; owner/body: indexes
  SpExpr lets[SP_NAMES];
  int let_name[SP_NAMES];
  SpCondition when[SP_CONDITIONS], keep[SP_CONDITIONS];
  int when_count, keep_count, delay;
  struct { int width; SpExpr address, value; } pokes[SP_POKES];
  int poke_count;
  struct { SpExpr a, b; uint32_t bytes; } aliases[SP_ALIASES];
  int alias_count;
  SpStep steps[SP_STEPS];
  int step_count;
  int has_leash, leash_frames, leash_every;
  SpExpr leash_a, leash_b, leash_c;
  int has_leash_span;
  float leash_dx, leash_dy;
  uint32_t passes[SP_PASSES];
  int pass_count;
  SpExpr shows[SP_SHOWS];
  int show_count;
  SpExpr unride[SP_UNRIDE];
  int unride_count;
  int has_tint;
  float hue_low, hue_high, hue_to, tint_value, tint_saturation;
  int has_side, side_settle, has_apart, apart_frames;
  SpExpr side_self, side_a, side_b;
  float side_gap, side_most, side_rx, side_ry, side_tol, side_drop, apart_step;
  uint64_t hides[SP_HIDES];
  int hide_nth[SP_HIDES];
  float hide_near[SP_HIDES];
  int hide_count;
} SpSpec;

// What the logic asks of the running game. Each returns 0 when it can't (an address outside memory, a function
// that isn't code): the step and its list stop there.
typedef struct {
  void *context;
  uint32_t (*reg)(void *context, int number);
  int (*read)(void *context, uint32_t address, int bytes, uint32_t *value);
  int (*write)(void *context, uint32_t address, int bytes, uint32_t value);
  int (*call)(void *context, uint32_t function, const uint32_t *arguments, int count, uint32_t *result);
  void (*say)(void *context, const char *line);  // may be 0
  uint8_t *(*span)(void *context, uint32_t address, uint32_t bytes);  // the bytes there, whole, or 0 (aliases)
} SpMachine;

typedef struct {
  uint32_t values[SP_NAMES];
  uint8_t known[SP_NAMES];
  uint32_t body, owner;  // body 0: no shadow
  int owning;            // > 0: drawables constructed now are the shadow's
  int held, failures, backoff, gave_up, apart, since_leash;
  uint64_t ticks, spawns, ends, forgotten, leashes, faults;
  uint32_t owned[SP_OWNED];  // drawables: open addressing, 0 = free, 1 = a grave
  int owned_count, owned_graves;
  uint32_t swapped_a[SP_ALIASES], swapped_b[SP_ALIASES], swapped_bytes[SP_ALIASES];  // the ranges exchanged now
  int swapped;
  // The side spot: the try that was placed, frames to its check (0: none due), where it was.
  int place_try, place_wait, stacked, push_dir, stuck;
  int flips;      // turns of the push that held neither way
  int warp_wait;  // frames to the next warp allowed
  int warped;     // the last placement was a warp
  int carried;    // a head ride (the game takes the rider along): left until they are apart or warp_wait ends
  float place_x, place_y, push_from;
  uint64_t places, place_misses, pushes, warps;  // warps: put beside the players when no push held
  uint64_t rides_broken;                         // sp_ride calls left out (sp_ride_broken)
} SpState;

enum { SP_SPOTS = 4, SP_WARP_WAIT = 600 };  // warps 10 s apart when no push holds; a head ride is left that long
#define SP_RIDER_RISE 0.5f    // a player this much higher and
#define SP_RIDER_ACROSS 0.4f  // this close across stands on its head
// The side rule alone (for tests): spot `which` (0..3) beside players at a and b (b_known 0: a alone).
void sp_side_spot(const SpSpec *spec, const float a[3], const float b[3], int b_known, int which, float out[3]);
// Whether x,y overlaps a player at p (closer than RX in x and RY in y; anything not a number counts as apart).
int sp_side_overlaps(const SpSpec *spec, float x, float y, const float p[3]);

typedef enum { SP_NOTHING, SP_SPAWNED, SP_ENDED, SP_FORGOTTEN, SP_FAILED, SP_LEASHED } SpEvent;
// At sp_ride: 1 when the game's move of `rider` by `mount` is to be left out (one is the shadow, the other an
// `unride` actor); counted in rides_broken. Names are as the last hook worked them out (no memory is read but theirs).
int sp_ride_broken(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t rider, uint32_t mount);
// Right after the shadow's own update: the `update` list, then the side check and the push apart.
void sp_after_update(SpState *state, const SpSpec *spec, const SpMachine *machine);

// 1 when the text is a whole profile for this module; else 0 and why. A text with no `sp` or sp_ line is refused.
int sp_spec_parse(const char *text, SpSpec *spec, char *why, size_t size);
void sp_state_init(SpState *state);
// The hooks. arg: r3 at the hook.
void sp_frame(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg);
SpEvent sp_tick(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg);
SpEvent sp_end(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t arg);
// The shadow's aliases, both addresses worked out now: count filled (at most SP_ALIASES), 0 if any can't be.
int sp_aliases(SpState *state, const SpSpec *spec, const SpMachine *machine, uint32_t a[SP_ALIASES], uint32_t b[SP_ALIASES],
               uint32_t bytes[SP_ALIASES]);
// Round the shadow's update: enter exchanges the aliased ranges (all of them or none; the count), leave exchanges
// the same ranges back, whatever the update did to the names they were worked out from.
int sp_alias_enter(SpState *state, const SpSpec *spec, const SpMachine *machine);
void sp_alias_leave(SpState *state, const SpMachine *machine);
// (Several pairs may share a range: leaving undoes them last to first.)
// The shadow's drawables.
void sp_own_add(SpState *state, uint32_t object);
void sp_own_remove(SpState *state, uint32_t object);
int sp_own_has(const SpState *state, uint32_t object);
int sp_draw_pass(const SpSpec *spec, uint32_t pass);
// For tests and the log.
int sp_evaluate(const SpState *state, const SpSpec *spec, const SpMachine *machine, const char *expression, uint32_t arg,
                uint32_t *value);
