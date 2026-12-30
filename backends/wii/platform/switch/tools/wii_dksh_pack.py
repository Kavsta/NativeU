#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Switch, build machine: shader texts (<key>.<v|f>.glsl, from wii_recipe_texts or the console's own dumps
in sdmc:/wii_recomp/glsl) -> uam -> one pack of deko3d shaders, shaders.dkp, that the console's deko3d
backend (src/gx_deko.c) loads at start. Horizon has no shader compiler, so a text missing here is a draw
the console skips; it dumps that text, and the next pack has it.

The pack, little-endian:
  header   "WDKP", u32 version (1), u32 count, u32 prefix hash (FNV-1a 32 of PREFIX; the console
           refuses a pack built with another prefix)
  entries  count x {u64 key, u32 offset, u32 size}, sorted by key; key = nx_glsl_key(kind, text)
  blobs    each a whole DKSH file from uam, at an offset that is a multiple of 256
A key is the text's own hash (FNV-1a 64 salted by its stage), so the name of a file is checked against
its text, and a text from any source lands in the same slot.

  wii_dksh_pack.py <out.dkp> <folder with .glsl> [more folders] [--uam PATH] [--jobs N]
A run folder pulled from the console works as a folder too: its glsl_<key>.<v|f>.glsl texts are taken, and
so are the texts in its missing-shaders.txt (dev builds with NX_WII_SHADER_REPORT=1).
The same key from two folders is one entry (the texts are the same by the key's definition).
"""
import argparse
import concurrent.futures
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

# Must match gx_deko.c's DEKO_PREFIX byte for byte (the hash in the header checks it).
PREFIX = (
    "#version 460\n"
    "#define GX_VARYING(n) layout(location = n)\n"
    "#define GX_BLOCK(n) layout(std140, binding = n)\n"
    "#define GX_MAP(n) layout(binding = n)\n"
    "#define GX_DEPTH(z, w) ((z) + (w))\n"
    "#define GX_EARLY_TESTS\n"
)
VERSION = 1
ALIGN = 256
STAGES = {"v": 0, "f": 1}  # GX_STAGE_VERTEX, GX_STAGE_FRAGMENT


def glsl_key(kind: int, text: bytes) -> int:
    """nx_glsl_key (src/nx_portable.c)."""
    value = 0xCBF29CE484222325 ^ (kind + 1)
    for byte in text:
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def fnv32(text: bytes) -> int:
    value = 2166136261
    for byte in text:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def pack(entries: dict) -> bytes:
    """entries: key -> DKSH bytes. The pack's bytes."""
    keys = sorted(entries)
    head = struct.pack("<4sIII", b"WDKP", VERSION, len(keys), fnv32(PREFIX.encode()))
    table_end = len(head) + 16 * len(keys)
    at = (table_end + ALIGN - 1) // ALIGN * ALIGN
    table, blobs = b"", bytearray(at - table_end)
    for key in keys:
        blob = entries[key]
        table += struct.pack("<QII", key, at, len(blob))
        blobs += blob
        at += len(blob)
        pad = (-at) % ALIGN
        blobs += bytes(pad)
        at += pad
    return head + table + bytes(blobs)


def text_name(name: str) -> str:
    """The key part of a text's file name: <key>.<v|f>.glsl, or glsl_<key>.<v|f>.glsl as the console
    also leaves it in an nxremote run folder (flat, beside the log)."""
    stem = name.split(".")[0]
    return stem[len("glsl_"):] if stem.startswith("glsl_") else stem


def one_per_key(paths):
    """One text per key and stage (the first by path): the same key from two folders (a run folder and
    glsl/, or two runs) is the same text, and two jobs on one key would share their work files."""
    chosen = {}
    for path in sorted(paths):
        chosen.setdefault((text_name(path.name), path.name.split(".")[1]), path)
    return sorted(chosen.values())


def report_texts(report: bytes):
    """(key hex, "v"|"f", text) of each whole record of a missing-shaders.txt (nx_wii_shader_report). A torn
    record (a run that died mid-write) is skipped, and reading goes on at the next record."""
    for head in re.finditer(rb"== ([0-9a-f]{16}) ([vf]) (\d+)\n", report):
        text = report[head.end():head.end() + int(head.group(3))]
        key, stage = head.group(1).decode(), head.group(2).decode()
        if f"{glsl_key(STAGES[stage], text):016x}" == key:  # A torn or cut record doesn't hash to its key.
            yield key, stage, text


def extract_reports(folders, into: Path):
    """The texts of the folders' missing-shaders*.txt files, as <key>.<v|f>.glsl files in `into`."""
    for folder in folders:
        for report in sorted(Path(folder).glob("missing-shaders*.txt")):
            for key, stage, text in report_texts(report.read_bytes()):
                (into / f"{key}.{stage}.glsl").write_bytes(text)
    return sorted(into.glob("*.glsl"))


def compile_one(uam: str, path: Path, work: Path):
    kind = STAGES[path.name.split(".")[-2]]
    text = path.read_bytes()
    key = glsl_key(kind, text)
    if f"{key:016x}" != text_name(path.name):
        return path, None, "name doesn't match its text's key"
    source = work / f"{key:016x}.{'vert' if kind == 0 else 'frag'}.glsl"
    source.write_bytes(PREFIX.encode() + text)
    out = work / f"{key:016x}.{kind}.dksh"
    done = subprocess.run([uam, "-s", "vert" if kind == 0 else "frag", "-o", str(out), str(source)],
                          capture_output=True, text=True)
    if done.returncode or not out.exists():
        return path, None, (done.stdout + done.stderr).strip()[-400:]
    return path, (key, out.read_bytes()), None


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("folders", nargs="+")
    parser.add_argument("--uam", default=shutil.which("uam") or
                        os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "tools/bin/uam"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--strict", action="store_true", help="fail when any text fails (default: pack the rest, warn)")
    args = parser.parse_args(argv)
    entries, failed = {}, []
    with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryDirectory() as extracted, \
            concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        found = [p for f in args.folders for p in Path(f).glob("*.glsl")
                 if p.name.count(".") == 2 and p.name.split(".")[1] in STAGES]
        texts = one_per_key(found + extract_reports(args.folders, Path(extracted)))
        for path, result, why in pool.map(lambda p: compile_one(args.uam, p, Path(folder)), texts):
            if result:
                entries[result[0]] = result[1]
            else:
                failed.append((path.name, why))
    for name, why in failed:
        print(f"failed: {name}: {why}", file=sys.stderr)
    data = pack(entries)
    Path(args.out).write_bytes(data)
    print(f"{len(entries)} shaders ({len(failed)} failed) -> {args.out}, {len(data)} bytes")
    return 1 if failed and (args.strict or not entries) else 0


if __name__ == "__main__":
    sys.exit(main())
