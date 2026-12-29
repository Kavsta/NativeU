#!/usr/bin/env python3
"""Compares the words a run booted with against a golden file.

  words_diff.py LOG GOLDEN [--strict-src]
  words_diff.py --gen OUT ENV.TXT --ref REF --title yoshi|pmcs     (writes a golden: the env file + that build's defaults)

Read from the log: the build's boot dump "[env] K=V" (env file), "[env] argument K=V" (--set=), "[env] default K=V"
(built in), or the form "[words] K=V src=env|default". A golden row the log lacks, or with another value = FAIL. Rows
marked core3 are excused only with --no-core3 and a "(no core 3" line in the log. Words the log has beyond the golden are listed (a newer
build's added defaults), not failed. Folder, pack and watchdog words may differ (--strict-local compares them). --strict-src also fails a word that moved between env and built-in default."""
import argparse
import os
import re
import sys

from unity_common import REPO, TABLE_RE, code_of, git

LINE = re.compile(r"\[(env|words)\] (?:(default|argument) )?([A-Z][A-Z0-9_]+)=(.*?)(?: src=(env|default))?\s*$")


# where a run keeps its files, and the agent's hang guard: they differ per arm by design (compared with --strict-local)
LOCAL = {"YEXP_GAME_DIR", "YEXP_SAVE_DIR", "YEXP_DKSH_PACK", "YEXP_DK_TRANS_SEED", "WWHD_DK_SHADER_CACHE_DIR",
         "YEXP_WATCHDOG_S"}


def parse_log(text):
    """-> {word: (value, src)}; a later line replaces an earlier one"""
    out = {}
    for line in text.split("\n"):
        m = LINE.search(line)
        if m:
            _, tag, key, value, src = m.groups()
            out[key] = (value, src or ("default" if tag == "default" else "env"))
    return out


def parse_env(text):
    out = {}
    for line in text.split("\n"):
        if "=" in line and not line.startswith("#"):
            k, v = line.rstrip("\r").split("=", 1)
            out[k] = v
    return out


def table(text, name):
    """the {"K", "V"} rows of the array `name` (values that are macros are left out)"""
    m = re.search(r"\b%s\s*\[[^=]*=\s*\{(.*?)\n\s*\};" % name, text, re.S)
    if not m:
        return []
    body = "\n".join(code_of(line) for line in m.group(1).split("\n"))
    return [(k, v[1:-1]) for k, v in TABLE_RE.findall(body) if v.startswith('"') and v.endswith('"')]


def golden(env, main_cpp, defaults_h, title):
    rows = {k: (v, "env", "") for k, v in env.items()}
    names = [("kYoshiP6", ""), ("kYoshiP8", ""), ("kYoshiP6Core3", "core3")] if title == "yoshi" else [("kPmcs", "")]
    tables = [(table(defaults_h, n), flag) for n, flag in names] + [(table(main_cpp, "kDefaults"), "")]
    for t, flag in tables:
        for k, v in t:
            rows.setdefault(k, (v, "default", flag))
    return rows


def read_golden(path):
    rows = {}
    with open(path) as fh:
        lines = fh.readlines()
    for line in lines:
        if line.strip() and not line.startswith("#"):
            f = line.rstrip("\n").split("\t") + [""]
            rows[f[0]] = (f[1], f[2], f[3])
    return rows


def compare(log, want, strict_src=False, strict_local=False, no_core3=False):
    """-> (failures, notes)"""
    got = parse_log(log)
    core3 = not (no_core3 and "(no core 3" in log)
    fails, notes = [], []
    if not got:
        return ["no [env] / [words] lines in the log"], notes
    for k, (v, src, flag) in sorted(want.items()):
        if k not in got:
            if flag == "core3" and not core3:
                notes.append("not needed without core 3: %s=%s" % (k, v))
            else:
                fails.append("missing: %s=%s (%s)" % (k, v, src))
        elif got[k][0] != v and k in LOCAL and not strict_local:
            notes.append("run-local: %s=%s, golden %s" % (k, got[k][0], v))
        elif got[k][0] != v:
            fails.append("changed: %s=%s (%s), golden %s (%s)" % (k, got[k][0], got[k][1], v, src))
        elif got[k][1] != src:
            (fails if strict_src else notes).append("source: %s now %s, golden %s" % (k, got[k][1], src))
    notes += ["new word: %s=%s (%s)" % (k, *got[k]) for k in sorted(set(got) - set(want))]
    return fails, notes


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a", help="LOG, or ENV.TXT with --gen")
    ap.add_argument("b", nargs="?", help="GOLDEN")
    ap.add_argument("--gen", metavar="OUT")
    ap.add_argument("--ref")
    ap.add_argument("--title", choices=("yoshi", "pmcs"))
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--strict-src", action="store_true")
    ap.add_argument("--no-core3", action="store_true", help="the launch gave no core 3 (the log must say so too)")
    ap.add_argument("--strict-local", action="store_true", help="also compare folder, pack and watchdog words")
    a = ap.parse_args(argv)
    if a.gen:
        show = lambda p: git(a.repo, "show", "%s:%s" % (a.ref, p), check=False)
        with open(a.a) as f:
            env = parse_env(f.read())
        rows = golden(env, show("runtime/src/yexp/yexp_main.cpp"),
                      show("runtime/src/yexp/yexp_word_defaults.h"), a.title)
        with open(a.gen, "w") as f:
            f.write("# golden words, title %s: env file %s + the built-in defaults of %s (%s)\n# word\tvalue\tsrc\tflag\n"
                    % (a.title, os.path.basename(os.path.dirname(a.a)) + "/" + os.path.basename(a.a), a.ref,
                       git(a.repo, "rev-parse", "--short=9", a.ref).strip()))
            for k, r in sorted(rows.items()):
                f.write("\t".join((k, *r)).rstrip("\t") + "\n")
        print("%s: %d words" % (a.gen, len(rows)))
        return 0
    with open(a.a, errors="replace") as f:
        log = f.read()
    fails, notes = compare(log, read_golden(a.b), a.strict_src, a.strict_local, a.no_core3)
    for n in notes:
        print("note " + n)
    for f in fails:
        print("FAIL " + f)
    print("words: %s (%d failures)" % ("FAIL" if fails else "PASS", len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
