#!/usr/bin/env python3
"""Mutation check for platform/switch/src/nx_goto_logic.c (kirbygoto): each mutant (one operator or value changed
on one line) is built with test/c/test_switch_goto.c and run; a mutant the tests still pass is listed as surviving.
Needs clang only.
  python3 mutate_goto_logic.py [--limit N] [--lines FIRST-LAST] [--jobs 8]"""
import argparse
import concurrent.futures
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
SOURCE = HERE.parent / "platform/switch/src/nx_goto_logic.c"
TEST = HERE / "c/test_switch_goto.c"
SWAPS = [(" < ", " <= "), (" <= ", " < "), (" > ", " >= "), (" >= ", " > "), (" && ", " || "), (" || ", " && "),
         (" == ", " != "), (" != ", " == "), (" + 1", " + 0"), (" - 1", " - 0"), (" + ", " - "), ("!strcmp", "strcmp"),
         ("return 0;", "return 1;"), ("return 1;", "return 0;"), ("= 1;", "= 0;"), ("++", "--"), ("!", ""),
         ("NX_GOTO_PASS", "NX_GOTO_SWAP_CODE"), ("NX_GOTO_REWRITE_CONFIG", "NX_GOTO_PASS"), ("NX_GOTO_NOT_FOUND", "NX_GOTO_PASS"),
         ("% 4", "% 2"), ("/ 4", "/ 2"), (" + 4", " + 0"), ("< 8", "< 4"), ("< 12", "< 8"), ("> 256", "> 300"), ("100000", "99999"),
         ("== 3", "== 4"), ("== 4", "== 3"), ("> 3", "> 4"), ("+= 7", "+= 6"), ("5, ", "4, "), ("== 7", "== 6"), ("== 5", "== 6"),
         ("== 2", "== 3"), ("i < 4", "i < 3"), ("<< 8", "<< 7"), ("24 - 8", "24 - 7"), ("1000", "999")]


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
        source = Path(folder) / "nx_goto_logic.c"
        source.write_text(text)
        (Path(folder) / "nx_goto_logic.h").write_text((SOURCE.parent / "nx_goto_logic.h").read_text())
        program = Path(folder) / "program"
        built = subprocess.run(["clang", "-w", "-O1", f"-I{folder}", str(TEST), str(source), "-o", str(program)],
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
