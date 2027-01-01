#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (recomp-fused) Mutation check of the single-precision float forms (ppc2c.fsingle), the epilogue isync rule
# (isyncfree.py) and the FPR save slots in locals (slotelide.py, ppc.h ppc_stfs_lfs / ppc_f32_rounded): each mutation
# breaks one rule in a temporary copy of tools/recomp and runtime/include (the tree is never touched); its test
# (tools/recomp/test_fused_single.py or test_slotelide.py) must fail. Usage: tools/swhdbase/mutate_fused.py [filter]
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
P, I, S, H = "tools/recomp/ppc2c.py", "tools/recomp/isyncfree.py", "tools/recomp/slotelide.py", "runtime/include/ppc.h"
TF, TS = "tools/recomp/test_fused_single.py", "tools/recomp/test_slotelide.py"
MUTATIONS = [
    (P, TF, "float form with one single operand", "if not FUSED or not all(is_single(*o) for o in ops):",
     "if not FUSED or not any(is_single(*o) for o in ops):"),
    (P, TF, "msub not negating b", 'neg = "-" if kind in ("msub", "nmsub") else ""', 'neg = "-" if kind in ("msub",) else ""'),
    (P, TF, "nmadd negation folded (no barrier)",
     'return "-(double)ppc_f32_rounded(%s)" % e[len("(double)"):] if kind in ("nmadd", "nmsub") else e',
     'return "-" + e if kind in ("nmadd", "nmsub") else e'),
    (P, TF, "fma operand order", 'e = "(double)__builtin_fmaf(%s, %s, %s%s)" % (f[0], f[1], neg, f[2])',
     'e = "(double)__builtin_fmaf(%s, %s, %s%s)" % (f[0], f[2], neg, f[1])'),
    (P, TF, "div as mul", '{"div": "/", "sub": "-", "add": "+", "mul": "*"}', '{"div": "*", "sub": "-", "add": "+", "mul": "*"}'),
    (P, TF, "sub reversed", '"(double)(%s %s %s)" % (f[0], {"div"', '"(double)(%s %s %s)" % (f[0] if kind != "sub" else f[1], {"div"'),
    (P, TF, "ps_madds1 slot 1 takes c ps0", 'L("madd", (a, 1), (cc, 1), (b, 1), nan3(A1, B1, C1, "%s * %s + %s" % (A1, M(cc, 1), B1))))\n        if xo5 == 18',
     'L("madd", (a, 1), (cc, 0), (b, 1), nan3(A1, B1, C1, "%s * %s + %s" % (A1, M(cc, 1), B1))))\n        if xo5 == 18'),
    (P, TF, "ps_sum0 reads b ps0", 'L("add", (a, 0), (b, 1), None, nan2(A0, B1, "%s + %s" % (A0, B1))), C1, F0(d), F1(d))',
     'L("add", (a, 0), (b, 0), None, nan2(A0, B1, "%s + %s" % (A0, B1))), C1, F0(d), F1(d))'),
    (P, TF, "nan3 operand order in a slot", "return nan2(h(x), h(y), e) if z is None else nan3(h(x), h(z), h(y), e)",
     "return nan2(h(x), h(y), e) if z is None else nan3(h(x), h(y), h(z), e)"),
    (P, TF, "fmuls float form checks frB", 'fl = fsingle("mul", (a, 0), (cc, 0))', 'fl = fsingle("mul", (a, 0), (b, 0))'),
    (P, TF, "every isync dropped", "if ISYNC_EPILOGUE and cur_addr in isync_free:", "if ISYNC_EPILOGUE:"),
    (I, TF, "no FPR reload needed", "    if not reload:\n        return False", "    if False:\n        return False"),
    (I, TF, "any FPR counts as a reload", "return op in (48, 50, 56) and d >= 14 and a in (1, 11)",
     "return op in (48, 50, 56) and a in (1, 11)"),
    (I, TF, "any reload base", "return op in (48, 50, 56) and d >= 14 and a in (1, 11)", "return op in (48, 50, 56) and d >= 14"),
    (I, TF, "any tail", "    if op in (32, 46, 48, 50, 56) and a in (1, 11):  # lwz", "    if True:  # lwz"),
    (I, TF, "branch target on the isync", "if word(a) != ISYNC or a in targets:", "if word(a) != ISYNC:"),
    (I, TF, "sync allowed in the run", "return xo in (4, 68, 20, 150, 84, 214, 598, 854)", "return xo in (4, 68, 20, 150, 84, 214)"),
    (S, TS, "no r1-derived check", "            if op in (48, 49, 50, 51, 56, 57) and ra in derived:\n                return {}",
     "            if False:\n                return {}"),
    (S, TS, "overlap as equality", "                        if off < hi and lo < off + size:", "                        if off == lo:"),
    (S, TS, "tail branch with the frame", "            elif st2 != POST:\n                return {}  # a tail branch",
     "            elif False:\n                return {}  # a tail branch"),
    (S, TS, "bctr allowed", "            elif not (bo & 0x14 == 0x14) or (w >> 1) & 0x3FF == 528:",
     "            elif not (bo & 0x14 == 0x14):"),
    (S, TS, "fall-through allowed", "            if t >= end:\n                return {}", "            if t >= end:\n                continue"),
    (S, TS, "any r1 write a restore", "    if op == 14 and d == 1 and a in (1, 11):\n        return True",
     "    if d == 1 or a == 1:\n        return True"),
    (S, TS, "write between stfd and stfs ignored", "                pend8.pop(fd, None)  # written", "                pass  # written"),
    (S, TS, "no merge needed", "        elif op == 52 and (w >> 16) & 31 == 1 and n in merged:", "        elif op == 52 and (w >> 16) & 31 == 1 and n in pend8:"),
    (S, TS, "volatile FPRs", "if op == 54 and (w >> 16) & 31 == 1 and n >= 14", "if op == 54 and (w >> 16) & 31 == 1"),
    (S, TS, "indexed r1", "        if _indexed_r1(w):\n            return {}", "        if False:\n            return {}"),
    (S, TS, "access below r1 outside the frame", "            if st != FRAME and off < 0:\n                return {}",
     "            if False:\n                return {}"),
    (P, TS, "save4 never converts", '    if kind == "save4":  # stfs then lfs: a single-precision value comes back as it is\n        return "%s = %s;" % (v, F0(d) if is_single(d, 0) else "ppc_stfs_lfs(%s)" % F0(d))',
     '    if kind == "save4":  # stfs then lfs: a single-precision value comes back as it is\n        return "%s = %s;" % (v, F0(d))'),
    (H, TS, "stfs_lfs always as it is", "    if (__builtin_expect((double)f == d, 1)) return d;", "    if (1) return d;"),
    (H, TS, "stfs_lfs rounds", "    if (__builtin_expect((double)f == d, 1)) return d;", "    return (double)f;"),
    (H, TF, "no barrier", '    __asm__("" : "+w"(x));', "    (void)0;"),
    (S, TS, "save without reloads", "        if kinds != {\"load8\", \"load4\"}:\n            return {}", "        if False:\n            return {}"),
    (S, TS, "r11 from r1 allowed", "    if 11 in derived:\n        return {}", "    if False:\n        return {}"),
    (P, TF, "check build unchecked", "    if SINGLE_CHECK:  # check builds", "    if False:  # check builds"),
]


def main():
    flt = sys.argv[1] if len(sys.argv) > 1 else ""
    caught = total = 0
    for path, test, name, old, new in MUTATIONS:
        if flt not in name:
            continue
        total += 1
        with tempfile.TemporaryDirectory() as tmp:
            for d in ("tools/recomp", "runtime/include"):
                shutil.copytree(os.path.join(ROOT, d), os.path.join(tmp, d), ignore=shutil.ignore_patterns("__pycache__"))
            f = os.path.join(tmp, path)
            text = open(f).read()
            if text.count(old) != 1:
                print("MUTANT TEXT NOT FOUND ONCE: %s" % name)
                return 2
            open(f, "w").write(text.replace(old, new))
            r = subprocess.run([sys.executable, os.path.join(tmp, test)], capture_output=True, text=True, timeout=900)
            ok = r.returncode != 0
            caught += ok
            print("%-45s %s" % (name, "caught" if ok else "NOT CAUGHT"))
    print("mutants: %d of %d caught" % (caught, total))
    return 0 if caught == total else 1


if __name__ == "__main__":
    sys.exit(main())
