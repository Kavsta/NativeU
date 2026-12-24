#!/usr/bin/env python3
"""nx_cpak.py - content pack for Switch SD cards (nxcpak 2026-12-23; reader: nWiiURuntime runtime/content_pack.h).

A title's content/ tree (thousands of files) becomes content.cpak (index) + content.cpak.000, .001, ... (raw bytes,
every part < 4 GiB for FAT32). On the card the runtime opens the parts once and serves every content read from them,
with no per-file SD open/stat/directory scan. Generic: reads the USER's own dump, stores nothing game-specific itself.

  nx_cpak.py pack   <content dir> <out dir> [--part-cap BYTES] [--align N] [--no-verify]
                    writes <out dir>/content.cpak + parts, deterministic (same input -> same bytes), then reads every
                    file back from the parts and checks its sha256 (the hash taken while reading the source)
  nx_cpak.py verify <out dir>/content.cpak [--src <content dir>]   re-read parts vs index sha256 (and vs the source)
  nx_cpak.py info   <out dir>/content.cpak
Interrupted packs leave no index (parts are written as *.tmp and renamed, the index last), so the runtime falls back to
the loose files instead of reading a half-written pack.
"""
import argparse
import hashlib
import os
import struct
import sys
import time

MAGIC = b"NXCPAK01"
VERSION = 1
HEADER = 64
FAT32_MAX = 4 * 1024 ** 3 - 1
DEFAULT_CAP = 4_000_000_000          # < 4 GiB - 1 with room to spare
SKIP = {".DS_Store", "Thumbs.db"}
CHUNK = 8 << 20


def fnv1a64(data, h=0xcbf29ce484222325):
    # FNV-1a 64 over the index body (a few hundred KB): byte loop is fine
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h


def walk(src):
    """Sorted (bytewise, true case) relative file paths and directory paths below src; ._ and .DS_Store skipped."""
    files, dirs = [], []
    for root, dnames, fnames in os.walk(src):
        dnames[:] = sorted(d for d in dnames if not d.startswith("._"))
        rel = os.path.relpath(root, src)
        for d in dnames:
            dirs.append(d if rel == "." else f"{rel}/{d}")
        for f in fnames:
            if f.startswith("._") or f in SKIP:
                continue
            path = os.path.join(root, f)
            if not os.path.isfile(path):
                continue
            files.append(f if rel == "." else f"{rel}/{f}")
    files = [f.replace(os.sep, "/") for f in files]
    dirs = [d.replace(os.sep, "/") for d in dirs]
    files.sort(key=lambda s: s.encode())
    dirs.sort(key=lambda s: s.encode())
    folded = {}
    for p in files + dirs:
        k = p.lower()
        if k in folded:
            raise SystemExit(f"case-insensitive name clash: {folded[k]} / {p} (the Wii U FS is case-insensitive)")
        folded[k] = p
    return files, dirs


def plan(src, files, cap, align):
    """(name, part, offset, size) per file; a file never spans parts."""
    out, part, used = [], 0, 0
    for name in files:
        size = os.path.getsize(os.path.join(src, name))
        if size > cap:
            raise SystemExit(f"{name} ({size} B) is larger than the part cap {cap}")
        at = (used + align - 1) // align * align
        if used > 0 and at + size > cap:
            part, used, at = part + 1, 0, 0
        out.append((name, part, at, size))
        used = at + size
    return out


def index_bytes(entries, dirs, part_sizes, hashes, align):
    strtab = bytearray()
    fe = bytearray()
    for (name, part, off, size), sha in zip(entries, hashes):
        nb = name.encode()
        if len(nb) > 0xFFFF:
            raise SystemExit(f"path too long: {name}")
        fe += struct.pack("<IHHQQ", len(strtab), len(nb), part, off, size) + sha
        strtab += nb
    de = bytearray()
    for d in dirs:
        nb = d.encode()
        de += struct.pack("<IHH", len(strtab), len(nb), 0)
        strtab += nb
    body = b"".join(struct.pack("<QQ", s, 0) for s in part_sizes) + bytes(fe) + bytes(de) + bytes(strtab)
    total = sum(e[3] for e in entries)
    head = MAGIC + struct.pack("<IIIIIIQQ", VERSION, len(entries), len(dirs), len(part_sizes), align, len(strtab),
                               total, fnv1a64(body))
    return head.ljust(HEADER, b"\0") + body


def read_index(path):
    data = open(path, "rb").read()
    if len(data) < HEADER or data[:8] != MAGIC:
        raise SystemExit(f"{path}: not a content pack index")
    ver, nf, nd, np_, align, sb, total, csum = struct.unpack_from("<IIIIIIQQ", data, 8)
    body = data[HEADER:]
    if ver != VERSION or fnv1a64(body) != csum:
        raise SystemExit(f"{path}: version/checksum mismatch")
    p = 0
    parts = [struct.unpack_from("<QQ", body, p + i * 16)[0] for i in range(np_)]
    p += np_ * 16
    raw = []
    for i in range(nf):
        no, nl, part, off, size = struct.unpack_from("<IHHQQ", body, p)
        raw.append((no, nl, part, off, size, body[p + 24:p + 56]))
        p += 56
    p += nd * 8
    strtab = body[p:p + sb]
    files = [(strtab[no:no + nl].decode(), part, off, size, sha) for no, nl, part, off, size, sha in raw]
    return {"parts": parts, "files": files, "dirs": nd, "align": align, "total": total}


def part_name(index, i):
    return f"{index}.{i:03d}"


def fmt_gb(n):
    return f"{n / 1e9:.2f} GB"


def do_pack(a):
    src, out = os.path.abspath(a.src), os.path.abspath(a.out)
    if a.part_cap > FAT32_MAX:
        raise SystemExit("part cap above the FAT32 file limit")
    files, dirs = walk(src)
    entries = plan(src, files, a.part_cap, a.align)
    nparts = (entries[-1][1] + 1) if entries else 1
    need = sum(e[3] for e in entries) + len(entries) * a.align
    os.makedirs(out, exist_ok=True)
    st = os.statvfs(out)
    free = st.f_bavail * st.f_frsize
    print(f"nx_cpak: {len(files)} files, {len(dirs)} dirs, {fmt_gb(sum(e[3] for e in entries))} -> {nparts} part(s) "
          f"in {out} (free {fmt_gb(free)})", flush=True)
    if free < need + (64 << 20):
        raise SystemExit(f"not enough space: need ~{fmt_gb(need)}, free {fmt_gb(free)}")
    index = os.path.join(out, "content.cpak")
    # an old index must never survive next to new parts: index first, then every old part / temp file
    for name in ["content.cpak"] + sorted(os.listdir(out)):
        if name == "content.cpak" or (name.startswith("content.cpak.") and not name.startswith("._")):
            try:
                os.remove(os.path.join(out, name))
            except FileNotFoundError:
                pass
    hashes, part_sizes = [], [0] * nparts
    t0, done, total = time.time(), 0, sum(e[3] for e in entries)
    cur, f = -1, None
    buf = bytearray(CHUNK)
    for name, part, off, size in entries:
        if part != cur:
            if f:
                f.close()
            cur = part
            f = open(part_name(index, part) + ".tmp", "wb")
        if f.tell() < off:
            f.write(b"\0" * (off - f.tell()))
        h = hashlib.sha256()
        got = 0
        with open(os.path.join(src, name), "rb", buffering=0) as s:
            while True:
                n = s.readinto(buf)
                if not n:
                    break
                mv = memoryview(buf)[:n]
                h.update(mv)
                f.write(mv)
                got += n
        if got != size:
            raise SystemExit(f"{name} changed while packing ({got} vs {size} B)")
        hashes.append(h.digest())
        part_sizes[part] = off + size
        done += size
        if a.progress and done and (len(hashes) % 500 == 0):
            el = time.time() - t0
            print(f"  {len(hashes)}/{len(entries)} files {fmt_gb(done)} {done / max(el, 1e-6) / 1e6:.0f} MB/s", flush=True)
    if f:
        f.close()
    if not entries:
        open(part_name(index, 0) + ".tmp", "wb").close()
    for i in range(nparts):
        if os.path.getsize(part_name(index, i) + ".tmp") != part_sizes[i]:
            raise SystemExit(f"part {i} size mismatch")
        os.replace(part_name(index, i) + ".tmp", part_name(index, i))
    idx = index_bytes(entries, dirs, part_sizes, hashes, a.align)
    with open(index + ".tmp", "wb") as o:
        o.write(idx)
    el = time.time() - t0
    print(f"nx_cpak: wrote {nparts} part(s) {[p for p in part_sizes]} + index {len(idx)} B in {el:.0f} s "
          f"({total / max(el, 1e-6) / 1e6:.0f} MB/s)", flush=True)
    if not a.no_verify:
        verify(index + ".tmp", None, a.progress)
    os.replace(index + ".tmp", index)     # the index last: a pack is only valid once fully written (and verified)
    print(f"nx_cpak: OK {index}")


def verify(index, src, progress=False):
    info = read_index(index)
    base = index[:-4] if index.endswith(".tmp") else index
    for i, size in enumerate(info["parts"]):
        if os.path.getsize(part_name(base, i)) != size:
            raise SystemExit(f"part {i}: size {os.path.getsize(part_name(base, i))} != index {size}")
    t0, bad, done = time.time(), 0, 0
    handles = {}
    for name, part, off, size, sha in info["files"]:
        f = handles.get(part) or handles.setdefault(part, open(part_name(base, part), "rb", buffering=0))
        f.seek(off)
        h = hashlib.sha256()
        left = size
        while left:
            chunk = f.read(min(CHUNK, left))
            if not chunk:
                break
            h.update(chunk)
            left -= len(chunk)
        if left or h.digest() != sha:
            print(f"  BAD (pack): {name}")
            bad += 1
        elif src:
            hs = hashlib.sha256()
            with open(os.path.join(src, name), "rb") as s:
                for chunk in iter(lambda: s.read(CHUNK), b""):
                    hs.update(chunk)
            if hs.digest() != sha:
                print(f"  BAD (source differs): {name}")
                bad += 1
        done += size
    for f in handles.values():
        f.close()
    if src:
        files, _ = walk(src)
        if len(files) != len(info["files"]):
            print(f"  source has {len(files)} files, pack {len(info['files'])}")
            bad += 1
    el = time.time() - t0
    if bad:
        raise SystemExit(f"nx_cpak verify: {bad} problem(s)")
    print(f"nx_cpak verify: {len(info['files'])} files {fmt_gb(done)} OK ({el:.0f} s, "
          f"{done / max(el, 1e-6) / 1e6:.0f} MB/s)", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack")
    p.add_argument("src")
    p.add_argument("out")
    p.add_argument("--part-cap", type=int, default=DEFAULT_CAP)
    p.add_argument("--align", type=int, default=4096)
    p.add_argument("--no-verify", action="store_true")
    p.add_argument("--progress", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("index")
    v.add_argument("--src")
    i = sub.add_parser("info")
    i.add_argument("index")
    a = ap.parse_args()
    if a.cmd == "pack":
        do_pack(a)
    elif a.cmd == "verify":
        verify(a.index, a.src, True)
    else:
        info = read_index(a.index)
        print(f"{len(info['files'])} files, {info['dirs']} dirs, {len(info['parts'])} parts {info['parts']}, "
              f"{fmt_gb(info['total'])}, align {info['align']}")


if __name__ == "__main__":
    sys.exit(main())
