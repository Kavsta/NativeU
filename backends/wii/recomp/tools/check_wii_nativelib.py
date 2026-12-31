#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Runs the native rows of translate/wii_nativelib.py against SWHD's translation of the game's own functions.

  check_wii_nativelib.py GEN_DIR [--profile configs/<title>/native.txt | --at row=ADDR ...] [--rounds N] [--mutants]
                         [--scan] [--bench]

GEN_DIR: a generated folder made by translate/swhd_wii.py WITHOUT the library (no --native-profile, or
WII_RECOMP_NATIVELIB=0): it holds the game's own bodies (swhd_code_*.c, s_X). It is the game's code: it stays on this
machine, and so does everything this tool builds (a temporary folder). For each row of the profile (or --at) the
function there must have the row's shape. Then one host program holds the translation (as g_X) and the row as the
build places it (body_text: the run-time state, the guard, the body, the fallback to the game's code), compiled with the
builds' flags (-O2 -ffp-contract=off ...), and runs both from the same random state:

- axfx_reverb_kernel: a random effect state (line lengths 1-40, indices below them or not, gains and line contents
  drawn from normal / tiny / huge / zero / denormal / inf / NaN / signalling-NaN bit patterns, the predelay present or
  not, the send and the second bus present or not, lines that overlap each other or the buffers), the busy flag,
  buffers with any int32; now and then a pointer into the hardware block or a line over the state (the guard must
  hand those to the game's code);
- ps_mtx_concat / ps_mtx_copy: matrices of those bit patterns, the output equal to an input or overlapping it, GQR0
  plain or quantised (the guard), a hardware pointer now and then.

- the gx_* rows (the GX library's register packers): a random state block (what the next draw must send, formats,
  counts, maps in and out of range), random arguments (in range, just past it, any bits), a texture object and region,
  matrices of the bit patterns above, the switch tables filled with any of the function's cases (or another address),
  the state pointer or an object in the hardware block now and then. The translation runs with the game's own callees,
  translated. **The write-gather pipe is captured**: every store that reaches the hardware block is logged (address,
  size, value, and a hash of the state block, object and region as they are at that moment, so a store moved across a
  pipe write shows too), and both logs must be equal. Registers: all but the volatile ones a return leaves dead
  (r0, r5-r12, ctr, ca, ov, cr0/1/5-7, f0, f3-f13); after gx_set_dirty_state (void) also r3, r4, f1, f2.

- the c_* rows (batch mem1: memmove, memset, the string functions): every size from 0 past the 64 KiB bound with the
  sizes the game's code switches loops at, all alignments, overlaps both ways, strings that end at any byte (one byte
  changed, one cut short, high bytes), counts around the length, the uncached mirrors; ranges at the ends of MEM1 and
  MEM2 (the last bytes: the body; past them: the game's code), the locked cache, the hardware block (reads give
  made-up values, stores are compared like the pipe's), a fill over the stack words the game's code uses. The pages
  past each memory are closed and opened by a fault, as the runtime's guard pages are, and so is one page inside
  MEM1 (a page the runtime holds): the row must open the same ones as the game's code, and a body none of the guard
  pages. **Registers: every one** (the translation itself writes back only r3, r4, f1, f2 and what it keeps in Cpu:
  ctr, ca, lr, r0 in a function with a frame; r5-r12 are its locals, a caller cannot see them);
- axfx_delay_kernel: as the reverb's, integers; every register too.

- bspline2_eval (batch spline1, a title's own spline point with its four basis functions, and its unpacker of a
  filled weights word in half the rounds: any word, the unpacker's constants proper or not): curves with rising knots
  (equal neighbours, any float among them), t in the span, on its ends, anywhere, or a double that is no float, the
  two small-data constants other than 0.0 / 1.0, GQR0 quantised, out over the inputs, and inputs / out / constants
  at every edge of the callee's frame; **with and without flush-to-zero** (FPCR, AArch64), as the body works in float
  where the translation works in double, and under the directed rounding modes (the body must hand those back). Memory: all of it, **the callee's dead frame
  too** (the body writes it as the game's code does). Registers: as the ps_* rows; on a translation that keeps every
  register in Cpu also r0, r5, r11. NaN-against-NaN is not excused (the body hands non-finite results back). A
  Yoshi-model GEN_DIR is fine; one made with a hot list (si_X inline twins) is not read by this tool: there the
  check word WII_NATIVE_BSPLINE_CHECK=1 compares in the running game.

- yarn_subdiv (batch yarn2, kind 31: the same engine's subdivision of a strand, a recursion that calls the spline
  point and two other evaluators, all translated): a curve header as bspline2_eval's plus the subdivision's fields
  (tolerance: zero, tiny, a chord's, huge or NaN; the depth word from below zero (past the body's host frames: the
  row is called again) to past 10; the weights cache: none, or filled words; the flag that picks the evaluator, the
  third float w: 0.0 or not), the two points (finite, any float), tA / tB in the span, equal, a double that is no
  float, NaN or huge (handed back), the 0.5 other than 0.5 (handed back), GQR0 quantised (handed back), the
  staging slot's count and point buffer, the skip table; the spline row's word on or off (its body called directly
  or the translation of 80013E7C). Memory: all of it, the dead frames of the recursion and of the evaluators too,
  and the staging array's and the skip table's pages. Registers: as the gx rows' (void: r3 and r4 are compared, f1
  and f2 not).

Compared per call: the whole register file (Cpu: r, f, p, CR bits, lr, ctr, XER bits, SPRs ...) bit for bit, and guest
memory (the test's arena, 2 MiB from 0x80000000) except the callee's dead frame below r1. Then the run-time words: with the row's
state off the build calls the game's copy. --mutants: small changes to the bodies (runtime/swhd/wii_nativelib.h) must each
be caught ("mutants: K of K caught"). --bench: ns per call of the translation and of the row on one ordinary input
(the machine should be quiet). --scan: every function in GEN_DIR with a row's shape (no run).
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
WII = os.path.dirname(os.path.dirname(HERE))
RUNTIME = os.path.join(WII, "recomp", "runtime")
sys.path.insert(0, os.path.join(WII, "recomp", "translate"))
import wii_nativelib as nl  # noqa: E402

_FN = re.compile(r"^void (s_[0-9A-F]{8})\(Cpu\* __restrict c\) \{\n.*?^\}", re.S | re.M)
FLAGS = ["-O2", "-w", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off"]

MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
Cpu cpu;
GxPipe gx_pipe;
int gx_efb_pokes_waiting;
int interrupt_budget;
void poll_interrupts(void) {}
static int hw_values;  /* c_* rows: made-up values (0 now and then), else 0: null pointers and indices, writes stay low */
static void window_read(uint32_t a);
uint32_t hw_read(uint32_t a, int b) {
    window_read(a);
    if (!hw_values) return 0;
    uint32_t v = 0;
    for (int i = 0; i < b; i++) { uint32_t x = (a + (uint32_t)i) * 0x9E3779B1u; v = v << 8 | (x >> 28 ? x >> 24 : 0); }
    return v;
}
/* the capture sink: every store to the hardware block, with a hash of the watched guest memory at that moment */
typedef struct { uint32_t a, v; int bytes; uint64_t seen; } HwWrite;
#define HW_MAX 8192
static HwWrite hw_log[HW_MAX], hw_game[HW_MAX];
static int hw_n, hw_game_n;
static uint32_t watch_at, watch_bytes;
void hw_write(uint32_t a, uint32_t v, int b) {
    uint64_t h = 1469598103934665603ull;
    if (watch_bytes) {
        const uint8_t* p = (const uint8_t*)GUEST_BASE + (watch_at & 0x3fffffffu);
        for (uint32_t i = 0; i < watch_bytes; i += 8) { uint64_t w; memcpy(&w, p + i, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    }
    if (a - 0xCC008000u < 0x1000u) a = 0xCC008000u;  /* the whole page is the pipe (psq_st's second word goes to + 4) */
    if (hw_n < HW_MAX) hw_log[hw_n] = (HwWrite){a, v, b, h};
    hw_n++;
}
#ifdef NL_CHECK_WINDOW  /* a short window may send a viewport's head to the ring and its floats to hw_write: any NaN pair */
#define NL_WINDOW_NAN 1
#else
#define NL_WINDOW_NAN 0
#endif
static unsigned long nan_pairs;
#ifdef NL_CHECK_WINDOW
/* WII_NL_PIPE_WINDOW=1 (kirbynw4r): the inline pipe (WII_RECOMP_PIPE_INLINE) with cpu.h's linear window open over a
 * ring, closed, or too short for a call; the burst off, so a store the window does not take is a logged hw_write.
 * The ring's bytes and where lin_at ends are compared, and a hardware read logs where lin_at stood (and closes the
 * window, as gx_fifo.c's settle may): a row must have published its bytes before any other hardware access. */
#define RING 8192
static uint64_t rnd(void);
static uint8_t ring[RING], ring_game[RING];
static long ring_game_used, ring_game_end_set;
static uint8_t* ring_lin_end;
static unsigned long window_bytes;
static void window_open(void) {
    for (int i = 0; i < RING; i++) ring[i] = (uint8_t)(0xA5 ^ i);
    gx_pipe.on = 0; gx_pipe.used = 0;
    switch (rnd() % 4) {
    case 0: gx_pipe.lin_at = gx_pipe.lin_end = 0; break;                                     /* closed */
    case 1: gx_pipe.lin_at = ring + 16; gx_pipe.lin_end = ring + 16 + rnd() % 900; break;    /* short: may run out */
    default: gx_pipe.lin_at = ring + 16; gx_pipe.lin_end = ring + RING - 16; break;          /* long */
    }
    ring_lin_end = gx_pipe.lin_end;
}
static void window_after_game(void) {
    memcpy(ring_game, ring, RING);
    ring_game_used = gx_pipe.lin_at ? gx_pipe.lin_at - ring : -1;
    ring_game_end_set = gx_pipe.lin_end ? gx_pipe.lin_end - ring : -1;
    for (int i = 0; i < RING; i++) ring[i] = (uint8_t)(0xA5 ^ i);
    gx_pipe.lin_end = ring_lin_end; gx_pipe.lin_at = ring_lin_end ? ring + 16 : 0;
}
static int window_compare(const char* row, int round) {
    long used = gx_pipe.lin_at ? gx_pipe.lin_at - ring : -1, end = gx_pipe.lin_end ? gx_pipe.lin_end - ring : -1;
    const long gu = ring_game_used;
    int i = 0;
    while (i < RING) {  /* a float both sides send as some NaN (the viewport's, as compare_hw allows): equal enough */
        if (ring[i] == ring_game[i]) { i++; continue; }
        int j = i - 3 < 0 ? 0 : i - 3, ok = 0;
        for (; j <= i && j + 4 <= RING; j++) {
            uint32_t x = (uint32_t)ring[j] << 24 | ring[j + 1] << 16 | ring[j + 2] << 8 | ring[j + 3];
            uint32_t y = (uint32_t)ring_game[j] << 24 | ring_game[j + 1] << 16 | ring_game[j + 2] << 8 | ring_game[j + 3];
            if ((x & 0x7FFFFFFFu) > 0x7F800000u && (y & 0x7FFFFFFFu) > 0x7F800000u) { ok = 1; break; }
        }
        if (!ok) break;
        nan_pairs++;
        i = j + 4;
    }
    if (used != gu || end != ring_game_end_set || i < RING) {
        printf("FAIL %s round %d: the linear window differs: lin_at %ld / %ld, lin_end %ld / %ld, first byte off at %d\n",
               row, round, gu, used, ring_game_end_set, end, i);
        return 1;
    }
    return 0;
}
#endif
static void window_read(uint32_t a) {
#ifdef NL_CHECK_WINDOW
    if (gx_pipe.lin_at) {  /* where lin_at stood, as a pseudo store (address | 1: no real store is odd here) */
        if (hw_n < HW_MAX) hw_log[hw_n] = (HwWrite){a | 1u, (uint32_t)(gx_pipe.lin_at - ring), 0, 0};
        hw_n++;
        gx_pipe.lin_at = gx_pipe.lin_end = 0;
    }
#else
    (void)a;
#endif
}
uint64_t guest_time_base(void) { return 0; }
void swhd_poll(Cpu* c) { (void)c; }
void swhd_poll_again(Cpu* c) { (void)c; abort(); }
void swhd_loop_poll(Cpu* c) { (void)c; }
PpcFunc swhd_self;
void ppc_dispatch(Cpu* c) { (void)c; abort(); }
/* indirect calls and jumps: the game's functions compiled here (F, by address); any other address is a made-up
 * callback that returns a region */
#define GX_REGION 0x80005100u
static void other_code(Cpu* __restrict c) { c->r[3] = GX_REGION; c->r[4] = 0x5A5A5A5Au; }
static PpcFunc code_at(uint32_t t) {
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++) if (F[i].at == t && F[i].fn) return (PpcFunc)F[i].fn;
    return (PpcFunc)other_code;
}
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* a, PpcFunc* f) { (void)a; (void)f; code_at(t)(c); }
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* a, PpcFunc* f) { (void)a; (void)f; return code_at(c->pc); }
void ppc_unimplemented(Cpu* c, uint32_t a, uint32_t i) { (void)c; (void)a; (void)i; abort(); }
void ppc_trap(Cpu* c, uint32_t a) { (void)c; (void)a; abort(); }
const SwhdEntry swhd_table[1];
const int swhd_table_count;
volatile unsigned char wii_nl_state[64];
volatile unsigned char wii_nl_count = 1;
volatile unsigned char wii_nl_ax_fx_fast;  /* the reverb: every other pair of rounds with WII_RECOMP_AX_FX_FAST=1 */
void wii_nl_fx_save(const uint8_t* B, const uint64_t* lo, const uint64_t* hi, const uint8_t* ints, int n) { (void)B; (void)lo; (void)hi; (void)ints; (void)n; abort(); }
void wii_nl_fx_swap(uint8_t* B, const uint32_t* state, int words) { (void)B; (void)state; (void)words; abort(); }
void wii_nl_fx_compare(const uint8_t* B, const uint32_t* state, int words) { (void)B; (void)state; (void)words; abort(); }
static int apart;  /* this reverb round: no line or buffer laid over another (so the single-precision loop may run) */
static unsigned long hits[64], falls[64];
static int gx_kind;  /* a gx_* row is under test */
static int mem_kind;  /* a c_* row is */
static int places;    /* a c_* row or the delay: the memory beside the arena counts too, its closed pages open */
int wii_nl_on(int row) { return wii_nl_state[row] == 1; }
void wii_nl_hit(int row) { hits[row]++; }
void wii_nl_fallback(int row) { falls[row]++; }
volatile unsigned char wii_nl_bs_check;  /* (the check word: off here; test_wii_nativelib.c has it) */
void wii_nl_bs_note(int what, uint64_t g, uint64_t r, uint32_t span, double t) { (void)what; (void)g; (void)r; (void)span; (void)t; }
void wii_nl_bs_detail(int where, uint32_t g, uint32_t b, uint32_t w) { (void)where; (void)g; (void)b; (void)w; }
volatile unsigned char wii_nl_sd_check;  /* (the subdivision's check word: off here) */
void wii_nl_sd_note(int what, uint64_t g, uint64_t r) { (void)what; (void)g; (void)r; }
void wii_nl_sd_detail(int where, uint32_t g, uint32_t b) { (void)where; (void)g; (void)b; }
unsigned long swhd_polls;

#define ARENA 0x80000000u  /* from 0: a state read from the hardware (zeros) writes near address 0 */
#define ASIZE 0x200000u
#define ST (ARENA + 0x101000u)
#define LINES (ARENA + 0x102000u)
#define BUFS (ARENA + 0x140000u)
#define STACK 0x80160000u
#define SDA2 0x80170000u
static uint64_t s_ = 88172645463325252ull;
static uint64_t rnd(void) { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }
static int no_nan;  /* WII_NL_NO_NAN=1: no NaN inputs (then no NaN-against-NaN difference may appear at all) */
static int tame;    /* this round: ordinary floats only (gains below 1), so the outputs are numbers every gain shows in */
static uint32_t rf(void) {  /* a float's bits: mostly ordinary, the rest the awkward kinds */
    if (tame) { float f = (float)((int64_t)(rnd() % 2000001) - 1000000) / 1000000.0f * 0.9f; uint32_t u; memcpy(&u, &f, 4); return u; }
    switch (rnd() % 16) {
    case 0: return 0;
    case 1: return 0x80000000u;
    case 2: return (uint32_t)rnd() & 0x807FFFFFu;                       /* denormal */
    case 3: return 0x7F800000u | ((uint32_t)rnd() & 0x80000000u);        /* inf */
    case 4: if (no_nan) return 0x3F800000u; return 0x7FC00000u | ((uint32_t)rnd() & 0x803FFFFFu);        /* quiet NaN */
    case 5: if (no_nan) return 0xBF800000u; return 0x7F800001u | ((uint32_t)rnd() & 0x803FFFFEu);        /* signalling NaN */
    case 6: { uint32_t v = (uint32_t)rnd(); return no_nan && (v & 0x7F800000u) == 0x7F800000u ? v & 0xBFFFFFFFu : v; }  /* anything */
    case 7: { float f = (float)((int32_t)rnd() % 100000) * 1e30f; uint32_t u; memcpy(&u, &f, 4); return u; }
    default: { float f = (float)((int64_t)(rnd() % 2000001) - 1000000) / 1000000.0f * 1.5f; uint32_t u; memcpy(&u, &f, 4); return u; }
    }
}
static uint32_t ri(void) {  /* an int32 sample */
    switch (rnd() % 6) {
    case 0: return 0x7FFFFFFFu; case 1: return 0x80000000u; case 2: return (uint32_t)rnd();
    default: return (uint32_t)((int32_t)(rnd() % 16777216) - 8388608);
    }
}
static void w32(uint32_t a, uint32_t v) { wr32s(a, v); }
static void fillf(uint32_t a, uint32_t n) { for (uint32_t i = 0; i < n; i++) w32(a + 4 * i, rf()); }
static uint8_t snap[ASIZE], after_game[ASIZE];
static Cpu cin, cgame;
static uint32_t heap;
static uint32_t take(uint32_t bytes) { uint32_t a = heap; heap += (bytes + 15) & ~15u; return a; }
static uint32_t line(uint32_t n) {
    uint32_t r = rnd() % 40;
    if (r == 0 && rnd() % 8 == 0) return 0xCC008000u;     /* hardware */
    if (r == 1 && rnd() % 8 == 0) return ST + 0x140u;                        /* over the state (its gains: no pointer is overwritten) */
    if (r < 5 && !apart && heap > LINES + 64) return LINES + 4 * (uint32_t)(rnd() % ((heap - LINES) / 4));  /* overlapping */
    uint32_t a = take(4 * n); fillf(a, n); return a;
}
static void prep_reverb(Cpu* c) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    heap = LINES;
    for (uint32_t i = 0; i < 0x148; i += 4) w32(ST + i, rf());
    uint32_t elen = 1 + rnd() % 40, plen = rnd() % 3 ? 1 + rnd() % 40 : 0;
    w32(ST + 0x18, elen); w32(ST + 0x3C, plen);
    #define IDX(n) ((uint32_t)(rnd() % 400 == 0 ? (n) + rnd() % 3 : rnd() % (n ? n : 1)))
    for (int k = 0; k < 3; k++) w32(ST + 0x0C + 4 * k, IDX(elen));
    w32(ST + 0x38, plen ? IDX(plen) : (uint32_t)rnd());
    for (int k = 0; k < 3; k++) { uint32_t n = 1 + rnd() % 40; w32(ST + 0x74 + 4 * k, n); w32(ST + 0x68 + 4 * k, IDX(n)); }
    for (int k = 0; k < 2; k++) { uint32_t n = 1 + rnd() % 40; w32(ST + 0xB8 + 4 * k, n); w32(ST + 0xB0 + 4 * k, IDX(n)); }
    for (int ch = 0; ch < 3; ch++) {
        uint32_t n = 1 + rnd() % 40; w32(ST + 0xE0 + 4 * ch, n); w32(ST + 0xD4 + 4 * ch, IDX(n));
        w32(ST + 4 * ch, line(elen));
        w32(ST + 0x2C + 4 * ch, plen ? line(plen) : 0);
        for (int k = 0; k < 3; k++) w32(ST + 0x44 + 12 * ch + 4 * k, line(rdl32(ST + 0x74 + 4 * k)));
        for (int k = 0; k < 2; k++) w32(ST + 0x98 + 8 * ch + 4 * k, line(rdl32(ST + 0xB8 + 4 * k)));
        w32(ST + 0xC8 + 4 * ch, line(n));
    }
    w32(ST + 0x10C, rnd() % 8 == 0 ? (uint32_t)rnd() | 1 : 0);
    uint32_t tabs = BUFS, buf = BUFS + 0x100;
    for (int t = 0; t < 3; t++)
        for (int k = 0; k < 3; k++) {
            uint32_t b = buf + (uint32_t)(t * 3 + k) * 0x200;
            if (rnd() % 30 == 0) b = rnd() & 1 ? 0xCC000000u : ST + 0x140u;      /* hardware, or over the state (its gains) */
            else if (!apart && rnd() % 20 == 0) b = buf + 4 * (uint32_t)(rnd() % 0x400);    /* overlapping */
            w32(tabs + 12 * t + 4 * k, b);
            if (b >= BUFS && b < ARENA + ASIZE) for (uint32_t i = 0; i < 96; i++) w32(b + 4 * i, ri());
        }
    w32(ST + 0x138, rnd() % 3 ? 0 : tabs + 12);
    w32(ST + 0x13C, rnd() % 3 ? 0 : tabs + 24);
    c->r[3] = rnd() % 60 ? tabs : 0xCC000000u;
    c->r[4] = rnd() % 80 ? ST : 0xCC008000u;
}
#ifdef WII_CPU_MODEL_YOSHI
#define SDK_HW 0
#else
#define SDK_HW 1
#endif
/* a finite float's bits of every kind (zero, denormal, huge, any): kirbynw4r's fused concat takes its fused way only with finite outputs */
static uint32_t rf_finite(void) {
    uint32_t v = rf();
    if ((v & 0x7F800000u) != 0x7F800000u) return v;
    switch (rnd() % 4) {
    case 0: return (uint32_t)rnd() & 0x807FFFFFu;  /* denormal */
    case 1: return ((uint32_t)rnd() & 0x80FFFFFFu) | 0x7E000000u;  /* huge: products overflow to inf, then inf - inf */
    default: return (uint32_t)rnd() & 0xFF7FFFFFu;  /* any finite */
    }
}
static void prep_mtx(Cpu* c, int kind) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    uint32_t a = ARENA + 0x100100, b = ARENA + 0x100200, d = ARENA + 0x100300;
    fillf(a, 12); fillf(b, 12); fillf(d, 12);
    if (kind == 1 && !tame && rnd() % 2 == 0)  /* finite but awkward: the fused body's own way, not the scalar one */
        for (uint32_t i = 0; i < 12; i++) { w32(a + 4 * i, rf_finite()); w32(b + 4 * i, rf_finite()); }
    switch (apart ? 7 : rnd() % 8) { case 0: d = a; break; case 1: d = b; break; case 2: d = a + 4 * (uint32_t)(rnd() % 12); break; }  /* --bench: apart */
    if (SDK_HW && rnd() % 40 == 0) a = 0xCC008000u;  /* not in a Yoshi-model translation: its accesses there are unchecked */
    if (SDK_HW && rnd() % 40 == 0) d = 0xCD000000u;
    c->spr[912] = rnd() % 6 ? (rnd() & 1 ? 0 : 0x00030003u) : (uint32_t)rnd();
    c->r[3] = a;
    if (kind == 1) { c->r[4] = b; c->r[5] = d; } else c->r[4] = d;
}
/* ---- batch sdk1 (PSMTX / PSVEC rows): matrices and vectors of the bit patterns above; the output equal to an input or
 * overlapping it, two inputs the same; GQR0 plain or quantised (the guard); the small-data constants the code loads
 * at the row's own displacements, ordinary (0.0, 1.0, 0.5, 3.0) or any bits; f1-f3 (the scale / translation
 * arguments) any bits. A hardware pointer now and then, except in a Yoshi-model translation, whose unchecked accesses
 * (proved never hardware) would fault there. */
static void prep_sdk(Cpu* c, size_t t, int vary) {
    const char* row = T[t].row;
    memset(ppc_ptr(ARENA), 0, ASIZE);
    uint32_t a = ARENA + 0x100100, b = ARENA + 0x100200, d = ARENA + 0x100300;
    fillf(a, 12); fillf(b, 12); fillf(d, 12);
    if (vary && rnd() % 8 == 0) { w32(a, rnd() & 1 ? 0 : 0x80000000u); w32(a + 4, 0); w32(a + 8, rnd() % 3 ? 0 : rf()); }  /* a zero vector */
    if (vary && rnd() % 6 == 0) for (int i = 0; i < 4; i++) w32(a + 16 + 4 * i, rnd() % 3 ? rdl32(a + 4 * i) : 0);  /* singular */
    if (vary) {
        switch (rnd() % 10) {
        case 0: d = a; break; case 1: d = b; break; case 2: d = a + 4 * (uint32_t)(rnd() % 12); break;
        case 3: b = a; break; case 4: d = b + 4 * (uint32_t)(rnd() % 3); break; case 5: b = a + 4 * (uint32_t)(rnd() % 12); break;
        }
        if (SDK_HW && rnd() % 40 == 0) a = 0xCC008000u;
        if (SDK_HW && rnd() % 40 == 0) d = 0xCD000000u;
        if (SDK_HW && rnd() % 60 == 0) b = 0xCC000000u;
        c->spr[912] = rnd() % 6 ? (rnd() & 1 ? 0 : 0x00030003u) : (uint32_t)rnd();
    }
    static const uint32_t usual[4] = {0x00000000u, 0x3F800000u, 0x3F000000u, 0x40400000u};  /* k_zero k_one k_half k_three */
    for (int k = 0; k < 4; k++)
        if (T[t].sda[k]) w32(SDA2 + T[t].sda[k], vary && rnd() % 4 == 0 ? rf() : usual[k]);
    if (vary && rnd() % 3 == 0)  /* f1-f3 as doubles that are not singles (frsp rounds them) */
        for (int i = 1; i <= 3; i++) { uint64_t u = rnd(); if (no_nan) u &= ~(1ull << 62); memcpy(&c->f[i], &u, 8); }
    if (!strcmp(row, "ps_mtx_identity")) c->r[3] = d;
    else if (!strcmp(row, "ps_vec_mag")) c->r[3] = a;
    else if (!strcmp(row, "ps_mtx_mult_vec") || !strcmp(row, "ps_vec_cross")) { c->r[3] = a; c->r[4] = b; c->r[5] = d; }
    else { c->r[3] = a; c->r[4] = d; }
    if (!vary) for (int i = 1; i <= 3; i++) { c->f[i] = 0.5 * i; c->p[i] = 0.25; }
}
/* ---- the gx_* rows ---- */
#define GX_STATE (ARENA + 0x4000u)
#define GX_OBJ (ARENA + 0x5000u)
#define GX_MTX (ARENA + 0x5200u)
#define GX_ASIZE 0x20000u
#define GX_STACK (ARENA + 0x8000u)
#define GX_R2 (ARENA + 0x12000u)
#define GX_R13 (ARENA + 0x18000u)
static uint32_t fbits(double d) { float f = (float)d; uint32_t u; memcpy(&u, &f, 4); return u; }
static uint32_t garg(void) {  /* an argument: small mostly, any bits now and then */
    switch (rnd() % 8) { case 0: return (uint32_t)rnd(); case 1: return (uint32_t)rnd() % 64; case 2: return 0xFFFFFFFFu; default: return (uint32_t)rnd() % 9; }
}
static uint32_t gidx(uint32_t n) { return rnd() % 24 ? (uint32_t)rnd() % n : n + (uint32_t)rnd() % 40; }
static void prep_gx(Cpu* c, size_t t) {
    const char* row = T[t].base;  /* a row over another: that one's setup */
#define IS(n) (!strcmp(row, n))
    memset(ppc_ptr(ARENA), 0, GX_ASIZE);
    c->r[1] = GX_STACK; c->r[2] = GX_R2; c->r[13] = GX_R13;
    for (uint32_t i = 0; i < 0x40; i += 4) w32(GX_STACK + i, (uint32_t)rnd());
    for (uint32_t i = 0; i < 0x600; i += 4) w32(GX_STATE + i, rnd() % 4 ? (uint32_t)rnd() : 0);
    for (uint32_t i = 0; i < 0x20; i += 4) { w32(GX_OBJ + i, (uint32_t)rnd()); w32(GX_REGION + i, (uint32_t)rnd()); }
    fillf(GX_MTX, 24);
    for (int i = 3; i <= 10; i++) c->r[i] = garg();
    c->spr[912] = rnd() % 8 ? (rnd() & 1 ? 0 : 0x00030003u) : (uint32_t)rnd();
    for (int i = 0; i < T[t].nr13; i++) for (int k = 0; k < 8; k++) wr8s(GX_R13 + T[t].r13[i] + k, (uint32_t)rnd());
    for (int i = 0; i < T[t].nr2; i++) { w32(GX_R2 + T[t].r2[i], rf()); if (T[t].dbl == i) w32(GX_R2 + T[t].r2[i] + 4, rf()); }
    if (T[t].tab) for (uint32_t i = 0; i < 64; i++) {
        uint32_t v = (uint32_t)rnd();
        if (T[t].ncases) v = rnd() % 200 ? T[t].cases[rnd() % T[t].ncases] : 0x80001234u;
        w32(T[t].tab + 4 * i, v);
    }
    uint32_t state = rnd() % 64 ? GX_STATE : 0xCC001000u;
    if (T[t].kgx) w32(GX_R2 + T[t].kgx, state);
    /* what the state holds in a game: one or a few things to send, maps and counts in range */
    uint32_t dirty = 0;
    for (uint64_t n = rnd() % 5; n; n--) dirty |= 1u << (rnd() % 32);
    if (rnd() % 8 == 0) dirty = (uint32_t)rnd();
    w32(GX_STATE + 0x5FC, dirty);
    wr8s(GX_STATE + 0x524, rnd() % 3 == 0); wr8s(GX_STATE + 0x525, rnd() % 3 == 0);
    if (rnd() % 3) w32(GX_STATE + 0x5E4, rnd() % 3 ? (uint32_t)(1u << rnd() % 8) & 0xFF : 0xFF);
    for (int i = 0; i < 16; i++) {
        uint32_t m = (uint32_t)rnd() % 8;
        switch (rnd() % 24) {
        case 0: m = 0xFF; break; case 1: m |= 0x100; break; case 2: m = 0x1FF; break;
        case 3: m = (uint32_t)rnd() % 0x800; break;  /* past the maps, in memory (below the callees' dead frames) */
        case 4: m = (0xCC003000u - GX_STATE - 0x564u) / 4; break;              /* its size in the hardware block */
        case 5: m = (uint32_t)-0x118 + (uint32_t)rnd() % 16; break;           /* the sizes this very loop writes */
        }
        w32(GX_STATE + 0x5A4 + 4 * i, m);
    }
    for (int i = 0; i < 8; i++) if (rnd() & 1) w32(GX_STATE + 0x584 + 4 * i, (uint32_t)rnd() % 16);
    for (uint32_t i = 0x528; i < 0x564; i += 4) w32(GX_STATE + i, no_nan ? fbits((double)(rnd() % 2001) - 1000) : rf());
    if (no_nan) for (int i = 0; i < T[t].nr2; i++) w32(GX_R2 + T[t].r2[i], fbits((double)(rnd() % 65) / 4 - 8));  /* no inf - inf either */
    if (IS("gx_begin")) {
        if (rnd() % 8) w32(GX_STATE + 0x5FC, 0);
        w32(GX_STATE, rnd() % 2 ? 0 : (uint32_t)1 << (rnd() % 32));
        w32(GX_STATE + 4, rnd() % 8 ? (uint32_t)((rnd() % 5) << 16 | rnd() % 80) : (uint32_t)((rnd() % 40) << 16 | rnd() % 300));
        c->r[3] = 0x80 + 8 * (rnd() % 8); if (rnd() % 2) c->r[5] = (uint32_t)rnd();
    } else if (IS("gx_load_tex_obj") || IS("gx_load_tex_obj_preloaded")) {
        c->r[3] = rnd() % 64 ? GX_OBJ : 0xCC001000u;
        wr8s(GX_OBJ + 0x1F, rnd() % 8 ? 2 | (rnd() & 1) : (uint32_t)rnd());
        w32(GX_OBJ + 0x14, rnd() % 4 ? (uint32_t)rnd() % 15 : (uint32_t)rnd());
        w32(GX_STATE + 0x518, rnd() % 8 ? T[t].near : 0x80001234u);
        w32(GX_STATE + 0x51C, 0x80001234u);
        if (IS("gx_load_tex_obj")) c->r[4] = gidx(8);
        else { c->r[5] = gidx(8); c->r[4] = rnd() % 32 ? GX_REGION : rnd() & 1 ? GX_OBJ + 4 * (uint32_t)(rnd() % 7) : 0xCC001000u; }
    } else if (IS("gx_load_pos_mtx_imm") || IS("gx_load_tex_mtx_imm")) {
        c->r[3] = rnd() % 32 ? GX_MTX + 4 * (uint32_t)(rnd() % 8) : 0xCC001000u;
        c->r[4] = rnd() % 8 ? 3 * (uint32_t)(rnd() % 42) : (uint32_t)rnd();
        if (rnd() % 8 == 0) c->r[4] = 0x3C + (uint32_t)rnd() % 8;  /* either side of the second block */
        c->r[5] = rnd() % 8 ? (uint32_t)rnd() & 1 : garg();
    } else if (IS("gx_init_tex_obj")) {
        c->r[3] = rnd() % 32 ? GX_OBJ + (uint32_t)(rnd() % 8 == 0) * 2 : 0xCC001000u;
        c->r[4] = (uint32_t)rnd(); c->r[10] = rnd() % 8 ? (uint32_t)rnd() & 1 : garg();
        if (rnd() % 4) { c->r[5] = 1 + (uint32_t)rnd() % 1024; c->r[6] = 1 + (uint32_t)rnd() % 1024; } else { c->r[5] = garg(); c->r[6] = garg(); }
        c->r[7] = rnd() % 4 ? (uint32_t)rnd() % 15 : garg();
        if (rnd() % 4) { w32(GX_R2 + T[t].r2[0], 0x43300000u); w32(GX_R2 + T[t].r2[0] + 4, 0); w32(GX_R2 + T[t].r2[1], fbits(16)); }
    } else if (IS("gx_init_tex_obj_lod")) {
        static const double k[7] = {-4, 4, 3.99, 32, 0, 10, 16};
        c->r[3] = rnd() % 32 ? GX_OBJ : 0xCC001000u; c->r[4] = gidx(8);
        if (rnd() % 4) {
            for (int i = 0; i < 7; i++) w32(GX_R2 + T[t].r2[i], fbits(k[i]));
            for (int i = 1; i < 4; i++) { static const double e[] = {0, 10, 4, -4, 3.99}; c->f[i] = rnd() % 8 ? (double)(float)((double)(rnd() % 4001) / 100 - 16) : e[rnd() % 5]; }
        }
    } else if (IS("gx_set_tev_color") || IS("gx_set_tev_kcolor") || IS("gx_set_tev_color_s10")) {
        c->r[4] = rnd() % 32 ? GX_OBJ : 0xCC001000u;
    } else if (IS("gx_set_tev_order")) {
        c->r[3] = gidx(16); c->r[4] = rnd() % 4 ? (uint32_t)rnd() % 9 : garg();
        c->r[5] = rnd() % 4 ? (uint32_t)rnd() % 9 : (uint32_t)(rnd() & 1 ? 0xFF : 0x100 | rnd() % 256);
        c->r[6] = rnd() % 4 ? (uint32_t)rnd() % 16 : 0xFF;
    } else if (IS("gx_set_vtx_desc")) {
        c->r[3] = gidx(26); if (rnd() % 3 == 0) c->r[4] = 0;
    } else if (IS("gx_set_vtx_attr_fmt")) {
        c->r[3] = gidx(8); c->r[4] = rnd() % 8 ? 9 + (uint32_t)rnd() % 17 : garg();
    } else if (IS("gx_set_tex_coord_gen")) {
        c->r[3] = gidx(8); c->r[4] = rnd() % 8 ? (uint32_t)rnd() % 12 : garg(); c->r[5] = rnd() % 8 ? (uint32_t)rnd() % 23 : garg();
        c->r[6] = (uint32_t)rnd() % 64;
    } else if (IS("gx_set_array")) {
        c->r[3] = rnd() % 8 ? 9 + (uint32_t)rnd() % 17 : garg(); c->r[4] = (uint32_t)rnd();
    } else if (IS("gx_set_chan_ctrl")) {
        c->r[3] = rnd() % 8 ? (uint32_t)rnd() % 6 : garg(); c->r[9] = (uint32_t)rnd() % 4;
    } else if (IS("gx_set_tev_swap_mode_table")) {
        c->r[3] = gidx(4);
    } else if (IS("gx_set_blend_mode")) {
        c->r[3] = rnd() % 8 ? (uint32_t)rnd() % 5 : garg();
    } else if (IS("gx_set_tev_indirect") || IS("gx_set_tev_direct") || IS("gx_set_alpha_compare")) {
    } else {
        c->r[3] = gidx(16);  /* a stage */
    }
#undef IS
}
/* ---- the c_* rows and the delay ---- */
#define PAGE 0x4000u                 /* the host's (16 KiB on the Mac): what opens at once */
#define MEM_ASIZE 0x40000u
#define MEM_STACK (ARENA + 0x3F000u)
#define HELD (ARENA + 0x100000u)     /* a page inside MEM1 that is closed, as one the runtime holds */
static const struct { uint32_t at, bytes; } ZONES[] = {  /* memory beside the arena: before each closed page, and more */
    {0x81800000u - 0x8000u, 0x8000u}, {0x94000000u - 0x8000u, 0x8000u}, {HELD - 0x8000u, 0x8000u}, {0x90000000u, 0x8000u}, {0xE0000000u, PAGE},
};
#define NZONES 5
static const uint32_t CLOSED[] = {0x81800000u, 0x94000000u, HELD, 0xE0004000u};
#define NCLOSED 4
static uint8_t zone_snap[NZONES][0x8000], zone_game[NZONES][0x8000], closed_game[NCLOSED][PAGE];
static int opened[NCLOSED], opened_game[NCLOSED];
static int outside;  /* this round reaches memory a body must not take */
static void close_pages(void) {
    for (int i = 0; i < NCLOSED; i++) if (opened[i]) {
        memset(ppc_ptr(CLOSED[i]), 0, PAGE);
        mprotect(ppc_ptr(CLOSED[i]), PAGE, PROT_NONE);
        opened[i] = 0;
    }
}
static int open_page(uint32_t physical) {  /* in the fault handler */
    for (int i = 0; i < NCLOSED; i++)
        if (physical - (CLOSED[i] & 0x3fffffffu) < PAGE && !opened[i]) {
            opened[i] = 1;
            return !mprotect(ppc_ptr(CLOSED[i]), PAGE, PROT_READ | PROT_WRITE);
        }
    return 0;
}
static uint32_t msize(void) {
    static const uint16_t edge[] = {19, 20, 21, 22, 31, 32, 33, 63, 64, 65, 127, 128, 129, 135, 136, 160, 161};
    if (tame) return (uint32_t)rnd() % 64;
    switch (rnd() % 16) {
    case 0: return 0;
    case 1: case 2: case 3: case 4: return (uint32_t)rnd() % 40;
    case 5: case 6: case 7: return edge[rnd() % (sizeof edge / sizeof edge[0])];
    case 8: return rnd() % 8 ? (uint32_t)rnd() % 6000 : 0xFFF0u + (uint32_t)rnd() % 32;
    default: return (uint32_t)rnd() % 400;
    }
}
static uint32_t mirror(uint32_t a) { return rnd() % 16 ? a : (a & 0x3FFFFFFFu) | ((uint32_t)(rnd() % 3) == 0 ? 0 : 0xC0000000u); }
/* somewhere for n bytes: the arena, or against an end of a memory (touching it, or a few bytes past it) */
static uint32_t place(uint32_t n, uint32_t arena_at) {
    uint32_t a = arena_at + (uint32_t)rnd() % 64;
    if (tame || n > 0x3000) return mirror(a);
    uint32_t past = rnd() & 1 ? 0 : (uint32_t)rnd() % (n + 1 < 40 ? n + 1 : 40);  /* bytes past the end */
    switch (rnd() % 20) {
    case 0: a = 0x81800000u - n + past; break;
    case 1: a = 0x94000000u - n + past; break;
    case 2: a = HELD - n + past; return mirror(a);
    case 3: a = 0x90000000u + (uint32_t)rnd() % 16; past = 0; break;
    case 4: a = rnd() & 1 ? 0xE0000000u + (uint32_t)rnd() % 64 : 0xE0004000u - n + past; if (n) outside = 1; return a;
    case 5: if (n > 2000) return mirror(a);
            if (n) outside = 1;
            return rnd() % 3 == 0 ? 0xCC008000u : rnd() & 1 ? 0xCD000000u + (uint32_t)rnd() % 64 : 0xD0000000u - (n + 1) / 2;  /* the last: runs into MEM2 */
    default: return mirror(a);
    }
    if (past) outside = 1;
    return mirror(a);
}
static void put(uint32_t a, uint8_t v) {  /* where the test has open memory; elsewhere nothing */
    uint32_t p = a & 0x3FFFFFFFu;
    int open = p < MEM_ASIZE;
    for (int k = 0; k < NZONES; k++) open |= p - (ZONES[k].at & 0x3FFFFFFFu) < ZONES[k].bytes;
    if (open) wr8s(a, v);
}
static void rfill(uint32_t a, uint32_t n) { for (uint32_t i = 0; i < n; i++) put(a + i, (uint8_t)rnd()); }
static uint8_t text_byte(void) { uint32_t r = (uint32_t)rnd(); return r & 0x300 ? 'a' + r % 26 : r % 255 + 1; }
static void prep_mem(Cpu* c, const char* row) {
    outside = 0;
    c->r[1] = MEM_STACK;
    for (uint32_t i = 0; i < 0x40; i += 4) w32(MEM_STACK - 0x20 + i, (uint32_t)rnd());
    if (!strcmp(row, "c_memmove") || !strcmp(row, "c_memset")) {
        uint32_t n = msize(), d = place(n, ARENA + 0x1000);
        c->r[3] = d; c->r[5] = n;
        if (n > 0x10000u) outside = 1;
        if (!strcmp(row, "c_memset")) {
            c->r[4] = rnd() % 3 == 0 ? (uint32_t)rnd() & 0xFFFFFF00u : (uint32_t)rnd();
            rfill(d - 8, n + 16);
            if (!tame && rnd() % 32 == 0) {  /* over, or against, the words the game's code keeps on the stack */
                d = MEM_STACK - 24 + (uint32_t)rnd() % 40;
                c->r[3] = d; if (n > 200) c->r[5] = n = (uint32_t)rnd() % 48;
                outside = n && d < MEM_STACK + 8 && d + n > MEM_STACK - 16;
            }
            if (n == 0) outside = 0;
            return;
        }
        uint32_t s = place(n, ARENA + 0x18000);
        if (!outside && rnd() % 3 == 0) {  /* overlapping, on either side, or the same */
            int32_t by = (int32_t)(rnd() % (2 * (n < 300 ? n : 300) + 1)) - (int32_t)(n < 300 ? n : 300);
            if (rnd() & 1) by &= ~7;
            if (((d & 0x3FFFFFFFu) + (uint32_t)by) - 0x1000u < 0x20000u) s = d + (uint32_t)by;
        } else if (!outside && rnd() % 3) {  /* the same alignment (of 4 or 8) */
            uint32_t t = s - ((s - d) & (rnd() & 1 ? 7 : 3));
            if ((t & 0x3FFFFFFFu) - 0x1000u < 0x30000u) s = t;
        }
        if (!tame && rnd() % 24 == 0 && (s & 0x3FFFFFFFu) - 0x1000u < 0x30000u) s ^= 0xC0000000u;  /* the same memory, another address */
        c->r[4] = s;
        rfill(s, n < 0x2000 ? n + 8 : 0x2000); rfill(d, n < 0x2000 ? n + 8 : 0x2000);
        if (n == 0 || s == d) outside = 0;
        return;
    }
    uint32_t n = tame ? 1 + (uint32_t)rnd() % 30 : rnd() % 3 ? (uint32_t)rnd() % 24 : (uint32_t)rnd() % 300, two = strcmp(row, "c_strlen");
    if (!tame && rnd() % 80 == 0) n = 0xFFF0u + (uint32_t)rnd() % 32;  /* about the bound */
    uint32_t a = place(n + 1, ARENA + 0x1000);
    uint32_t b = two ? place(n + 1, ARENA + 0x18000) : 0;
    if (two && rnd() & 1) { uint32_t t = b - ((b - a) & 3); if ((t & 0x3FFFFFFFu) - 0x1000u < 0x30000u) b = t; }
    rfill(a - 8, 32); if (two) rfill(b - 8, 32);
    if (n < 0x2000 && rnd() & 1) rfill(a + n + 1, 8);
    for (uint32_t i = 0; i < n; i++) { uint8_t v = text_byte(); put(a + i, v); if (two) put(b + i, v); }
    put(a + n, 0); if (two) put(b + n, 0);
    if (rnd() % 16 == 0) { put(a + n, 1); if (two) put(b + n, 1); }  /* goes on into what follows */
    if (n < 0x2000) { put(a + n + 1 + (uint32_t)rnd() % 4, 0); if (two && rnd() & 1) put(b + n + 1 + (uint32_t)rnd() % 4, 0); }
    if (two && n && rnd() & 1) {
        uint32_t i = (uint32_t)rnd() % n;
        put((rnd() & 1 ? a : b) + i, rnd() % 4 == 0 ? 0 : text_byte());
    }
    outside = 0;  /* where a string ends decides: the closed pages and the hardware log tell */
    c->r[3] = a;
    if (two) c->r[4] = rnd() % 64 ? b : a;
    if (!strcmp(row, "c_strncmp")) c->r[5] = rnd() % 16 == 0 ? 0 : rnd() % 16 == 0 ? 0xFFFFFFFFu - (uint32_t)rnd() % 2 : rnd() & 1 ? n + (uint32_t)rnd() % 5 - 2 : (uint32_t)rnd() % (n + 9);
    if (n > 0xFF00) {  /* the first byte that ends it (both are in the arena): past the bound, or not */
        uint32_t i = 0, most = strcmp(row, "c_strncmp") ? 0xFFFFFFFFu : c->r[5], other = two ? c->r[4] : a;
        while (i < most && rd8s(a + i) && rd8s(a + i) == rd8s(other + i)) i++;
        outside = i >= 0x10000u && i < most;
    }
    if ((a >> 28) == 0xE || (two && (c->r[4] >> 28) == 0xE)) outside = strcmp(row, "c_strncmp") || c->r[5];
}
static int over_state, dl_tables;
static uint32_t dl_line(uint32_t n) {  /* a line or a buffer of the delay: now and then where a body must not go */
    uint32_t a = take(4 * n);
    for (uint32_t i = 0; i < n; i++) w32(a + 4 * i, ri());
    switch (rnd() % 300) {
    case 0: return 0xCC008000u;
    case 9: case 10: case 11: case 12: {  /* against a memory's end: touching it, or a word or more past it */
        uint32_t past = rnd() & 1 ? 0 : 1 + (uint32_t)rnd() % n, end = rnd() & 1 ? 0x81800000u : 0x94000000u;
        a = end - 4 * (n - past);
        for (uint32_t i = 0; i < n - past; i++) w32(a + 4 * i, ri());
        return a; }
    case 13: case 14: if (dl_tables) return BUFS + 4 * (uint32_t)(rnd() % 9);  /* over the pointer tables, which are read once */
    case 1: over_state = 1; return ST + 0x4Cu;                             /* over the state's last word */
    case 2: return STACK - 0x40u - 4 * (uint32_t)(rnd() % 3);              /* over the registers the game's code keeps */
    case 3: case 4: case 5: case 6: case 7: case 8: return LINES + 4 * (uint32_t)(rnd() % ((heap - LINES) / 4 - n + 1));  /* overlapping */
    }
    return a;
}
static void prep_delay(Cpu* c) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    heap = LINES;
    for (uint32_t i = 0; i < 0x50; i += 4) w32(ST + i, rnd() % 4 ? (uint32_t)rnd() % 129 : (uint32_t)rnd());
    uint32_t len = 1 + (uint32_t)rnd() % 200, tabs = BUFS;
    over_state = dl_tables = 0;
    outside = rnd() % 60 == 0;  /* an index past the line: not what the body checked */
    w32(ST + 0x10, len); w32(ST + 0x0C, outside ? len + (uint32_t)rnd() % 3 : (uint32_t)rnd() % len);
    for (int k = 0; k < 3; k++) w32(ST + 0x1C + 4 * k, ri());
    for (int t = 0; t < 3; t++) for (int k = 0; k < 3; k++) w32(tabs + 12 * t + 4 * k, dl_line(96));
    dl_tables = 1;  /* made: a line may lie over them */
    for (int k = 0; k < 3; k++) w32(ST + 4 * k, dl_line(len));
    w32(ST + 0x34, rnd() % 16 == 0 ? (uint32_t)rnd() | 1 : 0);
    if (rdl32(ST + 0x34)) outside = 0;
    w32(ST + 0x48, rnd() & 1 ? 0 : tabs + 12);
    w32(ST + 0x4C, rnd() & 1 && !over_state ? 0 : tabs + 24);  /* overwritten: the bus is on until a 0 lands there */
    c->r[3] = tabs; c->r[4] = rnd() % 80 ? ST : 0xCC008000u;
}
/* kind 30 (kirbyyarnnative), bspline2_eval: a curve header, its knots and control rows, out and t. Mostly a proper
 * span (knots rising, t inside), then every awkward kind: knots equal or any float, t anywhere or not a float, the
 * constants other than 0.0 / 1.0, a quantised GQR0, out over the inputs (taken), out / knots / rows / the constants
 * inside the callee's frame (handed back); a filled weights word (the unpacker's path). Not here (the game's code
 * would leave the arena: test_wii_nativelib.c has the body's guards for them): an unfilled weights word (the game's
 * packer reads its tables), the header inside the function's frame (its pointers overwritten), a span past the arrays. */
static int bs_mode;  /* this round's FPCR: 0 as it is, else rounding modes and flush-to-zero */
static int bench_word;  /* --bench: 0 the basis functions' path, 1 a filled weights word */
static void prep_spline(Cpu* c, size_t t) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    const int bench = apart;
    const uint32_t n = 4 + (bench ? 12 : (uint32_t)rnd() % 13);          /* control rows */
    const uint32_t span = bench ? 7 : 3 + (uint32_t)rnd() % (n - 3);
    uint32_t curve = ST, knots = LINES + 0x100, rows = BUFS + 0x100, out = BUFS + 0x4000;
    const uint32_t frame = STACK - 0x80;
    const int odd = bench || tame ? 99 : (int)(rnd() % 30);
    if (odd == 0) knots = frame + 0x10 - 4 * (span - 2) + 4 * (uint32_t)(rnd() % 20);      /* the knots read inside the frame */
    if (odd == 1) rows = frame + 0x10 - 20 * (span - 3) + 4 * (uint32_t)(rnd() % 20);      /* the rows read inside the frame */
    if (odd == 2) out = frame + 4 * (uint32_t)(rnd() % 34);                                /* out inside the frame */
    if (odd == 4) out = rows + 20 * (span - 3) + 4 * (uint32_t)(rnd() % 16);               /* out over the rows read: taken */
    if (odd == 5) out = knots + 4 * (span - 2) + 4 * (uint32_t)(rnd() % 5);                /* out over the knots read: taken */
    if (odd == 6) out = curve + 4 * (uint32_t)(rnd() % 3);                                 /* out over the header: taken */
    /* the edges: the 6 knots / the 4 rows read end at the frame's first word, just below or just in it; or start at
     * the word past the saved return address (r1 + 8), or on it, or below */
    if (odd == 7) knots = (rnd() & 1 ? frame - 28 + 4 * (uint32_t)(rnd() % 3) : STACK + 8 - 4 * (uint32_t)(rnd() % 3)) - 4 * (span - 2);
    if (odd == 8) rows = (rnd() & 1 ? frame - 72 + 4 * (uint32_t)(rnd() % 3) : STACK + 8 - 4 * (uint32_t)(rnd() % 3)) - 20 * (span - 3);
    w32(curve + 4, rows); w32(curve + 8, knots);
    w32(curve, (uint32_t)rnd()); w32(curve + 12, (uint32_t)rnd());
    /* knots: rising by ordinary steps; now and then equal neighbours, or any float */
    float k = (float)((int)(rnd() % 2001) - 1000) / 16.0f;
    const int wild = !tame && rnd() % 6 == 0, steps = (int)(rnd() % 4);
    for (uint32_t i = 0; i < n + 4; i++) {
        uint32_t v; memcpy(&v, &k, 4);
        if (wild && rnd() % 3 == 0) v = rf();
        w32(knots + 4 * i, v);
        if (bench || steps == 0) k += 1.0f;
        else if (steps == 1) k += (float)(rnd() % 1000 + 1) / 64.0f;
        else if (steps == 2) k += rnd() % 4 ? (float)(rnd() % 1000 + 1) / 997.0f : 0.0f;       /* equal neighbours now and then */
        else k += (float)(rnd() % 3) * 0.5f;                                                  /* many equal */
    }
    for (uint32_t i = 0; i < n; i++) {
        for (int j = 0; j < 5; j++) w32(rows + 20 * i + 4 * (uint32_t)j, tame || bench ? fbits((double)((int)(rnd() % 20001) - 10000) / 8.0) : rnd() % 4 ? rf_finite() : rf());
    }
    /* t: in the span, on its ends, anywhere, any float, or a double that is no float */
    float k0, k1; { uint32_t v = rdl32(knots + 4 * span); memcpy(&k0, &v, 4); v = rdl32(knots + 4 * (span + 1)); memcpy(&k1, &v, 4); }
    float tf = k0 + (k1 - k0) * (float)(rnd() % 4097) / 4096.0f;
    if (bench) tf = k0 + 0.3125f;
    else if (!tame) switch (rnd() % 12) {
        case 0: tf = k0; break;
        case 1: tf = k1; break;
        case 2: { uint32_t v = rdl32(knots + 4 * (uint32_t)(rnd() % (n + 4))); memcpy(&tf, &v, 4); break; }
        case 3: { uint32_t v = rf(); memcpy(&tf, &v, 4); break; }
        case 4: tf = tf * 3.0f - 7.0f; break;
    }
    { uint32_t v; memcpy(&v, &tf, 4); c->f[1] = single_to_double(v); }
    if (!bench && !tame && rnd() % 30 == 0) { uint64_t u = rnd(); if (no_nan) u &= ~(1ull << 62); memcpy(&c->f[1], &u, 8); }
    if (!bench && !tame && rnd() % 30 == 0) c->f[1] = c->f[1] * 1.0000001;
    /* r2's constants (the row's own displacements): 0.0 and 1.0, now and then others */
    const int* d = T[t].sda;
    w32(SDA2 + d[0], !bench && !tame && rnd() % 30 == 0 ? (rnd() & 1 ? 0x80000000u : rf()) : 0);
    w32(SDA2 + d[1], !bench && !tame && rnd() % 30 == 0 ? rf() : 0x3F800000u);
    /* a constant where the game's code stores before it loads it: the back chain, a saved register, the return address
     * (or just outside: r1 - 0x84, r1 + 8); the other one elsewhere */
    if (odd == 9 || odd == 10) {
        static const uint32_t at[] = {0, 0x54, 0x58, 0x5C, 0x60, 0x64, 0x68, 0x6C, 0x70, 0x78, 0x7C, 0x84, 0x84, 0, (uint32_t)-4, 0x88};
        c->r[2] = frame + at[rnd() % 16] - (uint32_t)d[odd - 9];
        w32(c->r[2] + d[0], 0); w32(c->r[2] + d[1], 0x3F800000u);
    }
    c->r[3] = curve; c->r[4] = span; c->r[5] = 0; c->r[6] = out;
    /* the weights word, in half the rounds: filled (any bits but 0xFFFFFFFF: that one sends the game's code to its
     * packer, whose callee reads tables this arena does not have), the unpacker's constants (2^52 as a double, the
     * two scales: 1/1023 and 1/2047, now and then any float or another double), the word and the constants at the
     * edges of the two frames */
    w32(c->r[2] + d[2], 0x43300000u); w32(c->r[2] + d[2] + 4, 0);
    w32(c->r[2] + d[3], !bench && !tame && rnd() % 20 == 0 ? rf() : 0x3A802008u);
    w32(c->r[2] + d[4], !bench && !tame && rnd() % 20 == 0 ? rf() : 0x3A001002u);
    if (!bench && !tame && rnd() % 40 == 0) w32(c->r[2] + d[2] + 4 * (uint32_t)(rnd() & 1), (uint32_t)rnd());
    if (bench ? bench_word : (rnd() & 1)) {
        uint32_t word = (uint32_t)rnd();
        if (rnd() % 4 == 0) word = ((uint32_t)(rnd() % 300) << 22) | ((uint32_t)(rnd() % 700) << 11) | (uint32_t)(rnd() % 700);  /* a proper one: the sum near 1 */
        if (rnd() % 16 == 0) word &= (uint32_t)rnd();
        if (word == 0xFFFFFFFFu) word = 0;
        c->r[5] = BUFS + 0x8000;
        if (odd == 11) c->r[5] = frame - 0x28 + 4 * (uint32_t)(rnd() % 46);            /* the word by or in the frames */
        if (odd == 12) c->r[6] = out = frame - 0x2C + 4 * (uint32_t)(rnd() % 14);      /* out by or in the unpacker's frame */
        if (odd == 13) { rows = frame - 0x20 - 72 + 4 * (uint32_t)(rnd() % 12) - 20 * (span - 3); w32(curve + 4, rows);
            for (uint32_t i = 0; i < 5 * n; i++) w32(rows + 4 * i, rf_finite()); }                 /* the rows by or in it */
        if (odd == 15 || odd == 16) {                                                  /* a constant of the unpacker's by or in the frames */
            const int which = 2 + (int)(rnd() % 3);
            c->r[2] = frame - 0x28 + 4 * (uint32_t)(rnd() % 14) - (uint32_t)d[which];
            w32(c->r[2] + d[0], 0); w32(c->r[2] + d[1], 0x3F800000u);
            w32(c->r[2] + d[2], 0x43300000u); w32(c->r[2] + d[2] + 4, 0); w32(c->r[2] + d[3], 0x3A802008u); w32(c->r[2] + d[4], 0x3A001002u);
        }
        w32(c->r[5], word);
    }
    c->spr[912] = !bench && !tame && rnd() % 40 == 0 ? 0x00040004u | ((uint32_t)rnd() & 0x3F003F00u) : 0;
    if (SDK_HW && !bench && !tame && rnd() % 50 == 0) c->r[6] = 0xCC008000u;
}
static void prep_bench(Cpu* c, const char* row) {  /* WII_NL_BENCH_N bytes (24), from 4-byte aligned places */
    uint32_t n = getenv("WII_NL_BENCH_N") ? (uint32_t)atoi(getenv("WII_NL_BENCH_N")) : 24, a = ARENA + 0x8004, b = ARENA + 0x20008;
    c->r[1] = MEM_STACK; c->r[3] = a; c->r[4] = !strcmp(row, "c_memset") ? 0 : b; c->r[5] = n;
    for (uint32_t i = 0; i < n; i++) { wr8s(a + i, 'a' + i % 26); wr8s(b + i, 'a' + i % 26); }
    wr8s(a + n, 0); wr8s(b + n, 0);
}
/* kind 31 (kirbyyarnfull), yarn_subdiv: obj = a curve header (rows, knots as prep_spline's) with the subdivision's
 * fields, two points, t's in the span; the staging slot and the skip table at the row's own addresses (their pages
 * opened in main). Not here: an unfilled weights word (the game's packer reads tables this arena does not have). */
static char sd_said[200];  /* the round's inputs, said with a failure */
static void prep_subdiv(Cpu* c, size_t t) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    const int bench = apart;
    const int* d = T[t].sd;  /* k_zero, k_half, z0, o0, um, ua, ub (r2 displacements) */
    const uint32_t n = 4 + (bench ? 12 : (uint32_t)rnd() % 13), span = bench ? 7 : 3 + (uint32_t)rnd() % (n - 3);
    const uint32_t obj = ST, knots = LINES + 0x100, rows = BUFS + 0x100, pts = BUFS + 0x2000, ab = BUFS + 0x5000, wts = BUFS + 0x6000;
    w32(obj + 4, rows); w32(obj + 8, knots);
    float k = (float)((int)(rnd() % 2001) - 1000) / 16.0f;
    for (uint32_t i = 0; i < n + 4; i++) { w32(knots + 4 * i, fbits(k)); k += bench ? 1.0f : (float)(rnd() % 1000 + 1) / 64.0f; }
    for (uint32_t i = 0; i < 5 * n; i++) w32(rows + 4 * i, fbits((double)((int)(rnd() % 20001) - 10000) / 8.0));
    float k0, k1; { uint32_t v = rdl32(knots + 4 * span); memcpy(&k0, &v, 4); v = rdl32(knots + 4 * (span + 1)); memcpy(&k1, &v, 4); }
    float ta = k0 + (k1 - k0) * (float)(rnd() % 4097) / 4096.0f, tb = k0 + (k1 - k0) * (float)(rnd() % 4097) / 4096.0f;
    if (bench) { ta = k0; tb = k1; }
    c->f[1] = ta; c->f[2] = tb;
    const int odd = bench || tame ? 99 : (int)(rnd() % 40);
    if (odd == 0) c->f[2] = c->f[1];                                          /* tA == tB: a return */
    if (odd == 1) c->f[1] = c->f[1] * 1.0000001;                              /* a double that is no float */
    if (odd == 2) { uint64_t u = rnd() | 0x7FF0000000000000ull; memcpy(&c->f[2], &u, 8); }   /* NaN or inf: handed back */
    if (odd == 3) c->f[1] = 0x1p127;                                          /* huge: handed back */
    /* the points: ordinary, near each other, or any float */
    for (int i = 0; i < 4; i++) w32(ab + 4 * (uint32_t)i, odd == 4 ? rf() : fbits((double)((int)(rnd() % 4001) - 2000) / 16.0));
    /* the subdivision's fields */
    static const float tols[] = {0.0f, 1e-6f, 0.25f, 4.0f, 100.0f, 1e30f};
    w32(obj + 0xDC, odd == 5 ? rf() : fbits(tols[rnd() % 6]));
    int32_t depth = bench ? 6 : (int32_t)(rnd() % 11);
    if (odd == 6) depth = -(int32_t)(rnd() % 6);                              /* deep: up to 2^15 points, over the stack and r2's constants */
    if (odd == 7) depth = 10 + (int32_t)(rnd() % 3);
    w32(obj + 0xE0, (uint32_t)depth);
    const uint32_t nb = bench ? 10 : (uint32_t)(rnd() % 13), stride = (uint32_t)(rnd() % 4);
    wr8s(obj + 0x10, (uint8_t)nb); wr8s(obj + 0x11, (uint8_t)stride);
    const uint32_t e4 = (uint32_t)(rnd() % 64);
    w32(obj + 0xE4, e4);
    w32(obj + 0x0C, rnd() % 3 ? wts : 0);
    for (uint32_t i = 0; i < 0x1800; i++) { uint32_t w = (uint32_t)rnd(); if (rnd() % 4 == 0) w = ((uint32_t)(rnd() % 300) << 22) | ((uint32_t)(rnd() % 700) << 11) | (uint32_t)(rnd() % 700); w32(wts + 4 * i, w == 0xFFFFFFFFu ? 0 : w); }
    /* which evaluator: bit 1 of the halfword (mostly set) and w (mostly 0.0: the spline point) */
    const uint32_t fl = (bench || rnd() % 6) ? 2u : 0u;
    wr8s(obj + 0x14, (uint8_t)((uint32_t)rnd() & 0xFF)); wr8s(obj + 0x15, (uint8_t)(((uint32_t)rnd() & 0xFD) | fl));
    c->f[3] = (bench || rnd() % 6) ? 0.0 : single_to_double(rf_finite());
    /* r2's constants: the 0.0 word, the 0.5, the spline row's (0.0, 1.0, the unpacker's three) */
    w32(c->r[2] + d[0], !bench && !tame && rnd() % 30 == 0 ? rf() : 0);
    w32(c->r[2] + d[1], !bench && !tame && rnd() % 40 == 0 ? rf() : 0x3F000000u);
    w32(c->r[2] + d[2], 0); w32(c->r[2] + d[3], 0x3F800000u);
    w32(c->r[2] + d[4], 0x43300000u); w32(c->r[2] + d[4] + 4, 0); w32(c->r[2] + d[5], 0x3A802008u); w32(c->r[2] + d[6], 0x3A001002u);
    /* the staging slot (count, point buffer), the skip table */
    const uint32_t slot = (uint32_t)(rnd() % 3), at = T[t].pages[0] + 4 * slot;
    for (uint32_t i = 0; i < 6; i++) w32(T[t].pages[0] + 4 * i, 0);
    w32(at, (uint32_t)(rnd() % 100)); w32(at + 12, pts);
    for (uint32_t i = 0; i < 32; i++) w32(T[t].pages[1] + 4 * i, rnd() % 8 ? (1u << (i < 12 ? i : 12)) - 1u : (uint32_t)(rnd() % 50));
    c->r[3] = obj; c->r[4] = ab; c->r[5] = ab + 8; c->r[6] = span; c->r[7] = slot;
    if (odd == 8) c->r[4] = c->r[5];                                          /* the same point twice */
    c->spr[912] = !bench && !tame && rnd() % 40 == 0 ? 0x00040004u | ((uint32_t)rnd() & 0x3F003F00u) : 0;
    wii_nl_state[T[t].bsid] = bench || rnd() % 4 ? 1 : 2;                    /* the spline row's word: its body called directly, or not */
    snprintf(sd_said, sizeof sd_said, "odd %d, depth %d, n %u, stride %u, span %u, flags %u, w %a, tol %08X, slot %u, count %u, weights %08X, spline row %s, tA %a, tB %a",
             odd, depth, nb, stride, span, fl, c->f[3], rdl32(obj + 0xDC), slot, rdl32(at), rdl32(obj + 0x0C), wii_nl_state[T[t].bsid] == 1 ? "on" : "off", c->f[1], c->f[2]);
}
/* the pipe (and any other hardware store) of the game's translation against the row's. The viewport's floats are
 * computed: a NaN against a NaN there is the compiler's choice of payload, as in memory. */
static int compare_hw(const char* row, int round, unsigned long* nans) {
    int viewport = 0;
    if (hw_n > HW_MAX || hw_game_n > HW_MAX) { printf("FAIL %s round %d: hardware log full\n", row, round); return 1; }
    for (int i = 0; i < hw_n || i < hw_game_n; i++) {
        HwWrite* g = &hw_game[i]; HwWrite* h = &hw_log[i];
        if (i >= hw_n || i >= hw_game_n) {
            printf("FAIL %s round %d: the game's code makes %d hardware stores, the row %d\n", row, round, hw_game_n, hw_n);
            return 1;
        }
        if ((viewport || NL_WINDOW_NAN) && g->bytes == 4 && h->bytes == 4 && (g->v & 0x7FFFFFFFu) > 0x7F800000u && (h->v & 0x7FFFFFFFu) > 0x7F800000u && g->v != h->v) {
            (*nans)++;
            h->v = g->v;
        }
        if (viewport) viewport--;
        if (g->bytes == 4 && g->v == 0x0005101Au && !strcmp(row, "gx_set_dirty_state")) viewport = 6;  /* (a row over it: its base's name) */
        if (g->a != h->a || g->bytes != h->bytes || g->v != h->v || g->seen != h->seen) {
            printf("FAIL %s round %d: hardware store %d: game %08X = %0*X, row %08X = %0*X%s\n", row, round, i, g->a, 2 * g->bytes, g->v,
                   h->a, 2 * h->bytes, h->v, g->seen != h->seen ? " (guest memory differs at that moment)" : "");
            return 1;
        }
    }
    return 0;
}
static void drop_dead(const Cpu* g, Cpu* h, int void_too) {  /* registers a return leaves dead: taken as equal */
    h->r[0] = g->r[0]; for (int i = 5; i <= 12; i++) h->r[i] = g->r[i];
    h->ctr = g->ctr; h->ca = g->ca; h->ov = g->ov; h->pc = g->pc;
    for (int i = 0; i < 32; i++) if (i < 8 || i >= 20) h->crb[i] = g->crb[i];
    for (int i = 0; i <= 13; i++) if (i != 1 && i != 2) { h->f[i] = g->f[i]; h->p[i] = g->p[i]; }
    if (void_too) for (int i = 1; i <= 4; i++) { if (i > 2) h->r[i] = g->r[i]; else { h->f[i] = g->f[i]; h->p[i] = g->p[i]; } }
}
/* kind 30 on a translation that keeps every register in Cpu (not the Yoshi model): only what the body says it leaves
 * alone is taken as equal; r0, r5 and r11 (dead too) must be the processor's values, as the body sets them */
static void drop_dead_spline(const Cpu* g, Cpu* h) {
#ifdef WII_CPU_MODEL_YOSHI
    drop_dead(g, h, 0);
#else
    for (int i = 6; i <= 12; i++) if (i != 11) h->r[i] = g->r[i];
    h->ctr = g->ctr; h->pc = g->pc;
    for (int i = 0; i < 32; i++) if (i < 8 || i >= 20) h->crb[i] = g->crb[i];  /* the translation leaves dead compares out */
    for (int i = 0; i <= 13; i++) if (i != 1 && i != 2) { h->f[i] = g->f[i]; h->p[i] = g->p[i]; }
#endif
}
/* kind 31: what a return leaves dead (a void function: f1 and f2 too; r3 and r4 compared, the translation writes them) */
static void drop_dead_subdiv(const Cpu* g, Cpu* h) {
    h->r[0] = g->r[0]; for (int i = 5; i <= 12; i++) h->r[i] = g->r[i];
    h->ctr = g->ctr; h->ca = g->ca; h->ov = g->ov; h->pc = g->pc;
    for (int i = 0; i < 32; i++) if (i < 8 || i >= 20) h->crb[i] = g->crb[i];
    for (int i = 0; i <= 13; i++) { h->f[i] = g->f[i]; h->p[i] = g->p[i]; }
}
static uint8_t page_snap[2][0x8000], page_game[2][0x8000];
static uint32_t page_at(size_t t, int i);
static uint32_t cur_asize = ASIZE;
#define IS_FLUSH(t) (!strcmp(T[t].base, "gx_set_dirty_state"))  /* --bench: maps, counts, descriptor, a format, matrices */
typedef void (*Fn)(Cpu* __restrict);
/* Two NaN operands: which payload an operation keeps is the host compiler's choice (it may swap the operands of a
 * commutative + or *), in the translation as much as in a body, so a NaN against a NaN counts as equal (counted). */
/* nan_pairs: declared above (the window check) */
static int fnan(uint32_t v) { return (v & 0x7F800000u) == 0x7F800000u && (v & 0x007FFFFFu); }
static int dnan(double d) { return d != d; }
static int int_word(int kind, uint32_t a);
static int compare(const char* row, int kind, int round, Cpu* g, Cpu* h) {
    Cpu g2 = *g, h2 = *h;
    for (int i = 0; i < 32; i++) {
        if (kind >= 10) {}  /* gx: bit for bit */
        else if (kind == 0 && i == 2) { /* the reverb leaves fctiwz bits (0xFFF80000xxxxxxxx: a NaN as a double) in f2: exact */ }
        else if (dnan(g2.f[i]) && dnan(h2.f[i]) && memcmp(&g2.f[i], &h2.f[i], 8)) { nan_pairs++; h2.f[i] = g2.f[i]; }
        if (kind < 10 && dnan(g2.p[i]) && dnan(h2.p[i]) && memcmp(&g2.p[i], &h2.p[i], 8)) { nan_pairs++; h2.p[i] = g2.p[i]; }
    }
    if (memcmp(&g2, &h2, sizeof g2)) {
        const uint8_t* x = (const uint8_t*)&g2; const uint8_t* y = (const uint8_t*)&h2;
        size_t i = 0; while (x[i] == y[i]) i++;
        printf("FAIL %s round %d: registers differ at Cpu byte %zu (r 0..%zu, f %zu.., p %zu..)\n", row, round, i,
               sizeof g->r, offsetof(Cpu, f), offsetof(Cpu, p));
        return 1;
    }
    uint32_t r1 = g->r[1];
    const uint8_t* mem = (const uint8_t*)ppc_ptr(ARENA);
    for (uint32_t i = 0; i < cur_asize; i += 4) {
        uint32_t a = ARENA + i;
        if (kind != 30 && kind != 31 && a >= r1 - 0x100 && a < r1) continue;  /* the callee's frame: dead once it returned (kinds 30, 31: its bytes too) */
        uint32_t x, y;
        memcpy(&x, after_game + i, 4); memcpy(&y, mem + i, 4);
        if (x == y) continue;
        x = __builtin_bswap32(x); y = __builtin_bswap32(y);
        if (!int_word(kind, a) && fnan(x) && fnan(y)) { nan_pairs++; continue; }
        uint32_t o; memcpy(&o, snap + i, 4);
        printf("FAIL %s round %d: memory differs at %08X: game %08X host %08X (before %08X)\n", row, round, a, x, y, __builtin_bswap32(o));
        return 1;
    }
    return 0;
}
/* words that hold integers (samples, pointers, indices), compared exactly: everything in the buffer area, the copy's
 * output (copied as integers), and the reverb state's words other than its float fields */
static int int_word(int kind, uint32_t a) {
    if (kind == 2 || kind >= 10) return 1;
    if (a >= BUFS && a < STACK - 0x1000) return 1;
    return 0;
}
static const char* cur_row = "";
static int cur_side, cur_round;  /* side: 0 the game's translation, 1 the row, 2 the setup */
static void on_fault(int sig, siginfo_t* si, void* uc) {
    (void)uc;
    char m[200];
    long off = (long)((uint8_t*)si->si_addr - (uint8_t*)GUEST_BASE);
    if (places && cur_side != 2 && off >= 0 && off < 0x40000000 && open_page((uint32_t)off)) return;
    int n = snprintf(m, sizeof m, "FAIL %s round %d: %s touched memory outside the arena (signal %d, window offset 0x%lx)\n",
                     cur_row, cur_round, cur_side == 2 ? "the test's setup" : cur_side ? "the row" : "the game's translation", sig, off);
    write(1, m, (size_t)n);
    _exit(5);
}
/* the memory beside the arena, the pages opened, and whether a body took what is the game's code's */
static int compare_places(const char* row, int round, int by_body) {
    for (int i = 0; i < NCLOSED; i++) {
        if (opened[i] != opened_game[i] || (opened[i] && memcmp(closed_game[i], ppc_ptr(CLOSED[i]), PAGE))) {
            printf("FAIL %s round %d: the closed page at %08X: %s\n", row, round, CLOSED[i],
                   opened[i] == opened_game[i] ? "its bytes differ" : opened[i] ? "only the row went there" : "only the game's code went there");
            return 1;
        }
        if (by_body && opened[i] && CLOSED[i] != HELD) { printf("FAIL %s round %d: the body went past a memory's end (%08X)\n", row, round, CLOSED[i]); return 1; }
    }
    if (by_body && (outside || hw_n || hw_game_n)) { printf("FAIL %s round %d: the body took a range that is not all memory, an index past its line, or more than its bound\n", row, round); return 1; }
    for (int i = 0; i < NZONES; i++)
        if (memcmp(zone_game[i], ppc_ptr(ZONES[i].at), ZONES[i].bytes)) { printf("FAIL %s round %d: memory differs from %08X on\n", row, round, ZONES[i].at); return 1; }
    return 0;
}
static void set_consts(size_t t, int vary) {  /* r2's constants at the row's own displacements: 1.0, two gains, magic, 0.0 */
    const int* d = T[t].sda;
    w32(SDA2 + d[0], 0x3F800000u);
    w32(SDA2 + d[1], vary && rnd() % 4 == 0 ? rf() : 0x3F000000u);
    w32(SDA2 + d[2], vary && rnd() % 4 == 0 ? rf() : 0x3F333333u);
    w32(SDA2 + d[3], 0x43300000u); w32(SDA2 + d[3] + 4, 0x80000000u);
    w32(SDA2 + d[4], vary && rnd() % 8 == 0 ? rf() : 0);
}
static uint32_t page_at(size_t t, int i) { return T[t].pages[i] & ~0x3FFFu; }
int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 20000;
    no_nan = getenv("WII_NL_NO_NAN") && !strcmp(getenv("WII_NL_NO_NAN"), "1");
    if (mmap(GUEST_BASE, 0x40000000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
    /* only the arena and the unit rows' pages are memory: any other access faults (a stray write is not missed) */
    mprotect(GUEST_BASE + (ARENA & 0x3fffffffu), ASIZE, PROT_READ | PROT_WRITE);
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++)
        if (T[t].unit || T[t].tab)
            mprotect(GUEST_BASE + (((T[t].unit | T[t].tab) & 0x3fffffffu) & ~0x3fffu), 0x8000, PROT_READ | PROT_WRITE);
    for (int i = 0; i < NZONES; i++) mprotect(ppc_ptr(ZONES[i].at), ZONES[i].bytes, PROT_READ | PROT_WRITE);
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++)
        for (int i = 0; i < 2; i++) if (T[t].pages[i]) mprotect(ppc_ptr(page_at(t, i)), 0x8000, PROT_READ | PROT_WRITE);
    if (sysconf(_SC_PAGESIZE) > (long)PAGE) { printf("FAIL: the host's pages are over 16 KiB\n"); return 3; }
    setvbuf(stdout, NULL, _IONBF, 0);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    int bad = 0;
    if (getenv("WII_NL_BENCH")) {  /* --bench: time per call, the game's translation against the row, on one ordinary input */
        tame = 1; apart = 1;
        for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
            Cpu c; unsigned long f0;
            for (int tries = 0;; tries++) {
                memset(&c, 0, sizeof c); c.r[1] = STACK; c.r[2] = SDA2;
                if (T[t].kind == 0) prep_reverb(&c); else if (T[t].kind == 30) prep_spline(&c, t); else if (T[t].kind == 31) prep_subdiv(&c, t); else if (T[t].kind == 20) prep_bench(&c, T[t].row); else if (T[t].kind == 21) prep_delay(&c); else if (T[t].kind >= 10) prep_gx(&c, t); else if (T[t].kind == 3) prep_sdk(&c, t, 0); else prep_mtx(&c, T[t].kind);
                if (T[t].kind == 21) w32(ST + 0x34, 0);
                c.spr[912] = 0;
                if (T[t].kind < 10) w32(ST + 0x10C, 0);
                if (T[t].kind == 0) set_consts(t, 0);
                if (T[t].unit) { w32(T[t].unit, 0); w32(T[t].unit + 4, 0x3F800000u); }
                Cpu x = c; f0 = falls[T[t].id]; wii_nl_state[T[t].id] = 1; T[t].host(&x);
                if (falls[T[t].id] == f0) break;
                if (tries > 1000) { printf("%s: no input the body takes\n", T[t].row); return 4; }
            }
            int n = T[t].kind == 0 || T[t].kind == 21 ? 20000 : T[t].kind == 31 ? 2000 : 2000000;
            const uint32_t sd_count = T[t].kind == 31 ? T[t].pages[0] + 4 * c.r[7] : 0, sd_e4 = T[t].kind == 31 ? rdl32(ST + 0xE4) : 0;
            if (T[t].kind == 30 && getenv("WII_NL_BENCH_PRINT")) printf("bench %s: span %u, t %.6f\n", T[t].row, c.r[4], c.f[1]);
            if (T[t].kind == 0) memcpy(snap, ppc_ptr(ARENA), ASIZE);
            /* the first call may have used the input up: made again (tries as above, the generator's state differs) */
            uint32_t first = 0, dirty = IS_FLUSH(t) ? 0x0400041Du : 0;
            wii_nl_count = 0;  /* no counters: as a run without WII_NATIVE_COUNT */
            double best[3] = {1e30, 1e30, 1e30};
            const int arms = T[t].kind == 0 ? 3 : 2;  /* the reverb: also with WII_RECOMP_AX_FX_FAST=1 */
            for (int rep = 0; rep < 5; rep++)
                for (int k = 0; k < arms; k++) {
                    wii_nl_ax_fx_fast = k == 2;
                    if (T[t].kind == 0) memcpy(ppc_ptr(ARENA), snap, ASIZE);  /* every arm and rep from the same lines */
                    struct timespec a, b; Cpu x = c;
                    clock_gettime(CLOCK_MONOTONIC, &a);
                    for (int i = 0; i < n; i++) {
                        x.r[3] = c.r[3];
                        if (T[t].kind == 31) { x = c; w32(sd_count, 0); w32(ST + 0xE4, sd_e4); }  /* what a call uses up: the count, the cache's slot */
                        if (T[t].kind >= 10) {  /* what a call uses up: the arguments, what the next draw must send */
                            for (int r = 4; r <= 10; r++) x.r[r] = c.r[r];
                            for (int r = 1; r <= 3; r++) x.f[r] = c.f[r];
                            if (T[t].kind == 10) { w32(GX_STATE, first); w32(GX_STATE + 0x5FC, dirty); wr8s(GX_STATE + 0x5FB, 1); }
                        }
#ifdef NL_CHECK_WINDOW
                        gx_pipe.lin_at = ring + 16; gx_pipe.lin_end = ring + RING - 16;  /* --bench: an open window */
#endif
                        (k ? T[t].host : T[t].game)(&x);
                    }
                    clock_gettime(CLOCK_MONOTONIC, &b);
                    double ns = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / n;
                    if (ns < best[k]) best[k] = ns;
                }
            if (T[t].kind == 31) printf("bench %s: delegated %lu\n", T[t].row, sd_delegated);
            printf("bench %s%s: game's translation %.1f ns/call, row %.1f ns/call (x%.2f)\n", T[t].row, T[t].kind != 30 ? "" : bench_word ? " (a filled weights word)" : " (the basis functions)", best[0], best[1], best[0] / best[1]);
            if (T[t].kind == 30 && !bench_word) { bench_word = 1; t--; continue; }
            bench_word = 0;
            if (arms == 3) {
                unsigned long h0 = f32_hits; Cpu x = c; wii_nl_ax_fx_fast = 1; T[t].host(&x); wii_nl_ax_fx_fast = 0;
                printf("bench %s: row with WII_RECOMP_AX_FX_FAST=1 %.1f ns/call (x%.2f of the row)%s\n", T[t].row, best[2], best[1] / best[2],
                       f32_hits != h0 ? "" : " (NOT the single-precision loop: its lines overlap)");
            }
        }
        return 0;
    }
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
        unsigned long native = 0, pipe = 0;
        gx_kind = T[t].kind == 10;
        mem_kind = hw_values = T[t].kind == 20;
        places = T[t].kind >= 20;
        cur_asize = gx_kind ? GX_ASIZE : mem_kind ? MEM_ASIZE : ASIZE;
        mprotect(ppc_ptr(HELD), PAGE, PROT_READ | PROT_WRITE);
        if (mem_kind) { opened[2] = 1; close_pages(); }
        watch_at = GX_STATE; watch_bytes = gx_kind ? 0x1300 : 0;
        for (int round = 0; round < rounds && !bad; round++) {
            Cpu c; memset(&c, 0, sizeof c);
            for (int i = 0; i < 32; i++) { c.r[i] = (uint32_t)rnd(); c.f[i] = single_to_double(rf()); c.p[i] = single_to_double(rf()); c.crb[i] = rnd() & 1; }
            for (int i = 0; i < 1024; i++) c.spr[i] = 0;
            c.lr = (uint32_t)rnd(); c.ctr = (uint32_t)rnd(); c.ca = rnd() & 1; c.so = rnd() & 1; c.ov = rnd() & 1;
            c.r[1] = STACK; c.r[2] = SDA2;
            tame = round & 1; cur_round = round; cur_side = 2;
            wii_nl_ax_fx_fast = T[t].kind == 0 && (round >> 1) & 1;
            apart = wii_nl_ax_fx_fast && rnd() % 4 != 0;  /* the rest as before: overlaps the loop must refuse */
            if (T[t].kind == 0) prep_reverb(&c); else if (gx_kind) prep_gx(&c, t); else if (mem_kind) prep_mem(&c, T[t].row);
            else if (T[t].kind == 21) prep_delay(&c); else if (T[t].kind == 3) prep_sdk(&c, t, 1); else if (T[t].kind == 30) prep_spline(&c, t); else if (T[t].kind == 31) prep_subdiv(&c, t); else prep_mtx(&c, T[t].kind);
            /* r2's constants: 1.0, two gains, the int-to-double magic, 0.0 (sometimes other values) */
            if (T[t].kind == 0) set_consts(t, 1);
            if (T[t].unit) { w32(T[t].unit, rf()); w32(T[t].unit + 4, rf()); w32(T[t].unit + 8, rf()); w32(T[t].unit + 12, rf()); }
            memcpy(snap, ppc_ptr(ARENA), cur_asize);
            for (int i = 0; i < 2; i++) if (T[t].pages[i]) memcpy(page_snap[i], ppc_ptr(page_at(t, i)), 0x8000);
            uint8_t unit_snap[16]; if (T[t].unit) memcpy(unit_snap, ppc_ptr(T[t].unit), 16);
            if (places) for (int i = 0; i < NZONES; i++) memcpy(zone_snap[i], ppc_ptr(ZONES[i].at), ZONES[i].bytes);
            cin = c; cgame = c; cur_row = T[t].row; cur_side = 0; cur_round = round;
            hw_n = 0;
#if defined(__aarch64__)
            /* kind 30: the game's code and the body under every rounding mode, with and without flush-to-zero */
            uint64_t fpcr0 = 0;
            __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr0));
            bs_mode = T[t].kind != 30 && T[t].kind != 31 ? 0 : (round >> 1) % 16 >= 13 ? (round >> 1) % 16 - 12 + (round & 32 ? 4 : 0) : (round >> 1) & 1 ? 4 : 0;
            const unsigned long bs_before = bs_hits;
            if (bs_mode) { const uint64_t v = (fpcr0 & ~(7ull << 22)) | ((uint64_t)(bs_mode & 3) << 22) | ((uint64_t)(bs_mode >> 2) << 24); __asm__ volatile("msr fpcr, %0" : : "r"(v)); }
#endif
#ifdef NL_CHECK_WINDOW
            if (gx_kind) window_open();
#endif
            T[t].game(&cgame);
#if defined(__aarch64__)
            if (bs_mode) __asm__ volatile("msr fpcr, %0" : : "r"(fpcr0));
#endif
#ifdef NL_CHECK_WINDOW
            if (gx_kind) window_after_game();
#endif
            hw_game_n = hw_n; memcpy(hw_game, hw_log, sizeof hw_log[0] * (size_t)(hw_n < HW_MAX ? hw_n : HW_MAX)); hw_n = 0;
            memcpy(after_game, ppc_ptr(ARENA), cur_asize);
            memcpy(ppc_ptr(ARENA), snap, cur_asize);
            for (int i = 0; i < 2; i++) if (T[t].pages[i]) { memcpy(page_game[i], ppc_ptr(page_at(t, i)), 0x8000); memcpy(ppc_ptr(page_at(t, i)), page_snap[i], 0x8000); }
            if (T[t].unit) memcpy(ppc_ptr(T[t].unit), unit_snap, 16);
            if (places) {
                cur_side = 2;
                for (int i = 0; i < NZONES; i++) { memcpy(zone_game[i], ppc_ptr(ZONES[i].at), ZONES[i].bytes); memcpy(ppc_ptr(ZONES[i].at), zone_snap[i], ZONES[i].bytes); }
                for (int i = 0; i < NCLOSED; i++) { opened_game[i] = opened[i]; if (opened[i]) memcpy(closed_game[i], ppc_ptr(CLOSED[i]), PAGE); }
                close_pages();
            }
            Cpu ch = cin;
            wii_nl_state[T[t].id] = round % 97 == 13 ? 2 : 1;   /* now and then the row's word off */
            unsigned long f0 = falls[T[t].id];
            cur_side = 1;
#if defined(__aarch64__)
            if (bs_mode) { const uint64_t v = (fpcr0 & ~(7ull << 22)) | ((uint64_t)(bs_mode & 3) << 22) | ((uint64_t)(bs_mode >> 2) << 24); __asm__ volatile("msr fpcr, %0" : : "r"(v)); }
#endif
            T[t].host(&ch);
#if defined(__aarch64__)
            if (bs_mode) __asm__ volatile("msr fpcr, %0" : : "r"(fpcr0));
            if ((bs_mode & 3) && bs_hits != bs_before && T[t].kind == 30) { printf("FAIL %s round %d: the body took a call under a directed rounding mode\n", T[t].row, round); bad = 1; }
#endif
            int by_body = wii_nl_state[T[t].id] == 1 && falls[T[t].id] == f0;
            native += (unsigned long)by_body;
            if (places) {
                cur_side = 2;
                bad |= compare_places(T[t].row, round, by_body);
                close_pages();
            }
            pipe += (unsigned long)hw_game_n;
#ifdef NL_CHECK_WINDOW
            if (gx_kind && ring_game_used > 16) window_bytes += (unsigned long)(ring_game_used - 16);
#endif
            if (T[t].kind >= 20) bad |= compare_hw(T[t].row, round, &nan_pairs);
            if (gx_kind) { drop_dead(&cgame, &ch, !strcmp(T[t].base, "gx_set_dirty_state")); bad |= compare_hw(T[t].base, round, &nan_pairs); }
            if (T[t].kind == 30) { drop_dead_spline(&cgame, &ch); if (hw_n != hw_game_n) { printf("FAIL %s round %d: hardware accesses differ\n", T[t].row, round); bad = 1; } }
            if (T[t].kind == 31) {
                drop_dead_subdiv(&cgame, &ch);
                if (hw_n != hw_game_n) { printf("FAIL %s round %d: hardware accesses differ\n", T[t].row, round); bad = 1; }
                for (int i = 0; i < 2 && !bad; i++)
                    if (T[t].pages[i] && memcmp(page_game[i], ppc_ptr(page_at(t, i)), 0x8000)) {
                        const uint8_t* x = page_game[i]; const uint8_t* y = ppc_ptr(page_at(t, i)); uint32_t o = 0; while (x[o] == y[o]) o++;
                        printf("FAIL %s round %d: memory differs at %08X (the %s's page: game %02X, row %02X; %s)\n", T[t].row, round, page_at(t, i) + o, i ? "skip table" : "staging array", x[o], y[o], sd_said);
                        bad = 1;
                    }
            }
#ifdef NL_CHECK_WINDOW
            if (gx_kind && !bad) bad |= window_compare(T[t].row, round);
#endif
            if (bad) break;
            bad |= compare(T[t].row, T[t].kind, round, &cgame, &ch);
        }
        printf("%s: %d rounds, %lu through the native body, %lu handed to the game's code, NaN-against-NaN words %lu, hardware stores compared %lu\n",
               T[t].row, rounds, native, falls[T[t].id], nan_pairs, pipe);
#ifdef NL_CHECK_WINDOW
        if (gx_kind) {
            printf("%s: window mode: %lu pipe bytes through the linear window compared, %lu calls by one window test\n", T[t].row, window_bytes, pw_hits);
            const size_t n = strlen(T[t].row);
            if (!bad && n > 2 && !strcmp(T[t].row + n - 2, "_v") && pw_hits * 4 < (unsigned long)rounds) { printf("FAIL %s: under a quarter of the rounds took the one-test way\n", T[t].row); bad = 1; }
            window_bytes = 0; pw_hits = 0;
        }
#endif
        if (T[t].kind == 0) {
            printf("%s: %lu frames in single precision (WII_RECOMP_AX_FX_FAST)\n", T[t].row, f32_hits);
            if (!bad && f32_hits * 8 < (unsigned long)rounds) { printf("FAIL %s: under an eighth of the rounds took the single-precision loop\n", T[t].row); bad = 1; }
            wii_nl_ax_fx_fast = 0; apart = 0;
        }
        if (!bad && native * 4 < (unsigned long)rounds) { printf("FAIL %s: under a quarter of the rounds reached the body\n", T[t].row); bad = 1; }
#ifdef NL_PS_FUSED
        if (!strcmp(T[t].row, "ps_mtx_concat_v")) {  /* the fused way, not only its scalar fallback (inf / NaN) */
            printf("%s: %lu rounds by the fused way\n", T[t].row, fast_hits);
            if (!bad && fast_hits * 4 < (unsigned long)rounds) { printf("FAIL %s: under a quarter of the rounds took the fused way\n", T[t].row); bad = 1; }
            fast_hits = 0;
        }
#endif
        if (T[t].kind == 31) {
            printf("%s: %lu outermost calls by the body, %lu spline points by its body, %lu rounds past the body's host frames\n", T[t].row, sd_hits, bs_hits, sd_delegated);
            if (!bad && sd_hits < native) { printf("FAIL %s: the body's count is below the rounds it took\n", T[t].row); bad = 1; }  /* (the calls past its host frames: the row again, counted too) */
            sd_hits = 0; bs_hits = 0; sd_delegated = 0;
        }
        if (T[t].kind == 30) {
            printf("%s: %lu rounds by the body's arithmetic (round-to-nearest, flush-to-zero on and off; the directed modes handed back)\n", T[t].row, bs_hits);
            if (!bad && bs_hits != native) { printf("FAIL %s: the body's count differs from the rounds it took\n", T[t].row); bad = 1; }
            bs_hits = 0;
        }
        if (!bad && no_nan && nan_pairs) { printf("FAIL %s: NaN words without NaN inputs\n", T[t].row); bad = 1; }
        nan_pairs = 0;
    }
    printf(bad ? "FAILED\n" : "all equal\n");
    return bad;
}
"""
SDK1 = ("ps_mtx_identity", "ps_vec_mag", "ps_vec_normalize", "ps_mtx_mult_vec", "ps_vec_cross", "ps_mtx_trans_apply",
        "ps_mtx_scale_apply", "ps_mtx_inverse")
KIND = {"axfx_reverb_kernel": 0, "ps_mtx_concat": 1, "ps_mtx_copy": 2, "ps_mtx_concat_v": 1,  # the gx_* rows: 10
        "c_memmove": 20, "c_memset": 20, "c_strcmp": 20, "c_strncmp": 20, "c_strlen": 20, "axfx_delay_kernel": 21}
KIND.update({r: 3 for r in SDK1})
KIND["bspline2_eval"] = 30  # kirbyyarnnative: a title's own spline point (prep_spline)
KIND["yarn_subdiv"] = 31  # kirbyyarnfull: its subdivision (prep_subdiv)

# (old, new) in runtime/swhd/wii_nativelib.h: each must make the check fail
MUTANTS = [
    ("f8 = to_single(eg0 * f8);", "f8 = to_single(eg1 * f8);"),
    ("nl_stf(B, e + 4u * ei[2], f11);", "nl_stf(B, e + 4u * ei[1], f11);"),
    ("f10 = to_single(f10 + f8);", "f10 = to_single(f10 + f7);"),
    ("f8 = to_single(f8 - f7);\n            a = ab[ch][1]", "f8 = to_single(f8 + f7);\n            a = ab[ch][1]"),
    ("f7 = to_single(f1 * f7);", "f7 = to_single(f4 * f7);"),
    ("if (++li[ch] >= llen[ch]) li[ch] = 0;", "if (++li[ch] > llen[ch]) li[ch] = 0;"),
    ("const double f13 = to_single(f10 + f12);", "const double f13 = to_single(f10 + f11);"),
    ("nl_wr32(B, in[1], (uint32_t)ppc_fctiwz(f2));", "nl_wr32(B, in[1], (uint32_t)(int32_t)f2);"),
    ("if (plen && ++pi >= plen) pi = 0;", "if (plen && ++pi > plen) pi = 0;"),
    ("if (send) { x = nl_rd32(B, snd[ch]) + x; snd[ch] += 4; }", "if (send) { x = nl_rd32(B, snd[ch]) + x; }"),
    ("if (outb) r3 = bus[0];", ""),
    ("c->ctr = 0;", ""),
    ("nl_wr32(B, st + 0x10C, busy & 0xFFFFFFFDu);", "nl_wr32(B, st + 0x10C, busy & 0xFFFFFFFEu);"),
    ("if (!nl_range_ok(in[k], BUF) || !nl_apart(in[k], BUF, st, 0x148)) return 0;", "if (!nl_range_ok(in[k], BUF)) return 0;"),
    ("&& !is_hardware(a);", ";"),
    # WII_RECOMP_AX_FX_FAST: the single-precision loop (runs in every other pair of rounds)
    ("NlV4 f8 = vg0 * ve0,", "NlV4 f8 = vg1 * ve0,"),
    ("nl_v_st(E[0] + e2, E[1] + e2, E[2] + e2, vx);", "nl_v_st(E[0] + e1, E[1] + e1, E[2] + e1, vx);"),
    ("                f10 = f10 + f8;", "                f10 = f10 + f7;"),
    ("            f7 = vf1 * f7;", "            f7 = vf4 * f7;"),
    ("        const float f13 = t[0] + t[1];", "        const float f13 = t[0] + t[2];"),
    ("            if (snd) x = nl_rdp(S[ch] + 4u * s) + x;", ""),
    ("    if (bus) *r3 += BUF;", ""),
    ("((u << 8) & 0xff0000u)", "((u << 8) & 0xff00u)"),
    ("L[2] + 4u * lx[2]);\n", "L[2] + 4u * lx[1]);\n"),
    ("            vlp = f9;", ""),
    ("    *f2_0 = r2_0; *f2_1 = r2_1;", "    *f2_0 = r2_0;"),
    ("v0 = to_single(f8_0 * f0_1 + f12_0);", "v0 = to_single(f8_0 * f0_0 + f12_0);"),
    ("NL_ST(f13_0, f13_1, ab + 8);", "NL_ST(f13_1, f13_0, ab + 8);"),
    ("c->p[31] = f31_1;", ""),
    ("#define NL_ST(p0, p1, ea) (nl_stf_flush(B, (ea), p0)", "#define NL_ST(p0, p1, ea) (nl_stf(B, (ea), p0)"),
    ("return ((g >> 16) & 7) < 4 && (g & 7) < 4;", "return ((g >> 16) & 7) < 4;"),
    ("if (i == 16) { c->f[2] = single_to_double(w0);", "if (i == 24) { c->f[2] = single_to_double(w0);"),
    ("nl_wr32(B, d + i, nl_flush_word(w0));", "nl_wr32(B, d + i, nl_flush_word(w1));"),
    ("return w & 0x7f800000u ? w : w & 0x80000000u;", "return w;"),
]
_D, _B, _L, _P = "gx_set_dirty_state", "gx_begin", "gx_load_tex_obj", "gx_load_tex_obj_preloaded"
_PM, _TM, _TO, _LOD = "gx_load_pos_mtx_imm", "gx_load_tex_mtx_imm", "gx_init_tex_obj", "gx_init_tex_obj_lod"
_VD, _VF, _TG, _ORD = "gx_set_vtx_desc", "gx_set_vtx_attr_fmt", "gx_set_tex_coord_gen", "gx_set_tev_order"
_S10, _IND, _DIR, _SWT = "gx_set_tev_color_s10", "gx_set_tev_indirect", "gx_set_tev_direct", "gx_set_tev_swap_mode_table"
_CC = "gx_set_chan_ctrl"
# (row, old, new): the gx_* rows; `old` is looked for from the row's own body on
GX_MUTANTS = [
    # the pipe: a byte dropped, sizes, order, a value's bytes swapped, the state stored on the other side of a write
    (_D, "nl_pw8(p, 0x61); nl_pw32(p, v); }", "nl_pw32(p, v); }"),
    (_D, "nl_pw8(p, 0x61); nl_pw32(p, v); }", "nl_pw8(p, 0x61); nl_pw32(p, __builtin_bswap32(v)); }"),
    (_D, "nl_pw8(p, 8); nl_pw8(p, reg); nl_pw32(p, v); }", "nl_pw8(p, 8); nl_pw32(p, v); nl_pw8(p, reg); }"),
    (_D, "nl_pw8(p, 0x10); nl_pw32(p, reg);", "nl_pw8(p, 0x10); nl_pw8(p, reg);"),
    (_D, "    nl_pw_bp(p, s);\n    nl_pw_bp(p, v);", "    nl_pw_bp(p, v);\n    nl_pw_bp(p, s);"),
    (_D, "(size >> 10) & 0x3FF, 0, 16, 31", "(size >> 9) & 0x3FF, 0, 16, 31"),
    (_D, "((wrap >> 2) & 3) == 1", "((wrap >> 2) & 3) == 0"),
    (_D, "const uint32_t wrap = nl_pw_rd32(p, m + 0x584);", "const uint32_t wrap = nl_rd32(B, m + 0x584);"),
    (_D, "if (nl_rd32(B, gx + 0x5E4) == 0xFF) return;", "if (nl_rd32(B, gx + 0x5E4)) return;"),
    (_D, "((counts >> 10) & 15) + 1", "((counts >> 10) & 15)"),
    (_D, "if (i < 4) {", "{"),
    (_D, "& ~0x100u;\n        const uint32_t order", ";\n        const uint32_t order"),
    (_D, "&& (nl_rd32(B, gx + 0x5E8) & (1u << i))", ""),
    (_D, "nl_pw_bp(p, nl_rd32(B, gx + 0x254));\n        NL_GX_SENT();", "nl_pw_bp(p, nl_rd32(B, gx + 0x254));"),
    (_D, "nl_rd8(B, gx + 0x525) ? 2 : nl_rd8(B, gx + 0x524) != 0", "nl_rd8(B, gx + 0x524) ? 1 : 2 * (nl_rd8(B, gx + 0x525) != 0)"),
    (_D, "((coords << 3) & ~15u)", "(coords << 3)"),
    (_D, "        } while (left);\n        nl_pw8(p, 0);", "        } while (left);"),
    (_D, "nl_wr8(B, gx + 0x5FB, 0);", ""),
    (_D, "(fmt >> 9) & 1 ? 3 : 1", "(fmt >> 9) & 1 ? 2 : 1"),
    (_D, "s < 16; s += 2", "s < 14; s += 2"),
    (_D, "(dirty & 0x18) && nl_rd16", "(dirty & 0x10) && nl_rd16"),
    (_D, "nl_pw_xf(p, 0x1050 + i, nl_rd32(B, gx + 0xE8 + 4 * i));", "nl_pw_xf(p, 0x1050 + i, nl_rd32(B, gx + 0xE4 + 4 * i));"),
    (_D, "nl_pw_xf(p, 0x1018, a);\n            nl_wr16(B, gx + 2, 1);", "nl_pw_xf(p, 0x1018, a);"),
    (_D, "sy = to_single(minus_h * half)", "sy = to_single(h * half)"),
    (_D, "nl_flush_word(nl_rd32(B, gx + 0x52C + i))", "nl_rd32(B, gx + 0x52C + i)"),
    (_D, "        nl_wr16(B, gx + 2, 1);\n    }\n    nl_wr32(B, gx + 0x5FC, 0);", "    }\n    nl_wr32(B, gx + 0x5FC, 0);"),
    (_D, "    nl_wr32(B, gx + 0x5FC, 0);\n    nl_pw_close(p);", "    nl_pw_close(p);"),
    (_D, "return nl_range_ok(*gx, NL_GX_BYTES);", "return 1;"),
    (_D, "|| !nl_gqr0_floats(c)) return 0;", ") return 0;"),
    (_D, "nl_wr32(B, c->r[R1] + 4, c->lr);", ""),
    (_B, "if (nl_rd32(B, gx + 0x5FC)) return 0;", ""),
    (_B, "(bytes + 3) >> 2", "(bytes + 4) >> 2"),
    (_B, "wii_pipe_put16(n);", "wii_pipe_put16(size);"),
    (_B, "nl_wr16(B, gx + 2, 1);", "NL_GX_SENT();"),
    (_B, "c->r[4] = bytes ? 0 : size;", ""),
    (_B, "wii_pipe_put8(op);\n    wii_pipe_put16(c->r[5]);", "wii_pipe_put16(c->r[5]);\n    wii_pipe_put8(op);"),
    (_P, "if (map > 7 || !nl_range_ok(obj, 0x20) || !nl_range_ok(region, 8) ||", "if (map > 7 || !nl_range_ok(obj, 0x20) ||"),
    (_P, "map > 7 || !nl_range_ok(obj, 0x20) || !nl_range_ok(region, 8) || !(nl_rd8(B, obj + 0x1F) & 2)", "map > 7 || !nl_range_ok(obj, 0x20) || !nl_range_ok(region, 8)"),
    (_P, "    wii_pipe_put8(0x61);\n    nl_wr32(B, obj, mode0);", "    nl_wr32(B, obj, mode0);\n    wii_pipe_put8(0x61);"),
    (_P, "nl_gx_bp(image1);\n    nl_gx_bp(image2);", "nl_gx_bp(image2);\n    nl_gx_bp(image1);"),
    (_P, "size = nl_rd32(B, obj + 8), mode = nl_rd32(B, obj);", "size = image0, mode = mode0;"),
    (_P, "nl_rd32(B, gx + 0x5FC) | 1;", "nl_rd32(B, gx + 0x5FC);"),
    (_P, "    NL_GX_SENT();\n    c->r[3] = dirty;", "    c->r[3] = dirty;"),
    (_L, "nl_rd32(B, gx + 0x518) != region_cb ||", ""),
    (_L, "fmt - 8 <= 2 ? 0x258", "fmt - 8 <= 1 ? 0x258"),
    (_L, "(flags & 1 ? 0x358 : 0x2D8)", "(flags & 1 ? 0x2D8 : 0x358)"),
    (_PM, "nl_flush_word(nl_rd32(B, m + i))", "nl_rd32(B, m + i)"),
    (_PM, "nl_flush_word(nl_rd32(B, m + i))", "f32_as_u32((float)nl_ldf(B, m + i) + 0.0f)"),
    (_PM, "i < 48; i += 4) wii", "i < 44; i += 4) wii"),
    (_PM, "if (!nl_gqr0_floats(c) || !nl_range_ok(m, 48)) return 0;", "if (!nl_range_ok(m, 48)) return 0;"),
    (_PM, "(c->r[4] << 2) | 0x000B0000u", "(c->r[4] << 2) + 0x000B0000u"),
    (_TM, "slot < 0x40 ?", "slot <= 0x40 ?"),
    (_TM, "(kind == 1 ? 7u : 11u)", "(kind ? 7u : 11u)"),
    (_TM, "bytes = kind ? 32 : 48", "bytes = kind == 1 ? 32 : 48"),
    (_TO, "nl_wr8(B, obj + 0x1E, block);", ""),
    (_TO, "sx = 3; sy = 2; break;", "sx = 2; sy = 3; break;"),
    (_TO, "31 - nl_clz(w > h ? w : h)", "31 - nl_clz(w < h ? w : h)"),
    (_TO, "& 0x7FFF);", "& 0xFFFF);"),
    (_TO, "flags = 3;", "flags = 1;"),
    (_TO, "image, 27, 8, 31", "image, 27, 7, 31"),
    (_LOD, "else if (bias >= NL_K(k_bmax))", "else if (bias > NL_K(k_bmax))"),
    (_LOD, "c->r[5] == 1, 4, 27, 27", "c->r[5] == 0, 4, 27, 27"),
    (_LOD, "v & 0xFFF9FFFFu", "v"),
    (_LOD, "c->f[2] = hi;", ""),
    (_VD, "case 0x0E8: sh = 32; field = 0x524; break;", "case 0x0E8: sh = 32; field = 0x525; break;"),
    (_VD, "nl_rd32(B, gx + 0x5FC) | 8", "nl_rd32(B, gx + 0x5FC) | 4"),
    (_VD, "case 0x1C8: field = 0x18; sh = 8;", "case 0x1C8: field = 0x18; sh = 9;"),
    (_VD, "default: return 0;", "default: break;"),
    (_VD, "lo &= ~0x1800u;", "lo &= ~0x1000u;"),
    (_VF, "v | 0x80000200u", "v | 0x80000000u"),
    (_VF, "nl_wr32(B, gx + 0x5FC, dirty | 0x10);", ""),
    (_VF, "frac, 22, 5, 9", "frac, 21, 5, 9"),
    (_VF, "formats | (1u << fmt)", "1u << fmt"),
    (_TG, "src - 12, 12, 17, 19", "src - 11, 12, 17, 19"),
    (_TG, "src == 19 ? 0x20 : 0x30", "src == 20 ? 0x20 : 0x30"),
    (_TG, "nl_wr32(B, gx + 0x5FC, dirty | 0x04000000u);", ""),
    (_TG, "coord < 4 ? 6 * coord + 6", "coord < 4 ? 6 * coord"),
    (_ORD, "m3 = m >= 8 ? 0 : m", "m3 = m & 7"),
    (_ORD, "on = map != 0xFF && !(map & 0x100)", "on = !(map & 0x100)"),
    (_ORD, "nl_wr32(B, at, v);\n    nl_gx_bp(v);", "nl_gx_bp(v);\n    nl_wr32(B, at, v);"),
    (_ORD, "nl_wr32(B, gx + 0x5FC, nl_rd32(B, gx + 0x5FC) | 1);", ""),
    (_ORD, "scaled & ~bit", "scaled"),
    (_S10, "nl_gx_bp(bg);\n    nl_gx_bp(bg);\n    nl_gx_bp(bg);", "nl_gx_bp(bg);\n    nl_gx_bp(bg);"),
    (_S10, "ba, 12, 9, 19", "ba, 12, 8, 19"),
    (_IND, "nl_rd8(B, sp + 11), 19", "nl_rd8(B, sp + 8), 19"),
    (_IND, "c->r[7], 9, 19, 22", "c->r[7], 9, 20, 22"),
    (_DIR, "nl_gx_bp(id << 24);", "nl_gx_bp(id << 23);"),
    (_SWT, "    nl_wr32(B, at, rg);\n    nl_gx_bp(rg);", "    nl_gx_bp(rg);\n    nl_wr32(B, at, rg);"),
    (_SWT, "if (table > 3) return 0;", "if (table > 3) return 1;"),
    ("gx_set_tev_kcolor", "if (konst) { ra = nl_ins(ra, 8, 20, 8, 11);", "if (konst) { ra = nl_ins(ra, 8, 20, 9, 11);"),
    ("gx_set_tev_color", "if (!konst) { nl_gx_bp(bg); nl_gx_bp(bg); }", "if (!konst) nl_gx_bp(bg);"),
    ("gx_set_tev_color_in", "    nl_gx_bp(v);\n    nl_wr32(B, at, v);\n    NL_GX_SENT();", "    nl_gx_bp(v);\n    nl_wr32(B, at, v);"),
    ("gx_set_tev_alpha_in", "c->r[4], 13, 16, 18", "c->r[4], 12, 16, 18"),
    ("gx_set_tev_color_op", "if ((int32_t)op <= 1)", "if (op <= 1)"),
    ("gx_set_tev_alpha_op", "| 0x30000u;", "| 0x20000u;"),
    ("gx_set_tev_alpha_op", "return nl_gx_tev_op(c, k, 0x1C0);", "return nl_gx_tev_op(c, k, 0x180);"),
    ("gx_set_tev_kcolor_sel", "return nl_gx_tev_ksel(c, k, 14, 4);", "return nl_gx_tev_ksel(c, k, 4, 14);"),
    ("gx_set_tev_kalpha_sel", "m = 0x1Fu << sh;", "m = 0xFu << sh;"),
    ("gx_set_tev_swap_mode", "c->r[5], 2, 28, 29);\n    nl_wr32(B, at, v);", "c->r[5], 2, 28, 29);"),
    ("gx_set_alpha_compare", "0xF3000000u", "0xF2000000u"),
    ("gx_set_alpha_compare", "NL_GX_SENT();", ""),
    ("gx_set_blend_mode", "kind == 3, 11, 20, 20", "kind == 2, 11, 20, 20"),
    ("gx_set_blend_mode", "nl_wr32(B, gx + 0x220, v);", ""),
    (_CC, "atten ? c->r[8] : 0", "c->r[8]"),
    (_CC, "dirty |= chan == 4 ? 0x5000 : 0xA000;", "dirty |= 0x5000;"),
    (_CC, "lights, 7, 17, 20", "lights >> 1, 7, 17, 20"),
    ("gx_set_array", "c->r[3] == 25 ? 10 : c->r[3]", "c->r[3]"),
    ("gx_set_array", "nl_gx_cp(array | 0xA0, at);\n    nl_gx_cp(array | 0xB0, c->r[5]);", "nl_gx_cp(array | 0xB0, c->r[5]);\n    nl_gx_cp(array | 0xA0, at);"),
    ("gx_clear_vtx_desc", "nl_rd32(B, gx + 0x5FC) | 8", "nl_rd32(B, gx + 0x5FC)"),
    ("gx_clear_vtx_desc", "nl_wr8(B, gx + 0x524, 0);", ""),
]

_MM, _MS, _SC, _SN, _SL, _DL = "c_memmove", "c_memset", "c_strcmp", "c_strncmp", "c_strlen", "axfx_delay_kernel"
# (row, old, new) as above: the rows of batch mem1
MEM_MUTANTS = [
    # the copy: a length off by one, an overlap taken in the wrong order, the guards, each register
    (_MM, "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n);", "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n - 1);"),
    (_MM, "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n);", "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n + 1);"),
    (_MM, "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n);", "for (uint32_t i = 0; i < n; i++) nl_wr8(B, d + i, nl_rd8(B, s + i));"),
    (_MM, "nl_move(B + (d & 0x3fffffffu), B + (s & 0x3fffffffu), n);", "for (uint32_t i = n; i--;) nl_wr8(B, d + i, nl_rd8(B, s + i));"),
    (_MM, "memcpy(d, &a, 16); memcpy(d + mid, &b, 16);", "memcpy(d, &a, 16); memcpy(&y, s + n - 16 - mid, 16); memcpy(d + mid, &b, 16);"),
    (_MM, "n > 32 ? 16 : 0;  /* 33", "n > 48 ? 16 : 0;  /* 33"),
    (_MM, "d[0] = a; d[n >> 1] = m;", "d[0] = a;"),
    (_MM, "n > NL_MEM_MAX || ", ""),
    (_MM, "nl_ram_left(d) < n || ", ""),
    (_MM, "nl_ram_left(d) < n || ", "nl_ram_left(d) < n - 1 || "),
    (_MM, " || nl_ram_left(s) < n", ""),
    (_MM, "if (((s ^ d) >> 30) && !nl_apart(s, n, d, n)) return 0;", ""),
    (_MM, "n >= 128 && ((s ^ d) & 7) == 0", "n > 128 && ((s ^ d) & 7) == 0"),
    (_MM, "n > 20 && n < 128", "n >= 20 && n < 128"),
    (_MM, "- (((n - head) & 31) != 0)", ""),
    (_MM, "- (((n - head) & 15) != 0)", ""),
    (_MM, "head = 4 - (s & 3)", "head = (4 - (s & 3)) & 3"),
    (_MM, "nl_rd64(B, d + last + 8)", "nl_rd64(B, d + last)"),
    (_MM, "nl_rd64(B, d + last + 24)", "nl_rd64(B, d + last + 16)"),
    (_MM, "last = (n - ((d + n) & 7)) & 31", "last = n & 31"),
    (_MM, "c->ctr = 0;", ""),
    # the fill
    (_MS, "memset(p, (int)v, n);", "memset(p, (int)v, n - 1);"),
    (_MS, "memset(p, (int)v, n);", "memset(p, (int)v, n + 1);"),
    (_MS, "nl_put64((uint8_t*)&x + 8, w);", "nl_put64((uint8_t*)&x + 8, 0);"),
    (_MS, "memcpy(p + n - 4, &w, 4);", ""),
    (_MS, "& 0xFF, n = c->r[5]", ", n = c->r[5]"),
    (_MS, "n > NL_MEM_MAX || ", ""),
    (_MS, "nl_ram_left(d) < n || ", ""),
    (_MS, " || !nl_apart(d, n, r1 - 16, 24)", ""),
    (_MS, "nl_wr32(B, r1 + 4, c->lr);", ""),
    (_MS, "c->r[0] = c->lr;", ""),
    (_MS, "if (n == 0) return 1;", ""),
    (_MS, "n >= 32 && v", "n > 32 && v"),
    (_MS, "c->r[4] = v | v << 8;", "c->r[4] = v | v << 16;"),
    (_MS, "c->ca = 1;", ""),
    # the strings: signs, where they stop, the bounds, the pages, the registers
    (_SC, "nl_rd8(B, a + i) - nl_rd8(B, b + i);", "nl_rd8(B, b + i) - nl_rd8(B, a + i);"),
    (_SC, "nl_rd8(B, a + i) - nl_rd8(B, b + i);", "(uint32_t)(int32_t)(int8_t)(nl_rd8(B, a + i) - nl_rd8(B, b + i));"),
    (_SC, "nl_rd8(B, a + i) - nl_rd8(B, b + i);", "nl_rd8(B, a + i) < nl_rd8(B, b + i) ? -1u : nl_rd8(B, a + i) > nl_rd8(B, b + i);"),
    (_SC, "first - nl_rd8(B, b);", "nl_rd8(B, b) - first;"),
    (_SC, "if (!nl_ram_left(a) || !nl_ram_left(b)) return 0;", ""),
    (_SC, "c->r[4] = b + i;", ""),
    (_SC, "c->ca = 1;", ""),
    (_SC, "lead - (i - 1)", "lead - i"),
    (_SC, "i <= lead ?", "i < lead ?"),
    (_SC, "lead != 3 && first", "lead != 3"),
    (_SC, "stop = (x ^ y) | nl_zero_bytes(x);", "stop = x ^ y;"),
    (_SC, "stop = (x ^ y) | nl_zero_bytes(x);", "stop = nl_zero_bytes(x);"),
    (_SC, "& ~x & 0x8080808080808080ull", "& 0x8080808080808080ull"),
    (_SC, "nl_in_page(a + i) && ", ""),
    (_SC, " && nl_in_page(b + i)", ""),
    (_SC, "if (i >= left) return -1;", ""),
    (_SC, "la < lb ? la : lb", "la"),
    (_SC, "if (left > NL_MEM_MAX) left = NL_MEM_MAX;", ""),
    (_SN, "return i < most ? i : most;", "return i;"),
    (_SN, "nl_str_stop(B, a, b, n)", "nl_str_stop(B, a, b, n + 1)"),
    (_SN, "i == n ? b + n - 1 : b + i;", "b + i;"),
    (_SN, "nl_rd8(B, a + i) - nl_rd8(B, b + i)", "nl_rd8(B, b + i) - nl_rd8(B, a + i)"),
    (_SN, "c->ca = !(n == 0xFFFFFFFFu && i == 0);", ""),
    (_SN, "c->ca = !(n == 0xFFFFFFFFu && i == 0);", "c->ca = 1;"),
    (_SL, "if (i >= left) return 0;", ""),
    (_SL, "i + 8 <= left && nl_in_page(a + i)", "i + 8 <= left"),
    (_SL, "if (left > NL_MEM_MAX) left = NL_MEM_MAX;", ""),
    (_SL, "c->r[3] = i;", "c->r[3] = i + 1;"),
    (_SL, "c->r[4] = a + i;", ""),
    # the delay
    (_DL, "busy & 0xFFFFFFFDu", "busy & 0xFFFFFFFEu"),
    (_DL, "if (at >= len ||", "if ("),
    (_DL, "nl_apart((a), (n), st, SIZE) && ", ""),
    (_DL, " && nl_apart((a), (n), r1 - 0x40, 0x48)", ""),
    (_DL, "(nl_ram_left(a) >= (n) && ", "("),
    (_DL, "nl_ram_left(a) >= (n) && ", "nl_ram_left(a) >= 4 && "),
    (_DL, "nl_ram_left(a) >= (n) && ", "nl_ram_left(a) + 4 >= (n) && "),
    (_DL, "x[k] = nl_rd32(B, in[k] + i)", "x[k] = nl_rd32(B, nl_rd32(B, r3 + 4u * k) + i)"),
    (_DL, "fresh = 0x80 - old", "fresh = 0x7F - old"),
    (_DL, "(int32_t)(v) >> 7", "(v) >> 7"),
    (_DL, "NL_SAR7(fresh * x[k] + old * low[k])", "NL_SAR7(fresh * x[k]) + NL_SAR7(old * low[k])"),
    (_DL, "if (++at >= len) at = 0;", "if (++at > len) at = 0;"),
    (_DL, "NL_SAR7(wet[k] * gain2)", "NL_SAR7(wet[k] * gain)"),
    (_DL, "nl_wr32(B, st + 0x1C + 4u * k, low[k]);", ""),
    (_DL, "nl_wr32(B, st + 0x0C, at);", ""),
    (_DL, "wet[2] * (outb ? gain2 : gain)", "wet[2] * gain"),
    (_DL, "c->ctr = 0;", ""),
    (_DL, "if (send) c->r[3] = snd[0] + BUF;", ""),
    (_DL, "nl_wr32(B, r1 + 4, c->lr);\n#define", "#define"),
]


# batch sdk1: an operand order, a rounding, a store moved past a load, a guard, a register written back
SDK_MUTANTS = [
    ("ps_mtx_identity", "NL_PS_ST(f2_0, f2_1, m + 0x28);", "NL_PS_ST(f2_1, f2_0, m + 0x28);"),
    ("ps_mtx_identity", "c->f[2] = f2_0; c->p[2] = f2_1;", "c->f[2] = f2_0; c->p[2] = f2_0;"),
    ("ps_mtx_identity", "!nl_range_ok(m, 48) || ", ""),  # HW_GUARD: needs hardware pointers (not on a Yoshi-model gen)
    ("ps_vec_mag", "f2_0 = to_single(f0_0 * round25(f0_0));", "f2_0 = to_single(f0_0 * f0_0);"),
    ("ps_vec_mag", "f1_0 = to_single(f1_0 + f0_1); f1_1 = f0_1;", "f1_0 = to_single(f1_0 + f0_0); f1_1 = f0_1;"),
    ("ps_vec_mag", "if (f1_0 == f2_0) {", "if (f1_0 == f2_0 && 0) {"),
    ("ps_vec_normalize", "NL_PS_ST1(f3_0, d + 8);", "NL_PS_ST(f3_0, f3_1, d + 8);"),
    ("ps_vec_normalize", "f6_0 = to_single(-(f6_0 * f4_0 - f1_0));", "f6_0 = to_single(-(f6_0 * f4_0 - f0_0));"),
    ("ps_vec_normalize", "c->f[1] = f1_0; c->p[1] = f1_0;", "c->f[1] = f1_0; c->p[1] = 1.0;"),
    ("ps_mtx_mult_vec", "NL_PS_ST1(f12_0, d + 4);", "NL_PS_ST1(f12_0, d + 4); NL_PS_LD(f3_0, f3_1, m + 0x28);"),
    ("ps_mtx_mult_vec", "NL_PS_LD(f9_0, f9_1, m + 0x18);\n    NL_TS2(f10_0, f10_1, f8_0 * f0_0, f8_1 * f0_1);\n    NL_PS_ST1(to_single(f5_0 + f5_1), d);",
     "NL_PS_ST1(to_single(f5_0 + f5_1), d);\n    NL_PS_LD(f9_0, f9_1, m + 0x18);\n    NL_TS2(f10_0, f10_1, f8_0 * f0_0, f8_1 * f0_1);"),
    ("ps_mtx_mult_vec", "f3_1 * f1_1 + f4_1);\n    NL_PS_ST1", "f3_1 * f1_1 + f4_0);\n    NL_PS_ST1"),
    ("ps_vec_cross", "NL_PS_ST(-f5_0, -f8_1, d + 4);", "NL_PS_ST(-f5_0, -f8_0, d + 4);"),
    ("ps_vec_cross", "NL_TS2(f7_0, f7_1, f1_0 * f0_0, f1_1 * f0_0);", "NL_TS2(f7_0, f7_1, f1_0 * f0_0, f1_1 * f0_1);"),
    ("ps_vec_cross", "c->f[2] = f2_0; c->p[2] = f2_0;", "c->f[2] = f2_0; c->p[2] = f2_0; c->f[3] = f3_0;"),
    ("ps_mtx_trans_apply", "f8_1 = to_single(f3 + f8_1);", "f8_1 = to_single(f3 + f8_0);"),
    ("ps_mtx_trans_apply", "NL_PS_LD(f6_0, f6_1, s + 0x10);\n    NL_PS_ST(f5_0, f5_1, d + 8);", "NL_PS_ST(f5_0, f5_1, d + 8);\n    NL_PS_LD(f6_0, f6_1, s + 0x10);"),
    ("ps_mtx_trans_apply", "const double f1 = to_single(c->f[1]);", "const double f1 = c->f[1];"),
    ("ps_mtx_scale_apply", "NL_TS2(f2_0, f2_1, f2_0 * f3, f2_1 * f3);", "NL_TS2(f2_0, f2_1, f2_0 * f3, f2_1 * y);"),
    ("ps_mtx_scale_apply", "!nl_gqr0_floats(c) || ", ""),
    ("ps_mtx_inverse", "c->r[3] = 0;\n        c->f[1] = f1_0; c->p[1] = f1_1;", "c->r[3] = 0;\n        c->f[1] = f1_0; c->p[1] = f1_0;"),
    ("ps_mtx_inverse", "f0_0 = f0_1 = to_single(ppc_fres(f7_0));", "f0_0 = f0_1 = to_single(ppc_fres(f7_1));"),
    ("ps_mtx_inverse", "NL_PS_ST1(f7_0, d + 0x2C);", "NL_PS_ST(f7_0, f7_1, d + 0x2C);"),
    ("ps_mtx_inverse", "c->r[3] = 1;", "c->r[3] = 2;"),
    ("ps_mtx_inverse", "f4_0 = f11_1; f4_1 = f6_1;", "f4_0 = f11_1; f4_1 = f6_0;"),
]


# kirbynw4r: gx_set_dirty_state_v, its pipe bytes through one window test (caught in the window mode,
# WII_NL_PIPE_WINDOW=1: with the window closed both forms are the base row)
_DV = "gx_set_dirty_state_v"
GX_WINDOW_MUTANTS = [
    (_DV, "if ((uintptr_t)end - (uintptr_t)at < bound) return 0;", "if ((uintptr_t)end - (uintptr_t)at < 16) return 0;"),
    (_DV, "#define NL_GX_DIRTY_MAX 768u", "#define NL_GX_DIRTY_MAX 160u"),
    (_DV, "    if (p->w) { __atomic_store_n(&gx_pipe.lin_at, p->w, __ATOMIC_RELAXED); p->w = 0; }", "    p->w = 0;"),
    (_DV, "memcpy(p->w, &s, 4); p->w += 4; }", "memcpy(p->w, &s, 4); p->w += 3; }"),
    (_DV, "if (p->w) *p->w++ = (uint8_t)v; else", "if (p->w) *++p->w = (uint8_t)v; else"),
    (_DV, "    nl_pw_close(p);\n    return 1;\n}\nstatic inline int nl_gx_set_dirty_state(", "    return 1;\n}\nstatic inline int nl_gx_set_dirty_state("),
    (_DV, "const uint32_t s = __builtin_bswap32(v); memcpy(p->w, &s, 4);", "const uint32_t s = v; memcpy(p->w, &s, 4);"),
    (_DV, "    if (__builtin_expect(is_hardware(a), 0)) nl_pw_close(p);", ""),
]
# kirbynw4r: the fused concat (its own way on AArch64 / FMA hosts only: elsewhere it is the scalar row above)
SDK_MUTANTS += [
    ("ps_mtx_concat_v", "l = (float)__builtin_fma((double)bm[4 + j], a1, l);", "l = (float)__builtin_fma((double)bm[4 + j], a2, l);"),
    ("ps_mtx_concat_v", "o[4 * r + 2 + j] = (float)__builtin_fma(j ? u1 : u0, a3, q);", "o[4 * r + 2 + j] = (float)__builtin_fma(j ? u0 : u1, a3, q);"),
    ("ps_mtx_concat_v", "q = (float)__builtin_fma((double)bm[10 + j], a2, q);", "q = __builtin_fma((double)bm[10 + j], a2, q);"),
    ("ps_mtx_concat_v", "    w = w & 0x7f800000u ? w : w & 0x80000000u;\n", ""),
    ("ps_mtx_concat_v", "c->p[14] = o[5]; c->p[15] = o[7];", "c->p[14] = o[5]; c->p[15] = o[6];"),
    ("ps_mtx_concat_v", "|| !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa", "|| !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa"),
    ("ps_mtx_concat_v", "if (!nl_gqr0_floats(c) || !nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa", "if (!nl_range_ok(a, 48) || !nl_range_ok(b, 48) || !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa"),
]
# kirbyyarnnative: bspline2_eval's body (and its helpers above it: the last place each text stands)
# kind 31 (kirbyyarnfull): yarn_subdiv's body against the game's translated recursion and evaluators
SUBDIV_MUTANTS = [(("yarn_subdiv",) + m) for m in (
    ("nl_bs_st(pf + 0x74, lr);", "nl_bs_st(pf + 0x70, lr);"),
    ("nl_bs_st(pf + 0x3C + 0x10 * i, double_to_single_flushed(in->f[i][1]));", "nl_bs_st(pf + 0x3C + 0x10 * i, double_to_single_flushed(in->f[i][0]));"),
    ("double f4 = to_single(ay - by);", "double f4 = to_single(by - ay);"),
    ("if (!(f4 < tol || f4 == tol)) {", "if (!(f4 < tol)) {"),
    ("if (d < 10) goto split;", "if (d < 9) goto split;"),
    ("nl_wr32(B, obj + 0xE4, tv + e4 - 1u);", "nl_wr32(B, obj + 0xE4, tv + e4);"),
    ("r5 = r7 ? r7 + ((r5 + (uint32_t)po[0x11] * (s->span - 3u)) << 2) : 0;", "r5 = r7 ? r7 + ((r5 + (uint32_t)po[0x11] * (s->span - 2u)) << 2) : 0;"),
    ("const uint32_t flags = (((uint32_t)po[0x14] << 8) | po[0x15]) & 2u;", "const uint32_t flags = po[0x15] & 1u;"),
    ("c->f[1] = mid; c->p[1] = kh;", "c->f[1] = sum; c->p[1] = kh;"),
    ("            c->f[2] = w;\n", ""),
    ("if (z == w) {", "if (z != w) {"),
    ("nl_wr32(B, obj + 0xE0, e0 + 1u);", "nl_wr32(B, obj + 0xE0, e0);"),
    ("out[0] = e0b; out[1] = o[1];", "out[0] = e0b - 1u; out[1] = o[1];"),
    ("c->p[28 + i] = ppc_lfs_value(__builtin_bswap32(lo));", "c->p[28 + i] = c->f[28 + i];"),
    ("    if (!nl_gqr0_floats(c)) return 0;\n", ""),
)]
SPLINE_MUTANTS = [(("bspline2_eval",) + m) for m in (
    ("return (float)(-((double)den * (double)sq - (double)two));", "return e;"),                             # no Newton step
    # (the step in float, -(den * sq - two), is no mutant under round-to-nearest: den * sq and 2e lie within a factor
    # of two, the difference is exact, and rounding the product first lands on the result's own grid; it showed only
    # under the directed modes, which the body hands back)
    # (the same step or term with __builtin_fma on the doubles is no mutant: a product of two floats is exact in a
    # double, so fused and unfused round the same sum once; found by this list, 45 of 53 at first)
    ("return (float)((double)num * (double)recip + (double)acc);", "return num * recip + acc;"),             # the term in float
    ("return (float)((double)num * (double)recip + (double)acc);", "return (float)((double)d * (double)value * (double)recip + (double)acc);"),  # d * value not rounded
    ("if (value == 0.0f || d == 0.0f) return acc;", "if (value == 0.0f || d == 0.0f) return 0.0f;"),         # a skipped right term
    ("l1 = tf - km1,", "l1 = tf - k0,"),
    ("r2d = k2 - tf,", "r2d = k1 - tf,"),
    ("r3 = k3 - tf;", "r3 = k2 - tf;"),
    ("const float l0 = tf - k0,", "const float l0 = tf - k1,"),
    ("q2m1 = nl_bs_recip(k2 - km1)", "q2m1 = nl_bs_recip(k2 - k0)"),
    ("const float q10 = nl_bs_recip(k1 - k0);", "const float q10 = nl_bs_recip(k1 - km1);"),
    ("const float n2a = nl_bs_term(zero, n1a, r1, q1m1);", "const float n2a = nl_bs_term(zero, n1a, r1, q10);"),
    ("nl_bs_term(nl_bs_term(zero, n2b, l1, q2m1), n2c, r3, q30)", "nl_bs_term(nl_bs_term(zero, n2c, r3, q30), n2b, l1, q2m1)"),  # right before left
    ("    w3 = nl_bs_term(zero, n2c, l0, q30);", "    w3 = nl_bs_term(zero, n2c, l1, q30);"),
    # a filled weights word (the unpacker's path)
    ("const uint32_t ia = word >> 22,", "const uint32_t ia = word >> 21,"),
    ("ib = (word >> 11) & 0x7ffu,", "ib = (word >> 10) & 0x7ffu,"),
    ("w1 = kb * (float)ib;", "w1 = ka * (float)ib;"),
    ("const float sum = w2 + (w0 + w1);", "const float sum = (w2 + w0) + w1;"),                              # the sum's order
    ("        w3 = one - sum;", "        w3 = sum - one;"),
    ("        if (w3 < zero) w3 = zero;\n", ""),                                                             # a fourth weight below 0.0
    ("        if (nl_rd32(B, km) != 0x43300000u || nl_rd32(B, km + 4) != 0) return 0;\n", ""),               # another int-to-double constant
    ("if (!nl_apart(lo, 0xA8, wp, 4) || ", "if ("),                                                          # the word inside the function's frame
    ("    if (wp && !nl_apart(fr - 0x20u, 0x20, cp, 68)) return 0;\n", ""),                                  # the rows inside the unpacker's frame
    ("        nl_bs_st(pf - 0x20, fr);\n", ""),                                                              # the unpacker's frame
    ("nl_bs_st(pf - 0x14, ia);", "nl_bs_st(pf - 0x14, ib);"),
    ("nl_bs_st(pf - 0x08, 0x43300000u); nl_bs_st(pf - 0x04, ic);", "nl_bs_st(pf - 0x04, ic);"),
    ("const float s3x = s2x + a3x,", "const float s3x = s1x + (a2x + a3x),"),                                # the sum's order
    ("s1y = a0y + a1y;", "s1y = a0y + a2y;"),
    ("nl_bs_ld(pc + 44) * w2;", "nl_bs_ld(pc + 48) * w2;"),
    ("(span - 3u) * 20u;", "(span - 2u) * 20u;"),
    ("((span - 2u) << 2);", "((span - 3u) << 2);"),
    ("f64_as_u64((double)tf) != f64_as_u64(t) || ", ""),                                                     # a t that is no float
    (" || !nl_gqr0_floats(c)) return 0;", ") return 0;"),
    ("    if (!nl_bs_nearest()) return 0;\n", ""),
    ("!nl_apart(fr, 0x88, out, 8) || ", ""),
    ("!nl_apart(fr, 0x88, out, 8) || ", "!nl_apart(fr, 0x80, out, 8) || "),                                  # the return address above the frame
    (" || !nl_apart(fr, 0x88, cp, 68) || !nl_apart(fr, 0x88, kn, 24)) return 0;", " || !nl_apart(fr, 0x88, kn, 24)) return 0;"),
    (" || !nl_apart(fr, 0x88, cp, 68) || !nl_apart(fr, 0x88, kn, 24)) return 0;", " || !nl_apart(fr, 0x88, cp, 68)) return 0;"),
    ("!nl_apart(fr, 0x88, cp, 68)", "!nl_apart(fr, 0x88, cp, 64)"),
    ("!nl_apart(fr, 0x88, kn, 24)", "!nl_apart(fr, 0x88, kn + 4, 20)"),
    # (the 0.0's own guard dropped is nearly no mutant here: the 1.0 lies 12 bytes below it, so the 1.0's guard refuses
    # all but a 0.0 on the back chain, +4 (never stored) or +8 (stored after its last load), and the stack pointer's
    # bits as a float are a denormal the sums swallow; test_wii_nativelib.c places each constant alone)
    (" ||\n        !nl_apart(fr, 0x88, NL_BS_SDA(o0), 4)) return 0;", ") return 0;"),
    ("nl_rd32(B, NL_BS_SDA(z0)) != 0 || ", ""),
    (" || nl_rd32(B, NL_BS_SDA(o0)) != 0x3F800000u) return 0;", ") return 0;"),
    ("if (__builtin_expect(nl_bs_bad(s3x) | nl_bs_bad(s3y), 0)) return 0;", ""),                             # NaN / inf results kept
    # the frame's bytes (dead, compared all the same) and the registers
    ("nl_bs_st(pf, sp);", ""),
    ("nl_bs_st(pf + 0x84, c->lr);", ""),
    ("memcpy(pf + 0x70, &v, 8); }", "}"),
    ("nl_bs_st(pf + 0x78, double_to_single_flushed(c->f[31]));", "nl_bs_st(pf + 0x78, double_to_single(c->f[31]));"),
    ("const uint32_t f31b = double_to_single_flushed(c->p[31]);", "const uint32_t f31b = double_to_single(c->p[31]);"),
    ("for (int i = 0; i < 7; i++) nl_bs_st(pf + 0x54 + 4 * i, c->r[25 + i]);", "for (int i = 0; i < 6; i++) nl_bs_st(pf + 0x54 + 4 * i, c->r[25 + i]);"),
    ("nl_bs_stf(pf + 0x14, w0); nl_bs_stf(pf + 0x10, w1);", "nl_bs_stf(pf + 0x10, w0); nl_bs_stf(pf + 0x14, w1);"),
    ("nl_bs_stf(pf + 0x18, a3x);", "nl_bs_stf(pf + 0x18, a2x);"),
    ("nl_bs_stf(pf + 0x38, s1x);", ""),
    ("nl_bs_stf(pf + 0x48, s3x); nl_bs_stf(pf + 0x4C, s3y);", ""),
    ("c->r[3] = out; c->r[4] = fr + 0x48u;", "c->r[3] = out; c->r[4] = fr + 0x40u;"),
    ("c->r[3] = out; c->r[4] = fr + 0x48u;", "c->r[4] = fr + 0x48u;"),
    ("c->f[1] = x; c->p[1] = x; c->f[2] = x; c->p[2] = x;", "c->f[1] = x; c->p[1] = x; c->f[2] = x;"),
    ("c->f[1] = x; c->p[1] = x; c->f[2] = x; c->p[2] = x;", "c->f[1] = x; c->f[2] = x; c->p[2] = x;"),
    ("c->p[31] = single_to_double(f31b);", ""),
)]
# on a translation with every register in Cpu only (the Yoshi model's dead registers are its own leftovers)
SPLINE_PLAIN_MUTANTS = [(("bspline2_eval",) + m) for m in (
    ("c->r[0] = c->lr; ", ""),
    ("c->r[5] = fr + 0x18u; ", ""),
    ("c->r[11] = fr + 0x70u;", ""),
)]
SDK_HW_GUARD = {("ps_mtx_identity", "!nl_range_ok(m, 48) || "),
                ("ps_mtx_concat_v", "|| !nl_range_ok(ab, 48) || !nl_range_ok(k_unit, 8)) return 0;\n    const uint8_t* const pa")}


def gx_mutant(text, row, old, new):
    """the header with one change: the last place before the row's body ends where `old` stands (its own code, or a
    helper written above it); None when it is not there"""
    start = text.index("static inline int nl_%s(" % row)
    line_end = text.index("\n", start)
    end = line_end if text[start:line_end].rstrip().endswith("}") else text.index("\n}\n", start) + 3
    at = text.rfind(old, 0, end)
    return None if at < 0 else text[:at] + new + text[at + len(old):]


# WII_RECOMP_AX_FX_FAST (kirbyaxframe): the reverb frames its single-precision loop took
F32_HIT = ("static unsigned long f32_hits;\n#define NL_REVERB_F32_HIT() (f32_hits++)\n"
           "static unsigned long fast_hits;\n#define NL_PS_FAST_HIT() (fast_hits++)\n"
           "static unsigned long pw_hits;\n#define NL_PW_TAKEN() (pw_hits++)\n"
           "static unsigned long bs_hits;\n#define NL_BSPLINE_HIT() (bs_hits++)\n"
           "static unsigned long sd_hits;\n#define NL_SUBDIV_HIT() (sd_hits++)\n"
           "static unsigned long sd_delegated;\n#define NL_SUBDIV_AGAIN() (sd_delegated++)\n"
           "#define NL_SD_DEPTH 5  /* (kind 31: the subtrees past 5 host frames go to the row again, often) */\n")  # kirbynw4r: the fused form's own way
PRELUDE = []  # the generated folder's own #define lines (swhd_funcs.h: WII_CPU_MODEL_YOSHI ...), before the headers


def load_gen(gen):
    texts = {}
    PRELUDE[:] = []
    funcs = os.path.join(gen, "swhd_funcs.h")
    if os.path.exists(funcs):
        with open(funcs) as f:
            PRELUDE[:] = [ln for ln in f.read().splitlines() if ln.startswith("#define WII_")]
    for p in sorted(glob.glob(os.path.join(gen, "swhd_code_*.c"))):
        with open(p) as f:
            for m in _FN.finditer(f.read()):
                texts[int(m.group(1)[2:], 16)] = m.group(0)
    return texts


# Functions the translation replaces by nothing (hooks, empty ones) have no text: their words, when a row's shape names
# them, are read from the call the translator left out ("PPC_SET_LR(...); {  }"): blr.
BLR = 0x4E800020


def gen_reader(texts):
    words = {}
    for t in texts.values():
        a, w = nl.text_words(t)
        for k, x in enumerate(w or ()):
            words[a + 4 * k] = x
        for at, word in re.findall(r"PPC_SET_LR\(c, 0x[0-9A-F]{8}u\); \{\s*\} /\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/", t):
            words.setdefault(nl._branch_target(int(at, 16), int(word, 16)), BLR)

    def words_at(addr, n):
        out = [words.get(addr + 4 * k) for k in range(n)]
        return None if None in out else out
    return words_at


def scan(texts):
    words_at = gen_reader(texts)
    return sorted((a, r.name) for a in texts for r in nl.ROWS if r.crc and nl.matches(r, words_at, a))


_CALLS = re.compile(r"\bs_([0-9A-F]{8})\b")


def closure(texts, roots):
    """the game's functions reached from roots by direct calls and jumps"""
    seen, todo = set(), list(roots)
    while todo:
        a = todo.pop()
        if a in seen:
            continue
        seen.add(a)
        if a not in texts:
            raise KeyError("%08X is called but not in GEN_DIR" % a)
        todo += [int(x, 16) for x in _CALLS.findall(texts[a])]
    return sorted(seen)


def gx_fields(r, addr, pv, texts):
    """a gx row's guest data for the test's setup, from its params: r13 tables, r2 constants, the address table and the
    code addresses that may be in it"""
    r13 = [v for k, v in pv.items() if re.fullmatch(r"t\d|t_comp|t_nrm|t_tex|t_filt", k)]
    r2 = [k for k in pv if k.startswith("k_") and k != "k_gx"]
    tab = next((pv[k] for k in ("t_case", "t_size", "t_chan") if k in pv), "0")
    cases = [a for a in sorted(texts) if addr < a < addr + 4 * r.span[0]] if r.span and tab != "0" else []
    return ('.kgx = %s, .tab = %s, .near = %s, .nr13 = %d, .r13 = {%s}, .nr2 = %d, .r2 = {%s}, .dbl = %d, .ncases = %d, .cases = {%s}'
            % (pv.get("k_gx", "0"), tab, pv.get("region_cb", "0"), len(r13), ", ".join(r13) or "0", len(r2),
               ", ".join(pv[k] for k in r2) or "0", r2.index("k_magic") if "k_magic" in r2 else -1, len(cases),
               ", ".join("0x%08Xu" % a for a in cases) or "0")), cases


def build_and_run(texts, rows, rounds, runtime=RUNTIME):
    nl.configure(True, {"WII_RECOMP_NATIVELIB": "1", "WII_RECOMP_NATIVELIB_BATCH": "all"})  # an `over` row's off way: its base row
    out = ["".join(ln + "\n" for ln in PRELUDE) + F32_HIT + '#include "swhd/swhd_glue.h"\n#include "swhd/wii_nativelib.h"\n#include <stddef.h>\n']
    table = []
    out += ["void h_%08X(Cpu* __restrict c);\n" % addr for _, addr in rows]
    words_at = gen_reader(texts)
    values, fields, roots = {}, {}, []
    for row, addr in rows:
        r = nl.BY_NAME[row]
        pv = values[row] = nl.param_values(r, nl.text_words(texts[addr])[1], addr, words_at)
        roots.append(addr)
        if row not in KIND:
            fields[row], cases = gx_fields(r, addr, pv, texts)
            roots += cases + ([int(pv["region_cb"].rstrip("u"), 16)] if "region_cb" in pv else [])
    game = closure(texts, roots)
    out += ["void g_%08X(Cpu* __restrict c);\n" % a for a in game]
    for a in game:  # the game's own functions, translated: g_X
        out.append(_CALLS.sub(r"g_\1", texts[a]) + "\n")
    for row, addr in rows:
        r = nl.BY_NAME[row]
        name = "s_%08X" % addr
        _, words = nl.text_words(texts[addr])
        head = "void %s(Cpu* __restrict c) {\n" % name
        body = nl.body_text(r, addr, head, texts[addr], words, words_at).replace(nl.RUNTIME_INCLUDE, "")
        body = body.replace(head, "void h_%08X(Cpu* __restrict c) {\n" % addr)
        body = body.replace("f_%08X)" % addr, "h_%08X)" % addr).replace("%s)" % name, "h_%08X)" % addr)
        body = re.sub(r"\bf_%08X\b" % addr, "h_%08X" % addr, body)  # a `callee` that is the function itself: the row
        body = re.sub(r"\bf_([0-9A-F]{8})\b", r"g_\1", body)          # other `callee`s: the game's translated functions
        out.append(_CALLS.sub(r"g_\1", body) + "\n")
        pv = values[row]
        sda = ", ".join(pv.get(k, "0") for k in (("z0", "o0", "um", "ua", "ub") if KIND.get(row) == 30 else ("k_zero", "k_one", "k_half", "k_three", "k_none") if KIND.get(row) == 3 else
                                                  ("k_one", "k_k1", "k_k2", "k_magic", "k_zero"))) if row in KIND else "0"
        sd = ", ".join(pv.get(k, "0") for k in ("k_zero", "k_half", "bs_z0", "bs_o0", "bs_um", "bs_ua", "bs_ub"))
        pages = "%s, %s" % (pv.get("stage", "0"), pv.get("table", "0"))
        table.append('{.row = "%s", .base = "%s", .unit = %s, .game = g_%08X, .host = h_%08X, .kind = %d, .id = %d, .sda = {%s}, .sd = {%s}, .pages = {%s}, .bsid = %d, %s}'
                     % (row, r.over or row, pv.get("k_unit", "0"), addr, addr, KIND.get(row, 10), nl.ROW_ID[row], sda, sd, pages,
                        nl.ROW_ID["bspline2_eval"], fields.get(row, ".dbl = -1")))
    out.append("static const struct { const char* row; const char* base; uint32_t unit; void (*game)(Cpu* __restrict); "
               "void (*host)(Cpu* __restrict); int kind; int id; int sda[5]; int kgx; uint32_t tab, near; int nr13, r13[8], "
               "nr2, r2[8], dbl, ncases; uint32_t cases[40]; int sd[7]; uint32_t pages[2]; int bsid; } T[] = {%s};\n" % ",\n".join(table))
    out.append("static const struct { uint32_t at; void (*fn)(Cpu* __restrict); } F[] = {%s};\n"
               % ", ".join("{0x%08Xu, g_%08X}" % (a, a) for a in game))
    out.append("static uint32_t rdl32(uint32_t a) { return rd32s(a); }\n")
    with tempfile.TemporaryDirectory() as d:
        c = os.path.join(d, "t.c")
        with open(c, "w") as f:
            f.write("".join(out) + MAIN)
        if os.environ.get("WII_NL_KEEP"):  # debugging: the test's source (game code: stays on this machine)
            shutil.copy(c, os.environ["WII_NL_KEEP"])
        cc = os.environ.get("CC", "clang")
        extra = os.environ.get("WII_NL_CFLAGS", "").split()  # e.g. -DNL_PS_SCALAR: the bodies' other build
        if os.environ.get("WII_NL_PIPE_WINDOW") == "1":  # the inline pipe, its linear window open / short / closed
            extra += ["-DWII_RECOMP_PIPE_INLINE", "-DNL_CHECK_WINDOW"]
        p = subprocess.run([cc, *FLAGS, *extra, "-I", runtime, "-o", d + "/t", c, "-lm"], capture_output=True, text=True)
        if p.returncode:
            return 2, p.stderr[-3000:]
        p = subprocess.run([d + "/t", str(rounds)], capture_output=True, text=True, timeout=1800)
        return p.returncode, p.stdout + p.stderr[-2000:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("gen")
    ap.add_argument("--profile", default=os.path.join(WII, "..", "..", "configs", "wii-epic-yarn", "native.txt"))
    ap.add_argument("--at", action="append", default=[], help="row=ADDR (instead of the profile)")
    ap.add_argument("--rounds", type=int, default=20000)
    ap.add_argument("--mutants", action="store_true")
    ap.add_argument("--scan", action="store_true")
    ap.add_argument("--bench", action="store_true", help="time per call: translation vs row (an ordinary input)")
    a = ap.parse_args()
    texts = load_gen(a.gen)
    if a.scan:
        for addr, row in scan(texts):
            print("%08X %s" % (addr, row))
        return 0
    want = [(x.split("=")[0], int(x.split("=")[1], 16)) for x in a.at] or \
        [(row, addr) for addr, row in nl.title_rows(a.profile)[0]]
    words_at = gen_reader(texts)
    if any("WII_CPU_MODEL_YOSHI" in ln for ln in PRELUDE):
        other = sorted({row for row, _ in want if KIND.get(row) not in (1, 2, 3, 30, 31)})
        if other:  # their inputs put pointers in the hardware block, which a Yoshi-model translation reaches unchecked
            sys.exit("a Yoshi-model GEN_DIR (swhd_funcs.h): only the ps_* rows are checked on it; check %s on a "
                     "translation without WII_CPU_MODEL=yoshi" % ", ".join(other))
    for row, addr in want:
        if addr not in texts or not nl.matches(nl.BY_NAME[row], words_at, addr):
            sys.exit("%s at %08X: the code in GEN_DIR does not have the row's shape" % (row, addr))
    if a.bench:
        os.environ["WII_NL_BENCH"] = "1"
    rc, out = build_and_run(texts, want, a.rounds)
    print(out, end="")
    if rc or not a.mutants:
        return rc
    header = os.path.join(RUNTIME, "swhd", "wii_nativelib.h")
    text = open(header).read()
    todo = []
    gx_first = text.index("RVL SDK GX: the register packers")
    old_rows = [w for w in want if KIND.get(w[0], 10) < 3 and not nl.BY_NAME[w[0]].over]  # (rows over others: their own lists)
    yoshi = any("WII_CPU_MODEL_YOSHI" in ln for ln in PRELUDE)
    if old_rows:
        for old, new in MUTANTS:
            if yoshi and old == "&& !is_hardware(a);":  # no hardware pointer on a Yoshi-model gen
                print("mutant %-26s %-60r skipped (a hardware guard: no hardware pointer on a Yoshi-model gen)" % ("-", old))
                continue
            at = text.find(old)
            if at < 0 or at > gx_first:
                sys.exit("mutant text not found: %r" % old)
            todo.append((old_rows, old, text[:at] + new + text[at + len(old):]))
    window = os.environ.get("WII_NL_PIPE_WINDOW") == "1"
    for row, old, new in GX_MUTANTS + MEM_MUTANTS + SDK_MUTANTS + SPLINE_MUTANTS + SUBDIV_MUTANTS + ([] if yoshi else SPLINE_PLAIN_MUTANTS) + (GX_WINDOW_MUTANTS if window else []):
        rows = [w for w in want if w[0] == row or (nl.BY_NAME[w[0]].over == row and row.startswith("gx_"))]  # a gx row over another: its body too
        if not rows:
            continue
        if yoshi and (row, old) in SDK_HW_GUARD:
            print("mutant %-26s %-60r skipped (a hardware guard: no hardware pointer on a Yoshi-model gen)" % (row, old[:60]))
            continue
        changed = gx_mutant(text, row, old, new)
        if changed is None:
            sys.exit("mutant text not found: %s: %r" % (row, old))
        todo.append((rows, old, changed))
    caught, per_row = 0, {}
    with tempfile.TemporaryDirectory() as d:
        shutil.copytree(RUNTIME, os.path.join(d, "runtime"), ignore=shutil.ignore_patterns("data", "win"))
        for rows, old, changed in todo:
            with open(os.path.join(d, "runtime", "swhd", "wii_nativelib.h"), "w") as f:
                f.write(changed)
            mrc, out = build_and_run(texts, rows, max(a.rounds // 4, 2000), os.path.join(d, "runtime"))
            starved = "under a quarter of the rounds" in out  # the body was not reached: no difference was seen
            hit = mrc in (1, 5) and not starved  # 1: a difference; 5: a stray access outside the arena (the guard let a bad address through)
            caught += hit
            name = rows[0][0] if len(rows) == 1 else "-"
            k = per_row.setdefault(name, [0, 0])
            k[0] += hit
            k[1] += 1
            print("mutant %-26s %-60r %s" % (name, old[:60], ("caught" if mrc == 1 else "caught (stray access)") if hit else "NOT CAUGHT (%d)" % mrc), flush=True)
    for name, (k, n) in per_row.items():
        print("  %-28s %d of %d" % (name, k, n))
    print("mutants: %d of %d caught" % (caught, len(todo)))
    return 0 if caught == len(todo) else 1


if __name__ == "__main__":
    sys.exit(main())
