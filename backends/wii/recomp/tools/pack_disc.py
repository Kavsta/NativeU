#!/usr/bin/env python3
"""Pack an extracted Wii or GameCube disc folder into a disc pack: one small index and one
or two big part files, for a memory card (copying thousands of small files is slow).

  pack_disc.py pack   <extracted folder> <out folder> [--name disc] [--zstd | --lz4] [--level N] [--chunk-kb 256]
                      [--part-cap BYTES] [--no-verify]
                      writes <out>/<name>.cpak (the index) and <out>/<name>.cpak.000 (+ .001 past the part cap)
  pack_disc.py verify <out>/<name>.cpak [--src <extracted folder>]   every file's sha-256 against the index (and the folder)
  pack_disc.py info   <out>/<name>.cpak

The extracted folder is what extract_disc.py writes and the drive reads: sys/ (boot.bin,
fst.bin, main.dol, bi2.bin, apploader.img) and files/: only those go in the pack, as on
the Switch card's folder today. --extras adds disc/header.bin, disc/region.bin and tmd.bin
where the extraction kept them. ticket.bin is never packed (it carries the title's
encrypted key; the console runs without it, as from the card's folder). Before packing,
every file the disc's own file table lists must be in files/ at the size it gives, so a
half-copied extraction is refused rather than packed.

The format is the Wii U ports' content pack (NXCPAK01, the repository's tools/nx_cpak.py,
read by recomp/runtime/disc_pack.c): each file at a 4 KiB boundary in a part, never split
across parts, every part under 4 GiB (FAT32); the index holds every file's sha-256 and a
checksum of itself. Without --zstd the output is the same bytes for the same folder.
--zstd stores files that shrink as 256 KiB zstd chunks (level 19 by default), --lz4 as LZ4-HC
blocks (level 12): larger than zstd, decoded several times faster. Chunks and files that
shrink too little stay raw. The Switch and Mac consoles carry both decoders (third_party/).
The parts are written first and the index last, so an interrupted pack leaves no index for
the console to trust.

Run the console with the index in place of the folder: wii-recomp <out>/<name>.cpak, or on
the Switch NX_WII_DISC_PACK=sdmc:/.../<name>.cpak. Nothing in the pack is encrypted and it
needs no keys; it is the owner's own disc, and never goes in the repository.
"""
import argparse
import os
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
import nx_cpak  # noqa: E402

EXTRAS = ("tmd.bin", "disc/header.bin", "disc/region.bin")
SYSTEM_NEEDED = ("boot.bin", "fst.bin", "main.dol")
FAT32_MOST = 4 * 1024 ** 3 - 1
TREE_WALK = nx_cpak.walk  # Kept: pack() and check() stand in for nx_cpak.walk while they run.


def word(data, at):
    return struct.unpack_from(">I", data, at)[0]


def table_files(folder):
    """(relative path, size) of every file the disc's file table lists, below files/.
    Names are kept as bytes on the disc; extraction writes them as Latin-1 read as text."""
    system = folder / "sys"
    boot = (system / "boot.bin").read_bytes()
    table = (system / "fst.bin").read_bytes()
    if len(table) < 12:
        raise SystemExit(f"{system / 'fst.bin'} is too short to be a file table")
    gamecube = len(boot) > 0x20 and word(boot, 0x1c) == 0xc2339f3d
    total = word(table, 8)
    if total == 0 or total * 12 > len(table):
        raise SystemExit(f"{system / 'fst.bin'}: a bad entry count")
    names = table[total * 12:]
    found = []

    def walk(index, end, prefix):
        while index < end:
            entry = table[index * 12:index * 12 + 12]
            at = word(entry, 0) & 0xffffff
            stop = names.find(b"\0", at)
            if stop < 0:
                raise SystemExit("the file table's names run off its end")
            name = names[at:stop].decode("latin-1")
            if not name or name in (".", "..") or "/" in name:
                raise SystemExit(f"the file table has an unusable name {name!r}")
            if entry[0]:
                next_index = word(entry, 8)
                if next_index <= index:
                    raise SystemExit("the file table's folders don't nest")
                index = walk(index + 1, min(next_index, end), f"{prefix}{name}/")
            else:
                found.append((f"files/{prefix}{name}", word(entry, 8)))
                index += 1
        return index

    walk(1, total, "")
    return found, gamecube


def disc_files(folder, extras=False):
    """(files, dirs) to pack, relative to the folder, sorted bytewise; refuses a folder that
    isn't a whole extracted disc."""
    folder = Path(folder)
    for name in SYSTEM_NEEDED:
        if not (folder / "sys" / name).is_file():
            raise SystemExit(f"{folder} isn't an extracted disc: no sys/{name}")
    listed, _ = table_files(folder)
    missing = [(name, size) for name, size in listed
               if not (folder / name).is_file() or (folder / name).stat().st_size != size]
    if missing:
        name, size = missing[0]
        raise SystemExit(f"{len(missing)} file(s) the disc lists are missing or the wrong size, such as {name} ({size} bytes)")
    for root, names, _ in os.walk(folder):  # A linked folder would be left out of the walk below.
        for name in names:
            if os.path.islink(os.path.join(root, name)):
                raise SystemExit(f"{os.path.join(root, name)} is a link; pack a folder of real files")
    all_files, all_dirs = TREE_WALK(str(folder))
    keep = [f for f in all_files if f.startswith(("sys/", "files/")) or (extras and f in EXTRAS)]
    for f in keep:
        if (folder / f).is_symlink():
            raise SystemExit(f"{f} is a link; pack a folder of real files")
    kept = set(keep)
    left_out = [name for name, _ in listed if name not in kept]
    if left_out:
        raise SystemExit(f"{len(left_out)} file(s) the disc lists would not be packed, such as {left_out[0]}")
    dirs = [d for d in all_dirs if d in ("sys", "files") or d.startswith(("sys/", "files/"))]
    if any(f.startswith("disc/") for f in keep):
        dirs = sorted(dirs + ["disc"], key=str.encode)
    return keep, dirs


def pack(folder, out, name="disc", zstd=False, level=None, chunk_kb=256, part_cap=nx_cpak.DEFAULT_CAP, verify=True,
         threads=None, extras=False, lz4=False):
    """Writes <out>/<name>.cpak and its parts; returns the index's path."""
    folder, out = Path(folder).resolve(), Path(out).resolve()
    if part_cap > FAT32_MOST:
        raise SystemExit("the part cap is above the FAT32 file limit")
    if not name or "/" in name or name.startswith("."):
        raise SystemExit(f"a bad pack name {name!r}")
    if out == folder or folder in out.parents:
        raise SystemExit("the out folder must be outside the extracted folder")
    files, dirs = disc_files(folder, extras)
    out.mkdir(parents=True, exist_ok=True)
    index = out / f"{name}.cpak"
    staging = out / f".{name}.cpak.packing"
    # The old index goes first, so the console never pairs it with new parts; then old parts.
    for old in [index] + sorted(out.glob(f"{name}.cpak.[0-9][0-9][0-9]")):
        old.unlink(missing_ok=True)
    if staging.exists():
        for old in staging.iterdir():
            old.unlink()
    original_walk = nx_cpak.walk
    nx_cpak.walk = lambda source: (list(files), list(dirs)) if Path(source).resolve() == folder else original_walk(source)
    try:
        arguments = argparse.Namespace(src=str(folder), out=str(staging), part_cap=part_cap, align=4096, no_verify=not verify,
                                       progress=False, zstd=zstd, lz4=lz4, level=level, chunk_kb=chunk_kb,
                                       threads=threads or max(1, (os.cpu_count() or 4) - 2), dict=None,
                                       min_file_gain=nx_cpak.MIN_FILE_GAIN_PCT, only=[], dry_run=False)
        nx_cpak.do_pack(arguments)
    finally:
        nx_cpak.walk = original_walk
    written = staging / "content.cpak"
    parts = len(nx_cpak.read_index(str(written))["parts"])
    for i in range(parts):
        os.replace(nx_cpak.part_name(str(written), i), nx_cpak.part_name(str(index), i))
    os.replace(written, index)  # The index last.
    staging.rmdir()
    print(f"pack_disc: {index} + {parts} part(s), {len(files)} files")
    return index


def check(index, folder=None, extras=None):
    """Every file against its sha-256 in the index; with the folder, against it too, and the
    same set of files."""
    info = nx_cpak.read_index(str(index))
    packed = [entry[0] for entry in info["files"]]
    if extras is None:
        extras = any(name in EXTRAS for name in packed)
    if folder:
        files, _ = disc_files(folder, extras)
        if packed != files:
            raise SystemExit(f"the pack holds {len(packed)} files, the folder {len(files)} to pack")
    original_walk = nx_cpak.walk
    if folder:
        resolved = Path(folder).resolve()
        nx_cpak.walk = lambda source: disc_files(source, extras) if Path(source).resolve() == resolved else original_walk(source)
    try:
        nx_cpak.verify(str(index), str(folder) if folder else None)
    finally:
        nx_cpak.walk = original_walk


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("pack")
    p.add_argument("folder")
    p.add_argument("out")
    p.add_argument("--name", default="disc")
    p.add_argument("--zstd", action="store_true")
    p.add_argument("--lz4", action="store_true")
    p.add_argument("--level", type=int)
    p.add_argument("--chunk-kb", type=int, default=256)
    p.add_argument("--part-cap", type=int, default=nx_cpak.DEFAULT_CAP)
    p.add_argument("--threads", type=int)
    p.add_argument("--no-verify", action="store_true")
    p.add_argument("--extras", action="store_true")
    v = commands.add_parser("verify")
    v.add_argument("index")
    v.add_argument("--src")
    i = commands.add_parser("info")
    i.add_argument("index")
    a = parser.parse_args()
    if a.command == "pack":
        if a.zstd and a.lz4:
            raise SystemExit("--zstd or --lz4, not both")
        pack(a.folder, a.out, a.name, a.zstd, a.level, a.chunk_kb, a.part_cap, not a.no_verify, a.threads, a.extras, a.lz4)
    elif a.command == "verify":
        check(a.index, a.src)
    else:
        info = nx_cpak.read_index(a.index)
        print(f"{len(info['files'])} files, {info['dirs']} folders, {len(info['parts'])} part(s) {info['parts']}, "
              f"{nx_cpak.fmt_gb(info['total'])}, version {info['version']}, stored {nx_cpak.fmt_gb(info['stored'])}")


if __name__ == "__main__":
    main()
