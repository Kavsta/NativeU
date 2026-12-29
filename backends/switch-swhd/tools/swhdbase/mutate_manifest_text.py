#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Mutation check of the manifest text form: each mutation breaks one rule of
# runtime/src/yexp/yexp_manifest_text.h or of yexp_pack.py's manifest_from_text / manifest_to_text in a temporary
# copy (the tree is never touched); tools/swhdbase/test_manifest_text.sh (C++ test + cross-check) or
# test_yexp_pack.py must then fail. Usage: tools/swhdbase/mutate_manifest_text.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
H = "runtime/src/yexp/yexp_manifest_text.h"
P = "tools/swhdbase/yexp_pack.py"
MUTATIONS = [
    (H, "line length", "kBytesPerLine = 64;", "kBytesPerLine = 32;"),
    (H, "hex nibble order", "s += kHex[d[j] >> 4];\n            s += kHex[d[j] & 15];", "s += kHex[d[j] & 15];\n            s += kHex[d[j] >> 4];"),
    (H, "record count", "++*records;", ""),
    (H, "whole: cut tail kept", "if (i + 9 + size_t(packed) > n) break;", ""),
    (H, "whole: magic", 'if (n < 8 || memcmp(d, "WSM1", 4) != 0) return 0;', "if (n < 8) return 0;"),
    (H, "end line count", '"//@@ end " + std::to_string(lines)', '"//@@ end " + std::to_string(lines + 1)'),
    (H, "decode: end check", 'if (l != "//@@ end " + std::to_string(lines) || pos != t.size()) return false;', ""),
    (H, "decode: trailing data", " || pos != t.size()) return false;", ") return false;"),
    (H, "decode: short middle line", "if (out->size() % kBytesPerLine) return false;", ""),
    (H, "decode: upper case", "else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);",
     "else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);\n                else if (c >= 'A' && c <= 'F') v = v * 16 + (c - 'A' + 10);"),
    (H, "decode: byte count", "return out->size() == n && ", "return "),
    (H, "decode: record count", " && records == r;", ";"),
    (P, "py: sha256", '    if hashlib.sha256(d).hexdigest() != sha:\n        raise ValueError("sha256 does not match")\n', ""),
    (P, "py: byte count", '    if len(d) != n:\n        raise ValueError("%d bytes, header says %d" % (len(d), n))\n', ""),
    (P, "py: end count", "if not e or int(e[1]) != len(body):", "if not e:"),
    # (no mutant for the final-newline check: the end-line check refuses the same files, it only names the cause)
    (P, "py: short middle line", " or \\\n                (i < len(body) - 1 and len(l) != 2 * MTEXT_LINE):", ":"),
    (P, "py: record count", " or len(split_manifest(body)) != recs:", ":"),
    (P, "py: whole records", "body is None or len(body) + 8 != len(d) or", "body is None or"),
    (P, "py: upper case", 're.fullmatch(rb"(?:[0-9a-f]{2})+", l)', 're.fullmatch(rb"(?:[0-9a-fA-F]{2})+", l)'),
    (P, "py: ingest reads text", '"yexp-manifest.txt",\n', ""),
]


def run(tree):
    env = dict(os.environ, TMPDIR=tree)
    a = subprocess.run([os.path.join(tree, "tools/swhdbase/test_manifest_text.sh")], capture_output=True, env=env)
    if a.returncode:
        return "fail"
    b = subprocess.run([sys.executable, "-I", os.path.join(tree, "tools/swhdbase/test_yexp_pack.py")],
                       capture_output=True, env=env)
    return "fail" if b.returncode else "pass"


def tree_with(path, text):
    d = tempfile.mkdtemp(prefix="mtext_mut_")
    for rel in ("runtime/src/yexp", "runtime/tools", "tools/swhdbase"):
        shutil.copytree(os.path.join(ROOT, rel), os.path.join(d, rel), ignore=shutil.ignore_patterns("__pycache__"))
    if path:
        with open(os.path.join(d, path), "w") as f:
            f.write(text)
    return d


d = tree_with(None, None)
try:
    if run(d) != "pass":
        sys.exit("the unmutated tree does not pass")
finally:
    shutil.rmtree(d)
killed = 0
for path, name, old, new in MUTATIONS:
    src = open(os.path.join(ROOT, path)).read()
    if old not in src:
        print("STALE   %s: pattern not found" % name)
        continue
    d = tree_with(path, src.replace(old, new, 1))
    try:
        res = run(d)
    finally:
        shutil.rmtree(d)
    killed += res == "fail"
    print("%s %s" % ("killed  " if res == "fail" else "SURVIVED", name))
print("%d of %d mutations killed" % (killed, len(MUTATIONS)))
sys.exit(0 if killed == len(MUTATIONS) else 1)
