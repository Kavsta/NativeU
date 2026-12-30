# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""WII_SWHD_FIFO_FAST=1 (recomp/translate/fifofast.py, runtime/swhd/swhd_ppc.h): stores to the write-gather port inline.

- The pass on text: runs (one base, plain values, no label between), single stores, what is never touched (unchecked
  and stack accessors, 8-byte and paired-single stores, values with calls in a run).
- The helpers against the original accessors (C, random): synthetic store sequences of every width (st8, st16,
  st32, stf32 with NaNs and denormals, plus st64 / stf64 and stores to other hardware and to memory between),
  written as the translator writes them, once as they are and once after the pass, run from the same random states
  of cpu.h's inline pipe (linear window closed / short / long, the burst on or off and part full, EFB pokes waiting;
  hw_write reopens the window): ring bytes, lin_at / lin_end, burst, hw_write calls and memory must be the same.
- Whole programs (SWHD's translator, the Yoshi model and the default one): translated with the word, run state by
  state against emit.py's form in the differential driver's pipe-window mode (SWHD_PIPE_WINDOW): the same pipe bytes.
  The word off gives the same files as before (the pass is the only difference: off text + pass == on text).
- Mutants: the pass (room, base, any) and the helpers (range, swap, advance, room, float conversion): each fails.
Everything is synthetic: nothing comes from a disc.
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
WII = HERE.parent
RUNTIME = WII / "recomp/runtime"
TRANSLATE = WII / "recomp/translate"
sys.path.insert(0, str(TRANSLATE))
sys.path.insert(0, str(HERE))

import fifofast  # noqa: E402
import test_recomp_swhd as swhd_tests  # noqa: E402
import test_recomp_yoshicpu as ytests  # noqa: E402

SWHD = swhd_tests.SWHD
FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off"]


def counts():
    return {"runs": 0, "run_stores": 0, "run_bytes": 0, "single": 0}


class TransformTest(unittest.TestCase):
    def test_run_of_ea_lines(self):
        text = ("    { uint32_t ea = r3 + 0xFFFF8000u; st32(ea, fw2); } /* 802469CC: D0438000 */\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; stf32(ea, f31_0); } /* 802469D0: D3E38000 */\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; st32(ea, f32_as_u32((float)f0_0)); } /* 802469D4: D0038000 */\n")
        c = counts()
        out = fifofast.transform(text, c)
        self.assertEqual(c, {"runs": 1, "run_stores": 3, "run_bytes": 12, "single": 0})
        self.assertIn("swhd_fifo_room(r3 + 0xFFFF8000u, 12u)", out)
        self.assertIn("swhd_fifo_put32(fq_ + 0, fw2); swhd_fifo_putf32(fq_ + 4, f31_0); "
                      "swhd_fifo_put32(fq_ + 8, f32_as_u32((float)f0_0)); swhd_fifo_done(fq_ + 12);", out)
        self.assertIn(text, out)  # the original lines, unchanged, are the other branch

    def test_run_of_direct_lines_all_widths(self):
        text = ("    st8(r4 + 0xFFFF8000u, r3); /* 803D213C: 98648000 */\n"
                "    st16(r4 + 0xFFFF8000u, r5); /* 803D2140: B0A48000 */\n"
                "    st32(c->r[4] + 0xFFFF8000u, r0); /* 803D2144: 90048000 */\n")
        c = counts()
        out = fifofast.transform(text, c)
        self.assertEqual(c["runs"], 1)
        self.assertEqual(c["run_stores"], 2)  # c->r[4] is another base: alone
        self.assertIn("swhd_fifo_room(r4 + 0xFFFF8000u, 3u)", out)
        self.assertIn("swhd_fifo_put8(fq_ + 0, r3); swhd_fifo_put16(fq_ + 1, r5); swhd_fifo_done(fq_ + 3);", out)
        self.assertIn("swhd_fifo_st32(c->r[4] + 0xFFFF8000u, r0);", out)

    def test_breaks_and_untouched(self):
        text = ("    { uint32_t ea = r3 + 0xFFFF8000u; st32(ea, fw2); } /* 80000000: 00000000 */\n"
                "L_80000004: ;\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; st32(ea, ld32(r5)); } /* 80000004: 00000000 */\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; st32(ea, ea); } /* 80000008: 00000000 */\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; stf64(ea, f1_0); } /* 8000000C: 00000000 */\n"
                "    { uint32_t ea = r3 + 0xFFFF8000u; yst32(ea, r5); } /* 80000010: 00000000 */\n"
                "    st32s(PPC_SP + 0xFFFF8000u, r5); /* 80000014: 00000000 */\n"
                "    { uint32_t ea = r5 + 0x00000000u; psq_store_l(c, f5_0, f5_1, ea, 0, 0); } /* 80000018: 00000000 */\n"
                "    st32(r3 + 0x00008000u, r5); /* 8000001C: 00000000 */\n"
                "    st64(r3 + 0xFFFF8000u, x); /* 80000020: 00000000 */\n")
        c = counts()
        out = fifofast.transform(text, c)
        self.assertEqual(c["runs"], 0, out)
        self.assertEqual(c["single"], 3, out)  # fw2 (a label after it), ld32 value, `ea` as value
        for kept in ("stf64(ea, f1_0)", "yst32(ea, r5)", "st32s(PPC_SP", "psq_store_l(c, f5_0", "st32(r3 + 0x00008000u",
                     "st64(r3 + 0xFFFF8000u"):
            self.assertIn(kept, out)
            self.assertNotIn("swhd_fifo_" + kept, out)

    def test_inside_a_longer_line(self):
        text = ("    PPC_SET_LR(c, 1u); { r4 = 0u + 0xCC010000u; st8(r4 + 0xFFFF8000u, r0); r5 = r4 + 0xFFFF8000u; "
                "st32(r4 + 0xFFFF8000u, r0); { uint32_t ea = r4 + 0xFFFF8000u; stf32(ea, f1_0); } yst32(r4 + 0xFFFF8000u, r6); } /* 1: 2 */\n")
        c = counts()
        out = fifofast.transform(text, c)
        self.assertEqual(c, {"runs": 0, "run_stores": 0, "run_bytes": 0, "single": 3})
        self.assertIn("swhd_fifo_st8(r4 + 0xFFFF8000u, r0)", out)
        self.assertIn("swhd_fifo_st32(r4 + 0xFFFF8000u, r0)", out)
        self.assertIn("swhd_fifo_stf32(ea, f1_0)", out)
        self.assertIn(" yst32(r4 + 0xFFFF8000u, r6)", out)

    def test_word(self):
        os.environ.pop("WII_SWHD_FIFO_FAST", None)
        self.assertFalse(fifofast.active())
        os.environ["WII_SWHD_FIFO_FAST"] = "1"
        try:
            self.assertTrue(fifofast.active())
        finally:
            os.environ.pop("WII_SWHD_FIFO_FAST")


# ---- the helpers against the original accessors, on text written as the translator writes it ----

HARNESS = r'''
#include "swhd/swhd_ppc.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
Cpu cpu; int interrupt_budget; GxPipe gx_pipe; int gx_efb_pokes_waiting;
static uint8_t ring_bytes[2048];
static uint64_t hw_digest; static long hw_writes, hw_pipe;
uint32_t hw_read(uint32_t a, int b) { return a * 2654435761u >> (32 - 8 * b); }
void hw_write(uint32_t a, uint32_t v, int b) {
  hw_digest = hw_digest * 31 + a * 13 + v * 3 + (uint32_t)b; hw_writes++;
  hw_digest = hw_digest * 31 + (uint64_t)(gx_pipe.lin_at ? gx_pipe.lin_at - ring_bytes + 1 : 0) * 17 +
              (uint64_t)(gx_pipe.lin_end ? gx_pipe.lin_end - ring_bytes + 1 : 0) * 5 + gx_pipe.used;
  if (a - 0xcc008000u < 0x1000u) { hw_pipe++; if (gx_pipe.lin_at && gx_pipe.lin_end + 8 <= ring_bytes + sizeof ring_bytes) gx_pipe.lin_end += 8; }
}
void poll_interrupts(void) {}
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
#define MEM 0x80100000u
typedef struct { uint32_t r[8]; double f[8]; uint32_t fw[8]; } Regs;
static void seq_off(const Regs* q);
static void seq_on(const Regs* q);
typedef struct { uint8_t ring[sizeof ring_bytes]; GxPipe pipe; int pokes; uint64_t hw; uint8_t mem[256]; } State;
static void save(State* s) { memcpy(s->ring, ring_bytes, sizeof ring_bytes); s->pipe = gx_pipe; s->pokes = gx_efb_pokes_waiting; s->hw = hw_digest; memcpy(s->mem, flat(MEM), 256); }
static void load(const State* s) { memcpy(ring_bytes, s->ring, sizeof ring_bytes); gx_pipe = s->pipe; gx_efb_pokes_waiting = s->pokes; hw_digest = s->hw; memcpy(flat(MEM), s->mem, 256); }
static double odd_double(void) {
  static const uint64_t specials[] = {0x7ff4000000000001ull, 0x7ff8000000000000ull, 0xfff0000000000000ull, 0x0000000000000001ull,
                                       0x3810000000000000ull, 0x36a0000000000000ull, 0x47efffffe0000000ull, 0x8000000000000000ull};
  uint64_t v = next();
  if (v % 3 == 0) { uint64_t b = specials[(v >> 8) % 8]; double d; memcpy(&d, &b, 8); return d; }
  return (double)(int64_t)(v >> 20) / 4096.0;
}
int main(int argc, char** argv) {
  int states = argc > 1 ? atoi(argv[1]) : 20000;
  if (mmap(GUEST_BASE, 0x40000000, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) != GUEST_BASE) return 3;
  if (mprotect(flat(MEM), 0x1000, PROT_READ | PROT_WRITE)) return 3;
  State start, off; long fast_bytes = 0, fallback_states = 0, closed = 0;
  for (int s = 0; s < states; s++) {
    Regs q;
    for (int i = 0; i < 8; i++) { q.r[i] = (uint32_t)next(); q.f[i] = odd_double(); uint64_t b; memcpy(&b, &q.f[i], 8); q.fw[i] = (uint32_t)(b >> 29); }
    for (unsigned i = 0; i < sizeof ring_bytes; i++) ring_bytes[i] = (uint8_t)next();
    for (int i = 0; i < 256; i++) flat(MEM)[i] = (uint8_t)next();
    memset(&gx_pipe, 0, sizeof gx_pipe);
    uint64_t w = next();
    if (w % 6) { gx_pipe.lin_at = ring_bytes + (w >> 8) % 64; gx_pipe.lin_end = gx_pipe.lin_at + ((w >> 16) % 4 ? (w >> 20) % 72 : (w >> 20) % 1200); }
    else closed++;
    gx_pipe.on = (w >> 32) & 1; gx_pipe.used = (uint32_t)(w >> 40) % 33;
    for (int i = 0; i < 32; i++) gx_pipe.bytes[i] = (uint8_t)next();
    gx_efb_pokes_waiting = (w >> 48) % 7 == 0;
    hw_digest = 0;
    save(&start);
    seq_off(&q);
    save(&off);
    load(&start);
    long before = hw_writes;
    seq_on(&q);
    State on; save(&on);
    if (memcmp(off.ring, on.ring, sizeof on.ring) || off.pipe.lin_at != on.pipe.lin_at || off.pipe.lin_end != on.pipe.lin_end ||
        off.pipe.used != on.pipe.used || memcmp(off.pipe.bytes, on.pipe.bytes, 32) || off.hw != on.hw || memcmp(off.mem, on.mem, 256)) {
      printf("FAIL state %d: ring %d window %ld/%ld vs %ld/%ld burst %u vs %u hw %d mem %d\n", s, memcmp(off.ring, on.ring, sizeof on.ring) != 0,
             off.pipe.lin_at ? (long)(off.pipe.lin_at - ring_bytes) : -1L, off.pipe.lin_end ? (long)(off.pipe.lin_end - ring_bytes) : -1L,
             on.pipe.lin_at ? (long)(on.pipe.lin_at - ring_bytes) : -1L, on.pipe.lin_end ? (long)(on.pipe.lin_end - ring_bytes) : -1L,
             off.pipe.used, on.pipe.used, off.hw != on.hw, memcmp(off.mem, on.mem, 256) != 0);
      return 1;
    }
    if (on.pipe.lin_at) fast_bytes += on.pipe.lin_at - start.pipe.lin_at;
    if (hw_writes != before) fallback_states++;
  }
  printf("OK states %d, window bytes %ld, states with hw_write %ld, closed %ld\n", states, fast_bytes, fallback_states, closed);
  return 0;
}
'''


def store_line(op, base, value, address):
    """A store as SWHD's translator writes it (the ea form or the direct form, chosen by the address's low bit)."""
    if address & 4:
        return "    { uint32_t ea = %s + 0xFFFF8000u; %s(ea, %s); } /* %08X: 00000000 */\n" % (base, op, value, address)
    return "    %s(%s + 0xFFFF8000u, %s); /* %08X: 00000000 */\n" % (op, base, value, address)


def sequence(seed):
    """A function body: stores of every width to the port (base p, = 0xCC010000), runs and single ones, with stores
    to memory and other hardware, 8-byte stores to the port and a base that is not the port in between."""
    rnd = random.Random(seed)
    lines, address = [], 0x80001000
    values = {"st8": ["(uint8_t)r%d", "r%d"], "st16": ["(uint16_t)r%d", "r%d"],
              "st32": ["r%d", "fw%d", "f32_as_u32((float)f%d)"], "stf32": ["f%d"]}
    for _ in range(60):
        address += 4
        kind = rnd.random()
        if kind < 0.7:
            op = rnd.choice(["st8", "st16", "st32", "st32", "stf32", "stf32"])
            value = rnd.choice(values[op]) % rnd.randrange(8)
            lines.append(store_line(op, rnd.choice(["p", "p", "p", "p", "m"]), value, address))
        elif kind < 0.78:
            lines.append("    st32(0xCC003000u + %du, r%d); /* %08X: 00000000 */\n" % (rnd.randrange(4) * 4, rnd.randrange(8), address))
        elif kind < 0.86:
            lines.append("    st32(0x%08Xu, r%d); /* %08X: 00000000 */\n" % (0x80100000 + rnd.randrange(60) * 4, rnd.randrange(8), address))
        elif kind < 0.9:
            lines.append("    { uint32_t ea = p + 0xFFFF8000u; stf64(ea, f%d); } /* %08X: 00000000 */\n" % (rnd.randrange(8), address))
        elif kind < 0.95:
            lines.append("L_%08X: ;\n" % address)
        else:
            lines.append("    { uint32_t ea = n + 0xFFFF8000u; st32(ea, r%d); } /* %08X: 00000000 */\n" % (rnd.randrange(8), address))
    return "".join(lines)


def helpers_source(seed, check=False):
    body = sequence(seed)
    c = counts()
    if check:
        os.environ["WII_FIFO_FAST_CHECK"] = "1"
    try:
        fast = fifofast.transform(body, c)
    finally:
        os.environ.pop("WII_FIFO_FAST_CHECK", None)
    prologue = ("  uint32_t p = 0xCC010000u, m = 0x80108000u + (q->r[7] & 0x7cu), n = 0xCC011000u; (void)p; (void)m; (void)n;\n"
                "  (void)c;\n" + "".join("  uint32_t r%d = q->r[%d], fw%d = q->fw[%d]; double f%d = q->f[%d];\n" % (i, i, i, i, i, i)
                                          for i in range(8)))
    src = "#define WII_SWHD_FIFO_FAST 1\n" + ("#define WII_SWHD_FIFO_CHECK 1\n" if check else "") + HARNESS
    src += "static void seq_off(const Regs* q) { Cpu* c = &cpu;\n" + prologue + body + "  return; }\n"
    src += "static void seq_on(const Regs* q) { Cpu* c = &cpu;\n" + prologue + fast + "  return; }\n"
    return src, c


class HelpersTest(unittest.TestCase):
    """Off text vs on text, same states: the pipe, hw_write calls and memory the same."""

    def build_and_run(self, folder, seed, runtime=RUNTIME, extra=(), states=20000, check=False):
        src, c = helpers_source(seed, check)
        path = Path(folder) / ("h%d.c" % seed)
        path.write_text(src)
        exe = Path(folder) / ("h%d" % seed)
        r = subprocess.run(["clang", str(path), *FLAGS, f"-I{runtime}", "-DWII_RECOMP_PIPE_INLINE", "-DWII_SWHD_MEM_INLINE",
                            *extra, "-o", str(exe), "-lm"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        return subprocess.run([str(exe), str(states)], capture_output=True, text=True, timeout=120), c

    def test_same_pipe_and_hardware(self):
        with tempfile.TemporaryDirectory() as folder:
            total = counts()
            for seed in range(6):
                r, c = self.build_and_run(folder, seed)
                self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])
                for k in total:
                    total[k] += c[k]
                window = int(re.search(r"window bytes (\d+)", r.stdout).group(1))
                self.assertGreater(window, 0, r.stdout)
            self.assertGreater(total["runs"], 10, total)
            self.assertGreater(total["single"], 10, total)

    def test_check_form(self):
        # the dev check form: the game's path is the word-off one (same state), every fast run compared, none differ;
        # with the byte swap left out of put32 (a mutant) the check reports it while the state stays the off one
        with tempfile.TemporaryDirectory() as folder:
            r, _ = self.build_and_run(folder, 1, check=True, states=5000)
            self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])
            self.assertNotIn("DIFFER", r.stderr)
            runtime = Path(folder) / "runtime"
            shutil.copytree(RUNTIME, runtime, ignore=shutil.ignore_patterns("*.o", "__pycache__"))
            header = runtime / "swhd/swhd_ppc.h"
            old, new = self.HELPER_MUTANTS["swap"]
            header.write_text(header.read_text().replace(old, new))
            r, _ = self.build_and_run(folder, 1, runtime=runtime, check=True, states=5000)
            self.assertEqual(r.returncode, 0, r.stdout[-2000:])
            self.assertIn("fifo-check DIFFER", r.stderr)

    def test_default_accessors(self):
        # swhd_ppc.h without WII_SWHD_MEM_INLINE (st32 = cpu.h's wr32): the same
        with tempfile.TemporaryDirectory() as folder:
            src, _ = helpers_source(7)
            path = Path(folder) / "d.c"
            path.write_text(src)
            r = subprocess.run(["clang", str(path), *FLAGS, f"-I{RUNTIME}", "-DWII_RECOMP_PIPE_INLINE", "-o",
                                str(Path(folder) / "d"), "-lm"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            h = subprocess.run([str(Path(folder) / "d"), "20000"], capture_output=True, text=True, timeout=120)
            self.assertEqual(h.returncode, 0, h.stdout[-2000:])

    def test_without_inline_pipe_never_fast(self):
        # no WII_RECOMP_PIPE_INLINE: swhd_fifo_room is 0, every store the original path (all through hw_write)
        with tempfile.TemporaryDirectory() as folder:
            src, _ = helpers_source(3)
            path = Path(folder) / "n.c"
            path.write_text(src)
            r = subprocess.run(["clang", str(path), *FLAGS, f"-I{RUNTIME}", "-o", str(Path(folder) / "n"), "-lm"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr[-3000:])
            h = subprocess.run([str(Path(folder) / "n"), "5000"], capture_output=True, text=True, timeout=120)
            self.assertEqual(h.returncode, 0, h.stdout[-2000:])
            self.assertIn("window bytes 0,", h.stdout)

    # helper mutants: a copy of the runtime with swhd_ppc.h changed
    HELPER_MUTANTS = {
        "range": ("ea - 0xcc008000u < 0x1000u, 1)", "ea - 0xcc008000u < 0x2000u, 1)"),
        "swap": ("uint32_t s = __builtin_bswap32(v); memcpy(p, &s, 4); }", "memcpy(p, &v, 4); }"),
        "swap16": ("uint16_t s = __builtin_bswap16(v); memcpy(p, &s, 2); }", "memcpy(p, &v, 2); }"),
        "advance": ("swhd_fifo_done(p + n); } else slow(ea, v);", "swhd_fifo_done(p); } else slow(ea, v);"),
        "room": ("(uintptr_t)end - (uintptr_t)at >= (uintptr_t)n;", "(uintptr_t)end - (uintptr_t)at + 1 >= (uintptr_t)n;"),
        "float": ("swhd_fifo_put32(p, ppc_stfs_bits(d)); }", "swhd_fifo_put32(p, f32_as_u32((float)d)); }"),
    }

    def test_helper_mutants(self):
        for name, (old, new) in self.HELPER_MUTANTS.items():
            with self.subTest(mutant=name), tempfile.TemporaryDirectory() as folder:
                runtime = Path(folder) / "runtime"
                shutil.copytree(RUNTIME, runtime, ignore=shutil.ignore_patterns("*.o", "__pycache__"))
                header = runtime / "swhd/swhd_ppc.h"
                text = header.read_text()
                self.assertEqual(text.count(old), 1, name)
                header.write_text(text.replace(old, new))
                caught = False
                for seed in range(4):
                    r, _ = self.build_and_run(folder, seed, runtime=runtime, states=20000)
                    if r.returncode != 0:
                        caught = True
                        break
                self.assertTrue(caught, "helper mutant %s went unnoticed" % name)

    def test_pass_mutants(self):
        for mutant in ("room", "base", "any"):
            with self.subTest(mutant=mutant), tempfile.TemporaryDirectory() as folder:
                fifofast.MUTANT = mutant
                try:
                    caught = False
                    for seed in range(8):
                        r, _ = self.build_and_run(folder, seed)
                        if r.returncode != 0:
                            caught = True
                            break
                finally:
                    fifofast.MUTANT = ""
                if mutant == "any":
                    caught = caught or self.any_mutant_text()
                self.assertTrue(caught, "pass mutant %s went unnoticed" % mutant)

    def any_mutant_text(self):
        # values a run must not reorder (a load from memory the run's own stores may change): the mutant joins them
        fifofast.MUTANT = "any"
        try:
            out = fifofast.transform("    st32(p + 0xFFFF8000u, ld32(0x80100000u)); /* 80000000: 00000000 */\n"
                                     "    st32(p + 0xFFFF8000u, r3); /* 80000004: 00000000 */\n", counts())
        finally:
            fifofast.MUTANT = ""
        return "swhd_fifo_put32(fq_ + 0, ld32(0x80100000u))" in out


# ---- whole programs through SWHD's translator ----

def fifo_programs():
    lis, dform, mr = ytests.lis, ytests.dform, ytests.mr
    STW, STB, STH, STFS, STFD, LWZ = 36, 38, 44, 52, 54, 32

    def fifo_runs(a):
        a.word(lis(4, 0xCC01))
        for op, s in ((STW, 3), (STW, 5), (STFS, 1), (STFS, 2), (STH, 6), (STB, 7)):  # a run of 19 bytes
            a.word(dform(op, s, 4, -0x8000))
        a.word(dform(LWZ, 8, 3, 0))                     # lwz r8, 0(r3): memory, ends the run
        a.word(dform(STW, 8, 4, -0x8000))               # one alone
        a.word(dform(STFD, 3, 4, -0x8000))              # stfd: 8 bytes through hw_write, untouched
        a.word(dform(STW, 9, 4, -0x8000))
        a.word(dform(STFS, 4, 4, -0x8000))              # a run of two
        a.word(lis(10, 0xCC00))
        a.word(dform(STW, 3, 10, 0x3000))               # another register
        a.word(60 << 26 | 1 << 21 | 4 << 16 | (-0x8000 & 0xFFF))  # psq_st f1, -0x8000(r4): untouched
        a.word(dform(STW, 5, 4, -0x8000))
        a.word(dform(STB, 6, 4, -0x8000))
        a.word(dform(STH, 7, 4, -0x8000))
        a.blr()

    def fifo_loop(a):
        # a loop of runs (the label before them), the count from r5
        a.word(28 << 26 | 5 << 21 | 5 << 16 | 31)     # andi. r5, r5, 31
        a.addi(5, 5, 1)
        a.move_to_special(9, 5)                         # mtctr r5
        a.word(lis(4, 0xCC01))
        a.label("top")
        for op, s in ((STFS, 1), (STFS, 2), (STW, 3), (STFS, 3)):
            a.word(dform(op, s, 4, -0x8000))
        a.addi(3, 3, 4)
        a.conditional(16, 0, "top")                     # bdnz top
        a.blr()

    def fifo_not_port(a):
        # r12 is a memory pointer here and the port elsewhere in the function (both lines checked): the run's
        # address test sends the first two stores to memory
        a.addi(12, 3, 0x7FF0)
        a.word(dform(STW, 5, 12, -0x8000))
        a.word(dform(STW, 6, 12, -0x8000))
        a.word(lis(12, 0xCC01))
        a.word(dform(STW, 7, 12, -0x8000))
        a.word(dform(STW, 8, 12, -0x8000))
        a.word(mr(11, 12))
        a.word(dform(STFS, 1, 11, -0x8000))
        a.blr()

    return [("fifo_runs", fifo_runs), ("fifo_loop", fifo_loop), ("fifo_not_port", fifo_not_port)]


def programs_with_fifo():
    return fifo_programs() + ytests.yoshi_programs() + [("swhd_" + n, b) for n, b in swhd_tests.programs()]


def translate(words):
    saved = ytests.all_programs, ytests.NAMES
    ytests.all_programs = programs_with_fifo
    ytests.NAMES = [n for n, _ in programs_with_fifo()]
    try:
        return ytests.translate(words)
    finally:
        ytests.all_programs, ytests.NAMES = saved


def start_of(name):
    return ytests.BASE + [n for n, _ in programs_with_fifo()].index(name) * 0x1000


WINDOW = ["-DSWHD_PIPE_WINDOW", "-DWII_RECOMP_PIPE_INLINE"]


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class ProgramsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.on = translate({"WII_SWHD_FIFO_FAST": "1"})
        cls.off = translate({})

    @classmethod
    def tearDownClass(cls):
        for t in (cls.on, cls.off):
            shutil.rmtree(t[0], ignore_errors=True)

    def cases(self, t):
        through = start_of("through_memory")
        return [a for a in t[3] if not through <= a < through + 0x1000]

    def test_translated(self):
        r = self.on[4]
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-3000:])
        m = re.search(r"fifo: WII_SWHD_FIFO_FAST=1: runs (\d+) \((\d+) stores, (\d+) bytes\), single stores (\d+)", r.stdout)
        self.assertTrue(m, r.stdout[-2000:])
        runs, stores, _, single = map(int, m.groups())
        self.assertGreaterEqual(runs, 4)
        self.assertGreater(single, 2)
        self.assertIn("#define WII_SWHD_FIFO_FAST 1", (self.on[1] / "swhd_funcs.h").read_text())
        self.assertNotIn("fifo:", self.off[4].stdout)

    def test_off_plus_pass_is_on(self):
        # the word only adds the pass: the off files after the pass are the on files, byte for byte
        with tempfile.TemporaryDirectory() as folder:
            copy = Path(folder) / "g"
            shutil.copytree(self.off[1], copy)
            fifofast.apply(copy)
            names = sorted(p.name for p in self.on[1].iterdir() if p.is_file())
            self.assertEqual(names, sorted(p.name for p in copy.iterdir() if p.is_file()))
            for name in names:
                self.assertEqual((self.on[1] / name).read_bytes(), (copy / name).read_bytes(), name)
            for p in self.off[1].glob("swhd_*"):
                self.assertNotIn("swhd_fifo_", p.read_text(), p.name)

    def differential(self, t, cases, extra=WINDOW):
        with tempfile.TemporaryDirectory() as folder:
            r = swhd_tests.link_harness(folder, t[1], t[2], t[3], cases, extra=extra)
            if r.returncode == 9:
                r = swhd_tests.link_harness(folder, t[1], t[2], t[3], cases, extra=extra)
            return r

    def test_same_pipe_as_emit(self):
        r = self.differential(self.on, self.cases(self.on))
        self.assertEqual(r.returncode, 0, r.stdout[-4000:] + r.stderr[-2000:])
        compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
        moved = int(re.search(r"pipe window moved in (\d+) states", r.stdout).group(1))
        self.assertGreater(compared, 30 * len(self.cases(self.on)), r.stdout)
        self.assertGreater(moved, 100, r.stdout)

    def test_fifo_programs_compared(self):
        cases = [a for a in self.on[3] if start_of("fifo_runs") <= a < start_of("fifo_not_port") + 0x1000]
        r = self.differential(self.on, cases)
        self.assertEqual(r.returncode, 0, r.stdout[-4000:])
        compared = int(re.search(r"states compared (\d+)", r.stdout).group(1))
        self.assertGreater(compared, 40 * len(cases), r.stdout)
        text = "".join(ytests.function_text(self.on[1], a) for a in cases)
        self.assertIn("swhd_fifo_room(", text)
        self.assertIn("swhd_fifo_st", text)

    def test_control_off_window(self):
        # the window mode itself on the word-off translation (the driver's check holds without the pass)
        r = self.differential(self.off, self.cases(self.off))
        self.assertEqual(r.returncode, 0, r.stdout[-4000:])

    def test_text_mutants(self):
        # the translated fifo programs with a wrong total (one byte short) or a run's base swapped: caught
        cases = [a for a in self.on[3] if start_of("fifo_runs") <= a < start_of("fifo_loop") + 0x1000]

        def short_room(sources):
            for p in sources:
                p.write_text(re.sub(r"swhd_fifo_room\((\w+) \+ 0xFFFF8000u, (\d+)u\)",
                                    lambda m: "swhd_fifo_room(%s + 0xFFFF8000u, %du)" % (m.group(1), int(m.group(2)) - 1), p.read_text()))

        def no_advance(sources):
            for p in sources:
                p.write_text(re.sub(r"swhd_fifo_done\(fq_ \+ \d+\)", "swhd_fifo_done(fq_)", p.read_text()))

        for name, mutate in (("short_room", short_room), ("no_advance", no_advance)):
            with self.subTest(mutant=name), tempfile.TemporaryDirectory() as folder:
                r = swhd_tests.link_harness(folder, self.on[1], self.on[2], self.on[3], cases, mutate=mutate, extra=WINDOW)
                self.assertNotEqual(r.returncode, 0, "%s went unnoticed: %s" % (name, r.stdout[-1000:]))
                self.assertIn("pipe differs", r.stdout, r.stdout[-1000:])


@unittest.skipUnless(SWHD, "needs SWHD's translator (SWHD_RECOMP=.../tools/recomp)")
class DefaultModelTest(unittest.TestCase):
    """The word without the Yoshi model (every access checked): the same pipe as emit.py's form."""

    def test_default_model(self):
        t = translate({"WII_SWHD_FIFO_FAST": "1", "WII_CPU_MODEL": ""})
        try:
            self.assertEqual(t[4].returncode, 0, t[4].stderr[-2000:])
            self.assertNotIn("yoshi: memory model on", t[4].stdout)
            self.assertIn("fifo: WII_SWHD_FIFO_FAST=1", t[4].stdout)
            through = start_of("through_memory")
            cases = [a for a in t[3] if not through <= a < through + 0x1000]
            with tempfile.TemporaryDirectory() as folder:
                r = swhd_tests.link_harness(folder, t[1], t[2], t[3], cases, extra=WINDOW)
                self.assertEqual(r.returncode, 0, r.stdout[-4000:])
        finally:
            shutil.rmtree(t[0], ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
