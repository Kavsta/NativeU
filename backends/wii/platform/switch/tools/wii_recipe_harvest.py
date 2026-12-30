#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Recipe harvest text (the console's <run>/recipes-harvest-NN.txt, nx_wii_recipe_harvest: one "H <header hex>"
line a file, one "R <record hex>" line a recipe) -> shaders.bin, the file wii_recipe_texts reads.

  wii_recipe_harvest.py <out shaders.bin> [<run folder or .txt> ...] [--base shaders.bin ...]

--base: an existing shaders.bin whose recipes come first (same header). Given more than once, every one is merged in
that order: the title data's shaders.bin of several sessions or machines become one. Recipes are kept once each, in the order
first seen. A line that is torn (odd or wrong length, not hex) is skipped and counted; files whose header
differs from the first one are refused (another title or recipe version). Prints how many were read and new.
"""
import argparse
import sys
from pathlib import Path

HEADER_BYTES = 32  # gx_recipes.c RecipeHeader: magic, version, record_bytes, title_high, title_low, unused[3].


def record_bytes(header: bytes) -> int:
    return int.from_bytes(header[8:12], "little")


def read_harvest(text: str):
    """(header bytes or None, [record bytes], torn line count) of one harvest file."""
    header, records, torn = None, [], 0
    for line in text.splitlines():
        tag, _, value = line.partition(" ")
        try:
            data = bytes.fromhex(value)
        except ValueError:
            torn += 1
            continue
        if tag == "H" and len(data) == HEADER_BYTES and header is None:
            header = data
        elif tag == "R" and header is not None and len(data) == record_bytes(header):
            records.append(data)
        else:
            torn += 1
    return header, records, torn


def bin_as_text(data: bytes) -> str:
    """A shaders.bin as harvest text, so it merges like one (a torn last record is left out)."""
    if len(data) < HEADER_BYTES:
        return ""
    header = data[:HEADER_BYTES]
    size = record_bytes(header)
    if size <= 0:
        return ""
    lines = ["H " + header.hex()]
    lines += ["R " + data[at:at + size].hex() for at in range(HEADER_BYTES, len(data) - size + 1, size)]
    return "\n".join(lines) + "\n"


def harvest_files(paths):
    for path in map(Path, paths):
        if path.is_dir():
            yield from sorted(path.glob("recipes-harvest-*.txt"))
        else:
            yield path


def merge(base: bytes, texts):
    """(shaders.bin bytes, read, new, torn). base may be empty."""
    header = base[:HEADER_BYTES] if base else None
    seen, out = set(), []
    if base:
        size = record_bytes(header)
        if size <= 0:
            raise ValueError("the base's header gives no record size")
        for at in range(HEADER_BYTES, len(base) - size + 1, size):
            record = base[at:at + size]
            if record not in seen:
                seen.add(record)
                out.append(record)
    read = new = torn = 0
    for text in texts:
        file_header, records, file_torn = read_harvest(text)
        torn += file_torn
        if file_header is None:
            continue
        if header is None:
            header = file_header
        elif file_header != header:
            raise ValueError("a harvest file's header differs from the first (another title or recipe version)")
        for record in records:
            read += 1
            if record not in seen:
                seen.add(record)
                out.append(record)
                new += 1
    if header is None:
        return b"", read, new, torn
    return header + b"".join(out), read, new, torn


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("sources", nargs="*")
    parser.add_argument("--base", action="append", default=[])
    args = parser.parse_args(argv)
    if not args.sources and not args.base:
        parser.error("give harvest files or folders, or --base shaders.bin")
    bases = []
    for name in args.base:
        try:
            data = Path(name).read_bytes()
        except OSError as error:
            print(f"wii_recipe_harvest: {name}: {error.strerror}", file=sys.stderr)
            return 2
        if len(data) < HEADER_BYTES or record_bytes(data[:HEADER_BYTES]) <= 0:
            print(f"wii_recipe_harvest: {name}: not a shaders.bin (no header or no record size)", file=sys.stderr)
            return 2
        bases.append(data)
    base = bases[0] if bases else b""
    texts = [bin_as_text(b) for b in bases[1:]] + [p.read_text(errors="replace") for p in harvest_files(args.sources)]
    try:
        data, read, new, torn = merge(base, texts)
    except ValueError as error:
        print(f"wii_recipe_harvest: {error}", file=sys.stderr)
        return 2
    if not data:
        print("wii_recipe_harvest: no harvest header found", file=sys.stderr)
        return 1
    Path(args.out).write_bytes(data)
    print(f"{len(texts)} files, {read} recipes read, {new} new, {torn} torn lines skipped -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
