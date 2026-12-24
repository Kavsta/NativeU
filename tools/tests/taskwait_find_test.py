#!/usr/bin/env python3
# Unit test for tools/taskwait_find.py on synthetic PPC code in a minimal ELF (no game data):
# both worker shapes are found with their registers / offsets / addresses read from the code,
# in a plain and in an RPX-style zlib section; unrelated code yields nothing (exit 1).
import os, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(os.path.dirname(HERE), "taskwait_find.py")
fails = 0
BASE = 0x02000000


def expect(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        fails += 1


def bl(at, to):
    return 0x48000001 | ((to - at) & 0x03FFFFFC)


def code_words():
    w = {}
    def put(addr, words):
        for i, x in enumerate(words):
            w[addr + 4 * i] = x
    R, L, D, Y = BASE + 0x100, BASE + 0x200, BASE + 0x300, BASE + 0x400
    # task shape: run_queued_task(mgr) tests [[mgr+30]] then locks mgr+48
    put(R, [0x7C0802A6, 0x9421FFE8, 0x7C7F1B78, 0x80FF0030, 0x81070000, 0x2C080000, 0x387F0048, bl(R + 28, Y),
            0x4E800020])
    # worker loop: bl yield; lwz r3,0(r28); bl run; lwz r12,0(r28) <hook>; lbz r0,55(r12); cmpwi r0,0; beq loop
    put(L, [bl(L, Y), 0x807C0000, bl(L + 8, R), 0x819C0000, 0x880C0055, 0x2C000000, 0x4182FFE8])
    # destructor: stb r0,55(r29); li r30,3; lwzu r3,4(r31) (join loop head)
    put(D, [0x981D0055, 0x3BC00003, 0x847F0004, 0x4E800020])
    put(Y, [0x4E800020])
    # global shape: thread entry + run_one_job(lock 102FE81C, count at 102FE848+8)
    G, RUN = BASE + 0x500, BASE + 0x600
    put(G, [0x7C0802A6, 0x90010004, 0x9421FFF8, bl(G + 12, RUN), bl(G + 16, Y), 0x4BFFFFF8])
    put(RUN, [0x3FE01030, 0x387FE81C, bl(RUN + 8, Y), 0x3FA01030, 0x3BBDE848, 0x80BD0008, 0x4E800020])
    size = 0x800
    data = bytearray(size)
    for a, x in w.items():
        struct.pack_into(">I", data, a - BASE, x)
    return bytes(data)


def elf(text, compress):
    body = struct.pack(">I", len(text)) + zlib.compress(text) if compress else text
    flags = 0x08000006 if compress else 6
    ehdr = bytearray(52)
    ehdr[:4] = b"\x7fELF"
    shoff = 52 + len(body)
    struct.pack_into(">I", ehdr, 0x20, shoff)
    struct.pack_into(">HH", ehdr, 0x2E, 40, 2)
    sh0 = bytes(40)
    sh1 = struct.pack(">10I", 0, 1, flags, BASE, 52, len(body), 0, 0, 32, 0)
    return bytes(ehdr) + body + sh0 + sh1


def run(path, *a):
    return subprocess.run([sys.executable, "-I", TOOL, path, *a], capture_output=True, text=True)


TASK = ('"0200020C" = "TaskWait(rewrite=taskmgr_wait,idle=[[[r28]+30]]&b[[r28]+55],key=[r28]+48,'
        'timeout_us=50000,expect=819C0000)"')
SIG = '"02000308" = "TaskSignal(rewrite=taskmgr_wait,key=r29+48,expect=847F0004)"'
GLOB_PREFIX = '"02000510" = "TaskWait(rewrite=taskmgr_wait,idle=[102FE850],key=102FE81C,timeout_us=50000,expect='

with tempfile.TemporaryDirectory() as d:
    for compress in (False, True):
        p = os.path.join(d, "t%d.rpx" % compress)
        open(p, "wb").write(elf(code_words(), compress))
        r = run(p)
        lines = r.stdout.splitlines()
        tag = "zlib" if compress else "plain"
        expect(r.returncode == 0 and TASK in lines, tag + ": task-manager worker row (regs/offsets from the code)")
        expect(SIG in lines, tag + ": destructor TaskSignal row after the quit store")
        expect(any(l.startswith(GLOB_PREFIX) for l in lines), tag + ": global job-list worker row (lis/addi pairs)")
    r = run(os.path.join(d, "t0.rpx"), "--rewrite", "x", "--timeout-us", "0")
    expect("rewrite=x" in r.stdout and "timeout_us=0" in r.stdout, "--rewrite / --timeout-us")
    p = os.path.join(d, "none.rpx")
    open(p, "wb").write(elf(bytes(0x400), False))
    r = run(p)
    expect(r.returncode == 1 and r.stdout == "", "no worker shape: no rows, exit 1")

print("%d failure(s)" % fails if fails else "all taskwait_find tests passed")
sys.exit(1 if fails else 0)
