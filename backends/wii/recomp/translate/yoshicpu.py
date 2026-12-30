# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""WII_CPU_MODEL=yoshi (translation word, default off): the Yoshi port's guest memory model for a Wii program.

SWHD's translator (tools/recomp) is already the one the Yoshi port uses: Kirby's checkout (swhd-base base/main) is an
ancestor of base/shared2, and the translator differs only in title rows a Wii build never uses. What differs is the
runtime's memory path. Yoshi (a Wii U game, no hardware registers in game code) reaches guest memory with one add:
base + address. A Wii game also drives the hardware through ordinary loads and stores (0xCC00xxxx / 0xCD00xxxx,
the write-gather pipe at 0xCC008000, the picture memory at 0xC8000000), so swhd_ppc.h's accessors test every access
(cpu.h's is_hardware). This model drops that test wherever the translation can show the address is not hardware:

  - Per function, the registers that may hold a hardware address (taint), collected without regard to order (never
    too few): an addis / oris with a hardware upper half (emit.py --flat-memory's rule); anything computed from a
    tainted register by an integer operation; a stack slot a tainted register is stored to (r1 + d), and what is
    loaded back from it; a word loaded from a hardware-pointer global (below); argument registers r3-r10 a caller
    passes tainted at a direct call or tail jump (the callee starts with them tainted; to a fixpoint over the calls).
  - Hardware-pointer globals: a word of the program's data that is a hardware address, or a global (absolute or
    r13/r2-relative address) a tainted register is stored to anywhere (the SDK's register bases: __piReg = 0xCC003000
    is written at start-up, so the image holds 0 there). A function that loads one of them is all-checked.
  - WII_YOSHI_HW_FUNCS=<file>: guest functions (hex, one per line) kept all-checked; for accesses the rules miss
    (yoshi verify runs on the Mac log them: the fault handler does them through hw_read / hw_write and names the
    function).
An access through a register the rules mark, or from address zero (rA = 0), keeps the checked accessor (the same
cpu.h path: pipe_append, hw_read, hw_write); every other one becomes runtime/swhd/yoshi_mem.h's unchecked yld / yst
(window + masked address, no test). The mask stays: Yoshi's unmasked form needs the 0x80/0xC0/0x00 quarters mapped
onto the same memory, which a plain Horizon NRO can't do. An unchecked access that does reach the hardware hits the
window's unmapped hardware block: on the Switch a crash (the runtime refuses to start a yoshi title unless that block
is unmapped), on the Mac the fault handler does it and logs it (yoshi verify).

Not part of this model (codegen2's, on the default model): WII_SWHD_PS_BYVALUE, WII_SWHD_GQR_STATIC,
WII_SWHD_JT_SWITCH. Under WII_CPU_MODEL=yoshi they are ignored with one line each (never both mechanisms on a site).
Mutants for tests: WII_YOSHI_MUTANT=copy (taint not carried by integer operations), list (WII_YOSHI_HW_FUNCS
ignored), noreaders (no function counted as reading LR).
"""
import bisect
import os
import re
import struct
from pathlib import Path

from decode import name_of

CODEGEN2_WORDS = ("WII_SWHD_PS_BYVALUE", "WII_SWHD_GQR_STATIC", "WII_SWHD_JT_SWITCH")
MUTANT = os.environ.get("WII_YOSHI_MUTANT", "")


def active():
    return os.environ.get("WII_CPU_MODEL", "") == "yoshi"


def drop_codegen2_words():
    """Run before swhd_wii.py reads its words: the default model's site rewrites stay off under this model."""
    for word in CODEGEN2_WORDS:
        if os.environ.pop(word, None) is not None:
            print("yoshi: %s ignored (WII_CPU_MODEL=yoshi)" % word)


def is_hardware(address):
    """cpu.h's is_hardware: the masked hardware block 0x08000000-0x0fffffff (0xCC/0xCD registers, 0xC8 picture)."""
    return (address & 0x38000000) == 0x08000000


def is_hardware_upper(immediate):
    return is_hardware((immediate & 0xFFFF) << 16)


def sext16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def rt(w):
    return (w >> 21) & 31


def ra(w):
    return (w >> 16) & 31


def rb(w):
    return (w >> 11) & 31


CTR = 32  # the count register, as a pseudo-register for the taint (mtctr / mfctr)
INT_LOADS = {"lwz", "lwzu", "lwzx", "lwzux", "lwbrx"}
STORE_WORD = {"stw", "stwu", "stwx", "stwux"}
INDEXED_MEMORY = {"lwzx", "lwzux", "lbzx", "lbzux", "lhzx", "lhzux", "lhax", "lhaux", "lwbrx", "lhbrx", "stwx",
                  "stwux", "stbx", "stbux", "sthx", "sthux", "stwbrx", "sthbrx", "lfsx", "lfsux", "lfdx", "lfdux",
                  "stfsx", "stfsux", "stfdx", "stfdux", "stfiwx", "psq_lx", "psq_stx", "psq_lux", "psq_stux",
                  "dcbz", "dcbz_l", "lwarx", "stwcx.", "lswx", "stswx", "eciwx", "ecowx"}
D_MEMORY_OPS = set(range(32, 62)) - {58, 59}  # lwz..psq_stu (56, 57, 60, 61 are psq_l(u) / psq_st(u))


def memory_registers(w):
    """The address registers of a load or store (None: not one). rA = 0 in a D-form or indexed form is the number 0."""
    name = name_of(w)
    if w >> 26 in D_MEMORY_OPS:
        return (ra(w),)
    if name in INDEXED_MEMORY:
        return (ra(w), rb(w))
    if name in ("lswi", "stswi"):
        return (ra(w),)
    return None


class Image:
    """The DOL: words by address (text and data), its text range, and the small-data bases (r13, r2)."""

    def __init__(self, data):
        off = struct.unpack(">18I", data[0:72])
        addr = struct.unpack(">18I", data[72:144])
        size = struct.unpack(">18I", data[144:216])
        self.sections = [(addr[i], data[off[i]:off[i] + size[i]], i < 7) for i in range(18) if size[i]]
        self.data_words = []
        for a, body, text in self.sections:
            if not text:
                self.data_words += [(a + 4 * k, struct.unpack_from(">I", body, 4 * k)[0]) for k in range(len(body) // 4)]
        self.text = {}
        for a, body, text in self.sections:
            if text:
                for k in range(len(body) // 4):
                    self.text[a + 4 * k] = struct.unpack_from(">I", body, 4 * k)[0]
        self.sda = {13: self.base_register(13), 2: self.base_register(2)}

    def base_register(self, n):
        """lis rN, hi; ori/addi rN, rN, lo (the start-up code's small-data base), or None."""
        for a in sorted(self.text):
            w = self.text[a]
            if w >> 26 == 15 and rt(w) == n and ra(w) == 0:
                for k in (4, 8, 12):
                    v = self.text.get(a + k)
                    if v is None:
                        break
                    if v >> 26 == 24 and rt(v) == n and ra(v) == n:  # ori rN, rN, lo (rS at 21, rA at 16)
                        return ((w & 0xFFFF) << 16 | (v & 0xFFFF)) & 0xFFFFFFFF
                    if v >> 26 == 14 and rt(v) == n and ra(v) == n:
                        return ((w & 0xFFFF) << 16) + sext16(v) & 0xFFFFFFFF
        return None


def absolute_addresses(image, words):
    """(address, word, EA) for the D-form loads and stores in `words` whose address is a constant: rA from a lis /
    addi / ori just before (in address order), or r13 / r2 (small data)."""
    sda = {r: v for r, v in image.sda.items() if v is not None}
    consts, out = dict(sda), []
    volatile = set(range(0, 13)) - {1, 2}
    for a, w in words:
        op = w >> 26
        if op in D_MEMORY_OPS and op not in (56, 57, 60, 61):
            base = ra(w)
            value = consts.get(base) if base else None
            if value is not None:
                out.append((a, w, (value + sext16(w)) & 0xFFFFFFFF))
        # registers this instruction writes
        if op == 15 and ra(w) == 0:
            consts[rt(w)] = (w & 0xFFFF) << 16
        elif op == 14 and rt(w) in consts and ra(w) == rt(w):
            consts[rt(w)] = (consts[rt(w)] + sext16(w)) & 0xFFFFFFFF
        elif op == 14 and ra(w) == 0:  # li
            consts[rt(w)] = sext16(w) & 0xFFFFFFFF
        elif op == 14 and ra(w) in consts:
            consts[rt(w)] = (consts[ra(w)] + sext16(w)) & 0xFFFFFFFF
        elif op == 24 and rt(w) in consts:  # ori rA, rS, imm
            consts[ra(w)] = consts[rt(w)] | (w & 0xFFFF)
        elif op in (18, 16) and w & 1:  # a call: the volatile registers change, r13 / r2 / r14-r31 stay
            for r in volatile:
                consts.pop(r, None)
        elif op in (18, 16) or (op == 19 and (w >> 1) & 0x3FF in (16, 50, 528)):
            consts = dict(sda)  # a branch: what follows may be reached from elsewhere
        else:
            for r in written_registers(w):
                consts.pop(r, None)
    return out


RA_WRITERS_31 = {"and", "andc", "or", "orc", "nor", "nand", "xor", "eqv", "slw", "srw", "sraw", "srawi", "cntlzw",
                 "extsb", "extsh"}
NO_GPR_31 = {"cmp", "cmpl", "tw", "mtcrf", "mtmsr", "mtspr", "mtsr", "mtsrin", "sync", "eieio", "isync", "dcbf", "dcbst",
             "dcbi", "dcbt", "dcbtst", "dcbz", "icbi", "tlbie", "tlbsync", "mcrxr", "ecowx"}


def written_registers(w):
    """The general registers an instruction writes (for the constant tracking only; unknown: all)."""
    op, name = w >> 26, name_of(w)
    if name is None:
        return range(32)
    base = name.rstrip(".")
    if op in (16, 17, 18, 19, 3, 10, 11) or op in (59, 63):
        return ()
    if op in (20, 21, 23, 24, 25, 26, 27, 28, 29):
        return (ra(w),)
    if op == 4:  # paired singles: only the update forms write a general register
        return (ra(w),) if base in ("psq_lux", "psq_stux") else ()
    if op == 31:
        if base in RA_WRITERS_31:
            return (ra(w),)
        if base in NO_GPR_31 or base.startswith(("stf", "stfs", "stfd", "stfiw")):
            return (ra(w),) if base.endswith("ux") else ()
        if base.startswith("st") or base.startswith(("lf",)):
            return (ra(w),) if base.endswith("ux") else ()
        if base == "stwcx":
            return ()
        return (rt(w), ra(w)) if base.endswith("ux") else (rt(w),)
    if base == "lmw":
        return range(rt(w), 32)
    if base.startswith(("st", "psq_st", "lf", "psq_l")):
        return (ra(w),) if base.endswith("u") else ()
    if base.startswith("l"):
        return (rt(w), ra(w)) if base.endswith("u") else (rt(w),)
    return (rt(w),)  # addi, addis, mulli, subfic, addic


def propagates(w):
    """An integer operation carries taint from its sources to what it writes: (sources, targets), or None. Per form
    (emit.py's rule takes rT, rA and rB as both, which over-marks callers' argument registers)."""
    op, name = w >> 26, name_of(w)
    if not name:
        return None
    base = name.rstrip(".")
    if op in (14, 15, 12, 13, 7, 8):  # addi, addis, addic(.), mulli, subfic: rT from rA (rA = 0: the number 0)
        return ({ra(w)} if ra(w) or op not in (14, 15) else set()), (rt(w),)
    if op in (24, 25, 26, 27, 28, 29, 21, 23):  # ori..andis., rlwinm, rlwnm: rA from rS (and rB)
        return ({rt(w), rb(w)} if op == 23 else {rt(w)}), (ra(w),)
    if op == 20:  # rlwimi: rA from rS and its old value
        return {rt(w), ra(w)}, (ra(w),)
    if op == 31:
        if base in RA_WRITERS_31:
            return {rt(w), rb(w)}, (ra(w),)
        if base in ("add", "addc", "adde", "addze", "addme", "subf", "subfc", "subfe", "subfze", "subfme", "neg",
                    "mullw", "mulhw", "mulhwu", "divw", "divwu", "addo", "subfo", "nego"):
            return {ra(w), rb(w)}, (rt(w),)
        if base in ("mr",):
            return {rt(w)}, (ra(w),)
    return None


class Model:
    def __init__(self, image, entries, listed=()):
        self.image = image
        self.entries = sorted(entries)
        self.listed = set(listed) if MUTANT != "list" else set()
        self.bodies = {}
        ends = self.entries[1:] + [max(image.text) + 4 if image.text else 0]
        for start, end in zip(self.entries, ends):
            self.bodies[start] = [(a, image.text[a]) for a in range(start, end, 4) if a in image.text]
        self.seeds = {a: set() for a in self.entries}
        self.taint = {}
        self.rules = {"data": set(), "stored": set(), "list": set(), "seeded": set()}
        for a in self.listed:
            i = bisect.bisect_right(self.entries, a) - 1
            if i >= 0:
                self.rules["list"].add(self.entries[i])
            else:
                print("yoshi: listed %08X is in no function" % a)
        self.hw_globals_data = {a for a, w in image.data_words if is_hardware(w) and w >> 28 in (0x0, 0xC)}
        self.hw_globals_stored = set()
        self.solve()

    def function_taint(self, start, seeded=True):
        words = self.bodies[start]
        tainted = set(self.seeds[start]) if seeded else set()
        for _, w in words:
            if name_of(w) in ("addis", "oris") and is_hardware_upper(w):
                tainted.add(rt(w) if name_of(w) == "addis" else ra(w))
        loads_global = {a for a, w, ea in self.absolute[start] if name_of(w) in INT_LOADS and ea in self.hw_globals}
        tainted |= self.returned_taint(start, record=seeded)
        for a, w in words:
            if a in loads_global:
                tainted.add(rt(w))
        slots = set()
        changed = True
        while changed:
            changed = False
            for _, w in words:
                name = name_of(w)
                if name in STORE_WORD and ra(w) == 1 and rt(w) in tainted and not name.endswith("x"):
                    if sext16(w) not in slots:
                        slots.add(sext16(w))
                        changed = True
                if name in ("lwz", "lwzu") and ra(w) == 1 and sext16(w) in slots and rt(w) not in tainted:
                    tainted.add(rt(w))
                    changed = True
                if MUTANT == "copy":
                    continue
                if w & 0xFC1FFFFF == 0x7C0903A6 and rt(w) in tainted and CTR not in tainted:  # mtctr
                    tainted.add(CTR)
                    changed = True
                if w & 0xFC1FFFFF == 0x7C0902A6 and CTR in tainted and rt(w) not in tainted:  # mfctr
                    tainted.add(rt(w))
                    changed = True
                if name and name.rstrip(".").endswith("ux") and {ra(w), rb(w)} & tainted and ra(w) not in tainted:
                    tainted.add(ra(w))  # an indexed update form: rA = rA + rB
                    changed = True
                p = propagates(w)
                if p and p[0] & tainted:
                    for r in p[1]:
                        if r not in tainted:
                            tainted.add(r)
                            changed = True
        return tainted, bool(loads_global)

    def returned_taint(self, start, record=True):
        """After a call to a function that may return a hardware address: r3 and what is made from it, followed in
        address order to the next call, return or jump. The accesses through them keep the test (local_checked);
        a callee-saved register (r14-r31) given one is tainted for the whole function. Tainting r3 for the whole
        function instead would mark nearly every access (r3 is in most of them)."""
        out = set()
        words = self.bodies[start]
        for k, (a, w) in enumerate(words):
            if not (w >> 26 == 18 and w & 1):
                continue
            disp = ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000
            callee = (disp if w & 2 else a + disp) & 0xFFFFFFFF
            if callee in self.returns_pass and callee not in self.returns_taint:
                # it returns what it was given (a constructor's this, a list's next): only when this call gives one
                before = self.taint.get(start, set())
                loads_global = {a2 for a2, w2, ea in self.absolute[start] if name_of(w2) in INT_LOADS and ea in self.hw_globals}
                if not any(self.reaches(start, k, r, before, loads_global) for r in range(3, 11)):
                    continue
            elif callee not in self.returns_taint:
                continue
            local = {3}
            for a2, w2 in words[k + 1:]:
                op = w2 >> 26
                regs = memory_registers(w2)
                if regs and set(regs) & local and record:
                    self.local_checked.add(a2)
                if op == 18 or w2 in (0x4E800020, 0x4E800420, 0x4E800021, 0x4E800421):
                    break
                p = propagates(w2)
                made = set(p[1]) if p and p[0] & local else set()
                for r in written_registers(w2):
                    local.discard(r)
                local |= made
                out |= {r for r in made if r >= 14}
                if not local:
                    break
        return out

    def reaches(self, start, k, r, tainted, loads_global, given=True):
        """Whether register r may hold a hardware address just before instruction k of the function: the last write
        of r before it (in address order) makes one (lis / oris of a hardware upper half, a hardware global's load,
        a copy or sum of a tainted register, a stack reload of one, a call that returns one in r3), or nothing in the
        function writes r and it was given one. The function's taint has no order (it says which registers ever
        hold one); this asks the write that reaches the call, return or jump, so a register that once held a
        hardware address isn't passed on everywhere. What it misses faults (see the module notes)."""
        words = self.bodies[start]
        for a, w in reversed(words[:k]):
            op = w >> 26
            if op == 18 and w & 1:  # a call: the volatile registers are its
                if r != 3 and not 14 <= r <= 31:
                    return False
                if r == 3:
                    disp = ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000
                    return ((disp if w & 2 else a + disp) & 0xFFFFFFFF) in self.returns_taint
                continue
            if r == CTR and w & 0xFC1FFFFF == 0x7C0903A6:
                return rt(w) in tainted
            if r not in written_registers(w):
                continue
            if name_of(w) in ("addis", "oris") and is_hardware_upper(w) or a in loads_global:
                return True
            if name_of(w) in ("lwz", "lwzu") and ra(w) == 1:
                return r in tainted  # a stack reload: the function's slots say
            p = propagates(w)
            return bool(p and p[0] & tainted and r in p[1])
        return given and r in self.seeds[start]

    def returns_hardware(self, start, tainted):
        loads_global = {a for a, w, ea in self.absolute[start] if name_of(w) in INT_LOADS and ea in self.hw_globals}
        # (given=False: a function handed a hardware address in r3 that leaves r3 alone is mostly a void one)
        return any(w == 0x4E800020 and self.reaches(start, k, 3, tainted, loads_global, given=False)
                   for k, (_, w) in enumerate(self.bodies[start]))

    def edges(self):
        """Per function: direct calls (bl), and the functions it continues into without a call: b / bc targets in
        other functions, and the next function when the last instruction may fall through (SWHD splits a function
        where a branch lands inside it)."""
        entry_set = set(self.entries)
        self.calls = {s: set() for s in self.entries}
        self.continues = {s: set() for s in self.entries}
        self.fall = {s: None for s in self.entries}
        for i, start in enumerate(self.entries):
            words = self.bodies[start]
            end = self.entries[i + 1] if i + 1 < len(self.entries) else None
            for a, w in words:
                op = w >> 26
                if op == 18:
                    disp = ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000
                elif op == 16:
                    disp = ((w & 0xFFFC) ^ 0x8000) - 0x8000
                else:
                    continue
                target = (disp if w & 2 else a + disp) & 0xFFFFFFFF
                owner = self.owner(target)
                if owner is None or owner == start and target != start:
                    continue
                if w & 1:
                    if target in entry_set:
                        self.calls[start].add(target)
                else:
                    self.continues[start].add(owner)
            real = [w for _, w in words if name_of(w) is not None]  # padding (zero words) after a return isn't code
            if real and end is not None:
                last = real[-1]
                unconditional = last >> 26 == 18 and not last & 1 or last in (0x4E800020, 0x4E800420, 0x4C000064) \
                    or (last >> 26 == 19 and (last >> 21) & 0x14 == 0x14 and not last & 1)
                if not unconditional:
                    self.continues[start].add(end)
                    self.fall[start] = end

    def pass_on(self, start, tainted):
        """Seeds for the functions this one calls or continues into: the tainted registers that reach the call
        (r3-r10, the arguments), the jump or the fall-through (all of them)."""
        loads_global = {a for a, w, ea in self.absolute[start] if name_of(w) in INT_LOADS and ea in self.hw_globals}
        words = self.bodies[start]
        regs = tainted - {1, 2}

        def give(target, k, candidates):
            new = {r for r in candidates - self.seeds[target] if self.reaches(start, k, r, tainted, loads_global)}
            self.seeds[target] |= new

        for k, (a, w) in enumerate(words):
            op = w >> 26
            if op == 18:
                disp = ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000
            elif op == 16:
                disp = ((w & 0xFFFC) ^ 0x8000) - 0x8000
            else:
                continue
            target = (disp if w & 2 else a + disp) & 0xFFFFFFFF
            owner = self.owner(target)
            if owner is None or owner == start and target != start:
                continue
            if w & 1:
                if op == 18 and owner == target:
                    give(target, k, regs & set(range(3, 11)))
            else:
                give(owner, k, regs)
        if words and self.fall[start] is not None:
            give(self.fall[start], len(words), regs)

    def owner(self, address):
        i = bisect.bisect_right(self.entries, address) - 1
        return self.entries[i] if i >= 0 else None

    def solve(self):
        self.absolute = {s: absolute_addresses(self.image, self.bodies[s]) for s in self.entries}
        self.hw_globals = set(self.hw_globals_data)
        self.returns_taint = set()
        self.returns_pass = set()
        self.local_checked = set()
        self.edges()
        entry_set = set(self.entries)
        for _ in range(200):
            before = (len(self.hw_globals), sum(len(v) for v in self.seeds.values()), len(self.returns_taint),
                      len(self.returns_pass), len(self.local_checked))
            for start in self.entries:
                tainted, loads = self.function_taint(start)
                self.taint[start] = tainted
                for a, w, ea in self.absolute[start]:
                    if name_of(w) in STORE_WORD and rt(w) in tainted:
                        self.hw_globals.add(ea)
                        self.hw_globals_stored.add(ea)
                if 3 in tainted and start not in self.returns_taint:
                    # made inside (from no argument): every caller gets one; else only callers that give one
                    own = self.function_taint(start, seeded=False)[0] if self.seeds[start] else tainted
                    if self.returns_hardware(start, own):
                        self.returns_taint.add(start)
                    elif start not in self.returns_pass and self.returns_hardware(start, tainted):
                        self.returns_pass.add(start)
                if tainted - {1, 2}:
                    self.pass_on(start, tainted)
            if (len(self.hw_globals), sum(len(v) for v in self.seeds.values()), len(self.returns_taint),
                    len(self.returns_pass), len(self.local_checked)) == before:
                break
        else:
            raise SystemExit("yoshicpu: the taint did not settle in 200 rounds")
        for start in self.entries:
            _, loads = self.function_taint(start)
            if loads:
                ea_data = any(ea in self.hw_globals_data for _, w, ea in self.absolute[start] if name_of(w) in INT_LOADS)
                self.rules["data" if ea_data else "stored"].add(start)
            if self.seeds[start]:
                self.rules["seeded"].add(start)
        self.all_checked = self.rules["data"] | self.rules["stored"] | self.rules["list"]
        self.function_of = {}
        for start in self.entries:
            for a, _ in self.bodies[start]:
                self.function_of[a] = start

    def checked(self, address):
        """True when the access at `address` keeps the hardware test."""
        w = self.image.text.get(address)
        start = self.function_of.get(address)
        if w is None or start is None:
            return True
        regs = memory_registers(w)
        if regs is None:
            return True
        if start in self.all_checked or regs[0] == 0 or address in self.local_checked:
            return True
        return bool(set(regs) & self.taint[start])


_LINE = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/\s*$")
_ACCESS = re.compile(r"\b(ld|st)(8|16|32|64)\(|\b(ldf|stf)(32|64)\(|\bpsq_(load|store)(_l)?\(")


def _rename(m):
    if m.group(1):
        return "y%s%s(" % (m.group(1), m.group(2))
    if m.group(3):
        return "y%s%s(" % (m.group(3), m.group(4))
    return "ypsq_%s%s(" % (m.group(5), m.group(6) or "")


def transform(text, model, counts):
    """One generated file: each line an instruction comment ends, whose instruction is a load or store the model
    leaves unchecked, takes the unchecked accessors."""
    out = []
    for line in text.splitlines(keepends=True):
        m = _LINE.search(line)
        if m and _ACCESS.search(line):
            a = int(m.group(1), 16)
            if model.checked(a):
                counts["checked"] += len(_ACCESS.findall(line))
            else:
                n = len(_ACCESS.findall(line))
                line = _ACCESS.sub(_rename, line)
                counts["unchecked"] += n
        elif _ACCESS.search(line):
            counts["checked_other"] += len(_ACCESS.findall(line))
        out.append(line)
    return "".join(out)


_LISTED = re.compile(r"^(?:s_|si_|fi_|f_|e_)?([0-9A-Fa-f]{8})(?:_orig|_rc)?$")


def load_list(path):
    """Guest functions, one a line: hex, or a name the verify log prints (s_XXXXXXXX, si_, f_, _orig)."""
    if not path:
        return set()
    out = set()
    for line in Path(path).read_text().splitlines():
        line = line.split("#")[0].strip()
        if not line:
            continue
        m = _LISTED.match(line.split()[0])
        if not m:
            raise SystemExit("yoshicpu: %s: not a guest function: %r" % (path, line))
        out.add(int(m.group(1), 16))
    return out


TITLE_MARK = '__attribute__((visibility("default"))) const int wii_recomp_title_yoshi_mem = 1;'

# Stage-2 sub-words (each default off, also under the model; not exact as known: see yoshi_mem.h):
#   WII_YOSHI_TRUST_EABI: SWHD's trusting form (callee-saved registers in locals neither stored before a call nor read
#     after; needs a build without NX_WII_SWHD_WB_SAVED, which takes precedence in swhd_ppc.h);
#   WII_YOSHI_NO_LR: no return address stored at a direct call to a function that doesn't read LR as data (and isn't
#     kept in emit.py's form / a runtime hook); everything else keeps it (PPC_SET_LR_KEEP);
#   WII_YOSHI_HOST_F32: the host's single conversions (swhd_ppc.h).
SUBWORDS = {"WII_YOSHI_TRUST_EABI": "WII_SWHD_TRUST_EABI", "WII_YOSHI_NO_LR": "WII_SWHD_NO_LR",
            "WII_YOSHI_HOST_F32": "WII_YOSHI_HOST_F32"}


def subwords():
    return [w for w in SUBWORDS if os.environ.get(w, "0") == "1"]


def is_mflr(w):
    return w & 0xFC1FFFFF == 0x7C0802A6


def reads_register(w, r):
    """Does the instruction read general register r (as a source)? Over-approximate."""
    name = name_of(w)
    if name is None:
        return True
    op = w >> 26
    base_read = ra(w) == r and r != 0  # rA = 0 in an address or addi / addis is the number 0, not r0
    if op in D_MEMORY_OPS or op in (14, 15):
        return base_read or (name.startswith(("st", "psq_st")) and rt(w) == r)
    if op == 31 and (name.startswith(("l", "st", "dcb", "icb", "psq")) or name in ("stwcx.", "eciwx", "ecowx")):
        return base_read or rb(w) == r or (name.startswith("st") and rt(w) == r)
    if name.startswith(("st", "psq_st")) or name in ("stwcx.",):
        return rt(w) == r or ra(w) == r or (op == 31 and rb(w) == r)
    if op in (24, 25, 26, 27, 28, 29, 20, 21, 23):
        return rt(w) == r or (op == 23 and rb(w) == r) or (op == 20 and ra(w) == r)
    if op == 31:
        return r in (rt(w), ra(w), rb(w)) and not name.startswith("mf")
    return ra(w) == r or rb(w) == r


def lr_readers(model):
    """Functions that use LR's value other than to save it in their frame (stw rD, d(r1)) and put it back."""
    out = set()
    if MUTANT == "noreaders":
        return out
    for start, words in model.bodies.items():
        for k, (a, w) in enumerate(words):
            if not is_mflr(w):
                continue
            d = rt(w)
            for a2, w2 in words[k + 1:]:
                if name_of(w2) in ("stw", "stwu") and rt(w2) == d and ra(w2) == 1:
                    continue  # saved in the frame
                if w2 & 0xFC1FFFFF == 0x7C0803A6 and rt(w2) == d:
                    continue  # mtlr rD: put back
                if reads_register(w2, d):
                    out.add(start)
                    break
                if d in written_registers(w2):
                    break
    changed = True
    while changed:  # a function that continues into a reader (tail jump, split) reads it too
        changed = False
        for start in model.entries:
            if start not in out and model.continues[start] & out:
                out.add(start)
                changed = True
    return out


_SET_LR = re.compile(r"\bPPC_SET_LR\(")


def keep_lr(text, model, readers, hooks, counts):
    out = []
    for line in text.splitlines(keepends=True):
        if "PPC_SET_LR(" in line:
            m = _LINE.search(line)
            keep = True
            if m:
                a, w = int(m.group(1), 16), int(m.group(2), 16)
                if w >> 26 == 18 and w & 1:
                    disp = ((w & 0x03FFFFFC) ^ 0x02000000) - 0x02000000
                    target = (disp if w & 2 else a + disp) & 0xFFFFFFFF
                    keep = target in readers or target in hooks or target not in model.bodies
            if keep:
                line = _SET_LR.sub("PPC_SET_LR_KEEP(", line)
                counts["lr_kept"] += 1
            else:
                counts["lr_elided"] += 1
        out.append(line)
    return "".join(out)


def apply(generated, dol_bytes, entries, hooks=()):
    """After swhd_wii.py has written the title: the unchecked accessors where the model allows, the model's word in
    swhd_funcs.h (yoshi_mem.h comes in through swhd_ppc.h) and the title's mark (the runtime's checks)."""
    generated = Path(generated)
    listed = load_list(os.environ.get("WII_YOSHI_HW_FUNCS", ""))
    model = Model(Image(dol_bytes), entries, listed)
    counts = {"checked": 0, "unchecked": 0, "checked_other": 0, "lr_kept": 0, "lr_elided": 0}
    words = subwords()
    readers = lr_readers(model) if "WII_YOSHI_NO_LR" in words else set()
    for path in sorted(generated.glob("swhd_code_*.c")) + [generated / "swhd_inline_leaves.h"]:
        if path.exists():
            text = transform(path.read_text(), model, counts)
            if "WII_YOSHI_NO_LR" in words:
                text = keep_lr(text, model, readers, set(hooks), counts)
            path.write_text(text)
    funcs = generated / "swhd_funcs.h"
    defines = "#define WII_CPU_MODEL_YOSHI 1\n" + "".join("#define %s 1\n" % SUBWORDS[w] for w in words)
    funcs.write_text(defines + funcs.read_text())
    glue = sorted(generated.glob("swhd_glue_*.c"))[-1]
    glue.write_text(glue.read_text() + TITLE_MARK + "\n")
    lines = [
        "yoshi: memory model on (WII_CPU_MODEL=yoshi): accesses unchecked %d, checked %d (+%d not tied to one load or "
        "store)" % (counts["unchecked"], counts["checked"], counts["checked_other"]),
        "yoshi: functions all-checked: data hardware globals %d, stored hardware globals %d, list %d (of %d listed); "
        "callees given tainted arguments %d; hardware globals %d (data %d, stored %d); small data r13=%s r2=%s" % (
            len(model.rules["data"]), len(model.rules["stored"]), len(model.rules["list"]), len(listed),
            len(model.rules["seeded"]), len(model.hw_globals), len(model.hw_globals_data), len(model.hw_globals_stored),
            "%08X" % model.image.sda[13] if model.image.sda[13] is not None else "?",
            "%08X" % model.image.sda[2] if model.image.sda[2] is not None else "?"),
    ]
    lines.append("yoshi: sub-words: %s" % (" ".join(w[len("WII_YOSHI_"):].lower() for w in words) or "none"))
    if "WII_YOSHI_NO_LR" in words:
        lines.append("yoshi: return address stores kept %d, left out %d (%d functions read LR as data)" % (
            counts["lr_kept"], counts["lr_elided"], len(readers)))
    if MUTANT:
        lines.append("yoshi: MUTANT %s (a test build)" % MUTANT)
    (generated / "yoshi_report.txt").write_text("\n".join(lines) + "\n" + "".join(
        "all-checked %08X %s\n" % (a, rule) for rule in ("data", "stored", "list") for a in sorted(model.rules[rule])))
    print("\n".join(lines))
    return model, counts
