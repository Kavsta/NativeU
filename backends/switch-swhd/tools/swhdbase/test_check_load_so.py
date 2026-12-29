# SPDX-License-Identifier: LicenseRef-TBD-by-USER (licence TBD by USER)
"""Synthetic tests for check_load_so.py (no game data): python3 -I tools/swhdbase/test_check_load_so.py"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_load_so as c  # noqa: E402

FAILS = 0


def expect(name, got, want):
    global FAILS
    ok = got == want
    FAILS += not ok
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f": got {got!r}, want {want!r}"))


def log(windows, marks):
    """windows: (first, last, skip_so, verts_skipped, refused or None = SO_CPU off: no so_cpu fields)"""
    out = [f"[route] swap {swap}: mark {name} (vol/x)" for name, swap in marks]
    for a, b, skip, verts, refused in windows:
        out.append(f"[yexp] frame swaps={a}..{b} n=300 wall_ms=1 ms_f=1 fps=60")
        out.append("[yexp] render cpu_ms_f=1 draws_f=1")
        tail = "" if refused is None else f" so_cpu_draws=3.00 so_cpu_refused={refused:.2f}"
        out.append(f"[yexp] work (per frame) unimpl_imports=0.00 gx2_draws=300.00 gx2_skip_so={skip:.2f} "
                   f"gx2_skip_gs=0.00 gx2_so_verts_skipped={verts:.2f}{tail}")
    return out


def clean(*ranges):
    return [(a, b, 0, 0, 0) for a, b in ranges]


M = [("w1", 1398), ("level", 1976), ("music", 2158)]  # the ld-before marks: lo = 1676, hi = 2158
FULL = clean((1501, 1801), (1801, 2101), (2101, 2401))

expect("covered and clean passes", c.check(log(FULL, M))[0], 0)
expect("SO_CPU off, no skips, passes", c.check(log([(a, b, 0, 0, None) for a, b, *_ in FULL], M))[0], 0)
# the ld-before shape: SO skipped in every load window
expect("skip in load fails",
       c.check(log([(1501, 1801, 2.66, 3000, None), (1801, 2101, 5.51, 7000, None), (2101, 2401, 3.03, 4000, None)], M))[0], 1)
expect("refused in load fails", c.check(log(FULL[:1] + [(1801, 2101, 0, 0, 0.5)] + FULL[2:], M))[0], 1)
# one skipped draw in 300 frames prints skip 0.00, its vertices still show
expect("verts only fails", c.check(log(FULL[:1] + [(1801, 2101, 0, 0.4, None)] + FULL[2:], M))[0], 1)
expect("tiny skip fails", c.check(log(FULL[:1] + [(1801, 2101, 0.01, 0, None)] + FULL[2:], M))[0], 1)
# windows outside [level - lead, music] do not count
expect("skip before the lead ignored", c.check(log([(1201, 1501, 9, 9, None)] + FULL, M))[0], 0)
expect("skip after music ignored", c.check(log(FULL + [(2401, 2701, 9, 9, None)], M))[0], 0)
# boundaries: a window ending exactly at lo or starting exactly at hi is part of the load
expect("window ending at lo counts", c.check(log([(1376, 1676, 1, 1, None)] + clean((1676, 1976), (1976, 2276)), M))[0], 1)
expect("window ending before lo ignored",
       c.check(log([(1375, 1675, 1, 1, None)] + clean((1675, 1975), (1975, 2275)), M))[0], 0)
expect("window starting at hi counts", c.check(log(FULL[:2] + [(2101, 2158, 0, 0, 0), (2158, 2458, 1, 1, None)], M))[0], 1)
expect("lead 0 narrows", c.check(log([(1676, 1975, 1, 1, None)] + clean((1975, 2275)), M), lead=0)[0], 0)
# coverage: holes, short ends and a header without its work line cannot pass
expect("hole between windows", c.check(log(clean((1501, 1801), (1900, 2401)), M))[0], 2)
expect("one-swap hole", c.check(log(clean((1501, 1801), (1802, 2401)), M))[0], 2)
expect("first window starts late", c.check(log(clean((1700, 2101), (2101, 2401)), M))[0], 2)
expect("last window ends early", c.check(log(clean((1501, 1801), (1801, 2101)), M))[0], 2)
lines = log(FULL, M)
h = lines.index("[yexp] frame swaps=1801..2101 n=300 wall_ms=1 ms_f=1 fps=60")
del lines[h + 2]  # (header, render line, work line)
expect("header without work line", c.check(lines)[0], 2)
expect("unsorted windows still covered", c.check(log(list(reversed(FULL)), M))[0], 0)
# missing data is not a pass
expect("no level mark", c.check(log(FULL, [("music", 2158)]))[0], 2)
expect("no music mark", c.check(log(FULL, [("level", 1976)]))[0], 2)
expect("no windows in range", c.check(log(clean((1, 301)), M))[0], 2)
expect("music before level, far", c.check(log(clean((900, 3100)), [("level", 3000), ("music", 1000)]), lead=0)[0], 2)
expect("music inside the lead, before level", c.check(log(clean((1501, 2101)), [("level", 1976), ("music", 1900)]))[0], 2)
expect("music on the level swap is allowed", c.check(log(clean((1501, 2101)), [("level", 1976), ("music", 1976)]))[0], 0)
expect("no skip field", c.check([x.replace("gx2_skip_so", "gx2_skip_xx") for x in log(FULL, M)])[0], 2)
expect("no verts field", c.check([x.replace("gx2_so_verts_skipped", "gx2_so_verts_xx") for x in log(FULL, M)])[0], 2)
# parsing
expect("first mark wins", c.parse(log([], [("level", 10), ("level", 20)]))[0]["level"], 10)
expect("orphan work line", len(c.parse(["[yexp] work (per frame) gx2_skip_so=1.00"])[1]), 0)
expect("one work line per window", len(c.parse(["[yexp] frame swaps=1..301 n=300", "[yexp] work (per frame) gx2_skip_so=0.00",
                                                "[yexp] work (per frame) gx2_skip_so=1.00"])[1]), 1)
expect("custom marks", c.check(log([(1101, 1701, 2, 2, None)] + clean((1701, 2001)), M), "w1", "level", 0)[0], 1)


# the command line (exit codes)
def cli(*args):
    return subprocess.run([sys.executable, "-I", os.path.join(HERE, "check_load_so.py"), *args], capture_output=True).returncode


with tempfile.TemporaryDirectory() as d:
    def write(name, lines):
        p = os.path.join(d, name)
        open(p, "w").write("\n".join(lines) + "\n")
        return p
    good = write("good.log", log(FULL, M))
    bad = write("bad.log", log(FULL[:1] + [(1801, 2101, 1, 1, None)] + FULL[2:], M))
    expect("cli pass", cli(good), 0)
    expect("cli fail", cli(bad), 1)
    expect("cli --lead 0 skips the early window", cli(write("early.log", log([(1676, 1975, 1, 1, None)] + clean((1975, 2275)), M)),
                                                     "--lead", "0"), 0)
    expect("cli --from/--to", cli(bad, "--from", "w1", "--to", "level", "--lead", "0"), 2)
    expect("cli bad lead", cli(good, "--lead", "x"), 2)
    expect("cli missing file", cli(os.path.join(d, "none.log")), 2)
    expect("cli no args", cli(), 2)
    expect("cli two files", cli(good, good), 2)

print("failures:", FAILS)
sys.exit(1 if FAILS else 0)
