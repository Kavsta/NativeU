"""(recomp-fused) The Green Hills compiler's callee-saved FPR save slots kept in C locals instead of the guest stack.

A GHS function that uses f14-f31 saves each in its prologue and reloads it in its epilogues:

    stwu  r1, -N(r1)
    stfd  f31, X(r1)          ps0 as a double
    ps_merge10 f31, f31, f31  ps0 <-> ps1 (or ps_merge11: ps0 = ps1)
    stfs  f31, Y(r1)          ps1 as a single
    ...
    lfs   f31, Y(r1)          both halves = the saved ps1
    lfd   f31, X(r1)          ps0
    isync
    ...  addi r1, r1, N; blr

On the Switch every one of these is a byte-swapped guest memory access (and the single one a conversion each way).
The two slots are the compiler's own: no C object lives there, so the compiled program reaches them only through these
instructions (and the compiler's own r11-based helpers, refused below) (no C++ exception unwinder in the game reads them; Mono's unwinder reads only frames of Mono's own code,
which never uses paired singles). frame_slots() finds the functions where that can be shown from the code alone, and the
translation (ppc2c, fork_passes) then keeps the saved values in function locals: the store becomes an assignment, the
reload a read, bit for bit what the memory round trip gives (stfd/lfd move the bits; stfs then lfs is
ppc_stfs_lfs, ppc.h, or a plain copy when the value is known to be single precision). WWHD_RECOMP_FPR_SLOTS=1 turns it on
(default off: the control flow of the touched functions changes, so an older PGO profile drops theirs); off keeps
the memory form.

A function qualifies when:
- the prologue (a straight run from the entry: no branch target, no branch) holds stwu r1, -N(r1) as the first write of
  r1, then for one or more of f14-f31 the triple stfd fN, X(r1) / ps_merge10|11 fN, fN, fN / stfs fN, Y(r1), with fN not
  written otherwise in between;
- walking every path from the entry (the function's own code only), r1 has one known state at each instruction
  (before the frame, the frame, after the epilogue's restore), the frame is left only by an epilogue restore (addi r1,
  r1|r11, n; lwz r1, 0(r1); mr r1, r11), every exit is blr or a tail branch after that restore, there is no indirect
  jump (bctr), conditional return, or fall-through past the end, and no update-form or indexed access through r1 but
  the prologue's stwu; before the frame and after its restore no access below r1 (where the frame is or was);
- in the frame, every access through r1 that overlaps a slot is the slot's save or one of its reloads (lfd fN, X(r1) /
  lfs fN, Y(r1), same N), and every load into fN anywhere in the function is one of those reloads (an r11-based
  epilogue disqualifies);
- nothing enters the function but its entry: no branch from other code and no relocation into its body, no instruction
  hook inside (the caller checks the recompiler's entries, hooks and sites).
Pure functions over instruction words: tested in test_slotelide.py.
"""

PRE, FRAME, POST = 0, 1, 2
PROLOGUE_MAX = 64


def _sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def _target(w, a):
    op = w >> 26
    if op == 18:
        return (_sext(w & 0x03FFFFFC, 26) + (0 if w & 2 else a)) & 0xFFFFFFFF
    if op == 16:
        return (_sext(w & 0xFFFC, 16) + (0 if w & 2 else a)) & 0xFFFFFFFF
    return None


# D-form loads and stores: op -> (size, is_store, update, fpr)
_DFORM = {32: (4, 0, 0, 0), 33: (4, 0, 1, 0), 34: (1, 0, 0, 0), 35: (1, 0, 1, 0), 36: (4, 1, 0, 0), 37: (4, 1, 1, 0),
          38: (1, 1, 0, 0), 39: (1, 1, 1, 0), 40: (2, 0, 0, 0), 41: (2, 0, 1, 0), 42: (2, 0, 0, 0), 43: (2, 0, 1, 0),
          44: (2, 1, 0, 0), 45: (2, 1, 1, 0), 48: (4, 0, 0, 1), 49: (4, 0, 1, 1), 50: (8, 0, 0, 1), 51: (8, 0, 1, 1),
          52: (4, 1, 0, 1), 53: (4, 1, 1, 1), 54: (8, 1, 0, 1), 55: (8, 1, 1, 1)}


def _access(w):
    """(base register, offset, size, update) of a D-form / psq / lmw / stmw memory access, or None"""
    op = w >> 26
    d, a = (w >> 21) & 31, (w >> 16) & 31
    if op in _DFORM:
        size, _, upd, _ = _DFORM[op]
        return a, _sext(w & 0xFFFF, 16), size, upd
    if op in (46, 47):  # lmw stmw
        return a, _sext(w & 0xFFFF, 16), 4 * (32 - d), 0
    if op in (56, 57, 60, 61):  # psq_l psq_lu psq_st psq_stu (two singles at most: 8 bytes)
        return a, _sext(w & 0xFFF, 12), 8, op in (57, 61)
    return None


def _indexed_r1(w):
    """an indexed (X-form) memory access or an indexed update with r1 as rA or rB"""
    if w >> 26 == 31:
        xo = (w >> 1) & 0x3FF
        a, b = (w >> 16) & 31, (w >> 11) & 31
        mem = xo in (23, 55, 87, 119, 279, 311, 343, 375, 151, 183, 215, 247, 407, 439, 535, 567, 599, 631, 663, 695,
                     727, 759, 983, 20, 150, 534, 662, 790, 918, 1014, 86, 54, 278, 246, 470, 982, 533, 661, 597, 725)
        return mem and 1 in (a, b)
    if w >> 26 == 4 and (w >> 1) & 31 in (6, 7):  # psq_lx psq_stx (+u)
        return 1 in ((w >> 16) & 31, (w >> 11) & 31)
    return False


def _writes_r1(w):
    """the instruction may write r1 (a GPR destination of 1, or an update form with rA = 1)"""
    op = w >> 26
    d, a = (w >> 21) & 31, (w >> 16) & 31
    acc = _access(w)
    if acc and acc[3] and a == 1:
        return True
    if op in (32, 33, 34, 35, 40, 41, 42, 43, 7, 8, 12, 13, 14, 15):  # loads into rD, addi-family into rD
        return d == 1
    if op == 46:  # lmw rD.. : r1 only if rD <= 1
        return d <= 1
    if op in (20, 21, 23, 24, 25, 26, 27, 28, 29, 30):  # rlwimi rlwinm rlwnm ori oris xori xoris andi. andis. (rA)
        return a == 1
    if op == 31:
        xo = (w >> 1) & 0x3FF
        if xo in (28, 60, 124, 284, 316, 412, 444, 476, 24, 536, 792, 824, 954, 922, 26, 0x1A, 58):  # logical/shift: rA
            return a == 1
        if xo in (339, 371, 19, 83, 23, 55, 87, 119, 279, 311, 343, 375, 534, 790, 20):  # mfspr mftb mfcr mfmsr loads
            return d == 1
        return d == 1 and xo not in (0, 32, 4, 86, 54, 278, 246, 470, 982, 1014, 598, 854, 151, 183, 215, 247, 407,
                                     439, 662, 918, 150, 144, 467, 663, 695, 727, 759, 983)
    return False


def _restore(w):
    """an epilogue's restore of r1"""
    op = w >> 26
    d, a = (w >> 21) & 31, (w >> 16) & 31
    if op == 14 and d == 1 and a in (1, 11):
        return True
    if op == 32 and d == 1 and a == 1 and w & 0xFFFF == 0:  # lwz r1, 0(r1)
        return True
    return op == 31 and (w >> 1) & 0x3FF == 444 and a == 1 and d == 11 and (w >> 11) & 31 == 11  # mr r1, r11


def _fpr_dest(w):
    """the FPR an instruction writes, or None"""
    op = w >> 26
    d = (w >> 21) & 31
    if op in (48, 49, 50, 51, 56, 57, 59):
        return d
    if op == 31 and (w >> 1) & 0x3FF in (535, 567, 599, 631):
        return d
    if op == 63 and (w >> 1) & 0x3FF not in (0, 32, 64, 711, 134, 38, 70):
        return d
    if op == 4:
        xo5, xo = (w >> 1) & 31, (w >> 1) & 0x3FF
        if xo5 == 7 or xo in (0, 32, 64, 96, 1014):
            return None
        return d
    return None


def _is_merge11(w, n):
    """ps_merge10 fN, fN, fN (the halves swapped: GHS's form) or ps_merge11 fN, fN, fN (ps0 = ps1)"""
    return w >> 26 == 4 and (w >> 1) & 0x3FF in (592, 624) and (w >> 21) & 31 == n and (w >> 16) & 31 == n and (w >> 11) & 31 == n


def internal_targets(word, start, end):
    """direct branch targets inside [start, end) of the branches in it"""
    t = set()
    for a in range(start, end, 4):
        x = _target(word(a), a)
        if x is not None and start <= x < end and not (word(a) >> 26 == 18 and word(a) & 1):
            t.add(x)
    return t


def _is_memory(w):
    op = w >> 26
    if op in _DFORM or op in (46, 47, 56, 57, 60, 61):
        return True
    if op == 4 and (w >> 1) & 31 in (6, 7):
        return True
    return op == 31 and _indexed_r1((w & ~(31 << 16)) | (1 << 16))  # an X-form memory access (whatever its registers)


def _gpr_flow(w):
    """(source GPRs, destination GPRs) of an integer instruction, over-approximated; memory accesses and
    instructions without a GPR destination give ((), ())"""
    op = w >> 26
    d, a, b = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
    if op in (14, 15):  # addi addis: (rA|0)
        return ({a} if a else set()), {d}
    if op in (7, 8, 12, 13):  # mulli subfic addic addic.
        return {a}, {d}
    if op in (24, 25, 26, 27, 28, 29, 21):  # ori oris xori xoris andi. andis. rlwinm: rS -> rA
        return {d}, {a}
    if op == 20:  # rlwimi: rS, rA -> rA
        return {d, a}, {a}
    if op == 23:  # rlwnm
        return {d, b}, {a}
    if op == 31 and not _is_memory(w):
        return {d, a, b}, {d, a}
    return set(), set()


def derived_from_r1(word, start, end):
    """GPRs that may hold a value computed from r1 in [start, end) (flow-insensitive): an integer instruction with a
    source in r1 or in such a register makes its destinations such registers too (_gpr_flow). Memory accesses only
    use r1 as a base. r1 itself is not in the set."""
    der = set()
    while True:
        n = len(der)
        for a in range(start, end, 4):
            src, dst = _gpr_flow(word(a))
            if src & (der | {1}):
                der |= dst
        der.discard(1)
        if len(der) == n:
            return der


def frame_slots(word, start, end, targets=None):
    """{address: (kind, n, offset)} for the function [start, end), kind save8/save4/load8/load4; {} when it does not
    qualify (see the module text). word(addr) -> instruction; targets: branch targets inside the function's own code
    (its labels: a straight prologue stops at one)."""
    if targets is None:
        targets = internal_targets(word, start, end)
    # 1. the prologue
    frame_at = None
    pend8, merged, slots, saves = {}, {}, {}, {}
    a = start
    for _ in range(PROLOGUE_MAX):
        if a >= end or (a != start and a in targets):
            break
        w = word(a)
        op = w >> 26
        if op in (16, 18, 19, 17) or (op == 31 and (w >> 1) & 0x3FF in (4, 20, 150, 598, 854)):
            break
        if frame_at is None:
            if op == 37 and (w >> 21) & 31 == 1 and (w >> 16) & 31 == 1 and w & 0x8000:
                frame_at = a
            elif _writes_r1(w):
                return {}
            a += 4
            continue
        n = (w >> 21) & 31
        if op == 54 and (w >> 16) & 31 == 1 and n >= 14 and n not in pend8 and n not in slots:
            pend8[n] = (_sext(w & 0xFFFF, 16), a)
        elif _is_merge11(w, n) and n in pend8 and n not in merged:
            merged[n] = a
        elif op == 52 and (w >> 16) & 31 == 1 and n in merged:
            slots[n] = (pend8[n][0], _sext(w & 0xFFFF, 16))
            saves[pend8[n][1]] = ("save8", n, pend8[n][0])
            saves[a] = ("save4", n, slots[n][1])
            del pend8[n], merged[n]
        else:
            fd = _fpr_dest(w)
            if fd is not None:
                pend8.pop(fd, None)  # written between its stfd and its stfs: not the idiom
                merged.pop(fd, None)
            if _writes_r1(w):
                break  # (an epilogue's restore in a function without branches: the walk below checks every write)
        a += 4
    if not slots:
        return {}
    # registers that may hold an address derived from r1 (flow-insensitive, over-approximated): an FPR load through
    # one of them could read a slot (GHS's r11-based epilogues: addi r11, r1, n / mr r29, r1; addi r11, r29, n)
    derived = derived_from_r1(word, start, end)
    if 11 in derived:
        return {}  # r11 from r1: GHS's save/restore helpers reach the frame through it
    ranges = {}
    for n, (x, y) in slots.items():
        ranges[n] = ((x, x + 8), (y, y + 4))
    # 2. every path from the entry
    state = {start: PRE}
    work = [start]
    loads = {}
    while work:
        a = work.pop()
        st = state[a]
        if not (start <= a < end):
            return {}
        w = word(a)
        op = w >> 26
        nxt = []
        if a == frame_at:
            if st != PRE:
                return {}
            st2 = FRAME
        elif _writes_r1(w):
            if st != FRAME or not _restore(w):
                return {}
            st2 = POST
        else:
            st2 = st
        if _indexed_r1(w):
            return {}
        acc = _access(w)
        if acc and acc[0] == 1 and a != frame_at:  # (update forms through r1 write r1: refused above)
            base, off, size, upd = acc
            if st != FRAME and off < 0:
                return {}  # below r1 before the frame or after its restore: where the frame is (or was)
            if st == FRAME:
                for n, rr in ranges.items():
                    for k, (lo, hi) in enumerate(rr):
                        if off < hi and lo < off + size:
                            kind = ("save8", "save4")[k]
                            if saves.get(a) == (kind, n, lo):
                                continue
                            if op == (50, 48)[k] and (w >> 21) & 31 == n and off == lo:
                                loads[a] = (("load8", "load4")[k], n, lo)
                                continue
                            return {}
        fd = _fpr_dest(w)
        if fd is not None and fd in slots:  # a load into a saved FPR through an address that may come from r1
            ra, rb = (w >> 16) & 31, (w >> 11) & 31
            if op in (48, 49, 50, 51, 56, 57) and ra in derived:
                return {}
            if op == 31 and (w >> 1) & 0x3FF in (535, 567, 599, 631) and (ra in derived or rb in derived):
                return {}
            if op == 4 and (w >> 1) & 31 == 6 and (ra in derived or rb in derived):
                return {}
        # control flow
        if op == 18:
            t = _target(w, a)
            if w & 1:
                nxt.append(a + 4)
            elif start <= t < end:
                nxt.append(t)
            elif st2 != POST:
                return {}  # a tail branch with the frame still there
        elif op == 16:
            t = _target(w, a)
            if not (start <= t < end):
                return {}
            nxt += [t, a + 4] if not (w & 1) else [a + 4]
        elif op == 19 and (w >> 1) & 0x3FF in (16, 528):
            bo = (w >> 21) & 31
            if w & 1:
                if (w >> 1) & 0x3FF != 528:
                    return {}  # blrl
                nxt.append(a + 4)  # bctrl: a call
            elif not (bo & 0x14 == 0x14) or (w >> 1) & 0x3FF == 528:
                return {}  # a conditional return, or an indirect jump
            elif st2 != POST:
                return {}  # blr with the frame still there
        elif op in (17, 3, 2) or (op == 31 and (w >> 1) & 0x3FF == 4):
            nxt.append(a + 4)
        elif op == 19 and (w >> 1) & 0x3FF in (50, 18):  # rfi
            return {}
        else:
            nxt.append(a + 4)
        for t in nxt:
            if t >= end:
                return {}
            if t in state:
                if state[t] != st2:
                    return {}
            else:
                state[t] = st2
                work.append(t)
    if frame_at is None or frame_at not in state:
        return {}
    for s in saves:
        if s not in state or state[s] != FRAME:
            return {}
    # every saved register needs both of its reloads in the function: a save with no reload of its own is restored
    # some other way (a restore helper through r11 would read the slot from memory)
    for n in slots:
        kinds = {v[0] for v in loads.values() if v[1] == n}
        if kinds != {"load8", "load4"}:
            return {}
    out = dict(saves)
    out.update(loads)
    return out
