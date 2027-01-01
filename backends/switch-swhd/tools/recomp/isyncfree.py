"""(recomp-fused) The compiler's isync after the floating-point register reload in a function's epilogue.

ppc2c translates isync as an acquire fence (`dmb ishld` on the Switch): on the PowerPC an isync after a conditional
branch that depends on a load (the lock idioms: `lwarx; ...; stwcx.; bne-; isync`, `lwz; cmpwi; bne; isync`) keeps
later loads after that load. It has no other memory meaning (it is a context-synchronising instruction: it waits for
earlier instructions and refetches the following ones). The recompiled code has no self-modifying code and no
instruction fetch of its own (icbi is a no-op, every function is translated ahead of time), so the refetch half means
nothing here either.

The Green Hills compiler puts an isync at the end of every epilogue that reloads callee-saved floating-point registers
(`lfs fN, d(r1); lfd fN, d(r1); ...; isync; lwz r0, d(r1); mtlr r0; addi r1, r1, n; blr`; 5,988 sites in ASA's linked
image). C and C++ cannot ask for that instruction there: the program never relies on it as a fence. This module finds
those sites, and only those, so the translation can leave them out (WWHD_RECOMP_ISYNC_EPILOGUE=0 keeps them):

- backwards from the isync, a straight run (no branch target inside it or on the isync, no branch, trap, system call,
  lwarx/stwcx., sync/eieio or other isync) of at most RUN_MAX instructions holding at least one reload of a
  callee-saved FPR (`lfd fN, d(r1|r11)` or `lfs`/`psq_l` of f14-f31 from r1/r11);
  (a lock idiom's isync directly follows its branch: its run is empty);
- forwards, the epilogue's tail only (reloads from r1/r11, mtlr, the stack pointer's restore) up to blr or a tail
  branch, at most TAIL_MAX instructions, no branch target inside it.

Pure functions over instruction words: tested in test_fused_single.py.
"""

ISYNC = 0x4C00012C
BLR = 0x4E800020
RUN_MAX = 48
TAIL_MAX = 8


def _sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def branch_targets(words, base):
    """direct branch targets (b, bc; calls too) in the code: positions another path can enter at"""
    t = set()
    for i, w in enumerate(words):
        op = w >> 26
        a = base + 4 * i
        if op == 18:
            t.add((_sext(w & 0x03FFFFFC, 26) + (0 if w & 2 else a)) & 0xFFFFFFFF)
        elif op == 16:
            t.add((_sext(w & 0xFFFC, 16) + (0 if w & 2 else a)) & 0xFFFFFFFF)
    return t


def _stops(w):
    """an instruction a straight run may not hold: control flow, traps, system calls, reservations, barriers"""
    op = w >> 26
    if op in (2, 3, 16, 17, 18):  # tdi twi bc sc b
        return True
    if op == 19:  # bclr bcctr isync rfi (the CR logic ops are fine)
        xo = (w >> 1) & 0x3FF
        return xo in (16, 528, 150, 50, 18)
    if op == 31:
        xo = (w >> 1) & 0x3FF
        return xo in (4, 68, 20, 150, 84, 214, 598, 854)  # tw td lwarx stwcx. ldarx stdcx. sync eieio
    return False


def _fpr_reload(w):
    """lfd/lfs/psq_l of a callee-saved FPR (f14-f31) from the stack frame (r1, or r11 in the save/restore helpers)"""
    op = w >> 26
    d, a = (w >> 21) & 31, (w >> 16) & 31
    return op in (48, 50, 56) and d >= 14 and a in (1, 11)


def _tail_ok(w):
    """an instruction of an epilogue's tail after the isync"""
    op = w >> 26
    d, a = (w >> 21) & 31, (w >> 16) & 31
    if op in (32, 46, 48, 50, 56) and a in (1, 11):  # lwz lmw lfs lfd psq_l from the frame
        return True
    if w & 0xFC1FFFFF == 0x7C0803A6:  # mtlr rS
        return True
    if op == 14 and d in (1, 11) and a in (1, 11):  # addi r1|r11, r1|r11, n (the frame pointer's restore)
        return True
    if op == 31 and (w >> 1) & 0x3FF == 444 and a == 1 and d == (w >> 11) & 31 == 11:  # mr r1, r11
        return True
    return False


def epilogue_isync(word, in_text, targets, a):
    """True if the isync at `a` is the compiler's epilogue one (see the module text). word(addr) -> instruction,
    in_text(addr) -> bool, targets: branch_targets()."""
    if word(a) != ISYNC or a in targets:
        return False
    reload = False
    p = a - 4
    for _ in range(RUN_MAX):
        if not in_text(p):
            break
        w = word(p)
        if _stops(w):
            break
        reload = reload or _fpr_reload(w)
        if p in targets:
            break  # another path enters here: the run before it is not on that path (the instruction itself is)
        p -= 4
    if not reload:
        return False
    p = a + 4
    for _ in range(TAIL_MAX):
        if not in_text(p) or p in targets:
            return False
        w = word(p)
        if w == BLR or (w >> 26 == 18 and w & 3 == 0):  # blr, or a tail branch
            return True
        if not _tail_ok(w):
            return False
        p += 4
    return False
