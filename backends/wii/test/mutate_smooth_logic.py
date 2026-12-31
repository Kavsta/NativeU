#!/usr/bin/env python3
"""Mutation check for recomp/runtime/smooth_logic.c (kirbysmooth): each mutant (one operator or value changed
on one line) is built with test/c/test_smooth_logic.c and run; a mutant the tests still pass is listed as surviving.
Needs clang only.
  python3 mutate_smooth_logic.py [--limit N] [--lines FIRST-LAST] [--jobs 8]"""
import argparse
import concurrent.futures
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
SOURCE = HERE.parent / "recomp/runtime/smooth_logic.c"
TEST = HERE / "c/test_smooth_logic.c"
SWAPS = [(" < ", " <= "), (" <= ", " < "), (" > ", " >= "), (" >= ", " > "), (" && ", " || "), (" || ", " && "),
         (" == ", " != "), (" != ", " == "), (" + 1", " + 0"), (" + 4", " + 0"), (" + ", " - "), (" - ", " + "), (" * ", " / "),
         ("!strcmp", "strcmp"), ("return 0;", "return 1;"), ("return 1;", "return 0;"), ("= 1;", "= 0;"), ("= 0;", "= 1;"),
         ("++", "--"), ("!", ""), ("> 0", ">= 0"), (">= 0", "> 0"), ("< 0", "<= 0"), ("< 1", "< 2"), ("> 2", "> 3"),
         ("> 256", "> 300"), ("> 99999", "> 999999"), ("& 3", "& 1"), ("count < 3", "count < 2"), ("count > 4", "count > 5"),
         ("== 3", "== 4"), ("== 5", "== 6"), ("!= 3", "!= 4"), ("count == 4", "count == 3"), (", 16, ", ", 10, "),
         (", 10, ", ", 16, "), ("SMOOTH_LATE", "1.0"), ("SMOOTH_COST_SHARE", "0.5"), ("SMOOTH_LOCK_AFTER", "(SMOOTH_LOCK_AFTER + 1)"),
         ("SMOOTH_UNLOCK_AFTER", "(SMOOTH_UNLOCK_AFTER + 1)"), ("SMOOTH_UNLOCK_BELOW", "0.95"), ("SMOOTH_MAX_SKIP", "4"),
         ("SMOOTH_BOOST_ON_S", "2.5"), ("SMOOTH_BOOST_OFF_S", "10.5"), ("SMOOTH_BOOST_BELOW", "0.8"), ("SMOOTH_BOOST_HOLD_S", "20.5"),
         ("SMOOTH_BOOST_STAGE", "SMOOTH_BOOST_LOAD"), ("SMOOTH_BOOST_LOAD", "SMOOTH_BOOST_EITHER"),
         ("SMOOTH_BOOST_EITHER", "SMOOTH_BOOST_STAGE"), ("SMOOTH_BOOST_OFF", "SMOOTH_BOOST_STAGE"),
         ("s->last_skipped ? &s->step_cost : &s->draw_cost", "s->last_skipped ? &s->draw_cost : &s->step_cost"),
         ("used - step", "took - step"),
         ("SMOOTH_HOLD_RATE", "40.0"), ("SMOOTH_HOLD_ENTER_AFTER", "(SMOOTH_HOLD_ENTER_AFTER + 1)"), ("SMOOTH_HOLD_LEAVE_RATE", "45.0"),
         ("SMOOTH_HOLD_LEAVE_AFTER", "(SMOOTH_HOLD_LEAVE_AFTER + 1)"), ("s->held", "s->locked"), ("hold_leave_run--", "hold_leave_run = 0"),
         ("hold_leave_run > 0", "hold_leave_run >= 0"),
         ("!s->last_skipped ||", "s->last_skipped ||"), ("(step - left) / (drawn - left)", "(step - left) / drawn"),
         ("max_skip + 1", "max_skip + 2"), ("f / step", "f"), ("drawn <= step", "drawn < step"), ("left >= step", "left > step"),
         ("f < least", "f > least"), ("mode == 1 && s->cfg.hold", "mode >= 1 && s->cfg.hold"),
         ("on && s->cfg.mode != 1", "on && s->cfg.mode == 2"), ("on != 0 && on != 1", "on != 0 && on != 2"), ("max_skip + 1", "max_skip"), ("v[1]", "v[0]"), ("v[3]", "v[1]"), ("words[2]", "words[1]"),
         ("words[4]", "words[3]"), ("continue;", ";"), ("skip = 0", "skip = 1"), ("= wall;", "= 0;"), ("= work;", "= 0;")]


def mutants(text, first, last):
    lines = text.split("\n")
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if number < first or number > last or not stripped or stripped.startswith(("//", "#", "*")):
            continue
        for old, new in SWAPS:
            for match in re.finditer(re.escape(old), line):
                changed = line[:match.start()] + new + line[match.end():]
                yield number, f"{old.strip()} -> {new.strip()}", "\n".join(lines[:number - 1] + [changed] + lines[number:])


def killed(job):
    number, what, text = job
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "smooth_logic.c"
        source.write_text(text)
        (Path(folder) / "smooth_logic.h").write_text((SOURCE.parent / "smooth_logic.h").read_text())
        program = Path(folder) / "program"
        built = subprocess.run(["clang", "-w", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{folder}", str(TEST), str(source),
                                "-lm", "-o", str(program)],
                               capture_output=True, text=True)
        if built.returncode:
            return number, what, True  # Doesn't build: not a living mutant.
        try:
            run = subprocess.run([str(program)], capture_output=True, text=True, timeout=20)
        except subprocess.TimeoutExpired:
            return number, what, True
        return number, what, run.returncode != 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--lines", default="1-100000")
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    first, last = (int(x) for x in args.lines.split("-"))
    jobs = list(mutants(SOURCE.read_text(), first, last))
    if args.limit:
        jobs = jobs[:args.limit]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(killed, jobs))
    alive = [(n, w) for n, w, k in results if not k]
    for n, w in alive:
        print(f"SURVIVED line {n}: {w}: {SOURCE.read_text().split(chr(10))[n - 1].strip()}")
    print(f"{len(results) - len(alive)} killed, {len(alive)} survived of {len(results)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
