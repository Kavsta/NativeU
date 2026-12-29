#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Check run env files against a package (yexpint2 12-28).

    pkg_env_check.py <package dir> <env file> [<env file> ...]

Every env must
  - set YEXP_REMOTE_FRESH=1 (without it an nxremote run ends with a plain loader exit: no fresh restart,
    HW run 12-28 22:02 on 7629850 ended dirty that way),
  - set YEXP_STRICT_MUL to the package's strict mode (PKGMETA strict_mul=..., the pack was translated with it),
  - not turn YEXP_SO_AOT on when the package NRO links no compiled-ahead kernels (PKGMETA / PACKAGE.txt
    so_aot_kernels=0: package 4 ran its "so-aot" arm on the empty table, 12-29). Older packages without the count are
    not checked for it. A package with word_defaults=p6 (base/p6: runtime/src/yexp/yexp_word_defaults.h) has
    YEXP_SO_AOT=1 built in, so there an unset YEXP_SO_AOT counts as on.
For p6 / p8 packages one info line per env names the built-in defaults the env turns off or changes (not a problem: an A
arm does that on purpose; a "plain" arm should show none).
(base/p8) A package whose PACKAGE.txt / PKGMETA has pgo_train_words= (the configs its NRO's PGO profile was trained on,
'|' between configs, ',' between words, 'default' = the built-in defaults alone) gets one warning line per env that
runs none of them: a trained word turned off or an untrained word turned on runs code the profile laid out cold (q-p7:
the default arm ran 2 fps slow on a profile trained with YEXP_SO_WHOLE on). A warning is not a problem (exit stays 0):
an A/B arm that leaves the trained config on purpose shows it, and its numbers then carry that cost.
Exit 0 when all envs pass, 1 otherwise (one line per problem).
    pkg_env_check.py --train-words <env file> [K=V ...]   prints a training run's pgo_train_words part"""
import os
import sys


def read_words(text):
    words = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        words[k.strip()] = v.strip()
    return words


def package_meta(pkg_dir):
    """PKGMETA words, with so_aot_kernels from PACKAGE.txt when PKGMETA lacks it."""
    meta = {}
    for name in ("PACKAGE.txt", "PKGMETA"):  # PKGMETA last: it wins
        try:
            with open(os.path.join(pkg_dir, name)) as f:
                words = read_words(f.read())
        except OSError:
            continue
        if name == "PACKAGE.txt":
            words = {k: v for k, v in words.items() if k in ("so_aot_kernels", "word_defaults", "pgo_train_words")}
        meta.update(words)
    return meta


def package_strict(pkg_dir):
    return package_meta(pkg_dir).get("strict_mul")


def package_aot_kernels(pkg_dir):
    v = package_meta(pkg_dir).get("so_aot_kernels")
    try:
        return int(v) if v is not None else None
    except ValueError:
        return None


# (base/p6) yexp_word_defaults.h kYoshiP6 + kYoshiP6Core3 (the latter only on a launch with core 3 usable), in their
# order (test_pkg_env_check.py compares them with the header)
P6_DEFAULTS = [("YEXP_RDV_FAST", "1"), ("YEXP_MP_QUIET", "1"), ("YEXP_SO_AOT", "1"), ("WWHD_DYNAMIC_RES", "0.6"),
               ("YEXP_DYNRES_STEADY", "1"), ("YEXP_CORE3", "1"), ("YEXP_TEX_FIRST_N", "256"),
               ("WWHD_DK_ASYNC_COPY", "1"), ("WWHD_DK_ASYNC_COPY_CORE", "3")]


# (base/p8) yexp_word_defaults.h kYoshiP8, applied after kYoshiP6 (before the core-3 pair)
P8_DEFAULTS = [("YEXP_SO_WHOLE", "1"), ("YEXP_JOIN_FAST", "1"), ("YEXP_MUTEX_SPIN_US", "50")]


def defaults_of(word_defaults):
    """The built-in defaults of a word_defaults= value ({} for packages before base/p6)."""
    if word_defaults == "p6":
        return dict(P6_DEFAULTS)
    if word_defaults == "p8":
        return dict(P6_DEFAULTS[:7] + P8_DEFAULTS + P6_DEFAULTS[7:])
    return {}


def package_defaults(pkg_dir):
    """The package's built-in word defaults ({} for packages before base/p6)."""
    return defaults_of(package_meta(pkg_dir).get("word_defaults"))


# (base/p8) words whose code paths a PGO profile lays out: the built-in defaults plus these (on = an untrained path)
PGO_WORDS = ("YEXP_SO_AOT", "YEXP_SO_WHOLE", "YEXP_SO_HELPER", "YEXP_SO_REUSE", "YEXP_SO_FAST", "YEXP_IDX_KEEP",
             "YEXP_IDX_PERSIST", "YEXP_JOIN_FAST", "YEXP_MUTEX_SPIN_US", "YEXP_RDV_FAST", "YEXP_MP_QUIET",
             "YEXP_TEX_FIRST_N", "WWHD_DYNAMIC_RES", "YEXP_DYNRES_STEADY", "YEXP_CORE3", "WWHD_DK_ASYNC_COPY",
             "WWHD_DK_ASYNC_COPY_CORE", "YEXP_SO_CPU", "YEXP_SO_GRAIN", "YEXP_SO_HELPER_CORE", "YEXP_SO_HELPER_SPIN_US",
             "YEXP_SO_MEMO_INVAL")


def train_words(words):
    """The PGO_WORDS a training env sets (env file words + the run's own), for pgo_train_words: 'K=V,K=V' or 'default'."""
    # (review p8) an off value is kept as K=0: a training env that turns a built-in default off trained without it
    got = ["%s=%s" % (k, words[k] if _norm(words[k]) else "0") for k in sorted(words) if k in PGO_WORDS]
    return ",".join(got) or "default"


def parse_train_words(value):
    """pgo_train_words value -> [(label, {word: value})]; None when the value is missing or empty."""
    if not value:
        return None
    out = []
    for conf in value.split("|"):
        conf = conf.strip()
        words = {}
        for w in conf.split(","):
            w = w.strip()
            if not w or w == "default":
                continue
            if "=" not in w:
                return None
            k, v = w.split("=", 1)
            words[k.strip()] = v.strip()
        out.append((conf or "default", words))
    return out or None


def _norm(v):
    """off values compare equal: unset, '' and '0'"""
    return "" if v is None or v in ("", "0") else v


def pgo_leaves(words, defaults, configs):
    """[] when the env runs one of the trained configs (over PGO_WORDS + the defaults + the configs' words), else the
    differences to the nearest config: [(word, env value, trained value)] (values '' = off)."""
    keys = set(PGO_WORDS) | set(defaults)
    for _, c in configs:
        keys |= set(c)
    env = {k: _norm(words.get(k, defaults.get(k))) for k in keys}
    best = None
    for _, c in configs:
        want = {k: _norm(c.get(k, defaults.get(k))) for k in keys}
        diff = sorted((k, env[k], want[k]) for k in keys if env[k] != want[k])
        if not diff:
            return []
        if best is None or len(diff) < len(best):
            best = diff
    return best


def overridden(words, defaults):
    """Built-in defaults that the env sets to another value: [(key, env value, default)]."""
    return [(k, words[k], v) for k, v in defaults.items() if k in words and words[k] != v]


def aot_on(value):
    """YEXP_SO_AOT as yexp_so::parse_aot reads it: unset, empty or a leading '0' = off."""
    return bool(value) and not value.startswith("0")


def env_problems(words, strict, aot_kernels=None, defaults=None):
    problems = []
    aot = words.get("YEXP_SO_AOT", (defaults or {}).get("YEXP_SO_AOT"))
    if aot_kernels == 0 and aot_on(aot):
        problems.append("YEXP_SO_AOT=%s%s, but the package NRO links 0 compiled-ahead kernels (so_aot_kernels=0)"
                        % (aot, "" if "YEXP_SO_AOT" in words else " (built-in default)"))
    # (base/p7) YEXP_SO_WHOLE runs the table's whole-program functions: nothing without the table, nor with AOT off
    # (base/p8: a built-in default YEXP_SO_WHOLE with the env's YEXP_SO_AOT=0 is not a problem: the runtime then runs
    # neither, as the env asked; only a WHOLE the env itself turns on is checked)
    whole = words.get("YEXP_SO_WHOLE", "")
    if aot_on(whole) and (aot_kernels == 0 or not aot_on(aot)):
        problems.append("YEXP_SO_WHOLE=%s, but %s" % (whole, "the package NRO links 0 compiled-ahead kernels (so_aot_kernels=0)"
                                                      if aot_kernels == 0 else "YEXP_SO_AOT is off (the word needs it)"))
    if words.get("YEXP_REMOTE_FRESH") != "1":
        problems.append("YEXP_REMOTE_FRESH=1 missing (the run would not end in a fresh process)")
    if strict is not None:
        got = words.get("YEXP_STRICT_MUL", "off")
        if got != strict:
            problems.append("YEXP_STRICT_MUL=%s, the package's pack is %s" % (got, strict))
    return problems


def main(argv):
    if argv[:1] == ["--train-words"]:  # (base/p8) b1_chain.sh: pkg_env_check.py --train-words <env file> [K=V ...]
        if len(argv) < 2:
            return 2
        with open(argv[1]) as f:
            words = read_words(f.read())
        words.update(read_words("\n".join(argv[2:])))
        print(train_words(words))
        return 0
    if len(argv) < 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    strict = package_strict(argv[0])
    aot = package_aot_kernels(argv[0])
    defaults = package_defaults(argv[0])
    train_value = package_meta(argv[0]).get("pgo_train_words")
    configs = parse_train_words(train_value)
    if train_value and configs is None:
        print("%s: warning: pgo_train_words=%s cannot be read" % (argv[0], train_value))
    bad = 0
    for path in argv[1:]:
        with open(path) as f:
            words = read_words(f.read())
        for p in env_problems(words, strict, aot, defaults):
            print("%s: %s" % (path, p))
            bad += 1
        if defaults:
            ov = overridden(words, defaults)
            print("%s: info: built-in defaults changed by the env: %s" % (
                path, ", ".join("%s=%s (default %s)" % o for o in ov) if ov else "none (plain)"))
        if configs:
            leaves = pgo_leaves(words, defaults, configs)
            if leaves:
                print("%s: warning: runs outside the PGO-trained configs (%s): %s" % (
                    path, " | ".join(label for label, _ in configs),
                    ", ".join("%s=%s (trained %s)" % (k, e or "off", t or "off") for k, e, t in leaves)))
    if not bad:
        print("env check ok (%d env files, strict_mul %s, so_aot_kernels %s)" % (len(argv) - 1, strict,
                                                                               "?" if aot is None else aot))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
