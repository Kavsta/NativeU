#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Mutation check of the program search for console manifests (.bfsha and the other
# loose shader files), the GLSL re-naming, the coverage report and check_live.py: each mutation in a temporary copy must make test_shader_manifest.py or test_yexp_pack.py fail.
# Usage: tools/swhdbase/mutate_manifest_programs.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
M = "tools/switch/shader_manifest.py"
P = "tools/swhdbase/yexp_pack.py"
C = "tools/swhdbase/check_live.py"
MUTATIONS = [
    (M, "bfsha not scanned", '".gsh", ".bfsha")', '".gsh")'),
    (M, "gsh not scanned", '".gsh", ".bfsha")', '".bfsha")'),
    (M, "no loose search", "    if rest:\n        files = {}", "    if False:\n        files = {}"),
    (M, "cut at the wrong offset", "out[(p[0], p[1])] = data[off:off + p[1]]", "out[(p[0], p[1])] = data[off + 4:off + 4 + p[1]]"),
    (M, "unwanted archive programs kept", "if k in sizes}", "}"),
    (M, "command: archives only", "found = manifest_programs(recs, sys.argv[3])",
     "found = {k: v for k, v in archive_programs(sys.argv[3]).items() if k in wanted}"),
    (P, "comments stay in the hash", "    if c == g:\n        return source", "    if True:\n        return source"),
    (P, "asked not renamed", "[h for h in asked if h in renamed]", "[]"),
    (P, "coverage: untranslated covered", "if not hs & in_pack:", "if not hs:"),
    (P, "coverage: programs file cut", "if i + 12 + n > len(d):", "if i + 12 > len(d):"),
    (C, "live: queued passes", 'if not m[3].startswith("loaded-"):', 'if m[3] == "compiled":'),
    (C, "live: background compiles", "bool(live) or compiled > 0", "bool(live)"),
    (C, "live: empty log passes", "2 if empty else 0", "0"),
    (P, "tool not in the cache key", "    key.update(sha256_file(a.manifest_tool).encode())", "    pass"),
]


def run(tree):
    env = dict(os.environ, TMPDIR=tree)
    for t in ("tools/switch/test_shader_manifest.py", "tools/swhdbase/test_yexp_pack.py",
              "tools/swhdbase/test_check_live.py"):
        if subprocess.run([sys.executable, "-B", os.path.join(tree, t)], capture_output=True, env=env).returncode:
            return "fail"
    return "pass"


def tree_with(path, text):
    d = tempfile.mkdtemp(prefix="mprog_mut_")
    for rel in ("tools", "runtime/tools"):
        shutil.copytree(os.path.join(ROOT, rel), os.path.join(d, rel), ignore=shutil.ignore_patterns("__pycache__"))
    if path:
        with open(os.path.join(d, path), "w") as f:
            f.write(text)
    return d


d = tree_with(None, None)
try:
    if run(d) != "pass":
        sys.exit("the unmutated tree fails")
finally:
    shutil.rmtree(d)
survived = 0
for path, name, old, new in MUTATIONS:
    with open(os.path.join(ROOT, path)) as f:
        text = f.read()
    if text.count(old) != 1:
        sys.exit("mutation '%s': its text occurs %d times in %s" % (name, text.count(old), path))
    d = tree_with(path, text.replace(old, new))
    try:
        r = run(d)
    finally:
        shutil.rmtree(d)
    survived += r == "pass"
    print("%-32s %s" % (name, "killed" if r == "fail" else "SURVIVED"))
print("%d of %d mutants killed" % (len(MUTATIONS) - survived, len(MUTATIONS)))
sys.exit(1 if survived else 0)
