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
void hw_write(uint32_t a, uint32_t v, int b) { (void)a; (void)v; (void)b; }
uint64_t guest_time_base(void) { return 0; }
void swhd_poll(Cpu* c) { (void)c; }
void swhd_poll_again(Cpu* c) { (void)c; abort(); }
void swhd_loop_poll(Cpu* c) { (void)c; }
PpcFunc swhd_self;
void ppc_dispatch(Cpu* c) { (void)c; abort(); }
void swhd_icall_miss(Cpu* c, uint32_t t, uint32_t* a, PpcFunc* f) { (void)c; (void)t; (void)a; (void)f; abort(); }
PpcFunc swhd_ijump_miss(Cpu* c, uint32_t* a, PpcFunc* f) { (void)c; (void)a; (void)f; abort(); return 0; }
void ppc_unimplemented(Cpu* c, uint32_t a, uint32_t i) { (void)c; (void)a; (void)i; abort(); }
void ppc_trap(Cpu* c, uint32_t a) { (void)c; (void)a; abort(); }
const SwhdEntry swhd_table[1];
const int swhd_table_count;
volatile unsigned char wii_nl_state[64];
volatile unsigned char wii_nl_count = 1;
static unsigned long hits[64], falls[64];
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
        if (kind == 0 && i == 2) { /* the reverb leaves fctiwz bits (0xFFF80000xxxxxxxx: a NaN as a double) in f2: exact */ }
        else if (dnan(g2.f[i]) && dnan(h2.f[i]) && memcmp(&g2.f[i], &h2.f[i], 8)) { nan_pairs++; h2.f[i] = g2.f[i]; }
        if (dnan(g2.p[i]) && dnan(h2.p[i]) && memcmp(&g2.p[i], &h2.p[i], 8)) { nan_pairs++; h2.p[i] = g2.p[i]; }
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
    for (uint32_t i = 0; i < ASIZE; i += 4) {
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
    if (kind == 2) return 1;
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
        if (T[t].unit) mprotect(GUEST_BASE + ((T[t].unit & 0x3fffffffu) & ~0x3fffu), 0x8000, PROT_READ | PROT_WRITE);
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
                if (T[t].kind == 0) prep_reverb(&c); else prep_mtx(&c, T[t].kind);
                c.spr[912] = 0; w32(ST + 0x10C, 0);
                if (T[t].kind == 0) set_consts(t, 0);
                if (T[t].unit) { w32(T[t].unit, 0); w32(T[t].unit + 4, 0x3F800000u); }
                Cpu x = c; f0 = falls[T[t].id]; wii_nl_state[T[t].id] = 1; T[t].host(&x);
                if (falls[T[t].id] == f0) break;
                if (tries > 1000) { printf("%s: no input the body takes\n", T[t].row); return 4; }
            }
            int n = T[t].kind == 0 ? 20000 : 2000000;
            wii_nl_count = 0;  /* no counters: as a run without WII_NATIVE_COUNT */
            double best[2] = {1e30, 1e30};
            for (int rep = 0; rep < 5; rep++)
                for (int k = 0; k < 2; k++) {
                    struct timespec a, b; Cpu x = c;
                    clock_gettime(CLOCK_MONOTONIC, &a);
                    for (int i = 0; i < n; i++) { x.r[3] = c.r[3]; (k ? T[t].host : T[t].game)(&x); }
                    clock_gettime(CLOCK_MONOTONIC, &b);
                    double ns = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / n;
                    if (ns < best[k]) best[k] = ns;
                }
            printf("bench %s: game's translation %.1f ns/call, row %.1f ns/call (x%.2f)\n", T[t].row, best[0], best[1], best[0] / best[1]);
        }
        return 0;
    }
    for (size_t t = 0; t < sizeof T / sizeof T[0]; t++) {
        unsigned long native = 0;
        for (int round = 0; round < rounds && !bad; round++) {
            Cpu c; memset(&c, 0, sizeof c);
            for (int i = 0; i < 32; i++) { c.r[i] = (uint32_t)rnd(); c.f[i] = single_to_double(rf()); c.p[i] = single_to_double(rf()); c.crb[i] = rnd() & 1; }
            for (int i = 0; i < 1024; i++) c.spr[i] = 0;
            c.lr = (uint32_t)rnd(); c.ctr = (uint32_t)rnd(); c.ca = rnd() & 1; c.so = rnd() & 1; c.ov = rnd() & 1;
            c.r[1] = STACK; c.r[2] = SDA2;
            tame = round & 1; cur_round = round; cur_side = 2;
            if (T[t].kind == 0) prep_reverb(&c); else prep_mtx(&c, T[t].kind);
            /* r2's constants: 1.0, two gains, the int-to-double magic, 0.0 (sometimes other values) */
            if (T[t].kind == 0) set_consts(t, 1);
            if (T[t].unit) { w32(T[t].unit, rf()); w32(T[t].unit + 4, rf()); w32(T[t].unit + 8, rf()); w32(T[t].unit + 12, rf()); }
            memcpy(snap, ppc_ptr(ARENA), ASIZE);
            uint8_t unit_snap[16]; if (T[t].unit) memcpy(unit_snap, ppc_ptr(T[t].unit), 16);
            cin = c; cgame = c; cur_row = T[t].row; cur_side = 0; cur_round = round;
            T[t].game(&cgame);
            memcpy(after_game, ppc_ptr(ARENA), ASIZE);
            memcpy(ppc_ptr(ARENA), snap, ASIZE);
            if (T[t].unit) memcpy(ppc_ptr(T[t].unit), unit_snap, 16);
            Cpu ch = cin;
            wii_nl_state[T[t].id] = round % 97 == 13 ? 2 : 1;   /* now and then the row's word off */
            unsigned long f0 = falls[T[t].id];
            cur_side = 1;
            T[t].host(&ch);
            if (wii_nl_state[T[t].id] == 1 && falls[T[t].id] == f0) native++;
            bad |= compare(T[t].row, T[t].kind, round, &cgame, &ch);
        }
        printf("%s: %d rounds, %lu through the native body, %lu handed to the game's code, NaN-against-NaN words %lu\n",
               T[t].row, rounds, native, falls[T[t].id], nan_pairs);
        if (!bad && native * 4 < (unsigned long)rounds) { printf("FAIL %s: under a quarter of the rounds reached the body\n", T[t].row); bad = 1; }
        if (!bad && no_nan && nan_pairs) { printf("FAIL %s: NaN words without NaN inputs\n", T[t].row); bad = 1; }
        nan_pairs = 0;
    }
    printf(bad ? "FAILED\n" : "all equal\n");
    return bad;
}
"""
KIND = {"axfx_reverb_kernel": 0, "ps_mtx_concat": 1, "ps_mtx_copy": 2}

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


def load_gen(gen):
    texts = {}
    for p in sorted(glob.glob(os.path.join(gen, "swhd_code_*.c"))):
        with open(p) as f:
            for m in _FN.finditer(f.read()):
                texts[int(m.group(1)[2:], 16)] = m.group(0)
    return texts


def gen_reader(texts):
    def words_at(addr, n):
        t = texts.get(addr)
        if t is None:
            return None
        _, w = nl.text_words(t)
        return w[:n] if w and len(w) >= n else None
    return words_at


def scan(texts):
    words_at = gen_reader(texts)
    return sorted((a, r.name) for a in texts for r in nl.ROWS if r.crc and nl.matches(r, words_at, a))


def build_and_run(texts, rows, rounds, runtime=RUNTIME):
    out = ['#include "swhd/swhd_glue.h"\n#include "swhd/wii_nativelib.h"\n#include <stddef.h>\n']
    table = []
    out += ["void h_%08X(Cpu* __restrict c);\n" % addr for _, addr in rows]
    for row, addr in rows:
        r = nl.BY_NAME[row]
        game = texts[addr]
        _, words = nl.text_words(game)
        name = "s_%08X" % addr
        out.append(game.replace("void %s(" % name, "void g_%08X(" % addr, 1).replace(
            "PPC_ENTER_FN(0x%08Xu, %s)" % (addr, name), "PPC_ENTER_FN(0x%08Xu, g_%08X)" % (addr, addr)) + "\n")
        head = "void %s(Cpu* __restrict c) {\n" % name
        body = nl.body_text(r, addr, head, game, words).replace(nl.RUNTIME_INCLUDE, "")
        body = body.replace(head, "void h_%08X(Cpu* __restrict c) {\n" % addr)
        body = body.replace("f_%08X)" % addr, "h_%08X)" % addr).replace("%s)" % name, "h_%08X)" % addr)
        out.append(body + "\n")
        pv = nl.param_values(r, words)
        unit = pv.get("k_unit", "0")
        sda = ", ".join(pv.get(k, "0") for k in ("k_one", "k_k1", "k_k2", "k_magic", "k_zero"))  # r2 displacements
        table.append('{"%s", %s, g_%08X, h_%08X, %d, %d, {%s}}' % (row, unit, addr, addr, KIND[row], nl.ROW_ID[row], sda))
    out.append("static const struct { const char* row; uint32_t unit; void (*game)(Cpu* __restrict); "
               "void (*host)(Cpu* __restrict); int kind; int id; int sda[5]; } T[] = {%s};\n" % ", ".join(table))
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
    caught = 0
    with tempfile.TemporaryDirectory() as d:
        shutil.copytree(RUNTIME, os.path.join(d, "runtime"), ignore=shutil.ignore_patterns("data", "win"))
        for old, new in MUTANTS:
            if old not in text:
                sys.exit("mutant text not found: %r" % old)
            with open(os.path.join(d, "runtime", "swhd", "wii_nativelib.h"), "w") as f:
                f.write(text.replace(old, new, 1))
            mrc, _ = build_and_run(texts, want, max(a.rounds // 4, 2000), os.path.join(d, "runtime"))
            hit = mrc in (1, 5)  # 1: a difference; 5: a stray access outside the arena (the guard let a bad address through)
            caught += hit
            print("mutant %-60r %s" % (old[:60], ("caught" if mrc == 1 else "caught (stray access)") if hit else "NOT CAUGHT (%d)" % mrc))
    print("mutants: %d of %d caught" % (caught, len(MUTANTS)))
    return 0 if caught == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
