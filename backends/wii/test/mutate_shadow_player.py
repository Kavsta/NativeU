#!/usr/bin/env python3
"""Mutation check for recomp/runtime/shadow_player_logic.c and gx_tint.c (kirby3p): each mutant (one operator or
value changed on one line) is built with test/c/test_shadow_player_logic.c and run; a mutant the tests still pass is
listed as surviving. Needs clang only.
  python3 mutate_shadow_player.py [--file logic|tint] [--limit N] [--lines FIRST-LAST] [--jobs 8]"""
import argparse
import concurrent.futures
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
FILES = {"logic": "shadow_player_logic.c", "tint": "gx_tint.c"}
TEST = HERE / "c/test_shadow_player_logic.c"
SWAPS = [(" < ", " <= "), (" <= ", " < "), (" > ", " >= "), (" >= ", " > "), (" && ", " || "), (" || ", " && "),
         (" == ", " != "), (" != ", " == "), (" + 1", " + 0"), (" + 4", " + 0"), (" + ", " - "), (" - ", " + "), (" * ", " / "),
         ("!strcmp", "strcmp"), ("return 0;", "return 1;"), ("return 1;", "return 0;"), ("= 1;", "= 0;"), ("= 0;", "= 1;"),
         ("++", "--"), ("--", "++"), ("!", ""), ("> 0", ">= 0"), ("< 0", "<= 0"), ("continue;", ";"), ("break;", ";"),
         ("? 1 : 2", "? 2 : 1"), ("bytes = 1", "bytes = 2"), ("bytes = 2", "bytes = 1"), ("width = 1", "width = 2"),
         ("width = 2", "width = 4"), ("width = 4", "width = 2"), ("> 6", "> 7"), ("0, 31", "0, 32"), ("1, 100000", "0, 100000"),
         ("1, 4096", "1, 4097"), ("1, 4096", "0, 4096"), ("!= 3", "!= 4"), ("!= 4", "!= 5"), ("!= 6", "!= 7"), ("!= 1", "!= 2"),
         ("left == 6", "left == 5"), ("count >= 5", "count >= 4"), ("count >= 3", "count >= 2"), ("count < 2", "count < 1"),
         ("count < 3", "count < 2"), ("words += 4", "words += 3"), ("count -= 4", "count -= 3"), ("words += 2", "words += 1"),
         ("count -= 2", "count -= 1"), ("? 1 : 2;", "? 2 : 1;"), ("a + 4", "a + 0"), ("b + 4", "b + 0"),
         ("state->backoff * 2", "state->backoff * 3"), ("SP_BACKOFF_MOST", "(SP_BACKOFF_MOST * 2)"), ("SP_GIVE_UP", "(SP_GIVE_UP + 1)"),
         ("spec->delay * state->backoff", "spec->delay"), ("SP_OWNED * 3 / 4", "SP_OWNED"), ("SP_LIST_SPAWN", "SP_LIST_LIVE"),
         ("SP_LIST_END", "SP_LIST_LIVE"), ("SP_LIST_LEASH", "SP_LIST_LIVE"), ("SP_LIST_LIVE", "SP_LIST_LEASH"),
         ("leash_dx", "leash_dy"), ("leash_frames", "leash_every"), ("leash_every", "leash_frames"), ("table + slot", "table"),
         ("arguments[count++] = target;", ";"), ("state->owner = owner", "state->owner = 0"), ("first_slot(object)", "0"),
         ("(slot + 1) % SP_OWNED", "(slot + 2) % SP_OWNED"), ("FIRST_FREE_NAME", "0"), ("NAME_SDA", "NAME_ARG"),
         ("0.02f", "0.2f"), ("0.08f", "0.5f"), ("/ 4", "/ 1"), ("/ 2", "/ 1"), ("60 * ", "30 * "), ("+ 2)", "+ 3)"), ("+ 4)", "+ 5)"),
         ("hue_low", "hue_high"), ("hue_high", "hue_low"), ("t->value", "1"), ("t->saturation", "1"), ("saturation > 1", "saturation > 2"),
         ("+ 0.5f", "+ 0.0f"), ("255.0f", "256.0f"), ("<= 360", "<= 361"), ("< 360", "< 361"), ("<= 4", "<= 5"),
         (">= GX_TINTS", "> GX_TINTS"), ("number < 1", "number < 0"), ("& 0xff", "& 0x7f"), ("| 1;", "| 0;"), ("in != last_in", "0"),
         ("(8 * k)", "(8 * (2 - k))"), ("out[0] = chroma, out[1] = x", "out[0] = x, out[1] = chroma"),
         ("out[1] = chroma, out[2] = x", "out[1] = x, out[2] = chroma"), ("i < 5", "i < 4"), ("i < 3", "i < 2")]


def mutants(text, first, last):
    lines = text.split("\n")
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if number < first or number > last or not stripped or stripped.startswith(("//", "#", "*")):
            continue
        code = line.split("  // ")[0]
        for old, new in SWAPS:
            for match in re.finditer(re.escape(old), code):
                changed = line[:match.start()] + new + line[match.end():]
                yield number, f"{old.strip()} -> {new.strip()}", "\n".join(lines[:number - 1] + [changed] + lines[number:])


def killed(job):
    name, number, what, text = job
    with tempfile.TemporaryDirectory() as folder:
        for other in list(FILES.values()) + ["shadow_player_logic.h", "gx_tint.h"]:
            shutil.copy(RUNTIME / other, Path(folder) / other)
        (Path(folder) / name).write_text(text)
        program = Path(folder) / "program"
        built = subprocess.run(["clang", "-w", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-DGX_TINT_ALONE", f"-I{folder}",
                                str(TEST), *(str(Path(folder) / f) for f in FILES.values()), "-lm", "-o", str(program)],
                               capture_output=True, text=True)
        if built.returncode:
            return number, what, True  # Doesn't build: not a living mutant.
        try:
            run = subprocess.run([str(program)], capture_output=True, timeout=30)
        except subprocess.TimeoutExpired:
            return number, what, True
        return number, what, run.returncode != 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--file", default="logic", choices=sorted(FILES))
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--lines", default="1-100000")
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    first, last = (int(x) for x in args.lines.split("-"))
    name = FILES[args.file]
    source = (RUNTIME / name).read_text()
    jobs = [(name, *m) for m in mutants(source, first, last)]
    if args.limit:
        jobs = jobs[:args.limit]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(killed, jobs))
    alive = [(n, w) for n, w, k in results if not k]
    for n, w in alive:
        print(f"SURVIVED line {n}: {w}: {source.split(chr(10))[n - 1].strip()}")
    print(f"{len(results) - len(alive)} killed, {len(alive)} survived of {len(results)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
