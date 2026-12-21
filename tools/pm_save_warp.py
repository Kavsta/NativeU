#!/usr/bin/env python3 -I
"""Inspect a Color Splash data00.bin or write a separate harvest save.

    pm_save_warp.py check <data00.bin>
    pm_save_warp.py list  <data00.bin>
    pm_save_warp.py warp  <data00.bin> --map Fld_XX_Room [--bero NAME|*x,y,z,r] [--world-map 0|1] --out <new data00.bin>

Use private copies only. The output must be a new file. The tool checks the
save's CRC and room table. It cannot verify that an entrance is playable.
"""
import argparse
from pathlib import Path
import re
import zlib


def checksum(body):
    return ("%08x" % zlib.crc32(body)).encode("ascii")


def index_save(lines):
    """Index only direct Header/Pouch fields and course-level room sections."""
    stack, fields, rooms = [], {}, {}
    sections = {"Header": ("courseName",),
                "Pouch": ("course_name", "map_name", "bero_name", "is_world_map",
                          "last_play_course", "last_save_course", "dead_code")}
    seen = set()
    flat_course = None
    for index, line in enumerate(lines):
        line = line.removesuffix("\r")
        if line.startswith("<"):
            name = line[1:]
            if not stack and name in sections:
                if name in seen:
                    raise ValueError(f"duplicate section {name}")
                seen.add(name)
            # Retail saves nest rooms under their course and can contain
            # further Fld_* object entries. Flat tables use sibling entries.
            if not stack and re.fullmatch(r"Fld_[A-Za-z0-9]+", name):
                flat_course = name
            room = re.fullmatch(r"(Fld_[A-Za-z0-9]+)_[A-Za-z0-9_]+", name)
            if room and room[1] == (stack[-1] if stack else flat_course):
                rooms[name] = room[1]
            stack.append(name)
        elif line == ">":
            if not stack:
                raise ValueError("unmatched section end")
            stack.pop()
        elif len(stack) == 1:
            key, sep, value = line.partition("=")
            if sep and key in sections.get(stack[0], ()):
                if key in fields:
                    raise ValueError(f"duplicate field {key}")
                fields[key] = (index, value)
    if stack:
        raise ValueError("unclosed section")
    return fields, rooms


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     allow_abbrev=False)
    parser.add_argument("command", choices=("check", "list", "warp"))
    parser.add_argument("save", type=Path)
    parser.add_argument("--map")
    parser.add_argument("--bero")
    parser.add_argument("--world-map", choices=("0", "1", "00", "01"))
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if args.command == "warp":
        if not args.map or args.out is None:
            parser.error("warp requires both --map and --out")
    elif any(x is not None for x in (args.map, args.bero, args.world_map, args.out)):
        parser.error("map and output options are for warp only")

    try:
        data = args.save.read_bytes()
        body, trailer = data[:-8], data[-8:]
        if not body or trailer.lower() != checksum(body):
            raise ValueError("save CRC MISMATCH")
        # Latin-1 is a reversible byte mapping. Split on LF only so unrelated
        # fields, including non-ASCII text and original line endings, survive.
        lines = body.decode("latin1").split("\n")
        fields, rooms = index_save(lines)
        if args.command == "check":
            print("crc", trailer.decode("ascii"), "OK")
            for key, (_, value) in fields.items():
                print(f"  {key}={value}")
            return
        if args.command == "list":
            for room in rooms:
                print(room)
            return

        if args.map not in rooms:
            raise ValueError("unknown room, use list to see valid targets")
        course = rooms[args.map]
        updates = {"courseName": course, "course_name": course, "map_name": args.map,
                   "is_world_map": "01" if args.world_map in ("1", "01") else "00"}
        if args.bero is not None:
            if re.search(r"[\x00-\x1f\x7f]", args.bero):
                raise ValueError("invalid control character in --bero")
            updates["bero_name"] = args.bero
        for key, value in updates.items():
            if key not in fields:
                raise ValueError(f"missing field {key}")
            index, _ = fields[key]
            lines[index] = f"{key}={value}" + ("\r" if lines[index].endswith("\r") else "")
        edited = "\n".join(lines).encode("latin1")
        # Exclusive creation also rejects symlinks, hardlinks and case aliases.
        with args.out.open("xb") as dest:
            dest.write(edited + checksum(edited))
        print("wrote", args.out, "map", args.map, "course", course)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
