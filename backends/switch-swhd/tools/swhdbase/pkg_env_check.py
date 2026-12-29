#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Check run env files against a package (yexpint2 12-28).

    pkg_env_check.py <package dir> <env file> [<env file> ...]

Every env must
  - set YEXP_REMOTE_FRESH=1 (without it an nxremote run ends with a plain loader exit: no fresh restart,
    HW run 12-28 22:02 on 7629850 ended dirty that way),
  - set YEXP_STRICT_MUL to the package's strict mode (PKGMETA strict_mul=..., the pack was translated with it).
Exit 0 when all envs pass, 1 otherwise (one line per problem)."""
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


def package_strict(pkg_dir):
    try:
        with open(os.path.join(pkg_dir, "PKGMETA")) as f:
            return read_words(f.read()).get("strict_mul")
    except OSError:
        return None


def env_problems(words, strict):
    problems = []
    if words.get("YEXP_REMOTE_FRESH") != "1":
        problems.append("YEXP_REMOTE_FRESH=1 missing (the run would not end in a fresh process)")
    if strict is not None:
        got = words.get("YEXP_STRICT_MUL", "off")
        if got != strict:
            problems.append("YEXP_STRICT_MUL=%s, the package's pack is %s" % (got, strict))
    return problems


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    strict = package_strict(argv[0])
    bad = 0
    for path in argv[1:]:
        with open(path) as f:
            for p in env_problems(read_words(f.read()), strict):
                print("%s: %s" % (path, p))
                bad += 1
    if not bad:
        print("env check ok (%d env files, strict_mul %s)" % (len(argv) - 1, strict))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
