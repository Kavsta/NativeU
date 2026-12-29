# SPDX-License-Identifier: LicenseRef-TBD-by-USER (licence TBD by USER)
"""Mutation check of check_load_so.py: each mutant must make test_check_load_so.py fail.
    python3 -I tools/swhdbase/mutate_check_load_so.py"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "check_load_so.py")).read()
MUTANTS = [
    ("skip > 0 or", "skip > 1 or"),
    ("or verts > 0 or", "or verts > 1 or"),
    ("or refused > 0", "or refused > 1"),
    ("w[0] <= hi", "w[0] < hi"),
    ("w[1] >= lo", "w[1] > lo"),
    ("max(0, marks[start] - lead)", "marks[start]"),
    ("marks.setdefault(m.group(2), int(m.group(1)))", "marks[m.group(2)] = int(m.group(1))"),
    ("    if not hit:\n", "    if False:\n"),
    ("if \"gx2_skip_so\" not in f or", "if False and"),
    ("or \"gx2_so_verts_skipped\" not in f:", "or False:"),
    ("            cur = None\n", "            pass\n"),
    ("if m and cur:", "if m:"),
    ("if start not in marks or end not in marks:", "if start not in marks:"),
    ("if marks[end] < marks[start]:", "if False:"),
    ("if hit[0][0] > lo or", "if False or"),
    ("or hit[-1][1] < hi:", "or False:"),
    ("        if a1 > b0:\n", "        if a1 > b0 + 1:\n"),
    ("sorted(w for w in windows", "list(w for w in windows"),
    ("    if bad:\n", "    if False:\n"),
    ("f.get(\"so_cpu_refused\", 0.0)", "0.0"),
    ("    if len(args) != 1:\n", "    if not args:\n"),
    ("        return 2\n    code, msgs", "        return 1\n    code, msgs"),
    ("        print(__doc__)\n        return 2", "        print(__doc__)\n        return 0"),
    ("lead = int(opts[\"--lead\"])", "lead = 300"),
    ("opts[\"--from\"], opts[\"--to\"], lead)", "\"level\", \"music\", lead)"),
]


def main():
    killed = 0
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print(f"mutant {i}: pattern not unique/found: {a!r}")
            return 2
        d = tempfile.mkdtemp()
        try:
            open(os.path.join(d, "check_load_so.py"), "w").write(SRC.replace(a, b))
            shutil.copy(os.path.join(HERE, "test_check_load_so.py"), d)
            r = subprocess.run([sys.executable, "-I", os.path.join(d, "test_check_load_so.py")], capture_output=True)
            dead = r.returncode != 0
            killed += dead
            print(("killed  " if dead else "SURVIVED ") + f"{i}: {a.strip()!r} -> {b.strip()!r}")
        finally:
            shutil.rmtree(d)
    print(f"{killed}/{len(MUTANTS)} killed")
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
