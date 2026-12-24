#!/usr/bin/env python3
"""taskwait_find.py - find polling task-manager workers in a Wii U RPX and print TaskWait rows.

nxtaskwait (2026-12-23). Matches two worker shapes by instruction pattern (registers and
offsets are read from the code, branch words that the loader relocates are masked), so the
same rows can be produced for another version / region of a game without disassembling it:

  task    sys::task::Manager style (Paper Mario Color Splash): a worker loop
            run_queued_task(mgr); while (!mgr->quit) { OSYieldThread(); run_queued_task(mgr); }
          run_queued_task starts with an unlocked "queue head == 0" test and takes the
          manager's mutex; the destructor stores quit and then joins the workers in a loop.
  global  one global job list (Yoshi's Woolly World): a thread entry
            for (;;) { run_one_job(); OSYieldThread(); }
          run_one_job locks a global mutex and tests a global list count.

Usage: taskwait_find.py RPX [--rewrite taskmgr_wait] [--timeout-us 50000]
Prints TOML lines for [hle_hooks]. Exit 1 when nothing matches.
"""
import argparse
import struct
import sys
import zlib


def rpx_text(path):
    """(address, bytes) of the largest executable PROGBITS section (zlib sections inflated)."""
    d = open(path, "rb").read()
    if d[:4] != b"\x7fELF":
        raise SystemExit("not an ELF/RPX: %s" % path)
    shoff, = struct.unpack_from(">I", d, 0x20)
    shentsize, shnum = struct.unpack_from(">HH", d, 0x2E)
    best = None
    for i in range(shnum):
        _name, typ, flags, addr, off, size, _l, _i, _a, _e = struct.unpack_from(">10I", d, shoff + i * shentsize)
        if typ != 1 or not (flags & 4) or size == 0:
            continue
        data = d[off:off + size]
        if flags & 0x08000000:
            data = zlib.decompress(data[4:])
        if best is None or len(data) > len(best[1]):
            best = (addr, data)
    if best is None:
        raise SystemExit("no executable section in %s" % path)
    return best


class Code:
    def __init__(self, base, data):
        self.base, self.data = base, data

    def word(self, addr):
        off = addr - self.base
        if off < 0 or off + 4 > len(self.data):
            return None
        return struct.unpack_from(">I", self.data, off)[0]

    def words(self):
        for off in range(0, len(self.data) - 3, 4):
            yield self.base + off, struct.unpack_from(">I", self.data, off)[0]


def op(w):
    return w >> 26


def rt(w):
    return (w >> 21) & 31


def ra(w):
    return (w >> 16) & 31


def simm(w):
    v = w & 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def is_bl(w):
    return w is not None and op(w) == 18 and (w & 3) == 1


def bl_target(at, w):
    li = w & 0x03FFFFFC
    if li & 0x02000000:
        li -= 0x04000000
    return (at + li) & 0xFFFFFFFF


def is_lwz(w, d=None, a=None, off=None):
    return (w is not None and op(w) == 32 and (d is None or rt(w) == d) and (a is None or ra(w) == a)
            and (off is None or simm(w) == off))


def is_lbz(w):
    return w is not None and op(w) == 34


def is_addi(w, d=None, a=None):
    return w is not None and op(w) == 14 and (d is None or rt(w) == d) and (a is None or ra(w) == a)


def is_lis(w, d=None):
    return w is not None and op(w) == 15 and ra(w) == 0 and (d is None or rt(w) == d)


def lis_addi(hi, lo):
    return ((hi & 0xFFFF) << 16) + simm(lo) & 0xFFFFFFFF


def find_task(code):
    """Color Splash shape. Returns a list of (address, spec) rows."""
    rows = []
    for at, w in code.words():
        # loop body: bl yield ; lwz r3,0(rC) ; bl run ; lwz rM,0(rC) <hook> ; lbz r0,Q(rM) ; cmpwi r0,0 ; beq body
        if not is_lwz(w, d=3, off=0):
            continue
        c = ra(w)
        b1, hook_w, flag_w, cmp_w, beq_w = (code.word(at + 4 * k) for k in range(1, 6))
        if not (is_bl(b1) and is_lwz(hook_w, a=c, off=0) and is_lbz(flag_w) and ra(flag_w) == rt(hook_w)):
            continue
        if cmp_w is None or (cmp_w & 0xFC1FFFFF) != (0x2C000000) or rt(flag_w) != (cmp_w >> 16) & 31:
            continue
        if beq_w is None or (beq_w & 0xFFFF0003) != 0x41820000:
            continue
        body = (at + 5 * 4 + simm(beq_w & 0xFFFC)) & 0xFFFFFFFF
        if body != at - 4 or not is_bl(code.word(body)):
            continue
        hook, quit_off = at + 8, simm(flag_w)
        run = bl_target(at + 4, b1)
        # run_queued_task: mr r31,r3 ... lwz rX,Q(r31) ; lwz rY,0(rX) ; cmpwi rY,0 ; ... addi r3,r31,M ; bl lock
        queue_off = mutex_off = None
        self_reg = None
        for k in range(0, 24):
            x = code.word(run + 4 * k)
            if x is None:
                break
            if self_reg is None and (x & 0xFC0007FE) == 0x7C000378 and ra(x) != 3 and ((x >> 11) & 31) == 3 and rt(x) == 3:
                self_reg = ra(x)  # mr rS,r3
                continue
            if self_reg is not None and queue_off is None and is_lwz(x, a=self_reg):
                nxt = code.word(run + 4 * (k + 1))
                if is_lwz(nxt, a=rt(x), off=0):
                    queue_off = simm(x)
                continue
            if self_reg is not None and queue_off is not None and is_addi(x, d=3, a=self_reg) and is_bl(code.word(run + 4 * (k + 1))):
                mutex_off = simm(x)
                break
        if queue_off is None or mutex_off is None:
            continue
        rows.append((hook, "TaskWait(rewrite={rw},idle=[[[r%d]+%X]]&b[[r%d]+%X],key=[r%d]+%X,timeout_us={to},expect=%08X)"
                     % (c, queue_off, c, quit_off, c, mutex_off, hook_w)))
        # destructor: stb rX,QUIT(rD) ... lwzu r3,4(rL) within a few words (the join loop head)
        for at2, w2 in code.words():
            if op(w2) != 38 or simm(w2) != quit_off:
                continue
            d_reg = ra(w2)
            for k in range(1, 8):
                x = code.word(at2 + 4 * k)
                if x is not None and op(x) == 33 and rt(x) == 3 and simm(x) == 4:  # lwzu r3,4(rL)
                    rows.append((at2 + 4 * k, "TaskSignal(rewrite={rw},key=r%d+%X,expect=%08X)" % (d_reg, mutex_off, x)))
                    break
    return rows


def find_global(code):
    """Yoshi shape: mflr r0; stw r0,4(r1); stwu r1,-8(r1); bl run; bl yield_wrapper; b -8."""
    rows = []
    for at, w in code.words():
        if w != 0x7C0802A6:
            continue
        if code.word(at + 4) != 0x90010004 or code.word(at + 8) != 0x9421FFF8:
            continue
        b_run, b_yield, back = code.word(at + 12), code.word(at + 16), code.word(at + 20)
        if not (is_bl(b_run) and is_bl(b_yield) and back == 0x4BFFFFF8):
            continue
        run = bl_target(at + 12, b_run)
        # run: ... lis rA,HI ; addi r3,rA,LO ; bl lock ; lis rB,HI2 ; addi rB,rB,LO2 ; lwz r5,CNT(rB) ; cmpwi r5,0
        mutex = count = None
        for k in range(0, 16):
            x, y, z = code.word(run + 4 * k), code.word(run + 4 * k + 4), code.word(run + 4 * k + 8)
            if is_lis(x) and is_addi(y, d=3, a=rt(x)) and is_bl(z):
                mutex = lis_addi(x, y)
                p, q, r = (code.word(run + 4 * k + 12 + 4 * j) for j in range(3))
                if is_lis(p) and is_addi(q, d=rt(p), a=rt(p)) and is_lwz(r, a=rt(p)):
                    count = (lis_addi(p, q) + simm(r)) & 0xFFFFFFFF
                break
        if mutex is None or count is None:
            continue
        hook = at + 16
        rows.append((hook, "TaskWait(rewrite={rw},idle=[%08X],key=%08X,timeout_us={to},expect=%08X)"
                     % (count, mutex, b_yield)))
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rpx")
    ap.add_argument("--rewrite", default="taskmgr_wait")
    ap.add_argument("--timeout-us", type=int, default=50000)
    a = ap.parse_args(argv)
    base, data = rpx_text(a.rpx)
    code = Code(base, data)
    rows = find_task(code) + find_global(code)
    for hook, spec in sorted(set(rows)):
        print('"%08X" = "%s"' % (hook, spec.format(rw=a.rewrite, to=a.timeout_us)))
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main())
