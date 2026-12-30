#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpshaderall) MPL-2.0: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
"""Translation records made on a computer: the console then skips the Latte decompiler for every variant they hold.

Why: with a whole DKSH pack a first-visit variant still costs a decompiler run on the render thread (5-10 ms on the
Erista; the 75-243 ms spikes of a p6 play session were 11-19 of them in a window, all with their DKSH in the pack).
A record (runtime gfx/deko/shaders_dk.cpp cache_dk_translation, file WDT1) holds the decompiler's outputs for one
variant key; the console loads them at start (YEXP_DK_TRANS_SEED copies a file into a new cache dir).

  yexp_transpack.py gather --out M.wsm1 [--expand-cemu CEMU.wsm1] [--game-text TEXT]... PATH...
      every WSM1 manifest (.wsm1 / .bin), console text manifest (yexp-manifest.txt) under PATH (files or folders)
      merged, each distinct record once, in a stable order (by bytes). A yexp-manifest.txt is taken only when the
      yexp.log beside it names a TEXT in its "game dir in effect" line (none given: all; another title's runs
      share the log folders). --expand-cemu: a Cemu-derived manifest, each record also with every possible
      semantic-slot count and the runtime's rect states (yexp_pack.expand_semantic_counts), with SQ_CONFIG as the
      runtime writes it (runtime_sq_config: else no Cemu state has a console key).
  yexp_transpack.py build --tool DKSH_CACHE --manifest M.wsm1 --programs P.wsp1 [--programs ...] --out OUT.wdt1
                    [--pack WDK1] [--gl MISSING.wgs1] [--check WDT1] [--map FILE] [--strict-mul vs]
      dksh_cache transrec with the package's YEXP_STRICT_MUL (the key and the GLSL depend on it); several programs
      files are united first (first wins).
  yexp_transpack.py merge --out OUT.wdt1 IN.wdt1...
      the records of several WDT1 files, each key once (the first file's record wins), version checked.
  yexp_transpack.py pack-append --pack PACK --add WDK1... --out OUT
      a package's DKSH pack with the records of other WDK1 files appended (each GLSL hash once, failed records not
      taken), its stamp trailer kept (same stamp, uamId and flags; the record count updated): the NRO still takes it
      as its own. Refused when a file's uamId is not the pack's.
  yexp_transpack.py package --tool DKSH_CACHE --pack PACK --out OUT.bin [--strict-mul vs] [--canon 0|1]
                    [--game-text TEXT]... [--game-dir GAME --manifest-tool shader_manifest.py]
                    [--cemu-manifest M --cemu-programs P [--cemu-gs G]] [--cache DIR] PATH...
      (base/transstd) the package step: the records file for THIS package (its NRO's decompiler = the tool built
      from the same tree; its pack): gather PATH... (console / rig manifests, title-filtered) + the Cemu states
      expanded, the programs from the game dump (shader_manifest.py programs) + the Cemu programs, then transrec with
      the package's YEXP_STRICT_MUL and YEXP_DK_CANON_FETCH (the NRO's default). Cached under --cache by the sha256 of
      the tool, the states, the programs, the pack and the modes. Prints "package: records=N sha256=H canon=C".
      (gspack) --cemu-gs: the Cemu cache's geometry shaders (WGP1, corpus cemu/cemu_gs.bin) for transrec --gs: the
      states drawn in GS mode also give the ES (stage 3) and GS (stage 2) records of the runtime's YEXP_GS=1.
  yexp_transpack.py pkgmeta [--canon C] FILE
      (base/transstd) the package's lines for PACKAGE.txt / PKGMETA: dktrans_records=N, dktrans_canon=C,
      dktrans_sha256=H; dktrans_records=0 when FILE is missing or not WDT1 of this version.
  yexp_transpack.py info WDT1
      records, vertex / pixel, programs, bytes, and the distinct decompiler outputs (the record without its key, the
      unset texture-list tail zeroed): how many keys map onto one output.

Everything this tool reads or writes is game-derived (manifests: register states; programs; records): your own machines and
console only, never a repository or a release.
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import yexp_pack as yp  # noqa: E402

TRANS_MAGIC = b"WDT1"
TRANS_VERSION = 5  # runtime shaders_dk.cpp kTransVersion
TEX_UNITS = 18  # LATTE_NUM_MAX_TEX_UNITS
REC_PS, REC_VS, REC_GS, REC_ES = 0, 1, 2, 3  # the record stage byte (runtime yexp/yexp_gs.h RecordStage)
HEAD = 1 + 8 + 8 + 4 + 4 + 8  # vertex, key, base, units, exports, GLSL hash (the loader's minimum)


def die(msg):
    print("yexp_transpack: " + msg, file=sys.stderr)
    sys.exit(2)


# ---- WDT1: "WDT1", u32 version, then {u32 size, payload}; payload: u8 vertex, u64 key, u64 base, u32 units, ...
def trans_records(d):
    """[(key, payload)] in file order; ValueError when it is not WDT1 of this version. A cut tail ends the list."""
    if len(d) < 8 or d[:4] != TRANS_MAGIC:
        raise ValueError("not WDT1")
    version = struct.unpack_from("<I", d, 4)[0]
    if version != TRANS_VERSION:
        raise ValueError("WDT1 version %d, not %d" % (version, TRANS_VERSION))
    out, at = [], 8
    while at + 4 <= len(d):
        n = struct.unpack_from("<I", d, at)[0]
        if n < HEAD or at + 4 + n > len(d):
            break
        p = d[at + 4:at + 4 + n]
        out.append((struct.unpack_from("<Q", p, 1)[0], p))
        at += 4 + n
    return out


def trans_file(records):
    return TRANS_MAGIC + struct.pack("<I", TRANS_VERSION) + b"".join(struct.pack("<I", len(p)) + p for _, p in records)


def merge_records(lists):
    """each key once, the first list's record winning, in first-seen order"""
    seen, out = set(), []
    for recs in lists:
        for k, p in recs:
            if k not in seen:
                seen.add(k)
                out.append((k, p))
    return out


def output_of(payload):
    """a record without its key, the texture-list entries past the count zeroed (the console leaves them unset)"""
    x = bytearray(payload)
    if len(x) >= 39 + 4 * TEX_UNITS:
        count = x[38]
        for t in range(count, TEX_UNITS):
            x[39 + t] = 0
            x[39 + TEX_UNITS + 2 * t] = x[39 + TEX_UNITS + 2 * t + 1] = 0
    x[1:9] = b"\0" * 8
    return bytes(x)


def info(records):
    # payload byte 0: 0 pixel, 1 vertex, (swhd-base) YEXP_GS 2 geometry, 3 vertex as a GS's ES (runtime yexp/yexp_gs.h)
    vs = sum(1 for _, p in records if p[0] in (REC_VS, REC_ES))
    gs = sum(1 for _, p in records if p[0] == REC_GS)
    outputs = {output_of(p) for _, p in records}
    bases = {p[9:17] for _, p in records}
    glsl = {p[25:33] for _, p in records}
    es = sum(1 for _, p in records if p[0] == REC_ES)
    return {"records": len(records), "vs": vs, "gs": gs, "es": es, "ps": len(records) - vs - gs, "programs": len(bases), "glsl": len(glsl),
            "outputs": len(outputs), "bytes": len(trans_file(records))}


# ---- gather
SQ_CONFIG = 0x2300
DX9_CONSTS = 0x4
# runtime gx2_state.cpp GX2SetShaderModeEx / gx2_core.cpp set_default_state: ALU_INST_PREFER_VECTOR, PS_PRIO 3, VS_PRIO 2,
# GS_PRIO 1, ES_PRIO 0, DX9_CONSTS for the uniform-register mode
RUNTIME_SQ_CONFIG = 0x1B000008


def runtime_sq_config(record):
    """a Cemu-derived record with SQ_CONFIG as this runtime writes it: Cemu keeps only DX9_CONSTS (0 / 4), the runtime
    0x1B000008 | DX9_CONSTS. The decompiler's output is the same; the variant key (gather_state's SQ_CONFIG word) is
    not, so without this no Cemu state had a console key (yexpshaderall: 0 of 730 HW keys, 99.7 % of their outputs)."""
    r = yp.parse_record(record)
    regs = r[6]
    want = RUNTIME_SQ_CONFIG | (regs.get(SQ_CONFIG, 0) & DX9_CONSTS)
    if regs.get(SQ_CONFIG, 0) == want:
        return record
    regs[SQ_CONFIG] = want
    return yp.pack_record(r)


def manifest_paths(paths):
    out = []
    for p in paths:
        if os.path.isdir(p):
            for root, dirs, files in os.walk(p):
                dirs.sort()
                for f in sorted(files):
                    if f == "yexp-manifest.txt" or f.endswith(".wsm1") or f == "shader_manifest.bin":
                        out.append(os.path.join(root, f))
        else:
            out.append(p)
    return out


def log_game_ok(path, texts):
    """a text manifest's run folder belongs to the title: its yexp.log names one of texts in the game-dir line"""
    if not texts:
        return True
    log = os.path.join(os.path.dirname(path), "yexp.log")
    try:
        with open(log, "rb") as f:
            for line in f:
                if b"game dir in effect" in line:
                    return any(t.encode() in line for t in texts)
    except OSError:
        return False
    return False


def gather(paths, game_text=(), expand_cemu=None):
    """(WSM1 bytes of every distinct record, stats dict)"""
    recs, files, skipped, bad = set(), 0, 0, 0
    for path in manifest_paths(paths):
        with open(path, "rb") as f:
            d = f.read()
        if d.startswith(yp.MTEXT_MAGIC):
            if not log_game_ok(path, game_text):
                skipped += 1
                continue
            try:
                d = yp.manifest_from_text(d)
            except ValueError:
                bad += 1
                continue
        elif not yp.title_ok(path, game_text):  # (base/transstd review) a binary manifest in another title's run folder
            skipped += 1
            continue
        body = yp.manifest_records(d)
        if body is None:
            bad += 1
            continue
        files += 1
        recs.update(yp.split_manifest(d[8:]))
    added = 0
    if expand_cemu:
        with open(expand_cemu, "rb") as f:
            m, added = yp.expand_semantic_counts(f.read(), runtime_states=True)
        recs.update(runtime_sq_config(r) for r in yp.split_manifest(m[8:]))
    data = b"WSM1" + struct.pack("<I", yp.WSM1_VERSION) + b"".join(sorted(recs))
    return data, {"files": files, "other_title": skipped, "unreadable": bad, "records": len(recs), "cemu_expanded": added}


def cmd_gather(a):
    data, st = gather(a.paths, a.game_text, a.expand_cemu)
    with open(a.out, "wb") as f:
        f.write(data)
    print("gather: %(files)d manifests (%(other_title)d of another title, %(unreadable)d unreadable), "
          "%(records)d distinct records (Cemu expansion +%(cemu_expanded)d)" % st + " -> " + a.out)


def cmd_build(a):
    progs = {}
    for p in a.programs:
        for k, v in yp.read_programs(p).items():
            progs.setdefault(k, v)
    with tempfile.TemporaryDirectory() as tmp:
        pp = os.path.join(tmp, "programs.wsp1")
        yp.write_programs(pp, progs)
        cmd = [a.tool, "transrec", a.out, pp, a.manifest]
        for flag, v in (("--pack", a.pack), ("--gl", a.gl), ("--check", a.check), ("--map", a.map)):
            if v:
                cmd += [flag, v]
        env = dict(os.environ, YEXP_STRICT_MUL=a.strict_mul)
        r = subprocess.run(cmd, env=env)
    if r.returncode not in (0, 2):
        die("transrec failed (%d)" % r.returncode)
    with open(a.out, "rb") as f:
        st = info(trans_records(f.read()))
    print("build: %(records)d records (%(vs)d vs, %(ps)d ps) of %(programs)d programs, %(outputs)d distinct outputs, "
          "%(bytes)d bytes" % st)
    return r.returncode


def cmd_merge(a):
    lists = []
    for p in a.inputs:
        with open(p, "rb") as f:
            try:
                lists.append(trans_records(f.read()))
            except ValueError as e:
                die("%s: %s" % (p, e))
    out = merge_records(lists)
    with open(a.out, "wb") as f:
        f.write(trans_file(out))
    print("merge: %s -> %d records (%s) -> %s" % (" + ".join(str(len(x)) for x in lists), len(out),
                                                    "%d bytes" % len(trans_file(out)), a.out))


def pack_append(pack, adds):
    """(new pack bytes, appended count): adds = [WDK1 bytes]"""
    uam, recs, end = yp.wdk1_walk(pack)
    st = yp.read_stamp(pack, end)
    if st is None:
        raise ValueError("the pack has no stamp trailer")
    count, suam, stamp, flags = st
    if suam != uam or count != len(recs):
        raise ValueError("the pack's trailer does not match its records")
    have = {(r[0], r[1]) for r in recs}
    body = [r[3] for r in recs]
    added = 0
    for d in adds:
        auam, arecs, _ = yp.wdk1_walk(d)
        if auam != uam:
            raise ValueError("uamId %016x is not the pack's %016x" % (auam, uam))
        for stage, h, n, raw in arecs:
            if n == 0 or (stage, h) in have:
                continue
            have.add((stage, h))
            body.append(raw)
            added += 1
    return yp.wdk1_header(uam) + b"".join(body) + yp.stamp_trailer(len(body), uam, stamp, flags), added


def cmd_pack_append(a):
    with open(a.pack, "rb") as f:
        pack = f.read()
    adds = []
    for p in a.add:
        with open(p, "rb") as f:
            adds.append(f.read())
    try:
        out, added = pack_append(pack, adds)
    except ValueError as e:
        die(str(e))
    with open(a.out, "wb") as f:
        f.write(out)
    print("pack-append: +%d records -> %s (%d bytes)" % (added, a.out, len(out)))


def union_manifests(datas):
    """one WSM1 of every distinct record of several WSM1 files (stable order: by bytes)"""
    recs = set()
    for d in datas:
        if yp.manifest_records(d) is not None:
            recs.update(yp.split_manifest(d[8:]))
    return b"WSM1" + struct.pack("<I", yp.WSM1_VERSION) + b"".join(sorted(recs))


def package_key(tool, states, programs, pack, strict_mul, canon, gs=None):
    h = hashlib.sha256(b"yexp-transpack package 1|strict_mul=%s|canon=%d|" % (strict_mul.encode(), canon))
    for path in (tool, pack):
        h.update(yp.sha256_file(path).encode())
    if gs:  # (gspack) the GS programs (absent: the key of before)
        h.update(b"gs|" + yp.sha256_file(gs).encode())
    h.update(hashlib.sha256(states).digest())
    h.update(hashlib.sha256(programs).digest())
    return h.hexdigest()


def cmd_package(a):
    seen, st = gather(a.paths, a.game_text)
    print("package: %(files)d manifests (%(other_title)d of another title, %(unreadable)d unreadable), "
          "%(records)d distinct states" % st)
    datas = [seen]
    if a.cemu_manifest:
        cemu, cst = gather([], (), a.cemu_manifest)
        print("package: Cemu states %d (expanded +%d)" % (cst["records"], cst["cemu_expanded"]))
        datas.append(cemu)
    every = union_manifests(datas)
    with tempfile.TemporaryDirectory() as tmp:
        mp = os.path.join(tmp, "every.wsm1")
        with open(mp, "wb") as f:
            f.write(every)
        progs = {}
        if a.game_dir:  # the programs of the console states, from the game dump
            sp, pp = os.path.join(tmp, "seen.wsm1"), os.path.join(tmp, "seen.wsp1")
            with open(sp, "wb") as f:
                f.write(seen)
            r = subprocess.run([sys.executable, a.manifest_tool, "programs", sp, a.game_dir, pp])
            if r.returncode != 0 or not os.path.exists(pp):
                die("programs from the game dump failed (%d)" % r.returncode)
            progs.update(yp.read_programs(pp))
        if a.cemu_programs:
            for k, v in yp.read_programs(a.cemu_programs).items():
                progs.setdefault(k, v)
        if not progs:
            die("no programs (--game-dir / --cemu-programs)")
        pp = os.path.join(tmp, "all.wsp1")
        yp.write_programs(pp, progs)
        with open(pp, "rb") as f:
            pbytes = f.read()
        gs = a.cemu_gs if a.cemu_gs and os.path.exists(a.cemu_gs) else None
        key = package_key(a.tool, every, pbytes, a.pack, a.strict_mul, a.canon, gs)
        cached = os.path.join(a.cache, key + ".wdt1") if a.cache else None
        if cached and os.path.exists(cached):
            print("package: cached " + cached)
        else:
            out = os.path.join(tmp, "out.wdt1")
            env = dict(os.environ, YEXP_STRICT_MUL=a.strict_mul, YEXP_DK_CANON_FETCH=str(a.canon))
            r = subprocess.run([a.tool, "transrec", out, pp, mp, "--pack", a.pack,
                                "--gl", os.path.join(tmp, "missing.wgs1")] + (["--gs", gs] if gs else []), env=env)
            # (2 = two variants of one key gave other outputs: a key that misses state; such records could draw a
            # wrong picture, so the package gets none)
            if r.returncode != 0 or not os.path.exists(out):
                die("transrec failed (%d%s)" % (r.returncode, ": KEY COLLISION" if r.returncode == 2 else ""))
            if cached:
                os.makedirs(a.cache, exist_ok=True)
                shutil.copyfile(out, cached + ".tmp")
                os.replace(cached + ".tmp", cached)
            else:
                cached = os.path.join(tmp, "keep.wdt1")
                os.replace(out, cached)
        with open(cached, "rb") as f:
            d = f.read()
        try:
            info_ = info(trans_records(d))
        except ValueError as e:
            die("records: %s" % e)
        with open(a.out + ".tmp", "wb") as f:
            f.write(d)
        os.replace(a.out + ".tmp", a.out)
    print("package: records=%d sha256=%s canon=%d strict_mul=%s vs=%d ps=%d gs=%d es=%d programs=%d bytes=%d -> %s" % (
        info_["records"], hashlib.sha256(d).hexdigest(), a.canon, a.strict_mul, info_["vs"], info_["ps"], info_["gs"],
        info_["es"], info_["programs"], len(d), a.out))
    return 0


def pkgmeta_lines(path, canon):
    try:
        with open(path, "rb") as f:
            d = f.read()
        n = len(trans_records(d))
    except (OSError, ValueError):
        return ["dktrans_records=0"]
    return ["dktrans_records=%d" % n, "dktrans_canon=%d" % canon, "dktrans_sha256=" + hashlib.sha256(d).hexdigest()]


def cmd_pkgmeta(a):
    print("\n".join(pkgmeta_lines(a.file, a.canon)))
    return 0


def cmd_info(a):
    with open(a.file, "rb") as f:
        st = info(trans_records(f.read()))
    print(" ".join("%s=%d" % kv for kv in st.items()))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("gather")
    s.add_argument("--out", required=True)
    s.add_argument("--game-text", action="append", default=[])
    s.add_argument("--expand-cemu")
    s.add_argument("paths", nargs="*")
    s = sub.add_parser("build")
    s.add_argument("--tool", required=True)
    s.add_argument("--manifest", required=True)
    s.add_argument("--programs", action="append", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--pack")
    s.add_argument("--gl")
    s.add_argument("--check")
    s.add_argument("--map")
    s.add_argument("--strict-mul", default="vs", choices=sorted(yp.STRICT_MUL))
    s = sub.add_parser("merge")
    s.add_argument("--out", required=True)
    s.add_argument("inputs", nargs="+")
    s = sub.add_parser("pack-append")
    s.add_argument("--pack", required=True)
    s.add_argument("--add", action="append", required=True)
    s.add_argument("--out", required=True)
    s = sub.add_parser("package")
    s.add_argument("--tool", required=True)
    s.add_argument("--pack", required=True)
    s.add_argument("--out", required=True)
    s.add_argument("--strict-mul", default="vs", choices=sorted(yp.STRICT_MUL))
    s.add_argument("--canon", type=int, default=0, choices=(0, 1))
    s.add_argument("--game-text", action="append", default=[])
    s.add_argument("--game-dir", default="")
    s.add_argument("--manifest-tool", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "switch",
                                                           "shader_manifest.py"))
    s.add_argument("--cemu-manifest", default="")
    s.add_argument("--cemu-programs", default="")
    s.add_argument("--cemu-gs", default="")
    s.add_argument("--cache", default="")
    s.add_argument("paths", nargs="*")
    s = sub.add_parser("pkgmeta")
    s.add_argument("--canon", type=int, default=0, choices=(0, 1))
    s.add_argument("file")
    s = sub.add_parser("info")
    s.add_argument("file")
    a = ap.parse_args(argv)
    return {"gather": cmd_gather, "build": cmd_build, "merge": cmd_merge, "pack-append": cmd_pack_append,
            "package": cmd_package, "pkgmeta": cmd_pkgmeta, "info": cmd_info}[a.cmd](a) or 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
