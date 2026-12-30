#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
"""The Yoshi base's shader pack step: corpus of GLSL sources -> incremental DKSH cache -> pack + manifest.

  yexp_pack.py ingest --corpus DIR PATH...
      PATH: files or folders (searched): shadercache_gl.bin (WGS1, a rig run's cache), yexp-glsl*.txt (the console's
      text export) and yexp.log (its [dk-want] lines: which shaders a run asked for). Every source's hash is
      recomputed (a source that does not match is dropped and named); new sources are appended to
      DIR/sources.wgs1, asked shaders to DIR/asked.tsv. A file already ingested (same sha256) is skipped. Origin "hw"
      when the path has a /hw/ or /hwlogs/ folder, else "rig".
      --game-text TEXT (repeatable; base/transstd): a file in a console run folder (one with a yexp.log) is taken only
      when that log's "game dir in effect" line names a TEXT (another title's runs share the HW log folders: 162
      Color Splash shaders sat in the Yoshi p8 pack); files of folders without a yexp.log (rig caches) or whose log
      has no such line (a run that ended before it) are taken.
      --purge-other (with --game-text): also takes out of the corpus what the other title's files brought (their
      sources, asked lines and manifests), unless a taken file brings the same.
  yexp_pack.py build --corpus DIR --cache DIR --tool DKSH_CACHE --stamp STAMP --out DIR [--budget-mib 112]
                     [--jobs 4] [--no-cemu]
      union of DIR/sources.wgs1 and DIR/cemu/cemu_manifest.bin + cemu_programs.bin translated by the tool (with this
      tree's decompiler; cached by the tool's and the inputs' sha256), compiled only where the cache
      (--cache/<uamId>/) has no record yet (key: GLSL hash + the tool's uamId: compiler, patches, glsl_to_deko),
      then the pack OUT/yexp-dkshcache.nxpak (WDK1 + the package stamp trailer, runtime gfx/deko/shader_files.h) and
      OUT/manifest.json. Order: asked on HW, asked on the rig, other run sources, Cemu-only; by hash in each tier.
      Cemu vertex states whose clear mask is 0xFFFFFFFF do not say how many semantic slots the shader has: each
      possible count is translated (expand_semantic_counts); a clear / copy rect state is also translated as this
      runtime draws it (runtime_transform: no viewport-transform change from GX2SetSpecialState).
      (gspack) DIR/cemu/cemu_gs.bin (WGP1: the Cemu cache's geometry shaders, when present) goes to the tool's --gs:
      a state drawn in GS mode gives its ES, its pixel shader and its GS as the runtime translates them with YEXP_GS=1.
      Same inputs and tool: the same bytes.
  yexp_pack.py check NRO PACK
      the NRO's build stamp ("YEXP-BUILD-STAMP:<stamp>" + NUL) and uamId-independent checks against the pack's trailer;
      exit 0 when they match, 1 when not.
  yexp_pack.py info PACK
      header, trailer and counts of a pack.

The corpus, the cache and the packs are game-derived: your own machines only, never in a repository.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib

M64 = (1 << 64) - 1
WDK1_HEADER = 16
WDK1_RECORD_HEADER = 145  # u8 stage, u64 hash, i8 ubo[64], i8 sampler[64], u8 x4, u32 size
STAMP_SIZE = 128
STAMP_TEXT = 104
STAMP_MAGIC = b"YXPS"
STAMP_VERSION = 1
CODE_ALIGN = 0x100  # deko3d's DK_SHADER_CODE_ALIGNMENT
STAGE_VS, STAGE_GS, STAGE_PS = 0, 3, 4  # uam::Stage (STAGE_GS: YEXP_GS geometry shaders)
WGS1_PS, WGS1_VS, WGS1_GS = 0, 1, 2  # the WGS1 record-1 stage byte (runtime yexp/yexp_gs.h)
STAGE_OF_WGS1 = {WGS1_PS: STAGE_PS, WGS1_VS: STAGE_VS, WGS1_GS: STAGE_GS}
NAME_OF_WGS1 = {WGS1_PS: "ps", WGS1_VS: "vs", WGS1_GS: "gs"}
WGS1_OF_NAME = {b"ps": WGS1_PS, b"vs": WGS1_VS, b"gs": WGS1_GS}
NRO_MARKER = b"YEXP-BUILD-STAMP:"
PACK_NAME = "yexp-dkshcache.nxpak"
TIERS = ("hw", "rig", "run", "cemu")
STRICT_MUL = {"off": 0, "ps": 1, "vs": 2, "all": 3, "1": 3}  # runtime gfx/deko/strict_mul.h
STRICT_NAMES = ("off", "ps", "vs", "all")
STAMP_HAS_STRICT = 0x100
EXIT_DROPPED = 3  # ingest: sources dropped (hash mismatch / damaged), everything else went in


def die(msg):
    print("yexp_pack: " + msg, file=sys.stderr)
    sys.exit(2)


def glsl_hash(b, stage):
    """shaders_dk.cpp hash_bytes, seed 0x1111 (vertex) / 0x2222 (pixel) / 0x3333 (geometry). stage: the WGS1 stage
    byte (0 pixel, 1 vertex, 2 geometry; a bool works as before)."""
    h, n = {WGS1_VS: 0x1111, WGS1_GS: 0x3333}.get(int(stage), 0x2222), len(b) // 8 * 8
    for (w,) in struct.iter_unpack("<Q", b[:n]):
        h = ((h ^ w) * 0xFF51AFD7ED558CCD) & M64
        h ^= h >> 32
    for x in b[n:]:
        h = ((h ^ x) * 0x100000001B3) & M64
    return h ^ (h >> 29)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# ---- WGS1 (shadercache_gl.bin): records {u8 1, u8 stage, u64 hash, u32 packed, u32 size, zlib GLSL}, {2 ...}, {3 ...}
# (stage: WGS1_PS / WGS1_VS / WGS1_GS; "vertex" below is that byte)
def wgs1_records(d, end=None):
    """[(stage byte, hash, raw record bytes)] of the kind-1 records, in file order (every one, duplicates too).
    end (a list): gets the offset after the last whole record."""
    if d[:4] != b"WGS1":
        raise ValueError("not WGS1")
    i, out = 4, []
    while i < len(d):
        k = d[i]
        if k == 1 and i + 18 <= len(d):
            h, packed, _size = struct.unpack_from("<QII", d, i + 2)
            if i + 18 + packed > len(d):
                break
            out.append((d[i + 1], h, bytes(d[i:i + 18 + packed])))
            i += 18 + packed
        elif k == 2 and i + 17 <= len(d):
            i += 17
        elif k == 3 and i + 5 <= len(d):
            i += 5 + struct.unpack_from("<I", d, i + 1)[0]
        else:
            break  # a record cut short ends the file
    if end is not None:
        end.append(i)
    return out


def wgs1_record(vertex, h, glsl):
    z = zlib.compress(glsl, 6)
    return struct.pack("<BBQII", 1, int(vertex), h, len(z), len(glsl)) + z


# comment lines earlier builds' decompiler wrote into the GLSL, and so into its hash; this build's writes none
UNUSED_ATTR = re.compile(rb"^// skipped unused attribute for r\d+\r?\n", re.M)


def canonical(source):
    """(vertex, hash, WGS1 record) as this build's translator names it"""
    vertex, h, rec = source
    g = wgs1_glsl(rec)
    c = UNUSED_ATTR.sub(b"", g)
    if c == g:
        return source
    h = glsl_hash(c, vertex)
    return vertex, h, wgs1_record(vertex, h, c)


def wgs1_glsl(rec):
    _, _, h, packed, size = struct.unpack_from("<BBQII", rec, 0)
    g = zlib.decompress(rec[18:18 + packed])
    if len(g) != size:
        raise ValueError("%016x: size" % h)
    return g


def read_text_export(d):
    """The console's text export (yexp-glsl 1): [(vertex, hash, glsl)]; a text cut short keeps its whole sources."""
    if not d.startswith(b"//@@ yexp-glsl 1\n"):
        raise ValueError("not yexp-glsl 1")
    out, at = [], d.index(b"\n") + 1
    while True:
        end = d.find(b"\n", at)
        if end < 0:
            return out
        m = re.fullmatch(rb"//@@ (?:(vs|ps|gs) ([0-9a-f]{16}) (\d+)|end (\d+))", d[at:end])
        if not m or (m[3] and end + 1 + int(m[3]) > len(d)):
            return out
        if m[4]:
            return out
        n = int(m[3])
        out.append((WGS1_OF_NAME[m[1]], int(m[2], 16), d[end + 1:end + 1 + n]))
        at = end + 1 + n + 1


# ---- WDK1 + the package stamp trailer (runtime/src/gfx/deko/shader_files.h)
def wdk1_walk(d):
    """(uamId, [(stage, hash, dksh size, raw record bytes)], end offset)."""
    if len(d) < WDK1_HEADER or d[:4] != b"WDK1":
        raise ValueError("not WDK1")
    if struct.unpack_from("<I", d, 4)[0] != 1:
        raise ValueError("WDK1 version %d" % struct.unpack_from("<I", d, 4)[0])
    uam = struct.unpack_from("<Q", d, 8)[0]
    i, out = WDK1_HEADER, []
    while i + WDK1_RECORD_HEADER <= len(d):
        n = struct.unpack_from("<I", d, i + WDK1_RECORD_HEADER - 4)[0]
        if i + WDK1_RECORD_HEADER + n > len(d):
            break
        out.append((d[i], struct.unpack_from("<Q", d, i + 1)[0], n, bytes(d[i:i + WDK1_RECORD_HEADER + n])))
        i += WDK1_RECORD_HEADER + n
    return uam, out, i


def wdk1_header(uam):
    return b"WDK1" + struct.pack("<IQ", 1, uam)


def stamp_trailer(records, uam, stamp, flags=0):
    t = stamp.encode()
    if len(t) >= STAMP_TEXT or b"\0" in t:
        die("stamp too long or not text: %r" % stamp)
    return STAMP_MAGIC + struct.pack("<IIIQ", STAMP_VERSION, records, flags, uam) + t.ljust(STAMP_TEXT, b"\0")


def read_stamp(d, end):
    """(records, uamId, stamp) of the trailer right at end, or None."""
    if len(d) - end != STAMP_SIZE or d[end:end + 4] != STAMP_MAGIC:
        return None
    ver, records, flags, uam = struct.unpack_from("<IIIQ", d, end + 4)
    if ver != STAMP_VERSION:
        return None
    return records, uam, d[end + 24:end + STAMP_SIZE].split(b"\0", 1)[0].decode(errors="replace"), flags


def aligned(n):
    return (n + CODE_ALIGN - 1) & ~(CODE_ALIGN - 1)


# ---- corpus
def corpus_paths(corpus):
    return {k: os.path.join(corpus, v) for k, v in (
        ("sources", "sources.wgs1"), ("asked", "asked.tsv"), ("ingested", "ingested.tsv"),
        ("manifest", "cemu/cemu_manifest.bin"), ("programs", "cemu/cemu_programs.bin"), ("gs", "cemu/cemu_gs.bin"))}


def load_asked(path):
    asked = {}  # hash -> [stage "vs"/"ps", hw 0/1, rig 0/1, first status]
    if os.path.exists(path):
        with open(path) as f:
            for line in f:
                if line.startswith("#") or not line.strip():
                    continue
                st, h, hw, rig, status = line.rstrip("\n").split("\t")
                asked[int(h, 16)] = [st, int(hw), int(rig), status]
    return asked


def save_asked(path, asked):
    tmp = path + ".new"
    with open(tmp, "w") as f:
        f.write("# stage\thash\thw\trig\tfirst status\n")
        for h in sorted(asked):
            st, hw, rig, status = asked[h]
            f.write("%s\t%016x\t%d\t%d\t%s\n" % (st, h, hw, rig, status))
    os.replace(tmp, path)


def find_inputs(paths):
    found = []
    for p in paths:
        if os.path.isdir(p):
            for root, dirs, files in os.walk(p):
                dirs.sort()
                for name in sorted(files):
                    if name in ("shadercache_gl.bin", "yexp.log", "yexp-manifest.bin", "yexp-manifest.txt",
                                "shader_manifest.bin") or \
                            re.fullmatch(r"yexp-glsl(-\d+)?\.txt", name):
                        found.append(os.path.join(root, name))
        elif os.path.isfile(p):
            found.append(p)
        else:
            print("ingest: %s: missing, skipped" % p, file=sys.stderr)
    return found


def origin_of(path):
    parts = os.path.abspath(path).split(os.sep)
    return "hw" if ("hw" in parts or "hwlogs" in parts) else "rig"


def run_game_line(path):
    """the "game dir in effect" line of the yexp.log beside path: None when there is no yexp.log (not a console run
    folder), b"" when the log has no such line"""
    log = os.path.join(os.path.dirname(os.path.abspath(path)), "yexp.log")
    try:
        with open(log, "rb") as f:
            for line in f:
                if b"game dir in effect" in line:
                    return line
    except OSError:
        return None
    return b""


def title_ok(path, texts):
    """path belongs to the title: no game texts given, no run log beside it, a log without the game-dir line (a run
    that ended before it: unknown, taken as before), or the log's line names one of texts"""
    if not texts:
        return True
    line = run_game_line(path)
    return not line or any(t.encode() in line for t in texts)


def file_hashes(path, d):
    """(source hashes, asked hashes) a file brings into the corpus (a console manifest brings neither: its own file)"""
    if d.startswith(MTEXT_MAGIC) or d[:4] == b"WSM1":
        return set(), set()
    if os.path.basename(path) == "yexp.log":
        return set(), {int(m[2], 16) for m in re.finditer(rb"\[dk-want\] (vs|ps|gs) ([0-9a-f]{16}) (\S+)", d)}
    try:
        if d[:4] == b"WGS1":
            return {h for _, h, _ in wgs1_records(d)}, set()
        return {h for _, h, _ in read_text_export(d)}, set()
    except ValueError:
        return set(), set()


def purge_other(a, P, inputs):
    """takes out of the corpus what files of another title brought (sources, asked lines, manifests), unless a file of
    this title (or one without a run log) brings the same; -> (sources, asked, manifests) removed"""
    keep_src, keep_ask, keep_man = set(), set(), set()
    drop_src, drop_ask, drop_man = set(), set(), set()
    for path in inputs:
        with open(path, "rb") as f:
            d = f.read()
        srcs, asks = file_hashes(path, d)
        man = None
        if d.startswith(MTEXT_MAGIC) or d[:4] == b"WSM1":  # ingest's name: manifests/<sha256 of the file read>[:16]
            man = hashlib.sha256(d).hexdigest()[:16] + ".wsm1"
        if title_ok(path, a.game_text):
            keep_src |= srcs
            keep_ask |= asks
            if man:
                keep_man.add(man)
        else:
            drop_src |= srcs
            drop_ask |= asks
            if man:
                drop_man.add(man)
    drop_src -= keep_src
    drop_ask -= keep_ask
    drop_man -= keep_man
    removed = [0, 0, 0]
    if drop_src or drop_ask or drop_man:  # (review) what goes is kept aside once: purged/<time>/
        bak = os.path.join(a.corpus, "purged", time.strftime("%Y%m%d-%H%M%S"))
        os.makedirs(bak, exist_ok=True)
        for k in ("sources", "asked"):
            if os.path.exists(P[k]):
                shutil.copyfile(P[k], os.path.join(bak, os.path.basename(P[k])))
        for m in sorted(drop_man):
            mp = os.path.join(a.corpus, "manifests", m)
            if os.path.exists(mp):
                shutil.copyfile(mp, os.path.join(bak, m))
    if drop_src and os.path.exists(P["sources"]):
        with open(P["sources"], "rb") as f:
            d = f.read()
        end = []
        kept = []
        for v, h, rec in wgs1_records(d, end):
            if h in drop_src:
                removed[0] += 1
            else:
                kept.append(rec)
        tmp = P["sources"] + ".new"
        with open(tmp, "wb") as f:
            f.write(b"WGS1" + b"".join(kept))
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, P["sources"])
    asked = load_asked(P["asked"])
    for h in drop_ask:
        if asked.pop(h, None) is not None:
            removed[1] += 1
    save_asked(P["asked"], asked)
    for m in sorted(drop_man):
        mp = os.path.join(a.corpus, "manifests", m)
        if os.path.exists(mp):
            os.remove(mp)
            removed[2] += 1
    return removed


def cmd_ingest(a):
    P = corpus_paths(a.corpus)
    os.makedirs(a.corpus, exist_ok=True)
    have = set()
    if os.path.exists(P["sources"]) and os.path.getsize(P["sources"]) >= 4:
        with open(P["sources"], "rb") as f:
            d = f.read()
        end = []
        have = {h for _, h, _ in wgs1_records(d, end)}
        if end[0] != len(d):  # a write cut short (killed, disk full): new sources must not land after it
            print("ingest: %s: %d bytes after the last whole record removed" % (P["sources"], len(d) - end[0]),
                  file=sys.stderr)
            with open(P["sources"], "r+b") as f:
                f.truncate(end[0])
    else:
        with open(P["sources"], "wb") as f:
            f.write(b"WGS1")
    done = set()
    if os.path.exists(P["ingested"]):
        with open(P["ingested"]) as f:
            done = {line.split("\t")[0] for line in f if not line.startswith("#")}
    asked = load_asked(P["asked"])
    new_total = bad_total = files = other = 0
    inputs = find_inputs(a.paths)
    with open(P["sources"], "ab") as out, open(P["ingested"], "a") as log:
        for path in inputs:
            if not title_ok(path, a.game_text):  # (base/transstd) another title's run folder
                other += 1
                continue
            sha = sha256_file(path)
            if sha in done:
                continue
            with open(path, "rb") as f:
                d = f.read()
            origin = origin_of(path)
            new = bad = 0
            if d.startswith(MTEXT_MAGIC):  # the console's manifest as text (yexp-manifest.txt): back to WSM1 bytes
                try:
                    d = manifest_from_text(d)
                except ValueError as e:
                    print("ingest: %s: %s, skipped" % (path, e), file=sys.stderr)
                    continue
            if d[:4] == b"WSM1":  # a console's shader manifest (registers, no GLSL): translated by build, any mode
                kind = "wsm1"
                body = manifest_records(d)
                if body is None:
                    print("ingest: %s: not a shader manifest of version %d, skipped" % (path, WSM1_VERSION),
                          file=sys.stderr)
                    continue
                mdir = os.path.join(a.corpus, "manifests")
                os.makedirs(mdir, exist_ok=True)
                mp = os.path.join(mdir, sha[:16] + ".wsm1")
                with open(mp + ".tmp", "wb") as f:
                    f.write(d[:8] + body)
                    f.flush()
                    os.fsync(f.fileno())
                os.replace(mp + ".tmp", mp)
                new = len(split_manifest(body))
            elif os.path.basename(path) == "yexp.log":
                kind = "log"
                for m in re.finditer(rb"\[dk-want\] (vs|ps|gs) ([0-9a-f]{16}) (\S+)", d):
                    h = int(m[2], 16)
                    e = asked.setdefault(h, [m[1].decode(), 0, 0, m[3].decode()])
                    e[1 if origin == "hw" else 2] = 1
                    new += 1
            else:
                try:
                    if d[:4] == b"WGS1":
                        kind, srcs = "wgs1", [(v, h, rec) for v, h, rec in wgs1_records(d)]
                    else:
                        kind, srcs = "text", [(v, h, g) for v, h, g in read_text_export(d)]
                except ValueError as e:
                    print("ingest: %s: %s, skipped" % (path, e), file=sys.stderr)
                    continue
                for v, h, x in srcs:
                    if h in have:
                        continue
                    try:
                        g = wgs1_glsl(x) if kind == "wgs1" else x
                    except (zlib.error, ValueError):
                        g = None
                    if g is None or glsl_hash(g, v) != h:
                        bad += 1
                        print("ingest: %s: %016x does not match its source: dropped" % (path, h), file=sys.stderr)
                        continue
                    out.write(x if kind == "wgs1" else wgs1_record(v, h, g))
                    have.add(h)
                    new += 1
            # the file counts as done only once its sources and asked lines are on disk
            out.flush()
            os.fsync(out.fileno())
            save_asked(P["asked"], asked)
            log.write("%s\t%d\t%s\t%s\t%d\t%d\t%s\n" % (sha, len(d), kind, origin, new, bad, path))
            log.flush()
            done.add(sha)
            files += 1
            new_total += new if kind not in ("log", "wsm1") else 0
            bad_total += bad
    save_asked(P["asked"], asked)
    if a.game_text:
        print("ingest: %d files of another title skipped (game dir not %s)" % (other, " / ".join(a.game_text)))
    if a.purge_other:
        r = purge_other(a, P, inputs)
        print("ingest: purge of the other title's files: %d sources, %d asked lines, %d manifests removed" % tuple(r))
        with open(P["sources"], "rb") as f:
            have = {h for _, h, _ in wgs1_records(f.read())}
        asked = load_asked(P["asked"])
    print("ingest: %d new files, %d new sources (%d dropped); corpus %d sources, %d asked" %
          (files, new_total, bad_total, len(have), len(asked)))
    return EXIT_DROPPED if bad_total else 0


# ---- console shader manifests (runtime/src/gfx/deko/shader_manifest.cpp): "WSM1", u32 version, then
# {u8 1, u32 packed, u32 size, zlib data}
WSM1_VERSION = 1


# yexp-manifest.txt (runtime/src/yexp/yexp_manifest_text.h): "//@@ yexp-manifest 1", "//@@ bytes N records R sha256 H",
# the N bytes as hex (64 a line, only the last one shorter), "//@@ end <lines>"
MTEXT_MAGIC = b"//@@ yexp-manifest 1\n"
MTEXT_LINE = 64


def manifest_from_text(t):
    """the WSM1 bytes of a yexp-manifest.txt; ValueError when any field, the hex, the size, the record count or the
    SHA-256 does not match (a file cut short or damaged on the card is refused whole)"""
    if not t.startswith(MTEXT_MAGIC):
        raise ValueError("not a yexp-manifest text")
    lines = t.split(b"\n")
    if lines[-1] != b"":
        raise ValueError("no newline at the end (cut short)")
    lines = lines[1:-1]
    m = re.fullmatch(rb"//@@ bytes (\d+) records (\d+) sha256 ([0-9a-f]{64})", lines[0]) if lines else None
    if not m:
        raise ValueError("bad header line")
    n, recs, sha = int(m[1]), int(m[2]), m[3].decode()
    e = re.fullmatch(rb"//@@ end (\d+)", lines[-1]) if len(lines) > 1 else None
    body = lines[1:-1]
    if not e or int(e[1]) != len(body):
        raise ValueError("bad end line (cut short?)")
    for i, l in enumerate(body):
        if not re.fullmatch(rb"(?:[0-9a-f]{2})+", l) or len(l) > 2 * MTEXT_LINE or \
                (i < len(body) - 1 and len(l) != 2 * MTEXT_LINE):
            raise ValueError("bad hex line %d" % (i + 3))
    d = bytes.fromhex(b"".join(body).decode())
    if len(d) != n:
        raise ValueError("%d bytes, header says %d" % (len(d), n))
    if hashlib.sha256(d).hexdigest() != sha:
        raise ValueError("sha256 does not match")
    body = manifest_records(d)
    if body is None or len(body) + 8 != len(d) or len(split_manifest(body)) != recs:
        raise ValueError("not %d whole manifest records" % recs)
    return d


def manifest_to_text(d):
    """the text form of whole WSM1 bytes (tests; the console writes it with yexp_manifest_text.h)"""
    recs = len(split_manifest(d[8:]))
    out = [b"//@@ yexp-manifest 1", b"//@@ bytes %d records %d sha256 %s" % (len(d), recs,
                                                                           hashlib.sha256(d).hexdigest().encode())]
    out += [d[i:i + MTEXT_LINE].hex().encode() for i in range(0, len(d), MTEXT_LINE)]
    out.append(b"//@@ end %d" % ((len(d) + MTEXT_LINE - 1) // MTEXT_LINE))
    return b"\n".join(out) + b"\n"


def split_manifest(body):
    """the whole records of a manifest body (after its 8 byte header), as bytes"""
    out, i = [], 0
    while i + 9 <= len(body) and body[i] == 1:
        packed = struct.unpack_from("<I", body, i + 1)[0]
        if i + 9 + packed > len(body):
            break
        out.append(body[i:i + 9 + packed])
        i += 9 + packed
    return out


def manifest_records(d):
    """the whole records of a manifest file (a cut-short tail dropped), or None when it is not one"""
    if len(d) < 8 or d[:4] != b"WSM1" or struct.unpack_from("<I", d, 4)[0] != WSM1_VERSION:
        return None
    return b"".join(split_manifest(d[8:]))


def merged_manifest(corpus):
    """every ingested manifest's records, each distinct record once, in a stable order; None without any"""
    mdir = os.path.join(corpus, "manifests")
    if not os.path.isdir(mdir):
        return None
    recs = set()
    for name in sorted(os.listdir(mdir)):
        if name.endswith(".wsm1"):
            with open(os.path.join(mdir, name), "rb") as f:
                d = f.read()
            if manifest_records(d) is not None:
                recs.update(split_manifest(d[8:]))
    if not recs:
        return None
    return b"WSM1" + struct.pack("<I", WSM1_VERSION) + b"".join(sorted(recs))


# ---- programs files (tools/switch/shader_manifest.py WSP1) and coverage
def read_programs(path):
    """{(hash, size): code} of a WSP1 file; {} when there is none"""
    out = {}
    if os.path.exists(path):
        with open(path, "rb") as f:
            d = f.read()
        if d[:4] == b"WSP1" and len(d) >= 8:
            i = 8
            for _ in range(struct.unpack_from("<I", d, 4)[0]):
                if i + 12 > len(d):
                    break
                h, n = struct.unpack_from("<QI", d, i)
                if i + 12 + n > len(d):
                    break
                out[(h, n)] = d[i + 12:i + 12 + n]
                i += 12 + n
    return out


def write_programs(path, programs):
    with open(path, "wb") as f:
        f.write(b"WSP1" + struct.pack("<I", len(programs)))
        for (h, n), code in sorted(programs.items()):
            f.write(struct.pack("<QI", h, n) + code)


def program_of(record):
    """(hash, size) of the program a manifest record (split_manifest) names; None when it is not such a record"""
    try:
        d = zlib.decompress(record[9:])
        _, h, n = struct.unpack_from("<BQI", d, 0)
    except (zlib.error, struct.error):
        return None
    return h, n


def program_coverage(translated, in_pack, have_programs):
    """translated: [(manifest bytes, the translate step's --map file)]. Returns (programs named, [(hash, size, why)]
    of those no variant of which is in the pack)."""
    seen = {}  # (hash, size) -> the GLSL hashes its variants translated to
    for manifest, mpath in translated:
        hashes = {}
        if os.path.exists(mpath):
            with open(mpath) as f:
                for line in f:
                    i, _stage, h = line.split()
                    hashes[int(i)] = int(h, 16)
        for i, record in enumerate(split_manifest(manifest[8:])):
            p = program_of(record)
            if p is not None:
                seen.setdefault(p, set()).add(hashes.get(i, 0))
    out = []
    for p, hs in sorted(seen.items()):
        if not hs & in_pack:
            why = ("no program bytes (game files, Cemu cache)" if p not in have_programs else
                   "no variant translated" if not hs - {0} else "translated, not in the pack (compile or budget)")
            out.append((p[0], p[1], why))
    return len(seen), out


# ---- the semantic slot count of a Cemu vertex state (yexpcanon)
SQ_VTX_SEMANTIC_0, SQ_VTX_SEMANTIC_CLEAR = 0xA0E0, 0xA238
PA_CL_CLIP_CNTL, PA_CL_VTE_CNTL, DX_CLIP_SPACE_DEF = 0xA204, 0xA206, 1 << 19
# the runtime's viewport transform word: GX2's default (gx2_core.cpp set_default_state); its GX2SetSpecialState writes
# no transform registers, so the game's clear / copy rects keep it (and no DX clip space)
RUNTIME_VTE = 0x43F


def parse_record(record):
    """a split_manifest record -> [vertex, program hash, size, prefix, compact, fetch, {reg: value}, tail bytes]"""
    d = zlib.decompress(record[9:])
    vertex, h, n, prefix, compact, fs = struct.unpack_from("<BQIQBI", d, 0)
    o = 26
    fetch = d[o:o + fs]
    o += fs
    count = struct.unpack_from("<I", d, o)[0]
    o += 4
    regs = {}
    for _ in range(count):
        a, v = struct.unpack_from("<HI", d, o)
        regs[a] = v
        o += 6
    return [vertex, h, n, prefix, compact, fetch, regs, d[o:]]


def pack_record(r):
    vertex, h, n, prefix, compact, fetch, regs, tail = r
    items = sorted((a, v) for a, v in regs.items() if v)
    d = struct.pack("<BQIQBI", vertex, h, n, prefix, compact, len(fetch)) + fetch + struct.pack("<I", len(items))
    d += b"".join(struct.pack("<HI", a, v) for a, v in items) + tail
    z = zlib.compress(d, 6)
    return struct.pack("<BII", 1, len(z), len(d)) + z


def semantic_counts(regs):
    """the semantic slot counts a vertex state may have: None when its clear mask says it (the runtime's
    GX2SetVertexShader writes 0xFFFFFFFF << count), else 0 .. the longest run of slots from 0 holding distinct
    semantics (a shader's table names each semantic once; the slots after it hold what earlier shaders left)"""
    if regs.get(SQ_VTX_SEMANTIC_CLEAR, 0) != 0xFFFFFFFF:
        return None
    seen = set()
    for n in range(32):
        v = regs.get(SQ_VTX_SEMANTIC_0 + n, 0)
        if v == 0xFF or v in seen:
            return list(range(n + 1))
        seen.add(v)
    return list(range(33))


def runtime_transform(regs):
    """the registers of a Cemu state drawn without the viewport transform (a GX2SetSpecialState clear / copy rect) as
    this runtime has them for the same draw (RUNTIME_VTE, no DX clip space); None for any other state"""
    vte = regs.get(PA_CL_VTE_CNTL)
    if vte is None or (vte & 0x3F) == 0x3F:
        return None
    x = dict(regs)
    x[PA_CL_VTE_CNTL] = RUNTIME_VTE
    x[PA_CL_CLIP_CNTL] = regs.get(PA_CL_CLIP_CNTL, 0) & ~DX_CLIP_SPACE_DEF
    return x


def expand_semantic_counts(manifest, runtime_states=False):
    """WSM1 bytes with each vertex record whose slot count is not known (semantic_counts) replaced by one record per
    possible count (clear mask 0xFFFFFFFF << n; 0 for 32). The decompiler reads no cleared slot, so the variant of
    the count the game's shader has is among them. runtime_states: a record of a rect state (runtime_transform) is
    followed by the runtime's form of it (expanded the same way). Returns (bytes, records added)."""
    if manifest_records(manifest) is None:
        return manifest, 0
    out, added = [], 0
    for record in split_manifest(manifest[8:]):
        try:
            r = parse_record(record)
        except (zlib.error, struct.error):
            out.append(record)  # (not a runtime record: passed on as it is)
            continue
        forms = [r[6]]
        t = runtime_transform(r[6]) if runtime_states else None
        if t is not None:
            forms.append(t)
            added += 1
        for regs in forms:
            counts = semantic_counts(regs) if r[0] else None
            if counts is None:
                out.append(record if regs is r[6] else pack_record(r[:6] + [regs, r[7]]))
                continue
            for n in counts:
                x = list(r)
                x[6] = dict(regs)
                x[6][SQ_VTX_SEMANTIC_CLEAR] = (0xFFFFFFFF << n) & 0xFFFFFFFF
                out.append(pack_record(x))
            added += len(counts) - 1
    return manifest[:8] + b"".join(out), added


def translate_manifests(a, P, cache_dir, translated):
    """the corpus's console manifests translated in this pack's mode (programs from the game dump, --game-dir)"""
    if not a.game_dir:
        return [], 0
    m = merged_manifest(a.corpus)
    if m is None:
        return [], 0
    key = hashlib.sha256(b"strict_mul=%d|" % STRICT_MUL[a.strict_mul] + m)
    key.update(sha256_file(a.tool).encode())
    key.update(sha256_file(a.manifest_tool).encode())  # another program search: other programs
    key.update(os.path.abspath(a.game_dir).encode())
    if os.path.exists(P["programs"]):
        key.update(sha256_file(P["programs"]).encode())
    key = key.hexdigest()[:16]
    out = os.path.join(cache_dir, "mtranslate-%s.wgs1" % key)
    if not os.path.exists(out):
        for old in os.listdir(cache_dir):
            if old.startswith("mtranslate-"):
                os.remove(os.path.join(cache_dir, old))
        work = os.path.join(cache_dir, "mwork")
        os.makedirs(work, exist_ok=True)
        mp, pp = os.path.join(work, "merged.wsm1"), os.path.join(work, "programs.wsp1")
        with open(mp, "wb") as f:
            f.write(m)
        r = subprocess.run([sys.executable, a.manifest_tool, "programs", mp, a.game_dir, pp],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if r.returncode or not os.path.exists(pp):  # (a program missing from the dump: the others still go in)
            print("build: manifest programs (%d): %s" % (r.returncode, r.stdout.decode(errors="replace")[-1500:]),
                  file=sys.stderr)
            if not os.path.exists(pp):
                return [], len(split_manifest(m[8:]))
        have = read_programs(P["programs"])  # the Cemu cache's programs: those the dump's loose files do not give
        have.update(read_programs(pp))
        if have:
            write_programs(pp, have)
        env = dict(os.environ, YEXP_STRICT_MUL=a.strict_mul)
        r = subprocess.run([a.tool, "translate", mp, pp, out + ".tmp", "--map", out + ".map"], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode:
            die("manifest translate failed (%d): %s" % (r.returncode, r.stderr.decode(errors="replace")[-2000:]))
        os.replace(out + ".tmp", out)
        shutil.rmtree(work, ignore_errors=True)
    translated.append((m, out + ".map"))
    with open(out, "rb") as f:
        return wgs1_records(f.read()), len(split_manifest(m[8:]))


# ---- build
def run(cmd, **kw):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kw)
    if r.returncode:
        die("%s failed (%d): %s" % (" ".join(cmd), r.returncode, (r.stderr or r.stdout).decode(errors="replace")[-2000:]))
    return r.stdout.decode(errors="replace")


def tool_id(tool):
    out = run([tool, "id"]).strip()
    m = re.fullmatch(r"uamId ([0-9a-f]{16}) (.*)", out)
    if not m:
        die("unexpected '%s id' output: %r" % (tool, out))
    return int(m[1], 16), m[2]


def translate_cemu(a, P, cache_dir, translated):
    if a.no_cemu or not (os.path.exists(P["manifest"]) and os.path.exists(P["programs"])):
        return []
    key = hashlib.sha256(b"strict_mul=%d|semantic-counts 1|runtime-transform 1|" % STRICT_MUL[a.strict_mul])
    for p in (a.tool, P["manifest"], P["programs"]):
        key.update(sha256_file(p).encode())
    gs = P.get("gs")
    gs = gs if gs and os.path.exists(gs) else None  # (gspack) the GS programs, when the corpus has them
    if gs:
        key.update(b"gs|" + sha256_file(gs).encode())
    key = key.hexdigest()[:16]
    out = os.path.join(cache_dir, "translate-%s.wgs1" % key)
    with open(P["manifest"], "rb") as f:
        manifest, added = expand_semantic_counts(f.read(), runtime_states=True)
    if not os.path.exists(out):
        for old in os.listdir(cache_dir):  # only the current translation is kept
            if old.startswith("translate-"):
                os.remove(os.path.join(cache_dir, old))
        mp = out + ".wsm1"
        with open(mp, "wb") as f:
            f.write(manifest)
        env = dict(os.environ, YEXP_STRICT_MUL=a.strict_mul)  # translate.cpp reads it as the runtime does
        r = subprocess.run([a.tool, "translate", mp, P["programs"], out + ".tmp", "--map", out + ".map"] +
                           (["--gs", gs] if gs else []), env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        os.remove(mp)
        for line in r.stdout.decode(errors="replace").splitlines():
            if line.startswith("geometry:"):
                print("cemu " + line)
        if r.returncode:
            die("translate failed (%d): %s" % (r.returncode, r.stderr.decode(errors="replace")[-2000:]))
        os.replace(out + ".tmp", out)
    if added:
        print("cemu: %d more variants (unknown semantic counts, rect states as this runtime draws them)" % added)
    translated.append((manifest, out + ".map"))
    with open(out, "rb") as f:
        return wgs1_records(f.read())


def load_cache(cdir, uam):
    """hash -> (stage, dksh size, raw record) from cdir/records.wdk1 (made if missing); failures from failures.tsv."""
    path = os.path.join(cdir, "records.wdk1")
    recs = {}
    if os.path.exists(path) and os.path.getsize(path) < WDK1_HEADER:  # cut short before its header was whole
        os.remove(path)
    if os.path.exists(path):
        with open(path, "rb") as f:
            d = f.read()
        u, rs, end = wdk1_walk(d)
        if u != uam:
            die("%s: uamId %016x, the tool's is %016x" % (path, u, uam))
        if end != len(d):  # a write cut short: keep the whole records
            with open(path, "r+b") as f:
                f.truncate(end)
        for st, h, n, raw in rs:
            recs.setdefault(h, (st, n, raw))
    else:
        with open(path, "wb") as f:
            f.write(wdk1_header(uam))
    fails = {}
    fpath = os.path.join(cdir, "failures.tsv")
    if os.path.exists(fpath):
        with open(fpath) as f:
            for line in f:
                x = line.rstrip("\n").split("\t", 3)
                if len(x) == 4 and re.fullmatch(r"[0-9a-f]{16}", x[0]):  # a line cut short is skipped
                    fails[int(x[0], 16)] = tuple(x[1:])
    return recs, fails


def compile_missing(a, cdir, uam, todo):
    """todo: [(vertex, hash, raw WGS1 record)] -> appended to the cache; returns the count compiled now."""
    if not todo:
        return 0
    jobs = max(1, min(a.jobs, len(todo)))
    work = os.path.join(cdir, "work")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    parts = [todo[j::jobs] for j in range(jobs)]
    procs = []
    for j, part in enumerate(parts):
        src = os.path.join(work, "part%d.wgs1" % j)
        with open(src, "wb") as f:
            f.write(b"WGS1" + b"".join(rec for _, _, rec in part))
        procs.append(subprocess.Popen([a.tool, "compile", src, src[:-5] + ".wdk1", src[:-5] + ".fail.tsv"],
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE))
    for j, p in enumerate(procs):
        out, err = p.communicate()
        if p.returncode:
            die("compile part %d failed (%d): %s" % (j, p.returncode, err.decode(errors="replace")[-2000:]))
    with open(os.path.join(cdir, "records.wdk1"), "ab") as rf, open(os.path.join(cdir, "failures.tsv"), "a") as ff:
        for j, part in enumerate(parts):
            base = os.path.join(work, "part%d" % j)
            with open(base + ".wdk1", "rb") as f:
                d = f.read()
            u, rs, end = wdk1_walk(d)
            if u != uam or end != len(d) or [h for _, h, _, _ in rs] != [h for _, h, _ in part]:
                die("compile part %d: output does not match its input (uamId %016x, %d records for %d sources)" %
                    (j, u, len(rs), len(part)))
            for (v, h, _), (st, rh, n, raw) in zip(part, rs):
                if st != STAGE_OF_WGS1.get(int(v), STAGE_PS):
                    die("compile part %d: %016x stage %d" % (j, h, st))
            rf.write(b"".join(raw for _, _, _, raw in rs))
            with open(base + ".fail.tsv") as f:
                ff.write(f.read())
    shutil.rmtree(work, ignore_errors=True)
    return len(todo)


def cmd_build(a):
    P = corpus_paths(a.corpus)
    if not os.path.exists(P["sources"]):
        die("no corpus at %s (ingest first)" % a.corpus)
    uam, compiler = tool_id(a.tool)
    cdir = os.path.join(a.cache, "%016x" % uam + ("-" + a.cache_salt if a.cache_salt else ""))
    os.makedirs(cdir, exist_ok=True)
    with open(P["sources"], "rb") as f:
        runs = wgs1_records(f.read())
    translated = []
    cemu = translate_cemu(a, P, a.cache, translated)
    consoles, manifest_variants = translate_manifests(a, P, a.cache, translated)
    asked = load_asked(P["asked"])
    # union, first record of a hash wins; tier of each hash
    union, tier, renamed = {}, {}, {}
    for src, t in ((runs, "run"), (consoles, "run"), (cemu, "cemu")):
        for source in src:
            v, h, rec = canonical(source)
            if h != source[1]:
                renamed[source[1]] = h
            if h not in union:
                union[h] = (v, h, rec)
                tier[h] = t
    for old in [h for h in asked if h in renamed]:  # an earlier build's hash: the same shader under this one's
        e = asked.pop(old)
        n = asked.setdefault(renamed[old], e)
        if n is not e:
            n[1], n[2] = n[1] | e[1], n[2] | e[2]
    for h, (st, hw, rig, _status) in asked.items():
        if h in tier:
            tier[h] = "hw" if hw else ("rig" if rig else tier[h])
    recs, fails = load_cache(cdir, uam)
    todo = [union[h] for h in sorted(union) if h not in recs]
    compiled_now = compile_missing(a, cdir, uam, todo)
    if compiled_now:
        recs, fails = load_cache(cdir, uam)
    order = sorted(union, key=lambda h: (TIERS.index(tier[h]), h))
    budget = int(a.budget_mib * 1048576)
    body, code, chosen, left_out, failed = [], 0, [], [], []
    for h in order:
        st, n, raw = recs[h]
        if n == 0:
            failed.append(h)
            continue
        if left_out or code + aligned(n) > budget:
            left_out.append(h)
            continue
        code += aligned(n)
        body.append(raw)
        chosen.append((h, st, raw))
    flags = STAMP_HAS_STRICT | STRICT_MUL[a.strict_mul]
    pack = wdk1_header(uam) + b"".join(body) + stamp_trailer(len(body), uam, a.stamp, flags)
    os.makedirs(a.out, exist_ok=True)
    ppath = os.path.join(a.out, PACK_NAME)
    with open(ppath + ".tmp", "wb") as f:
        f.write(pack)
    os.replace(ppath + ".tmp", ppath)
    # read back
    u2, rs2, end2 = wdk1_walk(pack)
    st2 = read_stamp(pack, end2)
    if u2 != uam or len(rs2) != len(body) or st2 != (len(body), uam, a.stamp, flags):
        die("read back of %s does not match" % ppath)
    in_pack = {h for h, _, _ in chosen}
    missing = []
    for h in sorted(asked):
        if h in in_pack:
            continue
        why = "no source" if h not in union else ("failed" if h in fails or recs[h][1] == 0 else "budget")
        missing.append({"hash": "%016x" % h, "stage": asked[h][0], "why": why,
                        "asked_on": "hw" if asked[h][1] else "rig"})
    distinct = len({hashlib.sha256(raw[WDK1_RECORD_HEADER:]).digest() for _, _, raw in chosen})
    have_programs = set(read_programs(P["programs"]))
    for manifest, mpath in translated:  # (a manifest translation: its programs came from the game files too)
        with open(mpath) if os.path.exists(mpath) else open(os.devnull) as f:
            done = {int(x.split()[0]) for x in f if int(x.split()[2], 16)}
        have_programs |= {program_of(r) for i, r in enumerate(split_manifest(manifest[8:])) if i in done}
    named, uncovered = program_coverage(translated, in_pack, have_programs)
    man = {
        "coverage": {"programs": named, "covered": named - len(uncovered), "uncovered": len(uncovered)},
        "format": "yexp-pack-manifest 1",
        "stamp": a.stamp,
        "strict_mul": STRICT_NAMES[STRICT_MUL[a.strict_mul]],
        "uam_id": "%016x" % uam,
        "compiler": compiler,
        "pack": {
            "file": PACK_NAME, "bytes": len(pack), "sha256": hashlib.sha256(pack).hexdigest(),
            "shaders": len(body), "vs": sum(st == STAGE_VS for _, st, _ in chosen),
            "ps": sum(st == STAGE_PS for _, st, _ in chosen), "gs": sum(st == STAGE_GS for _, st, _ in chosen),
            "distinct_dksh": distinct,
            "code_kib": code >> 10, "budget_mib": a.budget_mib, "left_out_by_budget": len(left_out),
        },
        "corpus": {
            "sources": len(union), "from_runs": len(runs), "from_cemu": len(cemu),
            "from_console_manifests": len(consoles), "console_manifest_variants": manifest_variants,
            "tiers": {t: sum(1 for h in union if tier[h] == t) for t in TIERS},
            "asked": len(asked), "asked_hw": sum(1 for e in asked.values() if e[1]),
        },
        "failures": [{"hash": "%016x" % h, "stage": {STAGE_VS: "vs", STAGE_GS: "gs"}.get(recs[h][0], "ps"),
                      "where": fails.get(h, ("", "?", ""))[1], "error": fails.get(h, ("", "", "?"))[2]}
                     for h in sorted(failed)],
        "missing_asked": missing,
    }
    mtext = json.dumps(man, indent=1, sort_keys=True) + "\n"
    with open(os.path.join(a.out, "coverage.txt"), "w") as f:
        f.write("# programs of the Cemu cache + console manifests: %d, with a variant in the pack %d; not covered:\n"
                % (named, named - len(uncovered)))
        f.write("".join("%016x %6d  %s\n" % u for u in uncovered))
    print("coverage: %d of %d programs have a variant in the pack; %d not covered (coverage.txt)" %
          (named - len(uncovered), named, len(uncovered)))
    with open(os.path.join(a.out, "manifest.json"), "w") as f:
        f.write(mtext)
    print("pack %s: %d shaders (%d vs, %d ps, %d gs; %d distinct DKSH), %d bytes, code %d KiB of %.0f MiB, sha256 %s" %
          (ppath, len(body), man["pack"]["vs"], man["pack"]["ps"], man["pack"]["gs"], distinct, len(pack), code >> 10, a.budget_mib,
           man["pack"]["sha256"]))
    print("corpus %d sources (runs %d, cemu %d), compiled now %d, failed %d, left out by budget %d, asked %d, "
          "asked missing %d; uamId %016x; stamp %s" % (len(union), len(runs), len(cemu), compiled_now, len(failed),
                                                       len(left_out), len(asked), len(missing), uam, a.stamp))
    return 0


# ---- check / info
def nro_stamp(path):
    with open(path, "rb") as f:
        d = f.read()
    i = d.find(NRO_MARKER)
    if i < 0:
        return None
    j = d.find(b"\0", i)  # the marker ends with the string's NUL
    return d[i + len(NRO_MARKER):j].decode(errors="replace") if j > 0 else None


def pack_summary(path):
    with open(path, "rb") as f:
        d = f.read()
    uam, rs, end = wdk1_walk(d)
    return uam, rs, read_stamp(d, end), end, len(d)


def cmd_check(a):
    ns = nro_stamp(a.nro)
    uam, rs, st, end, size = pack_summary(a.pack)
    with_dksh = sum(1 for r in rs if r[2])
    problems = []
    if ns is None:
        problems.append("NRO has no build stamp (built before the package step)")
    if st is None:
        problems.append("pack has no stamp trailer" + ("" if end == size else " (%d bytes after the records)" % (size - end)))
    else:
        if st[0] != with_dksh:
            problems.append("pack stamp says %d shaders, file holds %d" % (st[0], with_dksh))
        if st[1] != uam:
            problems.append("pack stamp uamId %016x, records %016x" % (st[1], uam))
        if ns is not None and st[2] != ns:
            problems.append("pack made for NRO '%s', this NRO is '%s'" % (st[2], ns))
    smul = STRICT_NAMES[st[3] & 3] if st and st[3] & STAMP_HAS_STRICT else "?"
    print("NRO %s stamp '%s'; pack %s stamp '%s' uamId %016x shaders %d; translated with YEXP_STRICT_MUL=%s "
          "(the run env must match)" % (a.nro, ns, a.pack, st[2] if st else None, uam, with_dksh, smul))
    for p in problems:
        print("MISMATCH: " + p)
    print("check: " + ("ok" if not problems else "MISMATCH"))
    return 1 if problems else 0


def cmd_info(a):
    uam, rs, st, end, size = pack_summary(a.pack)
    print(json.dumps({"uam_id": "%016x" % uam, "records": len(rs), "with_dksh": sum(1 for r in rs if r[2]),
                      "vs": sum(1 for r in rs if r[0] == STAGE_VS), "gs": sum(1 for r in rs if r[0] == STAGE_GS), "stamp": st and {"records": st[0],
                      "uam_id": "%016x" % st[1], "stamp": st[2], "flags": st[3]}, "bytes": size, "records_end": end,
                      "code_kib": sum(aligned(r[2]) for r in rs) >> 10}, sort_keys=True))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("ingest")
    s.add_argument("--corpus", required=True)
    s.add_argument("--game-text", action="append", default=[], help="only console run folders whose yexp.log's game "
                   "dir line names this text (repeatable); folders without a yexp.log are always taken")
    s.add_argument("--purge-other", action="store_true", help="with --game-text: remove what another title's files "
                   "brought into the corpus earlier")
    s.add_argument("paths", nargs="+")
    s = sub.add_parser("build")
    s.add_argument("--corpus", required=True)
    s.add_argument("--cache", required=True)
    s.add_argument("--tool", required=True)
    s.add_argument("--stamp", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--budget-mib", type=float, default=112.0)
    s.add_argument("--jobs", type=int, default=4)
    s.add_argument("--no-cemu", action="store_true")
    s.add_argument("--game-dir", default="", help="the game dump (content/): translates the ingested console shader "
                   "manifests (yexp-manifest.txt / .bin) in this pack's mode")
    s.add_argument("--manifest-tool", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "switch",
                                                           "shader_manifest.py"))
    s.add_argument("--strict-mul", default="off", choices=sorted(STRICT_MUL),
                   help="YEXP_STRICT_MUL of the translations (the run env must use the same; recorded in the stamp)")
    s.add_argument("--cache-salt", default="", help="part of the cache key besides the uamId (pack_remote.sh: "
                   "a hash of uam's and glsl_to_deko's sources, in case a change forgot to bump the compiler name)")
    s = sub.add_parser("check")
    s.add_argument("nro")
    s.add_argument("pack")
    s = sub.add_parser("info")
    s.add_argument("pack")
    a = ap.parse_args(argv)
    if a.cmd == "ingest" and a.purge_other and not a.game_text:
        die("--purge-other needs --game-text")
    return {"ingest": cmd_ingest, "build": cmd_build, "check": cmd_check, "info": cmd_info}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
