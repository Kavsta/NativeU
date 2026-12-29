#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Writes the generic part of every title's word-defaults table from generic_set.tsv + overrides.tsv + detected.tsv.

  generic_gen.py            writes runtime/src/yexp/yexp_generic_words.h and golden/generic-<title>.words
  generic_gen.py --check    writes nothing; exit 1 when one of them is stale or a title table contradicts the set

Diagnostic words (layer diag, policy off-in-release, value "-") are never on by default. Only an overrides.tsv row with
the value dev:<v> turns one on, in the dev table that a release build (-DYEXP_RELEASE) leaves out. No table may set a
diag word, an unclassified diagnostic-looking word, or a verify mode (=2) by itself.

A bad row (unknown layer / policy / word / title, an override without reason or reviewer, a duplicate) stops both."""
import argparse
import hashlib
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "../../.."))
TITLES = ("yoshi", "pmcs", "other")
LAYERS = ("runtime", "harness", "build", "diag")
POLICIES = ("on", "on-detected", "opt-in", "off-in-release")
DEV = "dev:"
# a word that looks like a diagnostic must be in the set with layer diag before any table may set it
DIAG_RE = re.compile(r"STATS|HITCH|CENSUS|SAMPL|VERIFY|CAPTURE|TRACE|DUMP|PROF|DIAG|SHOT|_LOG|LOG_|COUNT|_FPS|HUD_LOAD|GPU_PASSES|PROBE")
VERIFY_WORDS = ("YEXP_SO_AOT", "YEXP_SO_WHOLE", "YEXP_IDX_KEEP", "YEXP_IDX_PERSIST")  # value 2 = check every result
PLATFORMS = ("switch", "mac", "both")
NOT_SET = "-"
HEADER_REL = "runtime/src/yexp/yexp_generic_words.h"
TABLES_REL = "runtime/src/yexp/yexp_word_defaults.h"
COMMON_REL = "runtime/src/yexp/yexp_main.cpp"  # kDefaults: applied after the generic set, so it must not disagree
GOLDEN_REL = "tools/swhdbase/generic/golden/generic-%s.words"
# the title tables of yexp_word_defaults.h (a key there must agree with the generic set, or be overridden)
TITLE_TABLES = {"yoshi": ("kYoshiP6", "kYoshiP8", "kYoshiS2", "kYoshiP6Core3"), "pmcs": ("kPmcs",), "other": ()}


class Bad(Exception):
    pass


def rows(path, fields):
    out = []
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            cols = line.split("\t")
            if len(cols) != len(fields) or not all(c.strip() == c and c for c in cols):
                raise Bad("%s:%d: needs %s (tab separated, none empty): %r"
                          % (os.path.basename(path), n, ", ".join(fields), line))
            out.append(dict(zip(fields, cols)))
    return out


def load(here=HERE):
    """-> (set rows, {(title, word): override row}, {(title, word)} detected), validated"""
    generic = rows(os.path.join(here, "generic_set.tsv"),
                   ("word", "value", "layer", "policy", "evidence", "platform", "since"))
    words = {}
    for r in generic:
        if not re.fullmatch(r"(YEXP|WWHD|PMCS|SCBL)_[A-Z0-9_]+", r["word"]):
            raise Bad("generic_set: not a word: %s" % r["word"])
        if r["word"] in words:
            raise Bad("generic_set: %s twice" % r["word"])
        for key, allowed in (("layer", LAYERS), ("policy", POLICIES), ("platform", PLATFORMS)):
            if r[key] not in allowed:
                raise Bad("generic_set %s: %s %r is not one of %s" % (r["word"], key, r[key], "/".join(allowed)))
        if (r["layer"] == "diag") != (r["policy"] == "off-in-release"):
            raise Bad("generic_set %s: layer diag and policy off-in-release go together" % r["word"])
        if r["layer"] == "diag":
            if r["value"] != NOT_SET:
                raise Bad("generic_set %s: a diag word has no default: value must be -" % r["word"])
        elif r["layer"] == "runtime" and DIAG_RE.search(r["word"]):
            raise Bad("generic_set %s: looks like a diagnostic word: layer diag" % r["word"])
        elif r["value"] == NOT_SET or not re.fullmatch(r"[A-Za-z0-9_.,-]+", r["value"]):
            raise Bad("generic_set %s: bad value %r" % (r["word"], r["value"]))
        words[r["word"]] = r
    overrides = {}
    for r in rows(os.path.join(here, "overrides.tsv"), ("title", "word", "value", "reason", "reviewer")):
        key = (r["title"], r["word"])
        if r["title"] not in TITLES:
            raise Bad("overrides: unknown title %s" % r["title"])
        if r["word"] not in words:
            raise Bad("overrides: %s is not in generic_set.tsv" % r["word"])
        if words[r["word"]]["layer"] not in ("runtime", "diag"):
            raise Bad("overrides: %s is layer %s, it is in no table" % (r["word"], words[r["word"]]["layer"]))
        if words[r["word"]]["layer"] == "diag":
            if r["value"] != NOT_SET and not re.fullmatch(DEV + r"[A-Za-z0-9_.,]+", r["value"]):
                raise Bad("overrides: %s %s: a diag word is on only as dev:<value> (left out of release builds)" % key)
        elif not re.fullmatch(r"[A-Za-z0-9_.,-]+", r["value"]):
            raise Bad("overrides: %s %s: bad value %r" % (r["title"], r["word"], r["value"]))
        if "PENDING" in r["reviewer"].upper():
            raise Bad("overrides: %s %s is not reviewed yet" % key)
        if key in overrides:
            raise Bad("overrides: %s %s twice" % key)
        overrides[key] = r
    detected = set()
    for r in rows(os.path.join(here, "detected.tsv"), ("title", "word", "evidence")):
        if r["title"] not in TITLES or words.get(r["word"], {}).get("policy") != "on-detected":
            raise Bad("detected: %s %s: unknown title, or the word is not on-detected" % (r["title"], r["word"]))
        detected.add((r["title"], r["word"]))
    return generic, overrides, detected


def effective(title, generic, overrides, detected):
    """-> [(word, value)] of the title's generic defaults, in the set's order. An override decides over the policy."""
    out = []
    for r in generic:
        if r["layer"] != "runtime":
            continue
        over = overrides.get((title, r["word"]))
        if over:
            if over["value"] != NOT_SET:
                out.append((r["word"], over["value"]))
        elif r["policy"] == "on" or (r["policy"] == "on-detected" and (title, r["word"]) in detected):
            out.append((r["word"], r["value"]))
    return out


def dev_effective(title, generic, overrides):
    """-> [(word, value)] of the title's dev-only diagnostic defaults (no release build has them)"""
    out = []
    for r in generic:
        over = overrides.get((title, r["word"]))
        if r["layer"] == "diag" and over and over["value"].startswith(DEV):
            out.append((r["word"], over["value"][len(DEV):]))
    return out


def stamp(tables, dev):
    text = "".join("%s:%s=%s\n" % (t, k, v) for part in (tables, dev) for t in TITLES for k, v in part[t])
    return hashlib.sha256(text.encode()).hexdigest()[:8]


def table_code(name, rows_):
    out = ["inline constexpr size_t %sCount = %d;" % (name, len(rows_)), "inline constexpr Default %s[] = {" % name]
    out += ['    {"%s", "%s"},' % kv for kv in rows_] or ["    {nullptr, nullptr},"]
    return out + ["};"]


def header(tables, dev):
    out = ["// SPDX-License-Identifier: MPL-2.0",
           "// GENERATED by tools/swhdbase/generic/generic_gen.py from generic_set.tsv, overrides.tsv, detected.tsv.",
           "// DO NOT EDIT: change the .tsv and run the generator (its --check fails a stale file).",
           "// The generic word defaults of each title. Included by yexp_word_defaults.h inside namespace yexpwords.",
           "// kGenericDev*: dev-only diagnostic words; a release build (-DYEXP_RELEASE) has none.",
           "#pragma once", ""]
    for t in TITLES:
        out += table_code("kGeneric" + t.capitalize(), tables[t])
    out += ["", "#ifndef YEXP_RELEASE"]
    for t in TITLES:
        out += table_code("kGenericDev" + t.capitalize(), dev[t])
    out.append("// the boot log names the generic set in effect")
    out.append('inline constexpr const char kGenericMarker[] = "word defaults generic-%s";' % stamp(tables, dev))
    out.append("#else")
    for t in TITLES:
        out += table_code("kGenericDev" + t.capitalize(), [])
    out.append('inline constexpr const char kGenericMarker[] = "word defaults generic-%s release";' % stamp(tables, dev))
    out += ["#endif", ""]
    return "\n".join(out)


def golden(title, tables, dev):
    out = ["# SPDX-License-Identifier: MPL-2.0",
           "# generated by generic_gen.py; do not edit. The generic defaults a %s dev boot must show (words_diff.py LOG this)."
           % title, "# word\tvalue\tsrc\tflag"]
    out += ["%s\t%s\tdefault" % kv for kv in sorted(tables[title] + dev[title])]
    return "\n".join(out) + "\n"


def table_rows(text, name, rel=TABLES_REL):
    m = re.search(r"\b%s\s*\[[^=]*=\s*\{(.*?)\n\s*\};" % name, text, re.S)
    if not m:
        raise Bad("%s: table %s not found" % (rel, name))
    body = "\n".join(line.split("//")[0] for line in m.group(1).split("\n"))
    consts = dict(re.findall(r'constexpr char (k\w+)\[\]\s*=\s*"([^"]*)"', text))
    return [(consts.get(k, k.strip('"')), v) for k, v in re.findall(r'\{\s*("[A-Z0-9_]+"|k\w+)\s*,\s*"([^"]*)"\s*\}', body)]


def contradictions(root, generic, overrides, tables):
    """title-table or common-table rows that set a generic word to something else than the title's generic value"""
    with open(os.path.join(root, TABLES_REL)) as f:
        text = f.read()
    with open(os.path.join(root, COMMON_REL)) as f:
        common = table_rows(f.read(), "kDefaults", COMMON_REL)
    enforced = {r["word"] for r in generic if r["layer"] == "runtime" and r["policy"] != "opt-in"}
    diag = {r["word"] for r in generic if r["layer"] == "diag"}
    classified = {r["word"] for r in generic}
    bad = []
    for title, names in TITLE_TABLES.items():
        have = dict(tables[title])
        found = [(name, row) for name in names for row in table_rows(text, name)]
        found += [("kDefaults", row) for row in common]
        for name, (k, v) in found + [("kGeneric", row) for row in tables[title]]:
            if k in diag or (k not in classified and DIAG_RE.search(k) and v != "0"):
                bad.append("%s sets diagnostic word %s=%s by default for %s (generic_set layer diag + a dev: override)"
                           % (name, k, v, title))
            if k in VERIFY_WORDS and v == "2":
                bad.append("%s sets verify mode %s=2 by default for %s" % (name, k, title))
        for name, (k, v) in found:
            over = overrides.get((title, k))
            # "-" says: no generic default here; the other tables may then say what they like, reviewed
            if (k not in enforced and not over) or (over and over["value"] == NOT_SET) or have.get(k) == v:
                continue
            # the title tables come first at boot, so a kDefaults row they shadow is harmless
            if name == "kDefaults" and any(n != "kDefaults" and r[0] == k for n, r in found):
                continue
            bad.append("%s sets %s=%s but the generic value for %s is %s (needs an overrides.tsv row)"
                       % (name, k, v, title, have.get(k)))
    return bad


def outputs(here=HERE):
    generic, overrides, detected = load(here)
    tables = {t: effective(t, generic, overrides, detected) for t in TITLES}
    dev = {t: dev_effective(t, generic, overrides) for t in TITLES}
    out = {HEADER_REL: header(tables, dev)}
    out.update({GOLDEN_REL % t: golden(t, tables, dev) for t in TITLES})
    return generic, overrides, tables, out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--root", default=ROOT, help="the tree to read and write (tests)")
    a = ap.parse_args(argv)
    try:
        generic, overrides, tables, out = outputs(os.path.join(a.root, "tools/swhdbase/generic"))
        problems = contradictions(a.root, generic, overrides, tables)
    except (Bad, OSError) as e:
        print("generic_gen: %s" % e)
        return 1
    for rel, text in out.items():
        path = os.path.join(a.root, rel)
        old = None
        if os.path.exists(path):
            with open(path) as f:
                old = f.read()
        if old == text:
            continue
        if a.check:
            problems.append("stale: %s (run tools/swhdbase/generic/generic_gen.py)" % rel)
        else:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                f.write(text)
            print("wrote " + rel)
    for p in problems:
        print("generic_gen: " + p)
    if not problems:
        print("generic_gen: OK (%s)" % ", ".join("%s %d" % (t, len(tables[t])) for t in TITLES))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
