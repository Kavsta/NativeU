#!/usr/bin/env python3
"""nxbigcache link gate (2026-12-24): run on a FASTMALLOC NRO .elf.

newlib's _memalign_r calls the wrapped _malloc_r BEFORE it takes __malloc_lock (best28 6-all abort,
va 0xFA57...): every call of the real memalign from our front must be bracketed by __wrap___malloc_lock.
Also: the fmalloc: line functions never call mallinfo (a whole-heap walk on the render thread).
Checks, per function of the ELF that calls the real `_memalign_r` (other than newlib's own wrappers):
the first `bl __wrap___malloc_lock` comes before the `bl _memalign_r`. Also reports, for newlib's
_memalign_r / _realloc_r, whether their inner `bl __wrap__malloc_r` comes before their lock (informational:
memalign = yes is why the bracket exists).

usage: nx_malloc_link_gate.py <elf> [objdump]   exit 0 = pass, 1 = fail, 2 = not a FASTMALLOC ELF
"""
import bisect
import re
import subprocess
import sys

NEWLIB_OK = {"_memalign_r", "_valloc_r", "_pvalloc_r", "aligned_alloc", "memalign", "posix_memalign",
             "__wrap_memalign"}  # libc entries and nxcnt's top-level wrap (it reaches __wrap__memalign_r)


def sym_list(elf, nm):
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    r = []
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3 and p[1] in "Tt":
            r.append((p[2], int(p[0], 16)))
    return r


def syms(elf, nm):
    return dict(sym_list(elf, nm))


def disasm(elf, objdump, start, stop):
    out = subprocess.run([objdump, "-d", "--no-show-raw-insn", f"--start-address={start:#x}",
                          f"--stop-address={stop:#x}", elf], capture_output=True, text=True, check=True).stdout
    return [l for l in out.splitlines() if re.search(r"\sbl?\s", l)]


def calls(lines):
    return [m.group(1) for l in lines for m in [re.search(r"<([^>+]+)", l)] if m]


def main():
    elf = sys.argv[1]
    objdump = sys.argv[2] if len(sys.argv) > 2 else "aarch64-none-elf-objdump"
    nm = objdump.replace("objdump", "nm")
    every = sym_list(elf, nm)  # local names repeat across files (several anonymous line(unsigned long))
    s = dict(every)
    if "__wrap__memalign_r" not in s or "_memalign_r" not in s:
        print("gate: not a FASTMALLOC ELF (no __wrap__memalign_r)")
        return 2
    addrs = sorted(set(a for _, a in every))  # aliases share an address (LTO folds destructors)

    def end_of(a):
        i = bisect.bisect_right(addrs, a)
        return addrs[i] if i < len(addrs) else a + 0x400

    for f in ("_memalign_r", "_realloc_r"):
        if f in s:
            c = calls(disasm(elf, objdump, s[f], end_of(s[f])))
            m = c.index("__wrap__malloc_r") if "__wrap__malloc_r" in c else -1
            k = c.index("__wrap___malloc_lock") if "__wrap___malloc_lock" in c else -1
            print(f"info: {f}: inner malloc {'BEFORE' if 0 <= m < k else 'after'} the lock")
    fail = 0
    checked = 0
    for name, a in sorted(s.items(), key=lambda kv: kv[1]):
        if name in NEWLIB_OK:
            continue
        c = calls(disasm(elf, objdump, a, end_of(a))) if ("memalign" in name or "chunk_alloc" in name or
                                                          "Front" in name or "Heap" in name or "Big" in name) else []
        if "_memalign_r" not in c:
            continue
        checked += 1
        i = c.index("_memalign_r")
        ok = "__wrap___malloc_lock" in c[:i]
        print(f"{'ok  ' if ok else 'FAIL'}: {name} calls _memalign_r {'inside' if ok else 'WITHOUT'} the lock")
        fail += 0 if ok else 1
    if checked == 0:
        print("FAIL: no caller of the real _memalign_r found (inlined under another name?)")
        return 1
    # nxfmcover: the fmalloc: line runs on the render thread every 300 swaps; a mallinfo() there walks the whole
    # heap under newlib's lock (b28b.elf: the line's mallinfo was render's __malloc_update_mallinfo). Its functions
    # (the anonymous line(unsigned long) of nx_fastmalloc.cpp and the Front/Heap format_line) must not call it.
    walkers = {"mallinfo", "_mallinfo_r", "__malloc_update_mallinfo"}
    for name, a in sorted(every, key=lambda kv: kv[1]):
        if not (re.search(r"_GLOBAL__N_\d+L?4lineEm", name) or "format_line" in name):
            continue
        c = set(calls(disasm(elf, objdump, a, end_of(a))))
        bad = c & walkers
        print(f"{'FAIL' if bad else 'ok  '}: {name} {'calls ' + ','.join(sorted(bad)) if bad else 'no heap walk'}")
        fail += 1 if bad else 0
    print(f"gate: {checked} memalign callers, {fail} failures -> {'FAIL' if fail else 'PASS'}")
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
