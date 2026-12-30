#!/usr/bin/env python3
"""Mutation check for platform/switch/src/gx_deko_logic.c: each mutant (one operator or value changed on one
line) is built with test/c/test_deko_logic.c and run on a synthetic pack; a mutant the tests still pass is
listed as surviving. Needs clang and devkitPro's deko3d.h (DEVKITPRO).
  python3 mutate_deko_logic.py [--limit N] [--lines FIRST-LAST]"""
import argparse
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
SOURCE = HERE.parent / "platform/switch/src/gx_deko_logic.c"
RUNTIME = HERE.parent / "recomp/runtime"
INCLUDE = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "libnx/include"
SWAPS = [(" < ", " <= "), (" <= ", " < "), (" > ", " >= "), (" >= ", " > "), (" && ", " || "), (" || ", " && "),
         (" == ", " != "), (" != ", " == "), (" + 1", " + 0"), (" - 1", " - 0"), (" + ", " - "), (" * 2", " * 3"),
         ("DkFilter_Linear", "DkFilter_Nearest"), ("DkMipFilter_Linear", "DkMipFilter_Nearest"),
         ("DkWrapMode_Repeat", "DkWrapMode_ClampToEdge"), ("DkFace_Front", "DkFace_Back"), ("16.0f", "8.0f"),
         ("DkBlendFactor_Src1Alpha", "DkBlendFactor_SrcAlpha"), ("DkPrimitive_Quads", "DkPrimitive_Triangles"),
         ("DkImageSwizzle_One", "DkImageSwizzle_Zero"), ("return 0;", "return 1;"), ("count--;", ";"), ("count++;", ";")]


def mutants(text):
    lines = text.split("\n")
    for number, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith(("//", "#", "*")) or not stripped:
            continue
        for old, new in SWAPS:
            for match in re.finditer(re.escape(old), line):
                changed = line[:match.start()] + new + line[match.end():]
                yield number + 1, f"{old.strip()} -> {new.strip()}", "\n".join(lines[:number] + [changed] + lines[number + 1:])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--limit", type=int, default=400)
    parser.add_argument("--lines", help="only mutants on source lines FIRST-LAST")
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location("pack", HERE.parent / "platform/switch/tools/wii_dksh_pack.py")
    tool = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tool)
    entries = {(0x9E3779B97F4A7C15 * (i + 1)) & 0xFFFFFFFFFFFFFFFF: bytes([i + 1]) * (37 + 300 * i) for i in range(7)}
    original = SOURCE.read_text()
    killed, survived, broken = 0, [], 0
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        (folder / "s.dkp").write_bytes(tool.pack(entries))
        (folder / "e.txt").write_text("".join(f"{k:016x} {len(b)} {b[0]}\n" for k, b in entries.items()))
        mutant_c = folder / "gx_deko_logic.c"
        first, last = map(int, args.lines.split("-")) if args.lines else (1, 1 << 30)
        chosen = [one for one in mutants(original) if first <= one[0] <= last]
        for count, (line, what, text) in enumerate(chosen):
            if count >= args.limit:
                break
            mutant_c.write_text(text.replace('#include "gx_deko_logic.h"', f'#include "{SOURCE.parent}/gx_deko_logic.h"'))
            program = folder / "program"
            built = subprocess.run(["clang", "-w", "-O0", "-fsanitize=address", f"-I{RUNTIME}", "-idirafter", str(INCLUDE), str(HERE / "c/test_deko_logic.c"),
                                    str(mutant_c), str(SOURCE.parent / "nx_portable.c"), "-o", str(program)], capture_output=True)
            if built.returncode:
                broken += 1
                continue
            try:
                run = subprocess.run([str(program), str(folder / "s.dkp"), str(folder / "e.txt")], capture_output=True, timeout=20)
                passed = run.returncode == 0
            except subprocess.TimeoutExpired:
                passed = False
            if passed:
                survived.append(f"line {line}: {what}")
            else:
                killed += 1
    for one in survived:
        print("survived:", one)
    print(f"{killed} killed, {len(survived)} survived, {broken} didn't build")
    return 0


if __name__ == "__main__":
    sys.exit(main())
