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
    not checked for it.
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
            words = {k: v for k, v in words.items() if k == "so_aot_kernels"}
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


def aot_on(value):
    """YEXP_SO_AOT as yexp_so::parse_aot reads it: unset, empty or a leading '0' = off."""
    return bool(value) and not value.startswith("0")


def env_problems(words, strict, aot_kernels=None):
    problems = []
    if aot_kernels == 0 and aot_on(words.get("YEXP_SO_AOT")):
        problems.append("YEXP_SO_AOT=%s, but the package NRO links 0 compiled-ahead kernels (so_aot_kernels=0)"
                        % words["YEXP_SO_AOT"])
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
    aot = package_aot_kernels(argv[0])
    bad = 0
    for path in argv[1:]:
        with open(path) as f:
            for p in env_problems(read_words(f.read()), strict, aot):
                print("%s: %s" % (path, p))
                bad += 1
    if not bad:
        print("env check ok (%d env files, strict_mul %s, so_aot_kernels %s)" % (len(argv) - 1, strict,
                                                                               "?" if aot is None else aot))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
