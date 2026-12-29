# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Switch statements for swhd_wii.py (translation word WII_SWHD_JT_SWITCH=1).

A compiler's switch is `cmplwi rX, N; bgt default; lis/addi table; rlwinm rO, rX, 2, 0, 29; lwzx rE, table, rO; mtctr rE;
bctr`. functions.py makes every word of data that points at code a function start, so each case became a function of its
own and the bctr an indirect tail jump whose one-entry site cache misses whenever the case changes.

find() recognises the pattern strictly: the bounds check must lie on the only path to the bctr (nothing branches in
between), the index loaded with must be the one compared, and the table must be initialised data of the program whose
words are all code. plan() then puts the cases back into the function around the bctr, where nothing but the table (or
code inside that function) refers to them; a table with a case that is called, stored elsewhere, replaced, or branched
to from outside stays an indirect jump.

What the site becomes (jump()) doesn't trust any of that: the index only picks which case to compare the address really
loaded (CTR) with, and an address that isn't that case's takes the indirect path as before. So an index out of range,
or a table the program wrote over, behaves as without the word. The cases keep emit.py's functions for anything that
still enters one by address.

What does change is where interrupts are taken: a case entered as a function polled there with every register written
back; now the loop turn that reaches it polls, with registers in locals, as SWHD's loops do (swhd_ppc.h, PPC_LOOP).
WII_SWHD_LOOP_POLL=0 (a debugging word) turns those polls off too: a loop made of a switch then has none."""
import bisect

BCTR = 0x4E800420
WINDOW = 40  # instructions looked at before a bctr
MAX_CASES = 1024
NO_GPR_WRITTEN = {36, 38, 44, 48, 50, 52, 54, 56, 60, 59, 63}  # stores, float loads and stores, float arithmetic
BASE_WRITTEN = {37, 39, 45, 49, 51, 53, 55, 57, 61}  # the same with update


def sext16(v):
    return v - 0x10000 if v & 0x8000 else v


class Targets(int):
    """The cases of a table for SWHD's analyses, which read jump_tables as (address of the first case, count) with
    the cases one instruction apart (first + 4 * k): here first + 4 * k is the k-th case, wherever it is."""

    def __new__(cls, targets):
        self = super().__new__(cls, targets[0])
        self.targets = tuple(targets)
        return self

    def __add__(self, offset):
        return self.targets[offset >> 2]

    def __reduce__(self):
        return Targets, (self.targets,)


class Table:
    def __init__(self, site, address, cases, hint):
        self.site, self.address, self.cases, self.hint = site, address, cases, hint

    @property
    def distinct(self):
        return sorted(set(self.cases))


def direct_target(addr, w):
    """Where a b, bc, bl or bcl goes, or None."""
    op = w >> 26
    if op == 18:
        off = w & 0x03FFFFFC
        off -= 0x04000000 if off & 0x02000000 else 0
    elif op == 16:
        off = sext16(w & 0xFFFC)
    else:
        return None
    return ((0 if w & 2 else addr) + off) & 0xFFFFFFFF


def _written_fields(w):
    """CR fields an instruction may write (all for anything unusual)."""
    op, xo = w >> 26, (w >> 1) & 0x3FF
    if op in (10, 11) or (op in (31, 63, 4) and xo in (0, 32)):
        return {(w >> 23) & 7}
    if op in (13, 28, 29):
        return {0}
    if op in (20, 21, 23):
        return {0} if w & 1 else set()
    if op in (31, 59, 63, 4):
        return set(range(8)) if w & 1 or xo in (144, 512, 64, 96) else set()
    if op == 19:
        return set(range(8))
    return set()


def _simulate(word, start, site, resets):
    """The symbols registers hold just before `site`, following the code from `start` straight on; forgotten where
    another path may join. Returns (ctr, registers, bounds)."""
    regs, compared, bounds, ctr = {}, {}, {}, None
    fresh = [0]

    def value(r):
        if r not in regs:
            fresh[0] += 1
            regs[r] = ("any", fresh[0])
        return regs[r]

    for a in range(start, site, 4):
        if a in resets:
            regs, compared, bounds, ctr = {}, {}, {}, None
        w = word(a)
        op, d, ra, rb = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        xo = (w >> 1) & 0x3FF
        for f in _written_fields(w):
            compared.pop(f, None)
        if op == 10 and not w & 0x00200000:  # cmplwi (32 bits)
            compared[d >> 2] = (value(ra), w & 0xFFFF)
            continue
        if op in (10, 11) or op in NO_GPR_WRITTEN:
            continue
        if op in BASE_WRITTEN:
            regs[ra] = ("any", ("at", a, 1))
            continue
        if op == 16 and not w & 3:  # bc: on the way past `bgt field, default` (or bge), the index is in range
            field, bit = ra >> 2, ra & 3
            if field in compared:
                sym, limit = compared[field]
                if d & 0x1E == 12 and bit == 1:
                    bounds[sym] = limit + 1
                elif d & 0x1E == 4 and bit == 0:  # bge
                    bounds[sym] = limit
            if not d & 4:  # counts CTR down
                ctr = None
            continue
        if op == 15 and ra == 0:  # lis
            regs[d] = ("const", (w & 0xFFFF) << 16)
            continue
        if op == 14 and ra and value(ra)[0] == "const":  # addi
            regs[d] = ("const", (value(ra)[1] + sext16(w & 0xFFFF)) & 0xFFFFFFFF)
            continue
        if op == 24 and value(d)[0] == "const":  # ori
            regs[ra] = ("const", value(d)[1] | (w & 0xFFFF))
            continue
        if op == 21 and (w & 0xFFFF) == (2 << 11 | 29 << 1):  # rlwinm rA, rS, 2, 0, 29
            regs[ra] = ("times4", value(d))
            continue
        if op == 31 and xo == 444 and d == rb and not w & 1:  # mr
            regs[ra] = value(d)
            continue
        if op == 31 and xo == 23 and ra:  # lwzx
            x, y = value(ra), value(rb)
            x, y = (y, x) if x[0] == "times4" else (x, y)
            regs[d] = ("entry", x[1], y[1]) if x[0] == "const" and y[0] == "times4" else ("any", ("load", a))
            continue
        if op == 31 and xo == 266 and not w & 0x401:  # add
            x, y = value(ra), value(rb)
            x, y = (y, x) if x[0] == "times4" else (x, y)
            regs[d] = ("slot", x[1], y[1]) if x[0] == "const" and y[0] == "times4" else ("any", ("sum", a))
            continue
        if op == 32 and ra:  # lwz
            x = value(ra)
            regs[d] = ("entry", (x[1] + sext16(w & 0xFFFF)) & 0xFFFFFFFF, x[2]) if x[0] == "slot" else ("any", ("load", a))
            continue
        if w & 0xFC1FFFFF == 0x7C0903A6:  # mtctr
            ctr = value(d)
            continue
        if op in (16, 17, 18, 19) or op == 46 or (op == 31 and xo in (533, 597)):
            regs, compared, bounds, ctr = {}, {}, {}, None  # calls, returns, traps, lmw, string loads
            continue
        if op == 31 and xo == 467:  # mtspr (the counter by its number included): nothing in a register changes
            if ((w >> 16) & 31) == 9:
                ctr = None
            continue
        # Anything else may write its first two register fields.
        regs[d] = ("any", ("at", a, 0))
        regs[ra] = ("any", ("at", a, 1))
    return ctr, regs, bounds


def find(p, read_data, starts):
    """The tables of the program: {bctr address: Table}. p: SWHD's Program (word, text_lo, text_hi); read_data(address):
    a word of initialised data or None; starts: known function starts (another way in)."""
    word = p.word
    joins, sites = set(starts), []
    for a in range(p.text_lo, p.text_hi, 4):
        w = word(a)
        if w == BCTR:
            sites.append(a)
        t = direct_target(a, w)
        if t is not None:
            joins.add(t)
    found = {}
    for site in sites:
        ctr, regs, bounds = _simulate(word, max(p.text_lo, site - 4 * WINDOW), site, joins)
        if site in joins or not ctr or ctr[0] != "entry" or ctr[2] not in bounds:
            continue
        _, address, index = ctr
        count = bounds[index]
        if not 2 <= count <= MAX_CASES or address & 3:
            continue
        cases = [read_data(address + 4 * k) for k in range(count)]
        if any(t is None or t & 3 or not p.text_lo <= t < p.text_hi for t in cases):
            continue
        hint = next(("c->r[%d]" % r for r in sorted(regs) if regs[r] == index), None) or \
            next(("(c->r[%d] >> 2)" % r for r in sorted(regs) if regs[r] == ("times4", index)), None)
        found[site] = Table(site, address, cases, hint)
    return found


def pointers_to_code(p, sections, tables):
    """Code addresses that data outside the tables holds, or that code makes with lis and addi/ori."""
    slots = {t.address + 4 * k for t in tables.values() for k in range(len(t.cases))}
    found = set()
    for address, words in sections:
        for k, w in enumerate(words):
            if p.text_lo <= w < p.text_hi and not w & 3 and address + 4 * k not in slots:
                found.add(w)
    high = {}
    for a in range(p.text_lo, p.text_hi, 4):  # functions.py's built_pointers
        w = p.word(a)
        op, d, ra = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        if op == 15 and ra == 0:
            high[d] = (w & 0xFFFF) << 16
        elif op == 14 and ra in high:
            found.add((high[ra] + sext16(w & 0xFFFF)) & 0xFFFFFFFF)
        elif op == 24 and d in high:
            found.add(high[d] | w & 0xFFFF)
    return found


def grower(p):
    """plan()'s grow: SWHD's Recompiler._fixpoint, from a list of the program's branches made once."""
    branches = []
    for a in range(p.text_lo, p.text_hi, 4):
        w = p.word(a)
        if w >> 26 in (16, 18) and not w & 1:
            t = direct_target(a, w)
            if p.text_lo <= t < p.text_hi:
                branches.append((a, t))

    def grow(entries):
        entries = set(entries)
        while True:
            order = sorted(entries)
            new = {t for a, t in branches if t not in entries and bisect.bisect_right(order, a) != bisect.bisect_right(order, t)}
            if not new:
                return entries
            entries |= new
    return grow


def plan(tables, entries, hard, grow):
    """Which tables' cases go back into their function. entries: every function start; hard: those that must stay
    one; grow(entries): entries with SWHD's own additions (a branch into the middle of another function).
    Returns (tables by site, entries)."""
    active = {s: t for s, t in tables.items() if not hard.intersection(t.cases)}
    while True:
        soft = {c for t in active.values() for c in t.cases}
        left = set(entries) - soft
        order = sorted(left)
        dropped = set()
        for site, t in active.items():
            at = bisect.bisect_right(order, site) - 1
            low, high = t.distinct[0], t.distinct[-1]
            if at < 0 or low < order[at]:
                dropped.add(site)
                continue
            between = order[at + 1:bisect.bisect_right(order, max(high, site))]
            if hard.intersection(between):
                dropped.add(site)
            else:  # code nothing refers to, between the cases
                left.difference_update(between)
        if not dropped:
            left = grow(left)
            order = sorted(left)

            def function(a):
                return bisect.bisect_right(order, a)
            dropped = {s for s, t in active.items() if any(function(c) != function(s) or c in left for c in t.distinct)}
            if not dropped:
                return active, left
        active = {s: t for s, t in active.items() if s not in dropped}


def jump(table, addr, otherwise):
    """The C of a bctr whose cases are labels of its function; otherwise: the indirect jump as without the word."""
    goto = "if (c->ctr == 0x%08Xu) goto L_%08X; break;"
    back = "PPC_LOOP(); " if table.distinct[0] <= addr else ""  # may close a loop, as SWHD's branch() does
    if table.hint is None:  # the index is gone: by address
        cases = " ".join("case 0x%08Xu: goto L_%08X;" % (t, t) for t in table.distinct)
        return "%sswitch (c->ctr) { %s } %s" % (back, cases, otherwise)
    cases = []
    for t in table.distinct:
        cases.append(" ".join("case %d:" % k for k, c in enumerate(table.cases) if c == t) + " " + goto % (t, t))
    return "%sswitch (%s) { %s } %s" % (back, table.hint, " ".join(cases), otherwise)
