#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""(base/generic) Mutation check of the generic word set: every mutant of a copy of the tree (a dropped or changed row,
an override without a reason, a broken generator rule) must fail test_generic_gen.py or test_generic_words.sh."""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
SET, OVER = "tools/swhdbase/generic/generic_set.tsv", "tools/swhdbase/generic/overrides.tsv"
GEN, HDR = "tools/swhdbase/generic/generic_gen.py", "runtime/src/yexp/yexp_generic_words.h"
TAB = "runtime/src/yexp/yexp_word_defaults.h"


def line_of(text, start):
    return next(line + "\n" for line in text.split("\n") if line.startswith(start))


def drop(start):
    return lambda s: s.replace(line_of(s, start), "", 1)


def sub(old, new):
    return lambda s: s.replace(old, new, 1)


# (name, file, edit, regenerate after the edit)
MUTANTS = [
    ("row dropped, stale", SET, drop("YEXP_AUDOUT_DRAIN\t"), False),
    ("row dropped, regenerated", SET, drop("YEXP_AUDOUT_DRAIN\t"), True),
    ("cpak row dropped", SET, drop("YEXP_FS_CPAK\t"), True),
    ("harness row dropped", SET, drop("YEXP_PACK_REQUIRED\t"), True),
    ("value changed, stale", SET, sub("YEXP_AUDOUT_DRAIN\t1", "YEXP_AUDOUT_DRAIN\t0"), False),
    ("value changed, regenerated", SET, sub("YEXP_AUDOUT_DRAIN\t1", "YEXP_AUDOUT_DRAIN\t0"), True),
    ("harness layer to runtime", SET, sub("1\tharness\ton", "1\truntime\ton"), True),
    ("opt-in promoted", SET, sub("YEXP_AUDIO_PRIO\t1\truntime\topt-in", "YEXP_AUDIO_PRIO\t1\truntime\ton"), True),
    ("override without reason", OVER, lambda s: s.replace("\t-\t" + s.split("\t-\t")[1].split("\t")[0], "\t-\t", 1), False),
    ("override without reviewer", OVER, lambda s: s.rsplit("\t", 1)[0] + "\t\n", False),
    ("override unreviewed", OVER, lambda s: s.rsplit("\t", 1)[0] + "\tREVIEW-PENDING\n", False),
    ("override dropped", OVER, drop("yoshi\t"), True),
    ("override for pmcs", OVER, sub("yoshi\tYEXP_REMOTE_FRESH", "pmcs\tYEXP_REMOTE_FRESH"), True),
    ("opt-in row dropped", SET, drop("YEXP_AUDIO_PRIO\t"), True),
    ("common table contradicts", "runtime/src/yexp/yexp_main.cpp", sub('{"SCBL_FSR", "0"},', '{"SCBL_FSR", "0"}, {"YEXP_FS_CPAK", "0"},'), False),
    ("diag default on in kDefaults", "runtime/src/yexp/yexp_main.cpp", sub('{"SCBL_FSR", "0"},', '{"SCBL_FSR", "0"}, {"YEXP_STATS", "300"},'), False),
    ("diag override not dev-only", OVER, sub("yoshi\tYEXP_STATS\tdev:300", "yoshi\tYEXP_STATS\t300"), True),
    ("diag dev rows in release", HDR, sub("#ifndef YEXP_RELEASE", "#if 1"), False),
    ("gen: diag tables not refused", GEN, sub("if k in diag or (", "if False and ("), False),
    ("gen: release guard gone", GEN, sub('"#ifndef YEXP_RELEASE"]', '"#if 1"]'), True),
    ("shot chord read in release", "runtime/src/yexp/yexp_exit_switch.cpp",
     sub('YEXP_DEV_TOOLS ? keys::shot_chord_on(getenv("YEXP_SHOT_CHORD")) : false', 'keys::shot_chord_on(getenv("YEXP_SHOT_CHORD"))'), False),
    ("shot chord dev override dropped", OVER, drop("yoshi\tYEXP_SHOT_CHORD\t"), True),
    ("header hand edit", HDR, sub('    {"YEXP_FS_CPAK", "1"},\n', ""), False),
    ("generic not applied", TAB, sub("    k += apply_generic(title, get, set, on_set);\n", ""), False),
    ("title table contradicts", TAB, sub('{"YEXP_JOIN_FAST", "1"},', '{"YEXP_JOIN_FAST", "1"}, {"YEXP_FS_CPAK", "0"},'), False),
    ("pmcs dev agent row dropped", OVER, drop("pmcs\tYEXP_REMOTE_FRESH\t"), True),
    ("agent word not diag", SET, sub("YEXP_REMOTE_FRESH\t-\tdiag\toff-in-release", "YEXP_REMOTE_FRESH\t1\truntime\ton"), True),
    ("gen: overrides ignored", GEN, sub('over = overrides.get((title, r["word"]))', "over = None"), True),
    ("gen: opt-in emitted", GEN, sub('r["policy"] == "on" or', 'r["policy"] != "on-detected" or'), True),
    ("gen: detected ignored", GEN, sub('and (title, r["word"]) in detected', ""), True),
    ("gen: harness emitted", GEN, sub('if r["layer"] != "runtime":', 'if r["layer"] == "build":'), True),
    ("gen: check never stale", GEN, sub('problems.append("stale:', '(lambda x: None)("stale:'), False),
    ("gen: check writes", GEN, sub("        if a.check:\n", "        if False:\n"), False),
    ("gen: no contradiction check", GEN, sub("return bad\n", "return []\n"), False),
    ("gen: pending reviewer ok", GEN, sub('if "PENDING" in r["reviewer"].upper():', 'if False:'), False),
]


def run(tree):
    for cmd in (["python3", "-B", "tools/swhdbase/generic/test_generic_gen.py"], ["bash", "tools/swhdbase/test_generic_words.sh"]):
        if subprocess.run(cmd, cwd=tree, capture_output=True).returncode:
            return False
    return True


def main():
    with tempfile.TemporaryDirectory() as tmp:
        clean = os.path.join(tmp, "clean")
        for d in ("tools/swhdbase/generic", "runtime/src"):
            shutil.copytree(os.path.join(ROOT, d), os.path.join(clean, d))
        for f in ("test_generic_words.sh", "test_generic_words.cpp"):
            shutil.copy(os.path.join(ROOT, "tools/swhdbase", f), os.path.join(clean, "tools/swhdbase", f))
        if not run(clean):
            print("FAIL: the unmutated copy does not pass")
            return 1
        killed = 0
        for i, (name, rel, edit, regen) in enumerate(MUTANTS):
            tree = os.path.join(tmp, "m%d" % i)
            shutil.copytree(clean, tree)
            path = os.path.join(tree, rel)
            with open(path) as f:
                old = f.read()
            new = edit(old)
            if new == old:
                print("STALE " + name)
                continue
            with open(path, "w") as f:
                f.write(new)
            if regen:  # a refusing generator leaves the old files: the tests decide
                subprocess.run(["python3", "-B", GEN], cwd=tree, capture_output=True)
            if run(tree):
                print("SURVIVED " + name)
            else:
                killed += 1
            shutil.rmtree(tree)
    print("%d of %d mutations killed" % (killed, len(MUTANTS)))
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
