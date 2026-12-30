#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(heapidx) Runs the gf_heap_* rows (nativelib.py + runtime/src/yexp/yexp_heapidx.{h,cpp}) against the translation of
the game's heap code, on this machine.

  check_heapidx.py GEN_DIR [--title yoshi] [--seqs N] [--ops M] [--mutants] [--bench]

GEN_DIR: generated code made WITHOUT the library (it must hold the game's own bodies). The four functions come from
titles/<title>/native.txt; each must have its row's shape in GEN_DIR (callees too), else the check stops.

Random sequences on 1-3 heaps (regions of 1 KiB - 512 KiB, start any byte alignment or 4-aligned): init (clear + init),
alloc (sizes 0 .. region, size words that wrap when rounded up, alignments 1 .. 4096), free of a live block, the
program writing random bytes into the data it got (stale headers in alignment pads get overwritten), re-init of a
heap mid-sequence, the game's per-frame count reset (+0x1C / +0x20 saved to +0x24 / +0x28, zeroed), long
fragmented free lists (alloc many, free every other). Every operation runs twice from the same
guest memory: the game's translation, then the row (index on, the full-list verify on); compared: r3 (and r4 for free,
whose callers ignore them, compared anyway) and every byte of the heap objects and regions.

Modes (verify on only in clean-v; the others as shipped, verify off):
  clean-v only rows edit the lists: the index must never disagree (misses, lost allocs, verify differences = 0)
  clean   the same with verify off
  tamper  2 % of the allocs / frees in the row universe call the game's code directly (an editor the index does not
          see): the guest bytes must still be equal (the heap's counters or the window check find the stale index and
          the game's walk is used). Init / clear are always rows (a re-init nobody reports leaves a list whose old
          links are still self-consistent: the index relies on init / clear being rows)
  noslot  a table of 1 heap for 2-3 heaps: the others always take the game's walk (done natively)
  off     YEXP_HEAPIDX off: the rows call the game's copies
  (yoshispikes2) the same with YEXP_HEAPIDX_ALLOC=1 (the alloc made from the index, heapidx::alloc_op):
  alloc-v clean-v with the alloc word: no difference, no miss / lost alloc / verify difference (the alloc verify too:
          the game's walk over the guest list takes the block the array gives), and most allocs made from the index
  alloc   the same with verify off
  alloc-t tamper with the alloc word, counted editors only: an editor that changes the list without counting is
          outside what the alloc index can see ("no earlier block fits" is not local; yexp_heapidx.h)

--mutants: small changes to yexp_heapidx.h must each be caught (bytes / registers differ, or an index check fails in
clean mode). --bench: game free vs row free time on one fragmented heap.

Nothing is stored but the compiled test, in a temporary folder.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_nativelib as cn  # noqa: E402
import nativelib  # noqa: E402

ROOT = os.path.join(HERE, "..", "..")
FAMILY = ("gf_heap_free", "gf_heap_alloc", "gf_heap_init", "gf_heap_clear")

MAIN = r"""
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/mman.h>
#define STACK 0x0F000000u
#define HOBJ 0x0F800000u   /* heap objects, 0x40 apart */
#define REGION 0x10000000u
#define RMAX 0x00080000u   /* per heap */
volatile unsigned char yexp_nl_state[64];
volatile unsigned char yexp_nl_count;
int yexp_nl_on(int row) { return yexp_nl_state[row] == 1; }
void yexp_nl_hit(int row) { (void)row; }
void yexp_hx_test_set(int on, int verify, int stats, int max_heaps);
void yexp_hx_test_totals(uint64_t* out);
void yexp_hx_test_alloc(int on);
void yexp_hx_test_alloc_totals(uint64_t* out);
static uint64_t s_ = 88172645463325252ull;
static uint64_t rnd(void) { s_ ^= s_ << 13; s_ ^= s_ >> 7; s_ ^= s_ << 17; return s_; }
enum { OP_FREE, OP_ALLOC, OP_INIT, OP_CLEAR, OP_SUM, OP_RESET };
static int nheap; static uint32_t hobj[3], hbase[3], hsize[3];
static uint32_t live[3][8192]; static int nlive[3];
static uint32_t span_lo, span_hi;
static uint8_t* pre; static uint8_t* post;
static uint64_t differ, ops, allocs_ok, frees, doubles, unexplained;
static int last_reset[3], after_double[3];
void yexp_hx_test_totals(uint64_t* out);
static int tamper, tamper_uncounted, mode_off;
static void snap(uint8_t* to) { memcpy(to, ppc_ptr(HOBJ), 0x100); memcpy(to + 0x100, ppc_ptr(span_lo), span_hi - span_lo); }
static void unsnap(const uint8_t* from) { memcpy(ppc_ptr(HOBJ), from, 0x100); memcpy(ppc_ptr(span_lo), from + 0x100, span_hi - span_lo); }
/* one operation in both universes; returns the result r3 */
static uint32_t op(int kind, uint32_t a3, uint32_t a4, uint32_t a5) {
    Cpu a, b; memset(&a, 0, sizeof a);
    for (int i = 0; i < 32; i++) a.r[i] = (uint32_t)rnd();
    a.r[1] = STACK; a.r[3] = a3; a.r[4] = a4; a.r[5] = a5; a.preempt = 0;
    b = a;
    /* tamper: the row universe runs the game's code (init / clear: rows always, see heapidx.h); half of those also put
       the heap's alloc / free counts back in both universes (an editor that does not count: only the window check
       can see it) */
    const int tam = tamper && kind <= OP_ALLOC && rnd() % 50 == 0, uncounted = tam && tamper_uncounted && rnd() % 2;
    const uint32_t ca = ld32(a3 + 0x1C), cf = ld32(a3 + 0x20);
    /* a miss or a lost alloc is explained only on the first row free / alloc on a heap after a double count reset */
    int hk = -1; for (int k = 0; k < nheap; k++) if (hobj[k] == a3) hk = k;
    uint64_t tb[8]; if (kind <= OP_ALLOC) yexp_hx_test_totals(tb);
    snap(pre);
    T[kind].game(&a);
    if (uncounted) { st32(a3 + 0x1C, ca); st32(a3 + 0x20, cf); }
    snap(post);
    unsnap(pre);
    if (tam) T[kind].game(&b); else T[kind].host(&b);
    if (kind <= OP_ALLOC) {
        uint64_t ta[8]; yexp_hx_test_totals(ta);
        if (!tam && ta[2] + ta[4] > tb[2] + tb[4] && !(hk >= 0 && after_double[hk])) unexplained++;
        if (hk >= 0) after_double[hk] = 0;
    }
    if (uncounted) { st32(a3 + 0x1C, ca); st32(a3 + 0x20, cf); }
    int ok = a.r[3] == b.r[3] && (kind != OP_FREE || a.r[4] == b.r[4]);
    snap(pre);
    const size_t n = 0x100 + (span_hi - span_lo);
    if (memcmp(pre, post, n)) {
        ok = 0;
        if (differ < 3) for (size_t i = 0; i < n; i++) if (pre[i] != post[i]) {
            printf("  first byte difference at %08X (op %d): game %02X row %02X\n", i < 0x100 ? HOBJ + (uint32_t)i : span_lo + (uint32_t)(i - 0x100), kind, post[i], pre[i]);
            break;
        }
    }
    if (!ok && differ++ < 3) printf("  op %d in %08X %08X %08X: game r3 %08X r4 %08X row r3 %08X r4 %08X\n", kind, a3, a4, a5, a.r[3], a.r[4], b.r[3], b.r[4]);
    if (!ok) unsnap(post);  /* go on from the game's state */
    ops++;
    return a.r[3];
}
static void init_heap(int k) {
    memset(ppc_ptr(hobj[k]), 0, 0x2c);
    op(OP_CLEAR, hobj[k], 0, 0);
    op(OP_INIT, hobj[k], hbase[k], hsize[k]);
    nlive[k] = 0;
}
static uint32_t pick_align(void) {
    static const uint32_t al[] = {1, 2, 4, 4, 4, 8, 16, 16, 32, 64, 128, 256, 4096};
    return al[rnd() % 13];
}
static void do_alloc(int k, uint32_t size) {
    uint32_t p = op(OP_ALLOC, hobj[k], size, pick_align());
    if (p && nlive[k] < 8192) {
        live[k][nlive[k]++] = p;
        allocs_ok++;
        uint32_t n = ((size + 3) & ~3u);
        if (n > 64) n = 64;
        if (rnd() % 2) for (uint32_t i = 0; i < n; i++) st8(p + i, (uint8_t)rnd());
    }
}
static void do_free(int k, int idx) {
    uint32_t p = live[k][idx];
    live[k][idx] = live[k][--nlive[k]];
    op(OP_FREE, hobj[k], p, 0);
    frees++;
}
static uint32_t pick_size(int k) {
    uint32_t m = rnd() % 16;
    if (m < 8) return (uint32_t)(rnd() % 64);
    if (m < 13) return (uint32_t)(rnd() % 1024);
    if (m < 15) return (uint32_t)(rnd() % (hsize[k] + 64));
    return 0xFFFFFFF0u + (uint32_t)(rnd() % 16);  /* rounds up past 2^32 */
}
static void sequence(int nops) {
    nheap = 1 + (int)(rnd() % 3);
    static const uint32_t sz[] = {0x400, 0x2000, 0x10000, 0x80000};
    uint32_t at = REGION;
    for (int k = 0; k < nheap; k++) {
        hobj[k] = HOBJ + 0x40u * (uint32_t)k + (rnd() % 4 == 0 ? 4u : 0u);
        hsize[k] = sz[rnd() % 4] - (uint32_t)(rnd() % 4 == 0 ? rnd() % 64 : 0);
        hbase[k] = at + (rnd() % 3 == 0 ? (uint32_t)(rnd() % 16) : 0u);
        at += RMAX + 0x100;
    }
    span_lo = REGION; span_hi = at;
    memset(ppc_ptr(span_lo), 0xA5, span_hi - span_lo);
    for (int k = 0; k < nheap; k++) { init_heap(k); last_reset[k] = after_double[k] = 0; }
    const int frag = rnd() % 3 == 0;
    for (int i = 0; i < nops; i++) {
        const int k = (int)(rnd() % nheap);
        if (frag && i < nops / 2) {  /* a long fragmented free list: small blocks, then every other one freed */
            last_reset[k] = 0;
            if (i < nops / 4) do_alloc(k, (uint32_t)(rnd() % 48));
            else if (nlive[k] > 1) do_free(k, (int)(rnd() % (nlive[k] / 2 + 1)) * 2 % nlive[k]);
            continue;
        }
        const uint32_t m = (uint32_t)(rnd() % 1000);
        if (m < 3) init_heap(k);
        else if (m < 30) { op(OP_SUM, hobj[k], 0, 0); continue; }  /* the game's free-total walk: clears the "changed" flag */
        else if (m < 45) {  /* the game's count reset (HW: once a frame); a second one with no row operation between
                               leaves nothing to check the counts against: the index is dropped (one miss or lost alloc) */
            doubles += last_reset[k];
            if (last_reset[k]) after_double[k] = 1;
            op(OP_RESET, hobj[k], 0, 0);
            last_reset[k] = 1;
            continue;
        }
        else if (m < 500 && nlive[k]) do_free(k, (int)(rnd() % nlive[k]));
        else do_alloc(k, pick_size(k));
        last_reset[k] = 0;
    }
}
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void bench_alloc(void) {
    /* (yoshispikes2) one 4 MiB heap, 20000 small blocks, every other one freed (10000 free blocks of 16-48 bytes), then
       3000 allocs of 64-127 bytes (none fits a hole: each walks the whole list to the tail): game's alloc vs the row */
    for (int pass = 0; pass < 2; pass++) {
        yexp_hx_test_set(1, 0, 0, 64);
        yexp_hx_test_alloc(pass);
        s_ = 54321;
        const uint32_t base = REGION, size = 0x400000;
        memset(ppc_ptr(HOBJ), 0, 0x2c);
        Cpu c; memset(&c, 0, sizeof c); c.r[1] = STACK;
        c.r[3] = HOBJ; T[OP_CLEAR].game(&c);
        c.r[3] = HOBJ; c.r[4] = base; c.r[5] = size; T[OP_INIT].game(&c);
        static uint32_t p[20000];
        for (int i = 0; i < 20000; i++) { c.r[3] = HOBJ; c.r[4] = 16 + (uint32_t)(rnd() % 32); c.r[5] = 4; T[OP_ALLOC].game(&c); p[i] = c.r[3]; }
        for (int i = 0; i < 20000; i += 2) { c.r[3] = HOBJ; c.r[4] = p[i]; T[OP_FREE].host(&c); }
        uint32_t sum = 0;
        const double t0 = now_s();
        for (int i = 0; i < 3000; i++) { c.r[3] = HOBJ; c.r[4] = 64 + (uint32_t)(rnd() % 64); c.r[5] = 4; (pass ? T[OP_ALLOC].host : T[OP_ALLOC].game)(&c); sum += c.r[3]; }
        const double t1 = now_s();
        printf("bench: %s alloc, 3000 allocs past a list of 10000 free blocks: %.3f ms (%.0f ns per alloc), sum %08X\n",
               pass ? "row (index)" : "game", (t1 - t0) * 1e3, (t1 - t0) * 1e9 / 3000, sum);
    }
}
static void bench(void) {
    /* one 4 MiB heap, 20000 small blocks, every other one freed (10000 free blocks), then free the rest in random
       order: game's free vs the row */
    for (int pass = 0; pass < 2; pass++) {
        yexp_hx_test_set(1, 0, 0, 64);
        s_ = 12345;
        const uint32_t base = REGION, size = 0x400000;
        memset(ppc_ptr(HOBJ), 0, 0x2c);
        Cpu c; memset(&c, 0, sizeof c); c.r[1] = STACK;
        c.r[3] = HOBJ; T[OP_CLEAR].game(&c);
        c.r[3] = HOBJ; c.r[4] = base; c.r[5] = size; T[OP_INIT].game(&c);
        static uint32_t p[20000];
        for (int i = 0; i < 20000; i++) { c.r[3] = HOBJ; c.r[4] = 16 + (uint32_t)(rnd() % 32); c.r[5] = 4; T[OP_ALLOC].host(&c); p[i] = c.r[3]; }
        for (int i = 0; i < 20000; i += 2) { c.r[3] = HOBJ; c.r[4] = p[i]; (pass ? T[OP_FREE].host : T[OP_FREE].game)(&c); }
        uint32_t q[10000];
        for (int i = 0; i < 10000; i++) q[i] = p[2 * i + 1];
        for (int i = 9999; i > 0; i--) { int j = (int)(rnd() % (uint64_t)(i + 1)); uint32_t t = q[i]; q[i] = q[j]; q[j] = t; }
        const double t0 = now_s();
        for (int i = 0; i < 10000; i++) { c.r[3] = HOBJ; c.r[4] = q[i]; (pass ? T[OP_FREE].host : T[OP_FREE].game)(&c); }
        const double t1 = now_s();
        printf("bench: %s free, 10000 frees into a list of up to 10000 free blocks: %.3f ms (%.0f ns per free)\n",
               pass ? "row (index)" : "game", (t1 - t0) * 1e3, (t1 - t0) * 1e9 / 10000);
    }
}
int main(int argc, char** argv) {
    const int seqs = atoi(argv[1]), nops = atoi(argv[2]);
    if (mmap(PPC_MEM_BASE, 0x40000000ull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) return 2;
    pre = malloc(0x100 + 3 * (RMAX + 0x100)); post = malloc(0x100 + 3 * (RMAX + 0x100));
    if (argc > 3 && !strcmp(argv[3], "bench")) {
        for (int i = 0; i < 64; i++) yexp_nl_state[i] = 1;
        bench();
        bench_alloc();
        return 0;
    }
    /* clean-v: verify on (its assertions: the index never disagrees); the others with verify off as shipped (verify marks a
       drifted index stale after every op, which would hide drift that builds up over many ops) */
    static const char* names[] = {"clean-v", "tamper", "noslot", "off", "clean", "alloc-v", "alloc", "alloc-t"};
    int bad = 0;
    for (int mode = 0; mode < 8; mode++) {
        for (int i = 0; i < 64; i++) yexp_nl_state[i] = 1;
        yexp_hx_test_set(mode != 3, mode == 0 || mode == 5, 1, mode == 2 ? 1 : 64);
        yexp_hx_test_alloc(mode >= 5);
        tamper = mode == 1 || mode == 7;
        tamper_uncounted = mode == 1;
        differ = ops = allocs_ok = frees = doubles = unexplained = 0;
        const int n = mode == 0 || mode == 4 || mode == 5 || mode == 6 ? seqs : seqs / 4 + 1;
        for (int s = 0; s < n; s++) sequence(nops);
        uint64_t t[8]; yexp_hx_test_totals(t);
        uint64_t at[3]; yexp_hx_test_alloc_totals(at);
        printf("%-7s %d sequences, %llu ops (%llu allocs, %llu frees): %llu differ; index: walks %llu, misses %llu, "
               "rebuilds %llu, alloc lost %llu, verify differences %llu, no slot %llu, count resets followed %llu (double resets %llu), unexplained misses %llu\n", names[mode], n,
               (unsigned long long)ops, (unsigned long long)allocs_ok, (unsigned long long)frees, (unsigned long long)differ,
               (unsigned long long)t[1], (unsigned long long)t[2], (unsigned long long)t[3], (unsigned long long)t[4],
               (unsigned long long)t[5], (unsigned long long)t[6], (unsigned long long)t[7], (unsigned long long)doubles, (unsigned long long)unexplained);
        if (mode >= 5) printf("        allocs from the index %llu, left to the game's code %llu, alloc verify differences %llu\n",
                              (unsigned long long)at[0], (unsigned long long)at[1], (unsigned long long)at[2]);
        bad |= differ != 0;
        /* (yoshispikes2) the alloc modes: as clean-v / clean / tamper, and the index made most allocs */
        if (mode == 5) bad |= unexplained != 0 || t[1] > t[2] || t[5] != 0 || at[2] != 0 || at[0] < 4 * at[1] || t[7] == 0;
        if (mode == 6) bad |= unexplained != 0 || t[1] > t[2] || at[0] < 4 * at[1] || t[7] == 0;
        if (mode == 7) bad |= t[2] + t[4] == 0 || at[0] == 0;
        if (mode >= 5) continue;
        /* clean: the index never disagrees, except on the first row op after a double count reset; every walk is a miss's */
        if (mode == 0) bad |= unexplained != 0 || t[1] > t[2] || t[5] != 0;
        if (mode == 0 || mode == 4) bad |= t[7] == 0;  /* the count resets were followed */
        if (mode == 1) bad |= t[2] == 0;  /* tamper: the counter or window checks must have found stale indexes */
        if (mode == 4) bad |= unexplained != 0 || t[1] > t[2];
        if (mode == 2) bad |= t[6] == 0;
    }
    return bad;
}
"""

# (text in yexp_heapidx.h, replacement): each must make the check fail
MUTANTS = [
    ("if (h < r7) { S = r7; break; }", "if (h + 0x40 < r7) { S = r7; break; }"),
    ("st8(heap + kChanged, 1);\n        c->r[3] = r3;", "c->r[3] = r3;"),
    ("uint32_t r3 = ms ? 1 : heap, mp = 0;", "uint32_t r3 = ms ? 1 : 0, mp = 0;"),
    ("c->r[4] = hp;", "c->r[4] = h;"),
    ("c->r[4] = T;", "c->r[4] = h;"),
    ("st16(h + kPad, 0);", ""),
    ("const uint32_t h = pad ? h0 - pad : h0;", "const uint32_t h = h0;"),
    ("st32(heap + kFreeCount, ld32(heap + kFreeCount) + 1);", ""),
    ("const bool used_tag = ld8(h0 + kTag) == 0x55;", "const bool used_tag = ld8(h0 + kTag) != 0x55;"),
    ("if (n2) st32(n2 + kPrev, ld32(h0 + kPrev));", ""),
    ("            if (hn) st32(hn + kPrev, h);", ""),
    ("            st32(S + kPrev, h);", ""),
    ("if (a + as + kHdr != b) return 0;", "if (a + as + kHdr + 4 != b) return 0;"),
    ("else if (ms && !mp) ix->v[i] = h;", "else if (ms && !mp) erase_at(*ix, i);"),
    ("else if (ms && mp) erase_at(*ix, i);", ""),
    ("if (use && !m && !insert_at(*ix, ix->n, h)) ix->state = kBad;", ""),
    ("        ix.v[i] = R;  // split", "        erase_at(ix, i);  // split"),
    ("        erase_at(ix, i);  // taken whole", "        ;  // taken whole"),
    # the window's checks are redundant in pairs (a node added or removed behind the index breaks a link on both sides):
    # each mutant drops a pair; one check alone is masked by its partner. "h is an entry" (a double free) is not made.
    # The heap-counter checks are the same kind of second layer: dropping the free-count or the alloc-count compare
    # alone is masked by the window (equivalent here, left out); dropping every check at once must be caught.
    ("inline bool heap_same(Index& ix, uint32_t dfree) {\n", "inline bool heap_same(Index& ix, uint32_t dfree) {\n    if (dfree < 2) return true;\n",
     "    const uint32_t n = ix.n;\n    const uint32_t* v = ix.v;\n", "    const uint32_t n = ix.n;\n    const uint32_t* v = ix.v;\n    if (n < 0xFFFFFFFFu) return !(i < n && v[i] == h);\n"),
    ("if (ld8(P + kTag) != kFreeTag || ld32(P + kNext) != S || ld32(P + kPrev) != PP) return false;\n        if (PP ? ld32(PP + kNext) != P : head != P) return false;", ""),
    ("        if (head != S) return false;", "        (void)head;",
     "if (ld8(S + kTag) != kFreeTag || ld32(S + kPrev) != P || ld32(S + kNext) != SN) return false;", "(void)SN;"),
    ("(std::lower_bound(ix.v, ix.v + ix.n, a) - ix.v)", "(std::lower_bound(ix.v, ix.v + ix.n, a + 0x40) - ix.v)"),
    ("T = S ? 0 : ix->v[ix->n - 1];", "T = S ? 0 : ix->v[0];"),
    ("    ix.allocs++;  // the game's alloc", "    // the game's alloc"),
    # the count reset: not followed (every reset drops the index), followed with a wrong free count
    ("    if (a <= ix.allocs && f <= want_f && ld32", "    if (false && a <= ix.allocs && f <= want_f && ld32"),
    ("        ix.frees = f - dfree;", "        ix.frees = f;"),
    ("        ix.allocs = a;\n", "        ix.allocs = a + 1;\n"),
    # (yoshispikes2) the alloc from the index (alloc modes). Not made: the signed size compare (differs only for
    # alignment 0, whose data pointer is 0: alloc_op leaves those to the game's code) and the window checks of the
    # chosen block (a second layer behind the counts, as the free's)
    ("if (rest >= 0x14) {", "if (rest >= 0x10) {"),
    ("if (s[i] >= rsize && fits(", "if (s[i] > rsize && fits("),
    ("    st16(u + kPad, uint16_t(pad));", ""),
    ("memset(ppc_ptr(zero_at), 0, zero_len);", "memset(ppc_ptr(zero_at), 0, zero_len - (zero_len ? 4 : 0));"),
    ("        ix.s[i] = rest - kHdr;", ""),
    ("            st8(heap + kChanged, 1);\n            st32(heap + kHead, R);", "            st32(heap + kHead, R);"),
    ("        if (rn) st32(rn + kPrev, R);", ""),
    ("    st32(heap + kAllocCount, ld32(heap + kAllocCount) + 1);\n    ix.allocs++;", "    ix.allocs++;"),
    ("        erase_at(ix, i);\n    }\n    const uint32_t u", "    }\n    const uint32_t u"),
    ("    for (uint32_t i = 0; i < n; i++)\n        if (s[i]", "    for (uint32_t i = n ? 1 : 0; i < n; i++)\n        if (s[i]"),
    ("pad = ((data + align - 1) & ~(align - 1)) - data;", "pad = ((data + align) & ~(align - 1)) - data;"),
    ("        taken = bs;", "        taken = need;"),
    ("            st32(ld32(heap + kUsedHead) + kPrev, u);", ""),
    ("            resize(*ix, i ? i - 1 : 0, i);", ""),
    ("        if (use) resize(*ix, ix->n ? ix->n - 1 : 0, ix->n);", ""),
    ("        ix.s[i] = ld32(R + kSize);", ""),
]


def build(texts, rows, mutate=None):
    """the test program in a temporary folder: (dir, path)"""
    src, imports = {}, set()
    todo = ["f_%08X" % a for _, a in rows]
    while todo:
        n = todo.pop()
        if n in src:
            continue
        if n not in texts:
            sys.exit("%s is not in GEN_DIR" % n)
        src[n] = texts[n]
        todo += re.findall(r"\b(f_[0-9A-F]{8})\(c\)", src[n])
        imports |= set(re.findall(r"\b(imp_[A-Za-z0-9_]+)\(c\)", src[n]))
    out = ['#include "ppc.h"\n#include <string.h>\n#include <stdlib.h>\nint g_ppc_trace; void ppc_trace_enter(uint32_t a) {} void ppc_preempt(Cpu* c) {}\n'
           'void ppc_preempt_again(Cpu* c, PpcFunc f) { f(c); }\n'
           'void ppc_keep_failed(Cpu* c, int n, uint32_t fn) { (void)c; (void)n; (void)fn; }\n'
           'extern volatile unsigned char yexp_nl_state[64]; extern volatile unsigned char yexp_nl_count;\n'
           'int yexp_nl_on(int row); void yexp_nl_hit(int row);\n']
    for imp in sorted(imports):
        if imp == "imp_coreinit_OSBlockSet":  # memset(r3, r4 byte, r5)
            out.append("void %s(Cpu* c) { memset(ppc_ptr(c->r[3]), (int)(c->r[4] & 0xFF), c->r[5]); }\n" % imp)
        else:
            out.append("void %s(Cpu* c) { (void)c; abort(); }\n" % imp)
    out += ["void %s(Cpu* __restrict c);\n" % n for n in src]
    out += [t + "\n" for t in src.values()]
    out.append("static void hx_count_reset(Cpu* __restrict c) {  /* the game's count reset: +0x24 / +0x28 = counts, counts = 0 */\n"
               "    const uint32_t h = c->r[3], f = ld32(h + 0x20), a = ld32(h + 0x1C);\n"
               "    st32(h + 0x28, f); st32(h + 0x1C, 0); st32(h + 0x20, 0); st32(h + 0x24, a);\n}\n")
    table = {}
    rows_at = dict(rows)
    for row, a in rows:
        n = "f_%08X" % a
        r = nativelib.BY_NAME[row]
        h = "void %s(Cpu* __restrict c) {\n" % n
        body = nativelib.body_text(r, a, h, src[n]).replace("%s_game" % n, "g%s_game" % n)
        body = body.replace(h, "void h%s(Cpu* __restrict c) {\n" % n, 1)
        out.append(body + "\n")
        table[row] = n
    order = ["gf_heap_free", "gf_heap_alloc", "gf_heap_init", "gf_heap_clear"]  # OP_* order
    total = "f_%08X" % nativelib.branch_target(rows_at["gf_heap_init"] + 4 * 15, cn.words_of(src[table["gf_heap_init"]])[15])
    out.append("static const struct { void (*game)(Cpu* __restrict); void (*host)(Cpu* __restrict); } T[] = {%s, {%s, %s}, "
               "{hx_count_reset, hx_count_reset}};\n" %
               (", ".join("{%s, h%s}" % (table[r], table[r]) for r in order), total, total))
    d = tempfile.mkdtemp(prefix="check_heapidx.")
    ydir = os.path.join(ROOT, "runtime", "src", "yexp")
    for f in ("yexp_heapidx.h", "yexp_heapidx.cpp"):
        shutil.copy(os.path.join(ydir, f), os.path.join(d, f))
    if mutate:
        p = os.path.join(d, "yexp_heapidx.h")
        s = open(p).read()
        for old, new in zip(mutate[0::2], mutate[1::2]):  # (old, new[, old2, new2])
            if old not in s:
                sys.exit("mutant text not found: %r" % (old,))
            s = s.replace(old, new, 1)
        open(p, "w").write(s)
    c = os.path.join(d, "t.c")
    with open(c, "w") as f:
        f.write("".join(out) + MAIN)
    inc = os.path.join(ROOT, "runtime", "include")
    cc, cxx = os.environ.get("CC", "cc"), os.environ.get("CXX", "c++")
    subprocess.check_call([cc, "-O2", "-w", "-I", inc, "-c", "-o", d + "/t.o", c])
    subprocess.check_call([cxx, "-std=c++17", "-O2", "-w", "-I", inc, "-I", d, "-c", "-o", d + "/h.o", d + "/yexp_heapidx.cpp"])
    subprocess.check_call([cxx, "-o", d + "/t", d + "/t.o", d + "/h.o", "-lm"])
    return d, d + "/t"


def run(path, args, timeout):
    try:
        p = subprocess.run([path] + args, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return 124, "timed out after %d s (counts as a difference)\n" % timeout
    return p.returncode, p.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("gen")
    ap.add_argument("--title", default="yoshi")
    ap.add_argument("--seqs", type=int, default=400)
    ap.add_argument("--ops", type=int, default=3000)
    ap.add_argument("--mutants", action="store_true")
    ap.add_argument("--bench", action="store_true")
    a = ap.parse_args()
    texts = cn.load_gen(a.gen)
    words_at = cn.gen_reader(texts)
    rows = []
    for addr, row in nativelib.title_rows(os.path.join(ROOT, "titles", a.title, "native.txt")):
        if not row.startswith("gf_heap_"):
            continue
        if not nativelib.matches(nativelib.BY_NAME[row], words_at, addr):
            sys.exit("%s at %08X: the code in GEN_DIR does not have the row's shape" % (row, addr))
        if row in FAMILY:
            rows.append((row, addr))
    if sorted(r for r, _ in rows) != sorted(FAMILY):
        sys.exit("titles/%s/native.txt lacks some of %s" % (a.title, ", ".join(FAMILY)))
    d, t = build(texts, rows)
    try:
        if a.bench:
            rc, out = run(t, ["0", "0", "bench"], 900)
            print(out, end="")
            return rc
        rc, out = run(t, [str(a.seqs), str(a.ops)], 3600)
        print(out, end="")
    finally:
        shutil.rmtree(d, ignore_errors=True)
    if rc:
        return rc
    if a.mutants:
        caught = 0
        for m in MUTANTS:
            md, mt = build(texts, rows, m)
            try:
                mrc, mout = run(mt, [str(max(a.seqs // 10, 20)), str(a.ops)], 300)
            finally:
                shutil.rmtree(md, ignore_errors=True)
            caught += mrc != 0
            print("mutant %-60r %s" % (m[0][:60], "caught" if mrc else "NOT CAUGHT"))
        print("mutants: %d of %d caught" % (caught, len(MUTANTS)))
        return 0 if caught == len(MUTANTS) else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
