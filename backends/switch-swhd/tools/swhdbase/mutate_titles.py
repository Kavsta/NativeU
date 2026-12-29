#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Mutants of tools/recomp/titles.py: tools/recomp/test_titles.py must fail for each (a temporary copy of the tree)."""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MUTANTS = [
    ('if k not in keys:\n                raise', 'if False:\n                raise'),
    ('elif required:', 'elif False:'),
    ('if unknown:\n        raise', 'if False:\n        raise'),
    ('if t not in tables:\n            raise', 'if False:\n            raise'),
    ('if out["name"] != title:', 'if False:'),
    ('if not isinstance(v, bool):', 'if False:'),
    ('elif not isinstance(v, str):', 'elif False:'),
    ('if not re.fullmatch(_RULES[kind], v):', 'if False:'),
    ('elif not re.fullmatch(_SAFE, v):', 'elif not v:'),
    ('kind == "sdmc" and not v.startswith("sdmc:/")', 'False'),
    ('".." in v.split("/")', 'False'),
    ('v.startswith("/") or ', ''),
    ('not all(isinstance(x, str) and re.fullmatch(_LISTS[kind], x) for x in v)', 'False'),
    ('if not os.path.isfile(os.path.join(d, "..", h.split(":")[0])):', 'if False:'),
    ('if f[k]]', 'if True]'),
    ('("ON" if f["codecs"] else "OFF")', '"OFF"'),
    ('";".join(t["switch"]["link_wrap"])', '""'),
    ('shlex.quote(v)', 'v'),
    ('if text != old:', 'if True:'),
    ('return 1\n    return 0', 'return 0\n    return 0'),
]


def main():
    killed = 0
    src = open(os.path.join(ROOT, "tools", "recomp", "titles.py")).read()
    with tempfile.TemporaryDirectory() as d:
        for sub in ("tools/recomp", "tools/swhdbase", "titles"):
            shutil.copytree(os.path.join(ROOT, sub), os.path.join(d, sub), ignore=shutil.ignore_patterns("__pycache__"))
        test = [sys.executable, "-B", os.path.join(d, "tools", "recomp", "test_titles.py")]
        if subprocess.run(test, capture_output=True).returncode:
            raise SystemExit("BASELINE FAILS")
        for old, new in MUTANTS:
            if src.count(old) != 1:
                raise SystemExit("STALE mutant: %r" % old)
            with open(os.path.join(d, "tools", "recomp", "titles.py"), "w") as f:
                f.write(src.replace(old, new))
            if subprocess.run(test, capture_output=True).returncode:
                killed += 1
            else:
                print("SURVIVED %r -> %r" % (old, new))
    print("killed %d/%d" % (killed, len(MUTANTS)))
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
