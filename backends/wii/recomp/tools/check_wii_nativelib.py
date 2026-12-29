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
uint32_t hw_read(uint32_t a, int b) { (void)a; (void)b; return 0; }  /* null pointers and indices: writes stay low */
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
static unsigned long hits[64], falls[64];
static int gx_kind;  /* a gx_* row is under test */
int wii_nl_on(int row) { return wii_nl_state[row] == 1; }
void wii_nl_hit(int row) { hits[row]++; }
void wii_nl_fallback(int row) { falls[row]++; }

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
    if (r < 5 && heap > LINES + 64) return LINES + 4 * (uint32_t)(rnd() % ((heap - LINES) / 4));  /* overlapping */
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
            else if (rnd() % 20 == 0) b = buf + 4 * (uint32_t)(rnd() % 0x400);    /* overlapping */
            w32(tabs + 12 * t + 4 * k, b);
            if (b >= BUFS && b < ARENA + ASIZE) for (uint32_t i = 0; i < 96; i++) w32(b + 4 * i, ri());
        }
    w32(ST + 0x138, rnd() % 3 ? 0 : tabs + 12);
    w32(ST + 0x13C, rnd() % 3 ? 0 : tabs + 24);
    c->r[3] = rnd() % 60 ? tabs : 0xCC000000u;
    c->r[4] = rnd() % 80 ? ST : 0xCC008000u;
}
static void prep_mtx(Cpu* c, int kind) {
    memset(ppc_ptr(ARENA), 0, ASIZE);
    uint32_t a = ARENA + 0x100100, b = ARENA + 0x100200, d = ARENA + 0x100300;
    fillf(a, 12); fillf(b, 12); fillf(d, 12);
    switch (rnd() % 8) { case 0: d = a; break; case 1: d = b; break; case 2: d = a + 4 * (uint32_t)(rnd() % 12); break; }
    if (rnd() % 40 == 0) a = 0xCC008000u;
    if (rnd() % 40 == 0) d = 0xCD000000u;
    c->spr[912] = rnd() % 6 ? (rnd() & 1 ? 0 : 0x00030003u) : (uint32_t)rnd();
    c->r[3] = a;
    if (kind == 1) { c->r[4] = b; c->r[5] = d; } else c->r[4] = d;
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
    const char* row = T[t].row;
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
        if (viewport && g->bytes == 4 && h->bytes == 4 && (g->v & 0x7FFFFFFFu) > 0x7F800000u && (h->v & 0x7FFFFFFFu) > 0x7F800000u && g->v != h->v) {
            (*nans)++;
            h->v = g->v;
        }
        if (viewport) viewport--;
        if (g->bytes == 4 && g->v == 0x0005101Au && !strcmp(row, "gx_set_dirty_state")) viewport = 6;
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
static uint32_t cur_asize = ASIZE;
#define IS_FLUSH(t) (!strcmp(T[t].row, "gx_set_dirty_state"))  /* --bench: maps, counts, descriptor, a format, matrices */
typedef void (*Fn)(Cpu* __restrict);
/* Two NaN operands: which payload an operation keeps is the host compiler's choice (it may swap the operands of a
 * commutative + or *), in the translation as much as in a body, so a NaN against a NaN counts as equal (counted). */
static unsigned long nan_pairs;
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
        if (a >= r1 - 0x100 && a < r1) continue;  /* the callee's frame: dead once it returned */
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
    int n = snprintf(m, sizeof m, "FAIL %s round %d: %s touched memory outside the arena (signal %d, window offset 0x%lx)\n",
                     cur_row, cur_round, cur_side == 2 ? "the test's setup" : cur_side ? "the row" : "the game's translation", sig, off);
    write(1, m, (size_t)n);
    _exit(5);
}
static void set_consts(size_t t, int vary) {  /* r2's constants at the row's own displacements: 1.0, two gains, magic, 0.0 */
    const int* d = T[t].sda;
    w32(SDA2 + d[0], 0x3F800000u);
    w32(SDA2 + d[1], vary && rnd() % 4 == 0 ? rf() : 0x3F000000u);
    w32(SDA2 + d[2], vary && rnd() % 4 == 0 ? rf() : 0x3F333333u);
    w32(SDA2 + d[3], 0x43300000u); w32(SDA2 + d[3] + 4, 0x80000000u);
    w32(SDA2 + d[4], vary && rnd() % 8 == 0 ? rf() : 0);
}
int main(int argc, char** argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 20000;
    no_nan = getenv("WII_NL_NO_NAN") && !strcmp(getenv("WII_NL_NO_NAN"), "1");
    if (mmap(GUEST_BASE, 0x40000000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
    /* only the arena and the unit rows' pages are memory: any other access faults (a stray write is not missed) */
    mprotect(GUEST_BASE + (ARENA & 0x3fffffffu), ASIZE, PROT_READ | PROT_WRITE);
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++)
        if (T[t].unit || T[t].tab)
            mprotect(GUEST_BASE + (((T[t].unit | T[t].tab) & 0x3fffffffu) & ~0x3fffu), 0x8000, PROT_READ | PROT_WRITE);
    setvbuf(stdout, NULL, _IONBF, 0);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    int bad = 0;
    if (getenv("WII_NL_BENCH")) {  /* --bench: time per call, the game's translation against the row, on one ordinary input */
        tame = 1;
        for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
            Cpu c; unsigned long f0;
            for (int tries = 0;; tries++) {
                memset(&c, 0, sizeof c); c.r[1] = STACK; c.r[2] = SDA2;
                if (T[t].kind == 0) prep_reverb(&c); else if (T[t].kind >= 10) prep_gx(&c, t); else prep_mtx(&c, T[t].kind);
                c.spr[912] = 0;
                if (T[t].kind < 10) w32(ST + 0x10C, 0);
                if (T[t].kind == 0) set_consts(t, 0);
                if (T[t].unit) { w32(T[t].unit, 0); w32(T[t].unit + 4, 0x3F800000u); }
                Cpu x = c; f0 = falls[T[t].id]; wii_nl_state[T[t].id] = 1; T[t].host(&x);
                if (falls[T[t].id] == f0) break;
                if (tries > 1000) { printf("%s: no input the body takes\n", T[t].row); return 4; }
            }
            int n = T[t].kind == 0 ? 20000 : 2000000;
            /* the first call may have used the input up: made again (tries as above, the generator's state differs) */
            uint32_t first = 0, dirty = IS_FLUSH(t) ? 0x0400041Du : 0;
            wii_nl_count = 0;  /* no counters: as a run without WII_NATIVE_COUNT */
            double best[2] = {1e30, 1e30};
            for (int rep = 0; rep < 5; rep++)
                for (int k = 0; k < 2; k++) {
                    struct timespec a, b; Cpu x = c;
                    clock_gettime(CLOCK_MONOTONIC, &a);
                    for (int i = 0; i < n; i++) {
                        x.r[3] = c.r[3];
                        if (T[t].kind >= 10) {  /* what a call uses up: the arguments, what the next draw must send */
                            for (int r = 4; r <= 10; r++) x.r[r] = c.r[r];
                            for (int r = 1; r <= 3; r++) x.f[r] = c.f[r];
                            w32(GX_STATE, first); w32(GX_STATE + 0x5FC, dirty); wr8s(GX_STATE + 0x5FB, 1);
                        }
                        (k ? T[t].host : T[t].game)(&x);
                    }
                    clock_gettime(CLOCK_MONOTONIC, &b);
                    double ns = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / n;
                    if (ns < best[k]) best[k] = ns;
                }
            printf("bench %s: game's translation %.1f ns/call, row %.1f ns/call (x%.2f)\n", T[t].row, best[0], best[1], best[0] / best[1]);
        }
        return 0;
    }
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
        unsigned long native = 0, pipe = 0;
        gx_kind = T[t].kind >= 10;
        cur_asize = gx_kind ? GX_ASIZE : ASIZE;
        watch_at = GX_STATE; watch_bytes = gx_kind ? 0x1300 : 0;
        for (int round = 0; round < rounds && !bad; round++) {
            Cpu c; memset(&c, 0, sizeof c);
            for (int i = 0; i < 32; i++) { c.r[i] = (uint32_t)rnd(); c.f[i] = single_to_double(rf()); c.p[i] = single_to_double(rf()); c.crb[i] = rnd() & 1; }
            for (int i = 0; i < 1024; i++) c.spr[i] = 0;
            c.lr = (uint32_t)rnd(); c.ctr = (uint32_t)rnd(); c.ca = rnd() & 1; c.so = rnd() & 1; c.ov = rnd() & 1;
            c.r[1] = STACK; c.r[2] = SDA2;
            tame = round & 1; cur_round = round; cur_side = 2;
            if (T[t].kind == 0) prep_reverb(&c); else if (gx_kind) prep_gx(&c, t); else prep_mtx(&c, T[t].kind);
            /* r2's constants: 1.0, two gains, the int-to-double magic, 0.0 (sometimes other values) */
            if (T[t].kind == 0) set_consts(t, 1);
            if (T[t].unit) { w32(T[t].unit, rf()); w32(T[t].unit + 4, rf()); w32(T[t].unit + 8, rf()); w32(T[t].unit + 12, rf()); }
            memcpy(snap, ppc_ptr(ARENA), cur_asize);
            uint8_t unit_snap[16]; if (T[t].unit) memcpy(unit_snap, ppc_ptr(T[t].unit), 16);
            cin = c; cgame = c; cur_row = T[t].row; cur_side = 0; cur_round = round;
            hw_n = 0;
            T[t].game(&cgame);
            hw_game_n = hw_n; memcpy(hw_game, hw_log, sizeof hw_log[0] * (size_t)(hw_n < HW_MAX ? hw_n : HW_MAX)); hw_n = 0;
            memcpy(after_game, ppc_ptr(ARENA), cur_asize);
            memcpy(ppc_ptr(ARENA), snap, cur_asize);
            if (T[t].unit) memcpy(ppc_ptr(T[t].unit), unit_snap, 16);
            Cpu ch = cin;
            wii_nl_state[T[t].id] = round % 97 == 13 ? 2 : 1;   /* now and then the row's word off */
            unsigned long f0 = falls[T[t].id];
            cur_side = 1;
            T[t].host(&ch);
            if (wii_nl_state[T[t].id] == 1 && falls[T[t].id] == f0) native++;
            pipe += (unsigned long)hw_game_n;
            if (gx_kind) { drop_dead(&cgame, &ch, !strcmp(T[t].row, "gx_set_dirty_state")); bad |= compare_hw(T[t].row, round, &nan_pairs); }
            if (bad) break;
            bad |= compare(T[t].row, T[t].kind, round, &cgame, &ch);
        }
        printf("%s: %d rounds, %lu through the native body, %lu handed to the game's code, NaN-against-NaN words %lu, hardware stores compared %lu\n",
               T[t].row, rounds, native, falls[T[t].id], nan_pairs, pipe);
        if (!bad && native * 4 < (unsigned long)rounds) { printf("FAIL %s: under a quarter of the rounds reached the body\n", T[t].row); bad = 1; }
        if (!bad && no_nan && nan_pairs) { printf("FAIL %s: NaN words without NaN inputs\n", T[t].row); bad = 1; }
        nan_pairs = 0;
    }
    printf(bad ? "FAILED\n" : "all equal\n");
    return bad;
}
"""
KIND = {"axfx_reverb_kernel": 0, "ps_mtx_concat": 1, "ps_mtx_copy": 2}  # the gx_* rows: 10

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
    (_D, "wii_pipe_put8(0x61); wii_pipe_put32(v); }", "wii_pipe_put32(v); }"),
    (_D, "wii_pipe_put8(0x61); wii_pipe_put32(v); }", "wii_pipe_put8(0x61); wii_pipe_put32(__builtin_bswap32(v)); }"),
    (_D, "wii_pipe_put8(8); wii_pipe_put8(reg); wii_pipe_put32(v);", "wii_pipe_put8(8); wii_pipe_put32(v); wii_pipe_put8(reg);"),
    (_D, "wii_pipe_put8(0x10); wii_pipe_put32(reg);", "wii_pipe_put8(0x10); wii_pipe_put16(reg);"),
    (_D, "    nl_gx_bp(s);\n    nl_gx_bp(v);", "    nl_gx_bp(v);\n    nl_gx_bp(s);"),
    (_D, "(size >> 10) & 0x3FF, 0, 16, 31", "(size >> 9) & 0x3FF, 0, 16, 31"),
    (_D, "((wrap >> 2) & 3) == 1", "((wrap >> 2) & 3) == 0"),
    (_D, "const uint32_t wrap = rd32(m + 0x584);", "const uint32_t wrap = nl_rd32(B, m + 0x584);"),
    (_D, "if (nl_rd32(B, gx + 0x5E4) == 0xFF) return;", "if (nl_rd32(B, gx + 0x5E4)) return;"),
    (_D, "((counts >> 10) & 15) + 1", "((counts >> 10) & 15)"),
    (_D, "if (i < 4) {", "{"),
    (_D, "& ~0x100u;\n        const uint32_t order", ";\n        const uint32_t order"),
    (_D, "&& (nl_rd32(B, gx + 0x5E8) & (1u << i))", ""),
    (_D, "nl_gx_bp(nl_rd32(B, gx + 0x254));\n        NL_GX_SENT();", "nl_gx_bp(nl_rd32(B, gx + 0x254));"),
    (_D, "nl_rd8(B, gx + 0x525) ? 2 : nl_rd8(B, gx + 0x524) != 0", "nl_rd8(B, gx + 0x524) ? 1 : 2 * (nl_rd8(B, gx + 0x525) != 0)"),
    (_D, "((coords << 3) & ~15u)", "(coords << 3)"),
    (_D, "        } while (left);\n        wii_pipe_put8(0);", "        } while (left);"),
    (_D, "nl_wr8(B, gx + 0x5FB, 0);", ""),
    (_D, "(fmt >> 9) & 1 ? 3 : 1", "(fmt >> 9) & 1 ? 2 : 1"),
    (_D, "s < 16; s += 2", "s < 14; s += 2"),
    (_D, "(dirty & 0x18) && nl_rd16", "(dirty & 0x10) && nl_rd16"),
    (_D, "nl_gx_xf(0x1050 + i, nl_rd32(B, gx + 0xE8 + 4 * i));", "nl_gx_xf(0x1050 + i, nl_rd32(B, gx + 0xE4 + 4 * i));"),
    (_D, "nl_gx_xf(0x1018, a);\n            nl_wr16(B, gx + 2, 1);", "nl_gx_xf(0x1018, a);"),
    (_D, "sy = to_single(minus_h * half)", "sy = to_single(h * half)"),
    (_D, "nl_flush_word(nl_rd32(B, gx + 0x52C + i))", "nl_rd32(B, gx + 0x52C + i)"),
    (_D, "        nl_wr16(B, gx + 2, 1);\n    }\n    nl_wr32(B, gx + 0x5FC, 0);", "    }\n    nl_wr32(B, gx + 0x5FC, 0);"),
    (_D, "    nl_wr32(B, gx + 0x5FC, 0);\n    return 1;", "    return 1;"),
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


def gx_mutant(text, row, old, new):
    """the header with one change: the last place before the row's body ends where `old` stands (its own code, or a
    helper written above it); None when it is not there"""
    start = text.index("static inline int nl_%s(" % row)
    line_end = text.index("\n", start)
    end = line_end if text[start:line_end].rstrip().endswith("}") else text.index("\n}\n", start) + 3
    at = text.rfind(old, 0, end)
    return None if at < 0 else text[:at] + new + text[at + len(old):]


def load_gen(gen):
    texts = {}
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
    out = ['#include "swhd/swhd_glue.h"\n#include "swhd/wii_nativelib.h"\n#include <stddef.h>\n']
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
        out.append(_CALLS.sub(r"g_\1", body) + "\n")
        pv = values[row]
        sda = ", ".join(pv.get(k, "0") for k in ("k_one", "k_k1", "k_k2", "k_magic", "k_zero")) if row in KIND else "0"
        table.append('{.row = "%s", .unit = %s, .game = g_%08X, .host = h_%08X, .kind = %d, .id = %d, .sda = {%s}, %s}'
                     % (row, pv.get("k_unit", "0"), addr, addr, KIND.get(row, 10), nl.ROW_ID[row], sda, fields.get(row, ".dbl = -1")))
    out.append("static const struct { const char* row; uint32_t unit; void (*game)(Cpu* __restrict); "
               "void (*host)(Cpu* __restrict); int kind; int id; int sda[5]; int kgx; uint32_t tab, near; int nr13, r13[8], "
               "nr2, r2[8], dbl, ncases; uint32_t cases[40]; } T[] = {%s};\n" % ",\n".join(table))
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
        p = subprocess.run([cc, *FLAGS, "-I", runtime, "-o", d + "/t", c, "-lm"], capture_output=True, text=True)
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
    old_rows = [w for w in want if w[0] in KIND]
    if old_rows:
        for old, new in MUTANTS:
            at = text.find(old)
            if at < 0 or at > gx_first:
                sys.exit("mutant text not found: %r" % old)
            todo.append((old_rows, old, text[:at] + new + text[at + len(old):]))
    for row, old, new in GX_MUTANTS:
        rows = [w for w in want if w[0] == row]
        if not rows:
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
