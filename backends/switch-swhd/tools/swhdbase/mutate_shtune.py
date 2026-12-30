# SPDX-License-Identifier: MPL-2.0
"""Mutation check of shtune.py: each mutant must make test_shtune.py fail.
    python3 -I tools/swhdbase/mutate_shtune.py"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "shtune.py")).read()
MUTANTS = [
    ('("FMUL", 0x5C680000, 0xFFF80000, RD | RA | PG | RB)', '("FMUL", 0x5C680000, 0xFFF80000, RD | RA | PG | RB | RC)'),
    ('("FMUL", 0x4C680000, 0xFFF80000, RD | RA | PG)', '("FMUL", 0x4C680000, 0xFFF80000, RD | RA | PG | RB)'),
    ('("MUFU", 0x50800000, 0xFFF80000, RD | RA | PG)', '("MUFU", 0x50800000, 0xFFF80000, RD | RA | PG | RB)'),
    ('("FFMA", 0x59800000, 0xFF800000, RD | RA | PG | RB | RC)', '("FFMA", 0x59800000, 0xFF800000, RD | RA | PG | RB | RC | 0xFF << 32)'),
    ('("KIL", 0xE3300000, 0xFFF00000, PG),\n', ''),
    ('("TEX", 0xC0000000, 0xE0000000, RD | RA | PG | RB)', '("TEX", 0xC0000000, 0xF0000000, RD | RA | PG | RB)'),
    ('("FSWZADD", 0x50F80000, 0xFFF80000, RD | RA | PG | RB),\n', ''),
    ('k = (n, w & ~clear)', 'k = (n, w)'),
    ('("FFMA", 0x51800000, 0xFF800000, RD | RA | PG | RC)', '("FFMA", 0x51800000, 0xFF800000, RD | RA | PG | RB)'),
    ('RD | RA | PG | RB | 0xFF << 28)', 'RD | RA | PG | RB)'),
    ('RD | RA | PG | RB | 0xFF << 28)', 'RD | RA | PG | RB | 0xFFF << 28)'),
    ('k = (n, w & ~clear)', 'k = (n, 0)'),
    ('            ipa.add(w & ~IPA[2])\n            continue', '            continue'),
    ('    if ia != ib:\n', '    if False:\n'),
    ('        if h not in out:\n            out[h] = (st, d)', '        out[h] = (st, d)'),
    ('    if sc.code_words(base) == sc.code_words(cand):\n        return False, "same code"\n', ''),
    ('    if a is None or b is None:\n        return False, "not a DKSH"\n', ''),
    ('if a["type"] != b["type"]:', 'if False:'),
    ('if b["insns"] >= a["insns"]:', 'if b["insns"] > a["insns"]:'),
    ('if b["warps"] < a["warps"]:', 'if b["warps"] < a["warps"] - 8:'),
    ('if b["scratch"] > a["scratch"]:', 'if False:'),
    ('    if sph(base) != sph(cand):\n', '    if False:\n'),
    ('    if va != vb:\n', '    if value_counts(va) != value_counts(vb):\n'),
    ('    if not base:\n        return False, "not in base"\n', '    if not base:\n        return True, "candidate"\n'),
    ('    if uam_id(base_path) != uam_id(cand_path):\n', '    if False:\n'),
    ('keep = [h for h, k, _ in rows if k]', 'keep = [h for h, k, _ in rows]'),
    ('            if f.endswith(".dksh"):\n                os.remove', '            if False:\n                os.remove'),
    ('use = frames or sorted(f for f in fr if f not in bad)', 'use = frames or sorted(fr)'),
    ('    if not use:\n        raise', '    if False:\n        raise'),
    ('        if f in bad:\n            raise', '        if False:\n            raise'),
    ('            if d.get("gt") is None:\n                raise', '            if False:\n                raise'),
    ('n = float(len(use)) or 1.0', 'n = 1.0'),
    ('r[2] / total if total else 0.0', 'r[2] / n if total else 0.0'),
    ('out.sort(key=lambda x: (-x[3], x[0]))', 'out.sort(key=lambda x: (-x[2], x[0]))'),
    ('stage = "vert" if src.endswith(".vert") else "frag"', 'stage = "frag"'),
    ('[tools[1]] + shlex.split(passes) + [a, "-o", b]', '[tools[1], a, "-o", b]'),
    ('"--version", "460", "--no-es"', '"--version", "450", "--no-es"'),
    ('                if os.path.exists(dst):\n                    os.remove(dst)\n', ''),
    ('            except OSError as e:\n                return False', '            except ValueError as e:\n                return False'),
    ('        if os.path.realpath(o.indir) == os.path.realpath(o.outdir):\n', '        if False:\n'),
    ('        if any(f.endswith((".frag", ".vert")) for f in os.listdir(o.outdir)):\n', '        if False:\n'),
    ('if not (f.endswith(".frag") or f.endswith(".vert")):', 'if False:'),
    ('return 0 if not bad else 2', 'return 0'),
    ('"--eliminate-local-multi-store --eliminate-dead-code-aggressive --merge-blocks")', '"--eliminate-local-multi-store --eliminate-dead-code-aggressive --merge-blocks --ccp")'),
]


def main():
    killed = 0
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print("mutant %d: pattern not unique/found: %r" % (i, a))
            return 2
        d = tempfile.mkdtemp()
        try:
            open(os.path.join(d, "shtune.py"), "w").write(SRC.replace(a, b))
            for f in ("test_shtune.py", "test_shader_cost.py", "shader_cost.py"):
                shutil.copy(os.path.join(HERE, f), d)
            try:
                r = subprocess.run([sys.executable, "-I", os.path.join(d, "test_shtune.py")], capture_output=True,
                                   timeout=60)
                dead = r.returncode != 0
            except subprocess.TimeoutExpired:  # a hang (e.g. a cycle in the shortest-way search) counts as caught
                dead = True
            killed += dead
            print(("killed   " if dead else "SURVIVED ") + "%d: %r -> %r" % (i, a.strip()[:60], b.strip()[:60]))
        finally:
            shutil.rmtree(d)
    print("%d/%d killed" % (killed, len(MUTANTS)))
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
