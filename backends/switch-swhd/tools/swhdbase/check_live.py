#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER: new file of the Yoshi Switch base.
"""The 0-live-compiles gate on a run's log(s).

  check_live.py yexp.log...
Every shader a draw asked for that was not in a cache ([dk-want] ... queued|compiled|failed) is printed; FAIL (exit 1)
when there is one, or when the backend's shaders_compiled lines add up to more than 0 (background compiles too);
exit 2 when a log has no [dk-want] line (not a run's log: nothing proven). The keys reach the pack corpus with the run's
yexp-glsl*.txt / yexp-manifest.txt (tools/swhdbase/build_remote.sh pushes them; yexp_pack.py ingest)."""
import re
import sys

WANT = re.compile(r"\[dk-want\] (vs|ps) ([0-9a-f]{16}) ([a-z-]+)")
COUNT = re.compile(r"\[yexp\] backend .*?\bshaders_compiled=(\d+)")


def check(text):
    """(shaders asked, [(stage, hash, state)] not loaded from a cache, compiles counted)"""
    asked, live, compiled = 0, [], 0
    for line in text.splitlines():
        m = WANT.search(line)
        if m:
            asked += 1
            if not m[3].startswith("loaded-"):
                live.append(m.groups())
        m = COUNT.search(line)
        if m:
            compiled += int(m[1])
    return asked, live, compiled


def main(paths):
    if not paths:
        sys.exit(__doc__)
    failed = empty = False
    for path in paths:
        with open(path, errors="replace") as f:
            asked, live, compiled = check(f.read())
        bad = bool(live) or compiled > 0
        for stage, h, state in live:
            print("live: %s %s %s" % (stage, h, state))
        print("%s: %s: %d shaders asked, %d not from a cache, %d compiles counted" %
              ("FAIL" if bad else "PASS" if asked else "NO DATA", path, asked, len(live), compiled))
        failed, empty = failed or bad, empty or not asked
    return 1 if failed else 2 if empty else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
