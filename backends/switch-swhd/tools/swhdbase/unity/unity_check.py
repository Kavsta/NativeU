#!/usr/bin/env python3
"""Has everything of every strand reached the target?

  unity_check.py TARGET                          TARGET = a ref of this repo, or a source folder
  unity_check.py nu/switch-shared --target-repo <NativeU> --prefix backends/switch-swhd/ [--prefix ...]

1. git level: each strand tip is an ancestor of the target, or every one of its commits has a patch-id twin there
   (git cherry), or is waived. In another repository nothing is an ancestor: patch-ids are compared with the paths cut
   at the prefix, and the result is a report only (a port may squash) unless --strict-commits.
2. manifest: every word / built-in default / reading line / function / file / test of unity_manifest.tsv is there, and no
   test lost assertions, unless waived.
With --prefix the target is the upstream base (--overlay-base) with the files under each prefix laid over it, in order.
Writes UNITY.txt; exit 1 on any gap."""
import argparse
import difflib
import os
import sys

import unity_manifest
from unity_common import (HERE, REPO, Tree, features, git, is_ancestor, load_strands, load_waivers, names,
                          patch_ids, shared_start, test_lines,
                          waived)


def target_tree(repo, target, target_repo=None, prefixes=(), overlay_base="08baf3c"):
    if not prefixes:
        return Tree(target_repo or repo, target)
    tree = Tree(repo, overlay_base) if overlay_base else Tree()
    for p in prefixes:
        part = Tree(target_repo or repo, target, p)
        if not part.files:
            raise SystemExit("nothing under prefix %r in %s" % (p, target))
        tree = tree.overlay(part)
    return tree


def git_level(repo, strands, waivers, target, target_repo, prefixes, strict):
    """target: a commit (None for a folder that is no repository)"""
    lines, fails = [], []
    foreign = bool(prefixes) or (target_repo and os.path.realpath(target_repo) != os.path.realpath(repo))
    theirs = {}
    if foreign and target:
        for p in prefixes or [""]:
            theirs.update(patch_ids(target_repo or repo, *(["--relative=" + p.rstrip("/") + "/"] if p else []), target))
    for s in strands:
        tip = git(repo, "rev-parse", "--short=9", "--verify", "-q", s["ref"], check=False).strip()
        if not tip:
            lines.append("%-16s %-10s NO        ref %s is gone" % (s["name"], "-", s["ref"]))
            fails.append(("commit", s["name"], "strand ref %s is gone" % s["ref"]))
            continue
        if s["kind"] == "tree":
            lines.append("%-16s %-10s (tree)    checked by the manifest only" % (s["name"], tip))
            continue
        if not target:
            lines.append("%-16s %-10s (folder)  checked by the manifest only" % (s["name"], tip))
            continue
        if not foreign and is_ancestor(repo, tip, target):
            lines.append("%-16s %-10s yes       ancestor" % (s["name"], tip))
            continue
        if foreign:
            mine = patch_ids(repo, "%s..%s" % (s["base"], tip))
            candidates = [c for pid, c in mine.items() if pid not in theirs]
        else:
            candidates = [c[2:] for c in git(repo, "cherry", target, tip, s["base"]).split("\n") if c.startswith("+ ")]
        missing = [c for c in candidates if not waived(waivers, "commit", c)]
        skipped = len(candidates) - len(missing)
        state = "NO" if missing else "waived" if skipped else "yes"
        if missing and foreign and not strict:
            state = "no-twin"
        lines.append("%-16s %-10s %-9s %d commit(s) without a patch-id twin, %d waived"
                     % (s["name"], tip, state, len(missing), skipped))
        if foreign and not strict:
            continue
        for sha in missing:
            subject = git(repo, "log", "-1", "--format=%h %s", sha).strip()
            lines.append("      missing %s" % subject)
            fails.append(("commit", sha[:9], "%s: %s" % (s["name"], subject)))
    if not foreign and target:
        listed = {s["ref"] for s in strands}
        for ref in git(repo, "for-each-ref", "--format=%(refname:short)", "refs/heads/base").split():
            if ref == "base/unity":  # these tools
                continue
            if ref not in listed and not is_ancestor(repo, ref, target):
                lines.append("note: %s is not in strands.tsv and not an ancestor of the target" % ref)
    return lines, fails


def manifest_level(tree, rows, waivers, repo):
    have = features(tree)
    fails, moved, checks = [], [], {}
    base_names = {}
    for p in sorted(tree.files):
        base_names.setdefault(os.path.basename(p), []).append(p)
    for kind, name, strand, value, tests in rows:
        if kind == "word":
            ok = name in have["word"]
        elif kind == "default":
            ok = "%s=%s" % (name, value) in have["default"]
        elif kind == "reader":
            ok = "%s\t%s" % (name, value) in have["reader"]
        elif kind == "func":
            ok = name in have["func"]
        elif kind == "file":
            ok = tree.has(name)
            if not ok:  # moved: the same name elsewhere with mostly the same text
                old = git(repo, "cat-file", "-p", value).split("\n")
                near = [p for p in base_names.get(os.path.basename(name), [])
                        if difflib.SequenceMatcher(None, old, tree.text(p).split("\n"), autojunk=False).ratio() >= 0.8]
                if near:
                    moved.append("%s -> %s (%s)" % (name, near[0], strand))
                    continue
        elif kind == "test":
            ok = tree.has(name)
        else:  # asserts
            if not tree.has(name):
                continue  # the 'test' row says it
            if name not in checks:
                checks[name] = test_lines(name, tree.text(name))
            ok = value in checks[name]
        if ok or waived(waivers, kind, name):
            continue
        detail = strand
        if kind == "default":
            now = sorted(d.split("=", 1)[1] for d in have["default"] if d.split("=", 1)[0] == name)
            detail = "%s: expected %s, target has %s" % (strand, value, ",".join(now) or "no table row")
        elif kind == "reader":
            detail = "%s: reading line gone or changed: %s" % (strand, value)
        elif kind == "asserts":
            detail = "%s: a checked line is gone: %s" % (strand, value)
        fails.append((kind, name, detail))
    for kind, name, strand, value, tests in rows:  # a test that stops naming a word it covered
        if kind != "word" or not tests or waived(waivers, "word", name):
            continue
        there = [t for t in tests.split(",") if tree.has(t)]
        if there and not any(names(tree.text(t), name) for t in there):
            fails.append(("test", name, "%s: no covering test names it any more (%s)" % (strand, tests)))
    return fails, moved


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("target")
    ap.add_argument("--repo", default=REPO, help="the swhd-base repository that holds the strands")
    ap.add_argument("--target-repo", help="repository TARGET is a ref of (default: --repo)")
    ap.add_argument("--prefix", action="append", default=[], help="backend folder in the target, e.g. backends/switch-swhd/")
    ap.add_argument("--overlay-base", default="08baf3c", help="base under the prefix folders ('' = none)")
    ap.add_argument("--strict-commits", action="store_true", help="fail on missing patch-ids in another repository too")
    ap.add_argument("--strands", default=os.path.join(HERE, "strands.tsv"))
    ap.add_argument("--manifest", default=os.path.join(HERE, "unity_manifest.tsv"))
    ap.add_argument("--waivers", default=os.path.join(HERE, "unity_waivers.tsv"))
    ap.add_argument("-o", "--out", default="UNITY.txt")
    a = ap.parse_args(argv)
    target, commit = a.target, None
    if os.path.isdir(target):
        target = os.path.abspath(target)
        top = git(target, "rev-parse", "--show-toplevel", check=False).strip()
        if top and os.path.realpath(top) == os.path.realpath(target):
            commit = git(target, "rev-parse", "HEAD").strip()
            a.target_repo = a.target_repo or (target if a.prefix else None)
    else:
        commit = git(a.target_repo or a.repo, "rev-parse", "--verify", target + "^{commit}").strip()
        target = commit
    strands, waivers = load_strands(a.strands), load_waivers(a.waivers)
    tips, rows = unity_manifest.read(a.manifest)
    lines, fails = git_level(a.repo, strands, waivers, commit, a.target_repo, a.prefix, a.strict_commits)
    # the committed manifest must be what the strands give now (a moved, dropped or edited entry is a failure)
    if set(tips) != {s["name"] for s in strands}:
        fails.append(("manifest", "strands", "strands.tsv and the manifest name different strands: %s"
                      % ", ".join(sorted(set(tips) ^ {s["name"] for s in strands}))))
    try:
        fresh = unity_manifest.build(a.repo, [dict(s) for s in strands], shared_start(a.strands))
    except (RuntimeError, SystemExit) as e:
        fails.append(("manifest", "rebuild", str(e)))
    else:
        diff = {tuple(r) for r in fresh} ^ {tuple(r) for r in rows}
        if diff:
            fails.append(("manifest", "stale", "%d rows differ from a rebuild (%s); rerun unity_manifest.py"
                          % (len(diff), ", ".join(sorted({"%s %s" % r[:2] for r in diff})[:5]))))
    tree = target_tree(a.repo, target, a.target_repo, a.prefix, a.overlay_base)
    mfails, moved = manifest_level(tree, rows, waivers, a.repo)
    fails += mfails
    out = ["unity check: target %s%s%s" % (a.target, " = " + commit[:9] if commit else "",
                                         " prefix " + " ".join(a.prefix) if a.prefix else ""),
           "", "strand           tip        contained"] + lines
    if moved:
        out += ["", "moved files (not a failure):"] + ["  " + m for m in moved]
    counts = {}
    for f in fails:
        counts[f[0]] = counts.get(f[0], 0) + 1
    out += ["", "manifest rows: %d; waivers: %d" % (len(rows), len(waivers)),
            "GAPS: %d %s" % (len(fails), counts if counts else "")] + ["  FAIL %-8s %s  [%s]" % f for f in fails]
    out += ["RESULT: %s" % ("FAIL" if fails else "PASS")]
    with open(a.out, "w") as f:
        f.write("\n".join(out) + "\n")
    print("\n".join(out))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
