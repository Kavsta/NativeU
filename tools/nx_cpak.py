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

relsize (2026-12-26): chunked zstd packs (index version 2; needs a runtime with the version-2 reader):
  nx_cpak.py pack <content dir> <out dir> --zstd [--level 19] [--chunk-kb 256] [--threads N] [--dict FILE] [--dry-run]
  nx_cpak.py compress <in>/content.cpak <out dir> [same options]   re-pack an existing pack (version 1 or 2) without the
                    loose files
  ... --lz4 [--level 12]   the same chunks as LZ4 blocks (LZ4-HC; method 2, liblz4 through ctypes, NX_CPAK_LZ4=<lib>):
                    a larger pack that decodes several times faster (for a console core with little room)
Every file is cut into chunk-kb chunks, each one zstd frame (with frame checksum) or one LZ4 block (method 2, no checksum:
a damaged block fails only if it no longer decodes to the chunk's size); a chunk that does not shrink by 3 %
is stored raw, a file that does not shrink by --min-file-gain (default 8) % in total is stored exactly as in version 1
(streamed audio, packed data: no decode on their reads).
--dry-run compresses and prints the sizes without writing anything. libzstd is loaded with ctypes (NX_CPAK_ZSTD=<lib>).
Interrupted packs leave no index (parts are written as *.tmp and renamed, the index last), so the runtime falls back to
the loose files instead of reading a half-written pack.
"""
import argparse
import ctypes
import ctypes.util
import hashlib
import os
import struct
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

MAGIC = b"NXCPAK01"
VERSION = 1
VERSION_CHUNKED = 2
METHOD_RAW, METHOD_ZSTD, METHOD_LZ4 = 0, 1, 2
RAW_BIT = 0x80000000
MIN_GAIN_PCT = 3                     # chunks that shrink less stay raw
MIN_FILE_GAIN_PCT = 8                # default --min-file-gain: files that shrink less in total stay raw (version-1 read path)
# larger files: raw-or-chunked decided on the first segment, then streamed (env overrides are for the tests)
WHOLE_MAX = int(os.environ.get("NX_CPAK_WHOLE_MAX", 512 << 20))
SEGMENT = int(os.environ.get("NX_CPAK_SEGMENT", 64 << 20))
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


class Zstd:
    """libzstd through ctypes (no Python module needed). One compression context per thread."""

    def __init__(self, level=19, dict_bytes=b""):
        lib = None
        for cand in (os.environ.get("NX_CPAK_ZSTD"), ctypes.util.find_library("zstd"), "/opt/homebrew/lib/libzstd.dylib",
                     "/usr/local/lib/libzstd.dylib", "libzstd.so.1"):
            if not cand:
                continue
            try:
                lib = ctypes.CDLL(cand)
                break
            except OSError:
                continue
        if lib is None:
            raise SystemExit("libzstd not found (set NX_CPAK_ZSTD=<path to libzstd>)")
        z, vp, sz, cp = lib, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p
        z.ZSTD_createCCtx.restype = vp
        z.ZSTD_createDCtx.restype = vp
        z.ZSTD_CCtx_setParameter.argtypes = [vp, ctypes.c_int, ctypes.c_int]
        z.ZSTD_CCtx_setParameter.restype = sz
        z.ZSTD_CCtx_loadDictionary.argtypes = [vp, cp, sz]
        z.ZSTD_CCtx_loadDictionary.restype = sz
        z.ZSTD_DCtx_loadDictionary.argtypes = [vp, cp, sz]
        z.ZSTD_DCtx_loadDictionary.restype = sz
        z.ZSTD_compress2.argtypes = [vp, cp, sz, cp, sz]
        z.ZSTD_compress2.restype = sz
        z.ZSTD_decompressDCtx.argtypes = [vp, cp, sz, cp, sz]
        z.ZSTD_decompressDCtx.restype = sz
        z.ZSTD_compressBound.argtypes = [sz]
        z.ZSTD_compressBound.restype = sz
        z.ZSTD_isError.argtypes = [sz]
        self.z, self.level, self.dict, self.tls = z, level, dict_bytes, threading.local()

    def _ctx(self):
        t = self.tls
        if not hasattr(t, "c"):
            t.c, t.d = self.z.ZSTD_createCCtx(), self.z.ZSTD_createDCtx()
            self.z.ZSTD_CCtx_setParameter(t.c, 100, self.level)   # ZSTD_c_compressionLevel
            self.z.ZSTD_CCtx_setParameter(t.c, 201, 1)            # ZSTD_c_checksumFlag
            if self.dict:
                self.z.ZSTD_CCtx_loadDictionary(t.c, self.dict, len(self.dict))
                self.z.ZSTD_DCtx_loadDictionary(t.d, self.dict, len(self.dict))
            t.buf = ctypes.create_string_buffer(self.z.ZSTD_compressBound(4 << 20) + 64)
        return t

    def compress(self, raw):
        t = self._ctx()
        raw = bytes(raw)
        n = self.z.ZSTD_compress2(t.c, t.buf, len(t.buf), raw, len(raw))
        if self.z.ZSTD_isError(n):
            raise SystemExit("zstd compress failed")
        return t.buf.raw[:n]

    def decompress(self, stored, raw_len):
        t = self._ctx()
        out = ctypes.create_string_buffer(max(raw_len, 1))
        n = self.z.ZSTD_decompressDCtx(t.d, out, raw_len, bytes(stored), len(stored))
        if self.z.ZSTD_isError(n) or n != raw_len:
            return None
        return out.raw[:raw_len]


class Lz4:
    """liblz4 through ctypes: LZ4-HC blocks (method 2). Thread-safe (no shared state)."""
    method = METHOD_LZ4

    def __init__(self, level=12):
        lib = None
        for cand in (os.environ.get("NX_CPAK_LZ4"), ctypes.util.find_library("lz4"), "/opt/homebrew/lib/liblz4.dylib",
                     "/usr/local/lib/liblz4.dylib", "liblz4.so.1"):
            if not cand:
                continue
            try:
                lib = ctypes.CDLL(cand)
                break
            except OSError:
                continue
        if lib is None:
            raise SystemExit("liblz4 not found (set NX_CPAK_LZ4=<path to liblz4>)")
        ci, cp = ctypes.c_int, ctypes.c_char_p
        lib.LZ4_compress_HC.argtypes = [cp, cp, ci, ci, ci]
        lib.LZ4_compress_HC.restype = ci
        lib.LZ4_decompress_safe.argtypes = [cp, cp, ci, ci]
        lib.LZ4_decompress_safe.restype = ci
        lib.LZ4_compressBound.argtypes = [ci]
        lib.LZ4_compressBound.restype = ci
        self.lib, self.level = lib, max(1, min(level, 12))

    def compress(self, raw):
        raw = bytes(raw)
        out = ctypes.create_string_buffer(self.lib.LZ4_compressBound(len(raw)) + 16)
        n = self.lib.LZ4_compress_HC(raw, out, len(raw), len(out), self.level)
        if n <= 0:
            raise SystemExit("lz4 compress failed")
        return out.raw[:n]

    def decompress(self, stored, raw_len):
        out = ctypes.create_string_buffer(max(raw_len, 1))
        n = self.lib.LZ4_decompress_safe(bytes(stored), out, len(stored), raw_len)
        return out.raw[:raw_len] if n == raw_len else None


def decoders(info):
    """method -> decoder for the methods a pack's files use (libraries loaded only when needed)."""
    used = {f[7] for f in info["files"]}
    out = {}
    if METHOD_ZSTD in used:
        out[METHOD_ZSTD] = Zstd(3, info["dict"])
    if METHOD_LZ4 in used:
        out[METHOD_LZ4] = Lz4()
    return out


class DirSource:
    """Loose content/ tree."""

    def __init__(self, src):
        self.src = src
        self.files, self.dirs = walk(src)

    def size(self, name):
        return os.path.getsize(os.path.join(self.src, name))

    def segments(self, name, seg):
        with open(os.path.join(self.src, name), "rb", buffering=0) as s:
            while True:
                b = s.read(seg)
                if not b:
                    break
                yield b

    def close(self):
        pass


class PackSource:
    """An existing pack (version 1 or 2) as the source: `compress` needs no loose files."""

    def __init__(self, index):
        self.index = index
        self.info = read_index(index)
        self.by_name = {f[0]: f for f in self.info["files"]}
        self.files = [f[0] for f in self.info["files"]]
        self.dirs = self.info["dir_names"]
        self.handles = {}
        self.codecs = decoders(self.info)

    def size(self, name):
        return self.by_name[name][3]

    def segments(self, name, seg):
        return file_segments(self.info, self.index, self.by_name[name], self.handles, self.codecs, seg)

    def close(self):
        for f in self.handles.values():
            f.close()


def file_segments(info, base, entry, handles, codecs, seg=SEGMENT):
    """Raw bytes of one pack file in pieces of about `seg`; raises ValueError on a damaged chunk / short part.
    codecs: method -> decoder (decoders(info))."""
    name, part, off, size, sha = entry[:5]
    f = handles.get(part) or handles.setdefault(part, open(part_name(base, part), "rb", buffering=0))
    if len(entry) < 8 or entry[7] == 0:
        f.seek(off)
        left = size
        while left:
            b = f.read(min(seg, left))
            if not b:
                raise ValueError(f"{name}: short part")
            left -= len(b)
            yield b
        return
    chunk, first = info["chunk"], entry[6]
    count = (size + chunk - 1) // chunk
    f.seek(off)
    out = []
    held = 0
    for c in range(count):
        word = info["chunks"][first + c]
        stored, raw_len = word & ~RAW_BIT, min(chunk, size - c * chunk)
        b = f.read(stored)
        if len(b) != stored:
            raise ValueError(f"{name}: short part")
        if not word & RAW_BIT:
            if entry[7] not in codecs:
                raise ValueError(f"{name}: unknown method {entry[7]}")
            b = codecs[entry[7]].decompress(b, raw_len)
            if b is None:
                raise ValueError(f"{name}: damaged chunk {c}")
        out.append(b)
        held += len(b)
        if held >= seg:
            yield b"".join(out)
            out, held = [], 0
    if out:
        yield b"".join(out)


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


def index_bytes_v2(entries, dirs, part_sizes, hashes, align, chunk, table, dict_bytes):
    """entries: (name, part, offset, size, stored, chunk_first, method)."""
    strtab = bytearray()
    fe = bytearray()
    for (name, part, off, size, stored, first, method), sha in zip(entries, hashes):
        nb = name.encode()
        if len(nb) > 0xFFFF:
            raise SystemExit(f"path too long: {name}")
        fe += struct.pack("<IHHQQ", len(strtab), len(nb), part, off, size) + sha + struct.pack("<QII", stored, first, method)
        strtab += nb
    de = bytearray()
    for d in dirs:
        nb = d.encode()
        de += struct.pack("<IHH", len(strtab), len(nb), 0)
        strtab += nb
    body = (b"".join(struct.pack("<QQ", s, 0) for s in part_sizes) + bytes(fe) + bytes(de) + bytes(strtab) +
            struct.pack(f"<{len(table)}I", *table) + dict_bytes)
    total = sum(e[3] for e in entries)
    head = MAGIC + struct.pack("<IIIIIIQQIII", VERSION_CHUNKED, len(entries), len(dirs), len(part_sizes), align,
                               len(strtab), total, fnv1a64(body), chunk, len(table), len(dict_bytes))
    return head.ljust(HEADER, b"\0") + body


def read_index(path):
    data = open(path, "rb").read()
    if len(data) < HEADER or data[:8] != MAGIC:
        raise SystemExit(f"{path}: not a content pack index")
    ver, nf, nd, np_, align, sb, total, csum = struct.unpack_from("<IIIIIIQQ", data, 8)
    body = data[HEADER:]
    if ver not in (VERSION, VERSION_CHUNKED) or fnv1a64(body) != csum:
        raise SystemExit(f"{path}: version/checksum mismatch")
    chunk, nchunks, dict_len = struct.unpack_from("<III", data, 48) if ver == VERSION_CHUNKED else (0, 0, 0)
    fsize = 72 if ver == VERSION_CHUNKED else 56
    p = 0
    parts = [struct.unpack_from("<QQ", body, p + i * 16)[0] for i in range(np_)]
    p += np_ * 16
    raw = []
    for i in range(nf):
        no, nl, part, off, size = struct.unpack_from("<IHHQQ", body, p)
        stored, first, method = struct.unpack_from("<QII", body, p + 56) if ver == VERSION_CHUNKED else (size, 0, 0)
        raw.append((no, nl, part, off, size, body[p + 24:p + 56], stored, first, method))
        p += fsize
    draw = [struct.unpack_from("<IH", body, p + i * 8) for i in range(nd)]
    p += nd * 8
    strtab = body[p:p + sb]
    p += sb
    table = list(struct.unpack_from(f"<{nchunks}I", body, p)) if nchunks else []
    p += nchunks * 4
    files = [(strtab[no:no + nl].decode(), part, off, size, sha, stored, first, method)
             for no, nl, part, off, size, sha, stored, first, method in raw]
    return {"parts": parts, "files": files, "dirs": nd, "align": align, "total": total, "version": ver, "chunk": chunk,
            "chunks": table, "dict": body[p:p + dict_len], "dir_names": [strtab[o:o + n].decode() for o, n in draw],
            "stored": sum(f[5] for f in files)}


def part_name(index, i):
    return f"{index}.{i:03d}"


def fmt_gb(n):
    return f"{n / 1e9:.2f} GB"


def do_pack_v2(a, source, out):
    """Chunked zstd pack from a DirSource / PackSource. Deterministic for the same input, level, chunk and libzstd."""
    chunk = a.chunk_kb * 1024
    if chunk < 4096 or chunk > (4 << 20) or chunk & (chunk - 1):
        raise SystemExit("--chunk-kb must be a power of two from 4 to 4096")
    dict_bytes = open(a.dict, "rb").read() if a.dict else b""
    lz4 = getattr(a, "lz4", False)
    if lz4 and dict_bytes:
        raise SystemExit("--dict is for zstd only")
    level = a.level if a.level is not None else (12 if lz4 else 19)
    codec = Lz4(level) if lz4 else Zstd(level, dict_bytes)
    method = codec.method if lz4 else METHOD_ZSTD
    pool = ThreadPoolExecutor(max_workers=max(1, a.threads))
    files, dirs = source.files, source.dirs
    if a.only:   # a sub-tree pack (tests, measurements): only files below these prefixes
        files = [n for n in files if any(n.startswith(p) for p in a.only)]
        dirs = [d for d in dirs if any((d + "/").startswith(p) or p.startswith(d + "/") for p in a.only)]
    total = sum(source.size(n) for n in files)
    print(f"nx_cpak: {len(files)} files, {len(dirs)} dirs, {fmt_gb(total)} -> chunked {'lz4hc' if lz4 else 'zstd'} level {level}, "
          f"chunk {a.chunk_kb} KiB, min file gain {a.min_file_gain} %, {a.threads} thread(s){', DRY RUN' if a.dry_run else ''}", flush=True)
    index = os.path.join(out, "content.cpak")
    if not a.dry_run:
        os.makedirs(out, exist_ok=True)
        st = os.statvfs(out)
        free = st.f_bavail * st.f_frsize
        if free < total // 2:   # the real need is known only after compressing; the writer stops at the first failed write
            raise SystemExit(f"not enough space: {fmt_gb(free)} free for up to {fmt_gb(total)}")
        for name in ["content.cpak"] + sorted(os.listdir(out)):
            if name == "content.cpak" or (name.startswith("content.cpak.") and not name.startswith("._")):
                try:
                    os.remove(os.path.join(out, name))
                except FileNotFoundError:
                    pass

    def squeeze(piece):
        z = codec.compress(piece)
        return (z, len(z)) if len(z) * 100 <= len(piece) * (100 - MIN_GAIN_PCT) else (piece, len(piece) | RAW_BIT)

    def chunks_of(seg):
        return list(pool.map(squeeze, [seg[i:i + chunk] for i in range(0, len(seg), chunk)]))

    entries, hashes, table, part_sizes = [], [], [], [0]
    state = {"f": None, "part": 0}
    stat = {"raw_files": 0, "chunked_raw": 0, "chunked_stored": 0, "raw_chunks": 0}

    def place(need):
        used = part_sizes[-1]
        at = (used + a.align - 1) // a.align * a.align
        if used > 0 and at + need > a.part_cap:
            part_sizes.append(0)
            state["part"] += 1
            if state["f"]:
                state["f"].close()
                state["f"] = None
            at = 0
        if not a.dry_run:
            if state["f"] is None:
                state["f"] = open(part_name(index, state["part"]) + ".tmp", "wb")
            if state["f"].tell() < at:
                state["f"].write(b"\0" * (at - state["f"].tell()))
        return at

    def put(data):
        if not a.dry_run:
            state["f"].write(data)
        part_sizes[-1] += len(data)

    t0, done = time.time(), 0
    for n_done, name in enumerate(files, 1):
        size = source.size(name)
        h = hashlib.sha256()
        segs = source.segments(name, SEGMENT)
        got, lens, first = 0, [], len(table)
        if size <= WHOLE_MAX:
            raw = b"".join(segs)
            h.update(raw)
            got = len(raw)
            cz = chunks_of(raw) if raw else []
            stored = sum(n & ~RAW_BIT for _, n in cz)
            chunked = bool(raw) and stored * 100 <= len(raw) * (100 - a.min_file_gain)
            if (stored if chunked else len(raw)) > a.part_cap:
                raise SystemExit(f"{name} ({stored if chunked else len(raw)} B stored) is larger than the part cap {a.part_cap}")
            at = place(stored if chunked else len(raw))
            part_sizes[-1] = at
            if chunked:
                for z, n in cz:
                    put(z)
                lens = [n for _, n in cz]
            else:
                put(raw)
                stored = len(raw)
        else:
            # big file: decided on its first segment, then streamed (a file never spans parts: placed by raw size)
            if size > a.part_cap:
                raise SystemExit(f"{name} ({size} B) is larger than the part cap {a.part_cap}")
            at = place(size)
            part_sizes[-1] = at
            chunked, stored = None, 0
            for seg in segs:
                h.update(seg)
                got += len(seg)
                if chunked is None:
                    cz = chunks_of(seg)
                    chunked = sum(n & ~RAW_BIT for _, n in cz) * 100 <= len(seg) * (100 - a.min_file_gain)
                elif chunked:
                    cz = chunks_of(seg)
                if chunked:
                    for z, n in cz:
                        put(z)
                    lens += [n for _, n in cz]
                    stored += sum(n & ~RAW_BIT for _, n in cz)
                else:
                    put(seg)
                    stored += len(seg)
        if got != size:
            raise SystemExit(f"{name} changed while packing ({got} vs {size} B)")
        if chunked:
            table += lens
            stat["chunked_raw"] += size
            stat["chunked_stored"] += stored
            stat["raw_chunks"] += sum(n & ~RAW_BIT for n in lens if n & RAW_BIT)
        else:
            stat["raw_files"] += size
        entries.append((name, state["part"], at, size, stored, first if chunked else 0, method if chunked else METHOD_RAW))
        hashes.append(h.digest())
        done += size
        if a.progress and n_done % 200 == 0:
            el = time.time() - t0
            print(f"  {n_done}/{len(files)} files {fmt_gb(done)} -> {fmt_gb(sum(part_sizes))} "
                  f"{done / max(el, 1e-6) / 1e6:.0f} MB/s", flush=True)
    pool.shutdown()
    if state["f"]:
        state["f"].close()
    idx = index_bytes_v2(entries, dirs, part_sizes, hashes, a.align, chunk, table, dict_bytes)
    el = time.time() - t0
    out_total = sum(part_sizes) + len(idx)
    print(f"nx_cpak: {fmt_gb(total)} -> {fmt_gb(out_total)} ({total / max(out_total, 1):.3f}x) in {el:.0f} s: "
          f"{len(part_sizes)} part(s) {part_sizes}, index {len(idx)} B ({len(table)} chunks); raw files "
          f"{fmt_gb(stat['raw_files'])}, chunked {fmt_gb(stat['chunked_raw'])} -> {fmt_gb(stat['chunked_stored'])} "
          f"(of which raw chunks {fmt_gb(stat['raw_chunks'])})", flush=True)
    if a.dry_run:
        print("nx_cpak: dry run, nothing written")
        return
    if not entries:
        open(part_name(index, 0) + ".tmp", "wb").close()
    for i in range(len(part_sizes)):
        if not os.path.exists(part_name(index, i) + ".tmp"):
            open(part_name(index, i) + ".tmp", "wb").close()
        if os.path.getsize(part_name(index, i) + ".tmp") != part_sizes[i]:
            raise SystemExit(f"part {i} size mismatch")
        os.replace(part_name(index, i) + ".tmp", part_name(index, i))
    with open(index + ".tmp", "wb") as o:
        o.write(idx)
    if not a.no_verify:
        verify(index + ".tmp", None, a.progress)
    os.replace(index + ".tmp", index)
    print(f"nx_cpak: OK {index}")


def do_compress(a):
    src_index, out = os.path.abspath(a.index), os.path.abspath(a.out)
    if not a.dry_run and os.path.dirname(src_index) == out:
        raise SystemExit("compress: the output folder must differ from the source pack's folder")
    source = PackSource(src_index)
    try:
        do_pack_v2(a, source, out)
    finally:
        source.close()


def do_pack(a):
    if a.zstd or getattr(a, "lz4", False):
        if a.part_cap > FAT32_MAX:
            raise SystemExit("part cap above the FAT32 file limit")
        return do_pack_v2(a, DirSource(os.path.abspath(a.src)), os.path.abspath(a.out))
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
    codecs = decoders(info)
    for entry in info["files"]:
        name, size, sha = entry[0], entry[3], entry[4]
        h = hashlib.sha256()
        got = 0
        try:
            for seg in file_segments(info, base, entry, handles, codecs, CHUNK):
                h.update(seg)
                got += len(seg)
        except ValueError as e:
            print(f"  BAD (pack): {e}")
            got = -1
        if got != size or h.digest() != sha:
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
    c = sub.add_parser("compress")
    c.add_argument("index")
    c.add_argument("out")
    c.add_argument("--part-cap", type=int, default=DEFAULT_CAP)
    c.add_argument("--align", type=int, default=4096)
    c.add_argument("--no-verify", action="store_true")
    c.add_argument("--progress", action="store_true")
    for q in (p, c):
        q.add_argument("--level", type=int, default=None, help="zstd 1-22 (default 19), lz4hc 1-12 (default 12)")
        q.add_argument("--lz4", action="store_true", help="LZ4-HC block chunks (method 2) instead of zstd frames")
        q.add_argument("--chunk-kb", type=int, default=256)
        q.add_argument("--threads", type=int, default=max(1, (os.cpu_count() or 4) - 2))
        q.add_argument("--dict")
        q.add_argument("--min-file-gain", type=int, default=MIN_FILE_GAIN_PCT)
        q.add_argument("--only", action="append", default=[])
        q.add_argument("--dry-run", action="store_true")
    p.add_argument("--zstd", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("index")
    v.add_argument("--src")
    i = sub.add_parser("info")
    i.add_argument("index")
    a = ap.parse_args()
    if a.cmd == "pack":
        do_pack(a)
    elif a.cmd == "compress":
        do_compress(a)
    elif a.cmd == "verify":
        verify(a.index, a.src, True)
    else:
        info = read_index(a.index)
        print(f"{len(info['files'])} files, {info['dirs']} dirs, {len(info['parts'])} parts {info['parts']}, "
              f"{fmt_gb(info['total'])}, align {info['align']}")
        if info["version"] == VERSION_CHUNKED:
            n = sum(1 for f in info["files"] if f[7])
            n_lz4 = sum(1 for f in info["files"] if f[7] == METHOD_LZ4)
            print(f"version 2: chunk {info['chunk'] // 1024} KiB, {len(info['chunks'])} chunks, {n} chunked files ({n_lz4} lz4), "
                  f"stored {fmt_gb(info['stored'])} ({info['total'] / max(info['stored'], 1):.3f}x), dict {len(info['dict'])} B")


if __name__ == "__main__":
    sys.exit(main())
