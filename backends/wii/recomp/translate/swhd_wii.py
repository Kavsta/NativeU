#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""A Wii program's code through SwitchWakerHD's recompiler (swhd-base tools/recomp, MPL-2.0, used as it is,
from its own checkout), fitted to this runtime.

usage: swhd_wii.py MAIN.DOL GENERATED [--swhd SWHD/tools/recomp]

GENERATED is emit.py's output for the same program (run it first, with the flags the title is built with).
This keeps emit.py's title.c, table.c, modules.c, apploader.c and functions.h, and replaces its part files:
  - swhd_code_NNN.c   SWHD's translation of every function in the program's text (s_XXXXXXXX(Cpu*)),
                      with the register file being this runtime's `cpu` (runtime/swhd/swhd_ppc.h).
  - swhd_kept.c       emit.py's own translation of the functions SWHD's form can't take: replaced system
                      functions, idle loops, code with untranslated words, anything outside the text.
  - swhd_glue_NNN.c   f_xxxxxxxx(void) for every other function (what table.c, modules and kept code call):
                      the condition register into SWHD's form, s_X(&cpu), and back; hook_X for SWHD code calling
                      kept code; instruction hooks for sc, rfi and mtmsr.
  - swhd_table.c      guest address -> s_X, for indirect calls.
Wii-only instructions SWHD's translator drops or can't do are written here (wii_translate): mfmsr/mtmsr, the
segment registers, the special registers this runtime acts on (decrementer, write-gather pipe, locked-cache DMA,
time base writes, SPRGs, SRRs, HIDs as plain storage), sc, rfi, blr through a constant link register, and the
cache-range loops emit.py --fold-cache-loops folds.

Build: the generated folder is then built as emit.py's would be (Mac title.dylib, or the Switch NRO with
NX_WII_GENERATED pointing at it); runtime/swhd/ is found through the runtime include path. The runtime side
(cpu.h's crb/preempt fields, the preempt flag set where interrupts become due) is harmless to emit.py's titles.
Debugging words: WII_SWHD_ONLY=lo-hi[,lo-hi] (translation: SWHD's form only for functions in those ranges, the
rest emit.py's); WII_SWHD_BISECT_BUILD=1 (translation: keep emit.py's parts too, as e_X, and a table of them), then
at run time WII_SWHD_EMIT=lo-hi runs emit.py's form for functions entered in that range: a bisect without
rebuilding. Native rows (wii_nativelib.py): --native-profile configs/<title>/native.txt (`nativelib on` turns the
generic set on; its address lines are the rows the title expects), WII_RECOMP_NATIVELIB=0|1, WII_RECOMP_NATIVELIB_OFF.
Run-time words: WII_SWHD_TICK_US (ticker, default 250), WII_SWHD_LOOP_POLL=0, NX_WII_TICK_CORE.
NX_WII_TICK_DEADLINE=1 (run time, default off): the ticker asks for a check only when something is due, 1 ms apart at
most (interrupts.c). WII_SWHD_HOOK_LAZY_CR=1 (translation, default off): see HOOK_LAZY_CR.
WII_SWHD_WB_CLEAN=1, WII_SWHD_MFCR_BIT=1 (translation, default off; kirbyhotfn): see hotfn.py.
--entry-hooks configs/<title>/goto.txt (or WII_SWHD_ENTRY_HOOKS; translation, default off; kirbygoto): see entryhooks.py.
WII_REGCC=1 (translation, default off; kirbyregcc): SWHD's register calling convention (swhd-base tools/recomp/regcc.py,
word SWHD_REGCC): s_X_rc(Cpu*, r3..r9) returning r3/r4 for the functions it can prove, s_X the register-file wrapper.
"""
import os
import re
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

# (kirbyyoshicpu) WII_CPU_MODEL=yoshi: the Yoshi port's memory model (yoshicpu.py). Before any other word is read.
sys.path.insert(0, str(HERE))
import yoshicpu  # noqa: E402
import fifofast  # noqa: E402  (kirbywgpipe)
import hotfn  # noqa: E402  (kirbyhotfn)
import entryhooks  # noqa: E402  (kirbygoto)
hotfn.setup_env()  # (WII_SWHD_WB_CLEAN: SWHD's word, read when its modules load below)
if yoshicpu.active():
    yoshicpu.drop_codegen2_words()


# (kirbyregcc) WII_REGCC=1: SWHD's own word, read when its modules load (below).
REGCC = os.environ.get("WII_REGCC", "0") == "1"
if REGCC:
    if os.environ.get("WII_SWHD_BISECT_BUILD") == "1":
        sys.exit("swhd_wii.py: WII_REGCC=1 and WII_SWHD_BISECT_BUILD=1: one or the other (the fast bodies have no bisect check)")
    os.environ["SWHD_REGCC"] = "1"
else:
    os.environ.pop("SWHD_REGCC", None)  # (only through WII_REGCC: the GQR split and the BISECT check know of it)


def option(name, default=None):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


SWHD = option("--swhd", os.environ.get("SWHD_RECOMP", ""))
if not SWHD or not Path(SWHD, "recomp.py").exists():
    sys.exit("swhd_wii.py: --swhd <swhd-base>/tools/recomp (or SWHD_RECOMP) is needed")
if REGCC and not Path(SWHD, "regcc.py").exists():
    sys.exit("swhd_wii.py: WII_REGCC=1 needs a translator with regcc.py (swhd-base base/kirby-regcc): %s has none" % SWHD)
sys.path.insert(0, SWHD)
import analyze  # noqa: E402
import fork_passes  # noqa: E402
import nativefn  # noqa: E402
import ppc2c  # noqa: E402
import recomp  # noqa: E402
import rawstore  # noqa: E402
import stackplain  # noqa: E402
import leaflocal  # noqa: E402
hotfn.check_translator(leaflocal)

import swhd_gqr  # noqa: E402  (this folder: GQR0 as plain floats, WII_SWHD_GQR_STATIC)
import swhd_tables  # noqa: E402  (this folder: switch statements, WII_SWHD_JT_SWITCH)
import wii_nativelib  # noqa: E402  (this folder: the native-function library, rows found by code shape)

DECREMENTER, CACHE_DMA_LOW, WRITE_PIPE_ADDRESS = 22, 923, 921
TIME_LOW_WRITE, TIME_HIGH_WRITE = 284, 285
SWHD_SPRS = {1, 8, 9, 268, 269} | set(range(912, 920)) | set(range(896, 904))
CACHE_WALK_XO = {86, 54, 470, 982, 278, 246}  # dcbf dcbst dcbi icbi dcbt dcbtst


class DolText:
    """The program's code (its text sections, with what lies between) as SWHD's Program: no relocations, no imports."""

    def __init__(self, data):
        off = struct.unpack(">18I", data[0:72])
        addr = struct.unpack(">18I", data[72:144])
        size = struct.unpack(">18I", data[144:216])
        texts = sorted((addr[i], off[i], size[i]) for i in range(7) if size[i])
        lo, hi = texts[0][0], max(a + s for a, _, s in texts)
        words = bytearray(hi - lo)
        for a, o, s in texts:
            words[a - lo:a - lo + s] = data[o:o + s]
        # Data between text sections (DOL data at the same addresses) stays: it's never run.
        for i in range(7, 18):
            a, o, s = addr[i], off[i], size[i]
            if s and lo <= a < hi:
                words[a - lo:min(a + s, hi) - lo] = data[o:o + min(s, hi - a)]
        self.text_lo, self.text_hi = lo, hi
        # What the file loads outside its text, for the tables of switch statements: (address, words).
        self.data_sections = [(addr[i], struct.unpack(">%dI" % (size[i] // 4), data[off[i]:off[i] + size[i] // 4 * 4]))
                              for i in range(7, 18) if size[i] and not addr[i] & 3]
        self.words = struct.unpack(">%dI" % ((hi - lo) // 4), bytes(words))
        self.entry = struct.unpack(">I", data[224:228])[0]
        self.import_calls, self.import_data, self.undef_calls, self.code_refs = {}, {}, set(), {}
        self.jump_tables = {}

    def data_word(self, a):
        for start, words in self.data_sections:
            if start <= a < start + 4 * len(words):
                return words[(a - start) >> 2]
        return None

    word = analyze.Program.word
    in_text = analyze.Program.in_text
    is_pic_base = analyze.Program.is_pic_base


class WiiBuild:
    name, title_id, sha256, canonical, randomizer = "WII", "wii", "0", True, False
    bounds, differing = {}, []

    def canon_code(self, a):
        return a

    def code(self, a):
        return a

    def body_differs(self, a):
        return False

    def code_steps(self):
        return []

    def data_steps(self):
        return []


def instruction_hook(addr):
    """The name of the hook for the instruction at addr: not a function entry (those are 4-aligned)."""
    return "hook_%08X" % (addr | 2)


HOOK_BODIES = {}  # instruction hook name -> C (this runtime's form, on `cpu`); found again in the text (workers)
_HOOK_USE = re.compile(r"\bhook_([0-9A-F]{7}[26AE])\(c\)")


FPSCR_XO = {583, 711, 134, 70, 38, 64}


def instruction_hook_body(addr, w):
    """What the instruction hook at addr does, in this runtime's form (None: not one)."""
    op, xo, d = w >> 26, (w >> 1) & 0x3FF, (w >> 21) & 31
    spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
    if op == 31 and xo == 146:
        return "cpu.msr = cpu.r[%d]; if (cpu.msr & 0x8000u) interrupts_turned_on();" % d
    if op == 31 and xo == 467:
        return {DECREMENTER: "decrementer_set(cpu.r[%d]);" % d,
                CACHE_DMA_LOW: "cpu.spr[%d] = cpu.r[%d]; locked_cache_transfer();" % (spr, d),
                WRITE_PIPE_ADDRESS: "cpu.spr[%d] = cpu.r[%d]; graphics_pipe_reset();" % (spr, d),
                TIME_LOW_WRITE: "cpu.spr[%d] = cpu.r[%d]; guest_time_base_set(0, cpu.r[%d]);" % (spr, d, d),
                TIME_HIGH_WRITE: "cpu.spr[%d] = cpu.r[%d]; guest_time_base_set(1, cpu.r[%d]);" % (spr, d, d)}.get(spr)
    if op == 17:
        return "system_call(0x%08xu);" % addr
    if op == 63 and xo in FPSCR_XO:  # emit.py's FPSCR (cpu.h: fpscr_write_fields and the rest set the host's mode)
        b, fm = (w >> 11) & 31, (w >> 17) & 0xFF
        return {583: "cpu.f[%d] = fpscr_as_double();" % d,
                711: "fpscr_write_fields(%d, (uint32_t)double_bits(cpu.f[%d]));" % (fm, b),
                134: "fpscr_write_field(%d, %d);" % (d >> 2, (w >> 12) & 15),
                70: "fpscr_clear_bit(%d);" % d,
                38: "fpscr_set_bit(%d);" % d,
                64: "cpu.cr[%d] = (uint8_t)fpscr_take_field(%d);" % (d >> 2, ((w >> 16) & 31) >> 2)}[xo]
    if op == 19 and xo == 50:
        return "cpu.msr = cpu.spr[27]; dispatch(cpu.spr[26]);"
    return None


# WII_SWHD_HOOK_LAZY_CR=1 (translation; default off): an instruction hook moves the condition register only where the
# runtime can look at it. mtmsr: only when a check for interrupts is about to run (interrupts_due_now), as its handler
# saves it in the thread's context and a switch loads another's. The hooks below never look at it: no crossing.
HOOK_LAZY_CR = os.environ.get("WII_SWHD_HOOK_LAZY_CR") == "1"
_HOOK_NO_CR = re.compile(r"(cpu\.spr\[\d+\] = cpu\.r\[\d+\]; )?(decrementer_set|locked_cache_transfer|graphics_pipe_reset|guest_time_base_set|"
                         r"fpscr_write_fields?|fpscr_clear_bit|fpscr_set_bit)\([^;]*\);|cpu\.f\[\d+\] = fpscr_as_double\(\);")
_HOOK_TURNED_ON = "if (cpu.msr & 0x8000u) interrupts_turned_on();"


def instruction_hook_function(name, body, lazy):
    if lazy and _HOOK_TURNED_ON in body:
        body = body.replace(_HOOK_TURNED_ON, "if ((cpu.msr & 0x8000u) && interrupts_due_now()) "
                            "{ SWHD_CR_OUT(c); interrupts_turned_on(); SWHD_CR_IN(c); }")
        return "void %s(Cpu* c) { extern int interrupts_due_now(void); %s }" % (name, body)
    if lazy and _HOOK_NO_CR.fullmatch(body):
        return "void %s(Cpu* c) { %s }" % (name, body)
    return "void %s(Cpu* c) { SWHD_CR_OUT(c); %s SWHD_CR_IN(c); }" % (name, body)


def cache_fold(p, addr, w):
    """emit.py's cache_loop: dcb*/icbi; addi rX, rX, n; bdnz back. The first becomes rX += n * ctr, ctr = 0;
    the other two nothing. None if the pattern isn't there."""
    if w >> 26 != 31 or (w >> 1) & 0x3FF not in CACHE_WALK_XO:
        return None
    if not p.in_text(addr + 8):
        return None
    add, br = p.word(addr + 4), p.word(addr + 8)
    ra, rt = (add >> 16) & 31, (add >> 21) & 31
    if add >> 26 != 14 or ra != rt or ra == 0:
        return None
    if br >> 26 != 16 or br & 3 or (br >> 21) & 31 != 16 or (br >> 16) & 31:
        return None
    if (addr + 8 + analyze.sext(br & 0xFFFC, 16)) & 0xFFFFFFFF != addr:
        return None
    return ra, analyze.sext(add & 0xFFFF, 16)


def constant_link(p, addr):
    """emit.py's constant_link: lis rS; addi/ori rS, rS; mtlr rS just before a plain blr = a jump."""
    if not all(p.in_text(a) for a in (addr - 12, addr - 8, addr - 4)):
        return None
    high, low, move = p.word(addr - 12), p.word(addr - 8), p.word(addr - 4)
    source = move >> 21 & 31
    if move & 0xFC1FFFFF != 0x7C0803A6 or high >> 26 != 15 or high >> 16 & 31 or high >> 21 & 31 != source:
        return None
    if low >> 26 == 14 and low >> 21 & 31 == source and low >> 16 & 31 == source:
        return ((high & 0xFFFF) << 16) + (low & 0xFFFF) - (0x10000 if low & 0x8000 else 0) & 0xFFFFFFFF
    if low >> 26 == 24 and low >> 21 & 31 == source and low >> 16 & 31 == source:
        return (high & 0xFFFF) << 16 | low & 0xFFFF
    return None


FOLDED = set()  # addi/bdnz addresses of folded cache loops


_R1 = re.compile(r"c->r\[1\]")
# WII_SWHD_NONLEAF_SP=1 (translation word, default off): the stack pointer is written PPC_SP (swhd_ppc.h: the same
# c->r[R1]) instead. SWHD's register-locals pass for functions with calls (leaflocal.transform_nonleaf) refuses any
# function with a call it doesn't know taking `c` ("name(c..."), and `st32s(c->r[R1] + ...` looked like one: with
# the plain form only 1,143 of Kirby's functions with calls got their registers in locals (hw9: 21,305 kept every
# register in the Cpu struct, 13.6 ms of the game thread's guest time). Same register file, same code otherwise.
NONLEAF_SP = os.environ.get("WII_SWHD_NONLEAF_SP", "0") == "1"
# WII_SWHD_HOT_LIST=<file> (translation word, default none): guest functions, hex, one per line, hottest first
# (platform/switch/tools/wii_hot_order.py --swhd-hot, from a sampler profile): SWHD's hot layout (fork_passes.py:
# these first, in their own files) and an always-inline copy of the small leaves among them for every caller. Without
# it no list: SWHD's own hot_functions.txt names another game's addresses.
HOT_LIST = os.environ.get("WII_SWHD_HOT_LIST", "")


def load_hot_list(path=HOT_LIST):
    if not path:
        return []
    return [int(l.split()[0], 16) for l in Path(path).read_text().splitlines() if l.strip() and not l.startswith("#")]
# Translation words of kirbyengine2's codegen round 2 (each default off):
# WII_SWHD_PS_BYVALUE=1: psq loads through the general path give their pair by value and one NaN test serves both
# elements (swhd_ppc.h; the generated swhd_funcs.h carries the word).
PS_BYVALUE = os.environ.get("WII_SWHD_PS_BYVALUE", "0") == "1"
# WII_SWHD_GQR_STATIC=1: functions with psq accesses through GQR0 get a body without its test (swhd_gqr.py).
GQR0_STATIC = os.environ.get("WII_SWHD_GQR_STATIC", "0") == "1"
# WII_SWHD_JT_SWITCH=1: switch statements stay switches in their function (swhd_tables.py).
JT_SWITCH = os.environ.get("WII_SWHD_JT_SWITCH", "0") == "1"
SP_TEXT = "PPC_SP" if NONLEAF_SP else "c->r[R1]"


def wii_translate(addr, w, ctx, _base=ppc2c.translate):
    """ppc2c.translate with the Wii's own instructions (see the module text). The stack pointer is written
    c->r[R1], which SWHD's register passes don't take into locals: it stays in the register file, so an interrupt
    taken at any function entry or loop turn finds it right (the handler's frame goes below it)."""
    return _R1.sub(SP_TEXT, wii_translate_any(addr, w, ctx, _base))


def wii_translate_any(addr, w, ctx, _base):
    p = ctx.p
    op, xo = w >> 26, (w >> 1) & 0x3FF
    d, a, b = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
    if addr in FOLDED:
        return ";"
    fold = cache_fold(p, addr, w)
    if fold and ctx.cur_start <= addr and addr + 8 < ctx.cur_end:
        FOLDED.update((addr + 4, addr + 8))
        r, step = fold
        return "c->r[%d] += (uint32_t)(%d) * c->ctr; c->ctr = 0;" % (r, step)
    if op == 31:
        spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
        if xo == 83:  # mfmsr
            return "c->r[%d] = c->msr;" % d
        if xo == 146:  # mtmsr: may take an interrupt at once (interrupts_turned_on)
            return "%s(c);" % instruction_hook(addr)
        if xo == 595:  # mfsr
            return "c->r[%d] = c->sr[%d];" % (d, a & 15)
        if xo == 210:  # mtsr
            return "c->sr[%d] = c->r[%d];" % (a & 15, d)
        if xo == 659:  # mfsrin
            return "c->r[%d] = c->sr[c->r[%d] >> 28];" % (d, b)
        if xo == 242:  # mtsrin
            return "c->sr[c->r[%d] >> 28] = c->r[%d];" % (b, d)
        if xo == 339 and spr not in SWHD_SPRS:  # mfspr
            if spr == DECREMENTER:
                return "c->r[%d] = decrementer_get();" % d
            if spr == WRITE_PIPE_ADDRESS:  # its low bit says the pipe holds bytes; read as empty, as Dolphin does
                return "c->r[%d] = c->spr[%d] & ~1u;" % (d, spr)
            return "c->r[%d] = c->spr[%d];" % (d, spr)
        if xo == 467 and spr not in SWHD_SPRS:  # mtspr
            if instruction_hook_body(addr, w):
                return "%s(c);" % instruction_hook(addr)
            return "c->spr[%d] = c->r[%d];" % (spr, d)
    if op == 17:  # sc
        return "%s(c);" % instruction_hook(addr)
    if op == 63 and xo in FPSCR_XO:  # mffs, mtfsf, mtfsfi, mtfsb0, mtfsb1, mcrfs: emit.py's FPSCR
        return "%s(c);" % instruction_hook(addr)
    if op == 19 and xo == 50:  # rfi: back to SRR0 with SRR1's state
        return "%s(c); return;" % instruction_hook(addr)
    if w == 0x4E800020 and (target := constant_link(p, addr)) is not None:
        return ctx.branch(addr, target)
    return _base(addr, w, ctx)


class WiiRecompiler(recomp.Recompiler):
    """SWHD's Recompiler with the codegen words above; without them its output is the base class's."""
    tables = {}
    merged = frozenset()

    def indirect_jump(self, addr):
        table = self.tables.get(addr)
        if table is None:
            return super().indirect_jump(addr)
        self.labels.update(table.cases)
        return swhd_tables.jump(table, addr, "c->pc = c->ctr; MUSTTAIL return %s;" % self.ijump_call)

    def emit_function(self, start):
        text, count = super().emit_function(start)
        if GQR0_STATIC and text:
            if REGCC and REGCC_WRAPPER in text:  # (kirbyregcc) the fast body, then its wrapper
                at = text.rindex("\nvoid f_", 0, text.index(REGCC_WRAPPER))
                text = swhd_gqr.transform(text[:at], ret="return PPC_RC_RET;") + text[at:]
            else:
                text = swhd_gqr.transform(text)
        return text, count


REGCC_WRAPPER = "{ /* regcc wrapper */"


def merge_tables(r, kept, banned):
    """WII_SWHD_JT_SWITCH: the cases of the program's switch statements back into their functions (swhd_tables.py).
    banned: sites to leave alone (their function turned out to need emit.py's form)."""
    p = r.p
    found = swhd_tables.find(p, p.data_word, r.p.starts)
    # A switch in a native row's code stays as it was: the row is matched on the function's text without its cases.
    reach = {s: (min(s, t.distinct[0]), max(s, t.distinct[-1]) + 4) for s, t in found.items()}
    rows = wii_nativelib.overlapping(reach, r.entries, native_words(r))
    tables = {s: t for s, t in found.items() if s not in banned and s not in rows}
    conditional = {swhd_tables.direct_target(p.text_lo + 4 * k, w) for k, w in enumerate(p.words) if w >> 26 == 16 and w & 1}
    hard = r.p.call_targets | conditional | swhd_tables.pointers_to_code(p, p.data_sections, found) | set(kept) | {p.entry}
    hard |= {c for s in rows for c in found[s].cases}  # (another table's cases going back would take them away)
    r.tables, r.entries = swhd_tables.plan(tables, r.entries, hard, swhd_tables.grower(p))
    r.merged = frozenset(a for a in r.p.starts if a not in r.entries)
    p.jump_tables = {s: (swhd_tables.Targets(t.distinct), len(t.distinct)) for s, t in r.tables.items()}
    print("swhd: switch tables: %d found, %d in their functions (%d cases, %d by index), %d function starts merged, "
          "%d left alone in native rows" % (len(found), len(r.tables), sum(len(t.distinct) for t in r.tables.values()),
                                            sum(t.hint is not None for t in r.tables.values()), len(r.merged), len(rows)))


def make_recompiler(dol, entries, kept, banned=()):
    r = object.__new__(WiiRecompiler)
    r.build = WiiBuild()
    r.mod_hooks, r.mod_checked, r.counted, r.switch_skipped = False, None, {}, set()
    r.preserve_registers = False
    r.p = DolText(dol)
    r.entries = {a for a in entries if r.p.in_text(a)}
    r.imports, r.data_import_addr, r.imm_override = {}, {}, {}
    r.canon_of, r.sites, r.skipped_hooks, r.hooks_in_changed = {}, set(), [], []
    called = set()
    for k, w in enumerate(r.p.words):
        if w >> 26 == 18 and w & 1:
            at = r.p.text_lo + 4 * k
            called.add((analyze.sext(w & 0x03FFFFFC, 26) + (0 if w & 2 else at)) & 0xFFFFFFFF)
    r.p.call_targets = called
    r.p.starts = frozenset(r.entries)
    if JT_SWITCH:
        merge_tables(r, kept, banned)
    r.hooks = {a for a in kept if a in r.p.starts}  # (emit.py has no function for the entries SWHD adds)
    r._fixpoint()
    # No relocations: any entry no bl reaches may be reached through a pointer (single-precision analysis).
    r.p.addr_taken = r.entries - called
    r.decomp_hooks_file, r.decomp, r.decomp_kept = None, set(), []
    return r


# stackplain.py's pass, also for c->r[R1] (the stack pointer as wii_translate writes it).
_SP_FN = r"(ld8|ld16|ld32|ld64|st8|st16|st32|st64|ldf32|ldf64|stf32|stf64)"
_SP_R1 = r"(?:\br1|c->r\[1\]|c->r\[R1\]|\bPPC_SP)"
_SP_BLOCK = re.compile(r"\{ uint32_t ea = " + _SP_R1 + r" \+ 0x[0-9A-F]+u; ")
_SP_CALL = re.compile(r"\b" + _SP_FN + r"\(ea\b")
_SP_DIRECT = re.compile(r"\b" + _SP_FN + r"\((" + _SP_R1 + r") \+ 0x")


def stack_plain(s):
    if "r1 + 0x" not in s and "r[1] + 0x" not in s and "r[R1] + 0x" not in s and "PPC_SP + 0x" not in s:
        return s
    s = _SP_DIRECT.sub(lambda m: m.group(1) + "s(" + m.group(2) + " + 0x", s)
    m = _SP_BLOCK.search(s)
    if m:
        start = m.end()
        depth, i = 1, start
        while i < len(s) and depth:
            if s[i] == "{":
                depth += 1
            elif s[i] == "}":
                depth -= 1
            i += 1
        s = s[:start] + _SP_CALL.sub(lambda m2: m2.group(1) + "s(ea", s[start:i]) + s[i:]
    return s


FUNCTION = re.compile(r"^void f_([0-9a-f]{8})\(void\) \{")


def emit_bodies(generated):
    """emit.py's functions: address -> source text, from its part files."""
    bodies = {}
    for path in sorted(generated.glob("part*.c")):
        cur = None
        for line in path.read_text().splitlines(keepends=True) + ["void <eof>\n"]:
            if line.startswith(("void ", "static ", "#", "extern ", "const ")) and cur is not None:
                bodies[cur[0]] = "".join(cur[1])
                cur = None
            m = FUNCTION.match(line)
            if m:
                cur = (int(m.group(1), 16), [line])
            elif cur is not None:
                cur[1].append(line)
    return bodies


def keeps_emit_form(body):
    """emit.py's form stays for system functions it replaces (a comment opens them), idle loops and code it
    could not translate either."""
    head = body.split("\n", 1)[0]
    return "{ /* " in head or "idle_wait" in body or "unimplemented(" in body


# SWHD's text -> this runtime's register file (cpu.h): f[n].ps0/ps1 are f[n]/p[n], the CR bits are crb[32],
# XER's bits are so/ov/ca, GQRs are SPRs 912-919; functions are s_X so they don't meet emit.py's f_x.
_RENAMES = [
    (re.compile(r"c->f\[(\d+)\]\.ps0"), r"c->f[\1]"),
    (re.compile(r"c->f\[(\d+)\]\.ps1"), r"c->p[\1]"),
    (re.compile(r"c->cr\b"), "c->crb"),
    (re.compile(r"c->xer_(so|ov|ca)\b"), r"c->\1"),
    (re.compile(r"c->gqr\[(\d+)\]"), lambda m: "c->spr[%d]" % (912 + int(m.group(1)))),
    (re.compile(r"\bf_([0-9A-F]{8})(_orig|_rc)?\b"), r"s_\1\2"),
    (re.compile(r"\bfi_([0-9A-F]{8})(_rc)?\b"), r"si_\1\2"),
]


def fit(text):
    for rx, to in _RENAMES:
        text = rx.sub(to, text)
    return text


_NATIVE_WORDS = [None]


def native_transform(text, call_name, *args, _base=nativefn.transform, **kwargs):
    """SWHD's nativefn.transform, with this library's rows first (wii_nativelib.py)"""
    new = wii_nativelib.transform(text, _NATIVE_WORDS[0])
    return new if new is not None else _base(text, call_name, *args, **kwargs)


def native_words(r):
    def words_at(addr, n):
        if addr & 3 or not r.p.in_text(addr) or not r.p.in_text(addr + 4 * n - 4):
            return None
        return [r.p.word(addr + 4 * i) for i in range(n)]
    return words_at


def outside_only(entries, only):
    """WII_SWHD_ONLY=lo-hi[,lo-hi...] (hex): only functions starting in these ranges take SWHD's form, the rest
    keep emit.py's (to find a function SWHD's form gets wrong, by halves)."""
    if not only:
        return set()
    ranges = [tuple(int(x, 16) for x in part.split("-")) for part in only.split(",") if part]
    return {a for a in entries if not any(lo <= a < hi for lo, hi in ranges)}


def main():
    dol, generated = Path(sys.argv[1]), Path(sys.argv[2])
    bodies = emit_bodies(generated)
    if not bodies:
        sys.exit("swhd_wii.py: no part files in %s (run emit.py first, or this ran already)" % generated)
    entries = sorted(bodies)
    data = dol.read_bytes()
    kept = {a for a, body in bodies.items() if keeps_emit_form(body)}
    kept |= outside_only(entries, os.environ.get("WII_SWHD_ONLY", ""))
    nativefn.BODIES.clear()
    hot = load_hot_list()
    fork_passes.load_hot_functions = lambda: hot
    if HOT_LIST:
        print("swhd: hot list %s: %d functions" % (HOT_LIST, len(hot)))
    expected, title_on = wii_nativelib.title_rows(option("--native-profile", ""))
    wii_nativelib.configure(title_on)
    nativefn.transform = native_transform
    ppc2c.translate = recomp.translate = fork_passes.translate = wii_translate
    stackplain.transform = stack_plain
    # Every psq access checks its GQR: SWHD counts GQR0 and GQR1 as floats when no mtspr writes them, as its runtime
    # starts threads that way; a Wii context (OSLoadContext) may carry any GQR.
    fork_passes.GQR_STATIC = recomp.GQR_STATIC = False
    # rawstore.py keeps an lfs word for a later stfs until a call: an indirect call (bctrl, blrl) is one too, and
    # may return a float in that register (Kirby's 8075A110: lfs f1; bctrl; stfs f1 stored the word from before).
    rawstore._CALL = re.compile(rawstore._CALL.pattern + r"|\bPPC_ICALL\(|\bPPC_IJUMP\(|\bPPC_HOOK_CALL\(")
    text = DolText(data)
    outside = {a for a in entries if not text.in_text(a)}
    kept |= outside
    swhd_out = generated / "swhd"
    banned = set()  # switch statements left as indirect jumps
    while True:
        r = make_recompiler(data, entries, kept, banned)
        _NATIVE_WORDS[0] = native_words(r)
        FOLDED.clear()
        wii_nativelib.configure(title_on)
        r.run(str(swhd_out), 30000)
        # Functions whose SWHD text still has an untranslated word keep emit.py's form too; one that got the cases of a
        # switch back is first tried without them.
        again = False
        for path in sorted(swhd_out.glob("code_*.c")):
            for m in re.finditer(r"ppc_unimplemented\(c, 0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u\)", path.read_text()):
                f = r.func_of(int(m.group(1), 16))
                switches = {s for s in r.tables if r.func_of(s) == f}
                if switches:
                    again, banned = True, banned | switches
                elif f is not None and f not in kept:
                    again = True
                    kept.add(f)
        if not again:
            break
        # A function newly kept must be a hook in SWHD's text: once more with the final list.
    for path in sorted(swhd_out.glob("code_*.c")):  # rows placed (written by the translator's workers)
        wii_nativelib.collect(path.read_text())
    print(wii_nativelib.report(expected), end="")
    # The cases a switch took back keep emit.py's functions, for anything that still enters one by its address.
    write_title(generated, swhd_out, r, bodies, kept | (r.merged & set(bodies)))
    if yoshicpu.active():  # (kirbyyoshicpu)
        yoshicpu.apply(generated, data, r.sorted_entries, r.hooks)
    if fifofast.active():  # (kirbywgpipe) after the model's renames: only checked stores are rewritten
        fifofast.apply(generated)
    if hotfn.wb_clean() or hotfn.mfcr_bit():  # (kirbyhotfn)
        hotfn.apply(generated)
    hooks_profile = entryhooks.profile_path(sys.argv)  # (kirbygoto) last: the bodies as every pass left them
    if hooks_profile:
        entryhooks.apply(generated, hooks_profile, entryhooks.extra_paths(sys.argv))
    elif entryhooks.extra_paths(sys.argv):  # (kirby3p) the extras ride on the first profile's pointers
        raise SystemExit("entry hooks: --entry-hooks-extra needs --entry-hooks (the title's first profile)")


def write_title(generated, swhd_out, r, bodies, kept):
    adapter = '#include "../../runtime/swhd/swhd_ppc.h"'
    funcs = (swhd_out / "funcs.h").read_text().replace('#include "ppc.h"', adapter)
    if os.environ.get("WII_SWHD_BISECT_BUILD") == "1":
        funcs = "#define WII_SWHD_BISECT 1\n" + funcs
    if PS_BYVALUE:
        funcs = "#define WII_SWHD_PS_BYVALUE 1\n" + funcs
    if GQR0_STATIC:
        funcs = "#define WII_SWHD_GQR_STATIC 1\n" + funcs
    if JT_SWITCH:
        funcs = "#define WII_SWHD_JT_SWITCH 1\n" + funcs
    if NONLEAF_SP:  # (for the run log: swhd_glue_title.h names it)
        funcs = "#define WII_SWHD_NONLEAF_SP 1\n" + funcs
    if REGCC:  # (kirbyregcc; funcs.h defines SWHD_REGCC itself when a function is fast)
        funcs = "#define WII_REGCC 1\n" + funcs
    funcs = fit(funcs.replace('#include "inline_leaves.h"', '#include "swhd_inline_leaves.h"'))
    hooks = sorted(set(r.hooks))
    funcs += "\n" + "".join("void hook_%08X(Cpu* c);\n" % a for a in hooks)
    (generated / "swhd_inline_leaves.h").write_text(fit((swhd_out / "inline_leaves.h").read_text()))
    HOOK_BODIES.clear()
    for path in sorted(swhd_out.glob("code_*.c")):
        for m in _HOOK_USE.finditer(path.read_text()):
            at = int(m.group(1), 16) & ~3
            HOOK_BODIES["hook_" + m.group(1)] = instruction_hook_body(at, r.p.word(at))
    funcs += "".join("void %s(Cpu* c);\n" % n for n in sorted(HOOK_BODIES))
    (generated / "swhd_funcs.h").write_text(funcs)
    for path in sorted(swhd_out.glob("code_*.c")):
        text = fit(path.read_text().replace('#include "funcs.h"', '#include "swhd_funcs.h"'))
        (generated / ("swhd_" + path.name)).write_text(text)
    bisect = os.environ.get("WII_SWHD_BISECT_BUILD") == "1"
    for path in sorted(generated.glob("part*.c")):
        if bisect:
            # (a debugging build) emit.py's form of every function stays, as e_x, for swhd_emit_form: at run time
            # WII_SWHD_EMIT=lo-hi runs these instead of SWHD's, to find a function SWHD's form gets wrong.
            text = re.sub(r"^void f_([0-9a-f]{8})\(void\) \{", r"void e_\1(void) {", path.read_text(), flags=re.M)
            (generated / ("swhd_emit_" + path.name)).write_text(text)
        path.unlink()
    swhd_entries = sorted(r.entries)
    kept_text = ['#include "functions.h"'] + [bodies[a] for a in sorted(kept) if a in bodies]
    (generated / "swhd_kept.c").write_text("\n".join(kept_text) + "\n")
    glue = ['#include "functions.h"', '#include "swhd_funcs.h"', '#include "../../runtime/swhd/swhd_glue.h"']
    parts = [list(glue)]
    for i, a in enumerate(a for a in sorted(bodies) if a not in kept):
        if len(parts[-1]) > 6000:
            parts.append(list(glue))
        parts[-1].append("void f_%08x(void) { SWHD_ENTER_FROM_RUNTIME(s_%08X); }" % (a, a))
    hook_part = list(glue) + ['#include "../../runtime/swhd/swhd_glue_title.h"',
                              "__attribute__((visibility(\"default\"))) const int wii_recomp_title_defers_interrupts = 1;",
                              # (kirbyyoshicpu) the Cpu layout it was built with (title.c compares it with the console's)
                              "__attribute__((visibility(\"default\"))) const int wii_recomp_title_cpu_crb_at = "
                              "(int)__builtin_offsetof(Cpu, crb);"]
    for a in hooks:
        hook_part.append("void hook_%08X(Cpu* c) { SWHD_CR_OUT(c); f_%08x(); SWHD_CR_IN(c); }" % (a, a))
    for name, body in sorted(HOOK_BODIES.items()):
        hook_part.append(instruction_hook_function(name, body, HOOK_LAZY_CR))
    if HOOK_LAZY_CR:
        print("swhd: WII_SWHD_HOOK_LAZY_CR=1: %d of %d instruction hooks without the condition register's round trip" %
              (sum(instruction_hook_function(n, b, True) != instruction_hook_function(n, b, False) for n, b in HOOK_BODIES.items()), len(HOOK_BODIES)))
    table = ",\n".join("{0x%08xu, s_%08X}" % (a, a) for a in swhd_entries)
    hook_part.append("const SwhdEntry swhd_table[] = {\n%s\n};\nconst int swhd_table_count = %d;" % (table, len(swhd_entries)))
    if bisect:
        emitted = sorted(bodies)
        hook_part.append("".join("void e_%08x(void);\n" % a for a in emitted))
        hook_part.append("const SwhdEmitEntry swhd_emit_table[] = {\n%s\n};\nconst int swhd_emit_table_count = %d;" %
                         (",\n".join("{0x%08xu, e_%08x}" % (a, a) for a in emitted), len(emitted)))
    parts.append(hook_part)
    for old in generated.glob("swhd_glue_*.c"):
        old.unlink()
    for i, lines in enumerate(parts):
        (generated / ("swhd_glue_%03d.c" % i)).write_text("\n".join(lines) + "\n")
    print("swhd: stack pointer as %s" % SP_TEXT)
    print("swhd: %d functions (%d entries of emit.py's), %d kept in emit.py's form, %d instruction hooks, "
          "%d folded cache loops" % (len(swhd_entries), len(bodies) - len(kept), len(kept), len(HOOK_BODIES), len(FOLDED) // 2))


if __name__ == "__main__":
    main()
