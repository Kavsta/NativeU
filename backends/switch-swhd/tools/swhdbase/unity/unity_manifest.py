#!/usr/bin/env python3
"""Writes unity_manifest.tsv: every feature the strands added (word, built-in default, reading code, function, file,
test) with the strand that has it first and the test files that name it.

What the unity target must hold is a three-way union of the strands: everything a strand tip has that its upstream base
does not, minus what another strand removed or changed after the point the two share (so a later value replaces the
older one, and two branches that each add something need both)."""
import argparse
import os
import sys

from unity_common import HERE, REPO, Tree, features, git, is_ancestor, is_test, load_strands, \
    names, shared_start, \
    test_lines

FIELDS = ("word", "default", "reader", "func", "file", "test", "asserts")


def build(repo, strands, shared=None):
    commits = [s for s in strands if s["kind"] == "commit"]
    for s in strands:
        s["sha"] = git(repo, "rev-parse", "--short=9", s["ref"]).strip()
    order = sorted(commits, key=lambda s: int(git(repo, "log", "-1", "--format=%ct", s["sha"])))
    order += [s for s in strands if s["kind"] == "tree"]
    for s in commits:  # a strand on top of the shared line would otherwise "supersede" the strands merged under it
        if shared and s["kind"] == "commit" and is_ancestor(repo, shared, s["sha"]):
            raise SystemExit("strand %s is built on the shared line: give it kind ontop and base = the shared-line commit "
                             "it starts from" % s["name"])
    ontop = [s for s in strands if s["kind"] == "ontop"]
    order += ontop
    trees, cache = {}, {}

    def tree(ref):
        if ref not in trees:
            trees[ref] = Tree(repo, ref)
        return trees[ref]

    def sets(ref):
        if ref not in cache:
            cache[ref] = features(tree(ref))
            cache[ref]["file"] = {p for p in tree(ref).files if not p.startswith("runtime/third_party/")}
        return cache[ref]

    maximal = [s for s in commits
               if not any(t["sha"] != s["sha"] and is_ancestor(repo, s["sha"], t["sha"]) for t in commits)]
    # every merge base (criss-cross merges have several)
    pairs = {(a["sha"], mb) for a in maximal for b in maximal if a["sha"] != b["sha"]
             for mb in git(repo, "merge-base", "--all", a["sha"], b["sha"]).split()}
    pairs |= {(s["sha"], s["base"]) for s in ontop}  # what such a strand itself removed
    heads = maximal + [s for s in strands if s["kind"] == "tree"] + ontop
    required = {}
    for k in ("word", "default", "reader", "func", "file"):
        have, removed = set(), set()
        for s in heads:
            have |= sets(s["sha"])[k] - sets(s["base"])[k]
        for tip, mb in pairs:
            removed |= sets(mb)[k] - sets(tip)[k]
        required[k] = have - removed
    # a word is required while any head still reads it, whatever a sibling did to one of its lines
    # test files the strands added, and upstream ones they changed (more checks in them are part of the strand)
    changed = {p for s in heads for p, blob in tree(s["sha"]).files.items()
               if is_test(p) and not p.startswith("runtime/third_party/") and blob != tree(s["base"]).files.get(p)}
    removed_tests = {p for p in changed for tip, mb in pairs if tree(mb).has(p) and not tree(tip).has(p)}
    tests = sorted(changed - removed_tests)
    text, owner = {}, {}
    for p in tests:
        owner[p] = next(s["name"] for s in order if tree(s["sha"]).has(p))
        text[p] = "\n".join(tree(s["sha"]).text(p) for s in heads if tree(s["sha"]).has(p))

    # the same union for what each test checks: two strands adding checks to one file need both
    def checks(ref, p):
        return test_lines(p, tree(ref).text(p)) if tree(ref).has(p) else set()

    asserts = {}
    for p in tests:
        have, removed = set(), set()
        for s in heads:
            have |= checks(s["sha"], p) - checks(s["base"], p)
        for tip, mb in pairs:
            removed |= checks(mb, p) - checks(tip, p)
        asserts[p] = sorted(have - removed)

    def first(kind, item):
        return next((s["name"] for s in order if item in sets(s["sha"])[kind]), "?")

    rows = []
    for k in ("word", "default", "reader", "func", "file"):
        for item in sorted(required[k]):
            if k == "file" and is_test(item):
                continue
            name, value = item, ""
            if k == "default":
                name, value = item.split("=", 1)
            elif k == "reader":
                name, value = item.split("\t", 1)
            covers = ",".join(p for p in tests if names(text[p], name.split("/")[-1])) \
                if k in ("word", "default", "func") else ""
            if k == "file":  # the content, to tell a moved file from another one of the same name
                value = next(tree(s["sha"]).files[name][1] for s in heads if tree(s["sha"]).has(name))
            rows.append((k, name, first(k, item), value, covers))
    for p in tests:
        rows.append(("test", p, owner[p], "", p))
        rows.extend(("asserts", p, owner[p], line, p) for line in asserts[p])
    return rows


def write(rows, strands, path):
    with open(path, "w") as f:
        f.write("# generated by unity_manifest.py; do not edit by hand (waive in unity_waivers.tsv)\n")
        for s in strands:
            f.write("# tip\t%s\t%s\n" % (s["name"], s["sha"]))
        f.write("# kind\tname\tstrand\tvalue\ttests\n")
        for r in rows:
            f.write("\t".join(r) + "\n")


def read(path):
    tips, rows = {}, []
    with open(path) as f:
        lines = f.readlines()
    for line in lines:
        line = line.rstrip("\n")
        if line.startswith("# tip\t"):
            _, name, sha = line.split("\t")
            tips[name] = sha
        elif line and not line.startswith("#"):
            f = line.split("\t")
            if f[0] in ("reader", "asserts"):  # the code itself may hold tabs
                f = f[:3] + ["\t".join(f[3:-1]), f[-1]]
            rows.append(tuple(f + [""] * (5 - len(f))))
    return tips, rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", default=REPO)
    ap.add_argument("--strands", default=os.path.join(HERE, "strands.tsv"))
    ap.add_argument("-o", "--out", default=os.path.join(HERE, "unity_manifest.tsv"))
    ap.add_argument("--allow-rewind", action="store_true",
                    help="write although a listed strand is gone or its old tip is no longer in it (work is being dropped)")
    a = ap.parse_args(argv)
    strands = load_strands(a.strands)
    rows = build(a.repo, strands, shared_start(a.strands))
    if os.path.exists(a.out) and not a.allow_rewind:
        now = {s["name"]: s["sha"] for s in strands}
        lost = [n for n, sha in read(a.out)[0].items() if n not in now or (sha != now[n] and not is_ancestor(a.repo, sha, now[n]))]
        if lost:
            raise SystemExit("not written: strand(s) %s dropped or rewound since the last manifest (--allow-rewind)"
                             % ", ".join(sorted(lost)))
    write(rows, strands, a.out)
    n = {k: sum(1 for r in rows if r[0] == k) for k in FIELDS}
    untested = sum(1 for r in rows if r[0] == "word" and not r[4])
    print("%s: %s; words no strand test names: %d" % (a.out, ", ".join("%d %s" % (n[k], k) for k in FIELDS), untested))


if __name__ == "__main__":
    sys.exit(main())
