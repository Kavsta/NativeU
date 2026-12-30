#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0. Unit tests of tools/swhdbase/yexp_pack.py with synthetic shaders and a fake
# dksh_cache (no game data). Usage: python3 tools/swhdbase/test_yexp_pack.py [-v]
#   YEXP_PACK_UNDER_TEST=<path>: test another copy of yexp_pack.py (the mutation check).
import hashlib
import importlib.util
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import textwrap
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
UNDER_TEST = os.environ.get("YEXP_PACK_UNDER_TEST", os.path.join(HERE, "yexp_pack.py"))
spec = importlib.util.spec_from_file_location("yexp_pack", UNDER_TEST)
yp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(yp)

FAKE_UAM = 0x0123456789ABCDEF
FAKE_TOOL = textwrap.dedent('''\
    #!/usr/bin/env python3
    # fake dksh_cache: id / compile / translate, same file formats as the real tool
    import hashlib, os, struct, sys, zlib
    a = sys.argv[1:]
    def log(s):
        with open(os.environ["FAKE_LOG"], "a") as f:
            f.write(s + "\\n")
    if a == ["id"]:
        print("uamId %016x fake uam | glsl_to_deko 2" % int(os.environ.get("FAKE_UAM", "%d" % 0x0123456789ABCDEF)))
    elif a[0] == "compile":
        d = open(a[1], "rb").read(); i = 4; out = bytearray(b"WDK1" + struct.pack("<IQ", 1, int(os.environ.get("FAKE_UAM", "%d" % 0x0123456789ABCDEF))))
        fails = []; n = 0
        while i < len(d):
            v = d[i + 1]; h, packed, size = struct.unpack_from("<QII", d, i + 2)
            g = zlib.decompress(d[i + 18:i + 18 + packed]); i += 18 + packed; n += 1
            dk = b"" if b"FAILME" in g else b"DKSH" + hashlib.sha256(g).digest() * (1 + len(g) % 3)
            if b"BIG" in g: dk = dk * 20
            if not dk: fails.append("%016x\\t%s\\tuam\\terror: synthetic failure" % (h, "vs" if v else "ps"))
            out += bytes([0 if v else 4]) + struct.pack("<Q", h) + b"\\xff" * 128 + bytes([1, 1, 0xff, 0xff]) + struct.pack("<I", len(dk)) + dk
        open(a[2], "wb").write(out); open(a[3], "w").write("".join(x + "\\n" for x in fails))
        log("compile %d" % n)
    elif a[0] == "translate":
        d = open(a[1], "rb").read(); mode = {"1": "all"}.get(os.environ.get("YEXP_STRICT_MUL", "off"), os.environ.get("YEXP_STRICT_MUL", "off"))
        if d[:4] == b"WSM1":  # (synthetic manifests: each record's data is a GLSL text; the mode is appended)
            out = b"WGS1"; i = 8
            while i < len(d):
                packed = struct.unpack_from("<I", d, i + 1)[0]; g = d[i + 9:i + 9 + packed] + mode.encode(); i += 9 + packed
                v = g.startswith(b"VS")
                h = int(os.environ["FAKE_HASHER"] and __import__("subprocess").check_output([os.environ["FAKE_HASHER"], "1" if v else "0"], input=g).decode(), 16)
                z = zlib.compress(g); out += bytes([1, v]) + struct.pack("<QII", h, len(z), len(g)) + z
            open(a[3], "wb").write(out); log("mtranslate " + mode)
        else:
            open(a[3], "wb").write(d); log("translate " + mode + (" gs=" + open(a[a.index("--gs") + 1], "rb").read().decode() if "--gs" in a else ""))
    else:
        sys.exit(3)
''')


FAKE_HASHER = textwrap.dedent('''\
    #!/usr/bin/env python3
    import sys
    sys.path.insert(0, %r)
    import yexp_pack
    print("%%016x" %% yexp_pack.glsl_hash(sys.stdin.buffer.read(), sys.argv[1] == "1"))
''') % os.path.dirname(os.path.abspath(yp.__file__))

FAKE_MANIFEST_TOOL = textwrap.dedent('''\
    import os, sys
    a = sys.argv[1:]
    assert a[0] == "programs" and os.path.isdir(a[2]), a
    open(a[3], "wb").write(b"WSP1")
    with open(os.environ["FAKE_LOG"], "a") as f:
        f.write("programs\\n")
''')


def wsm1(texts, tail=b""):
    return b"WSM1" + struct.pack("<I", 1) + b"".join(b"\x01" + struct.pack("<II", len(t), len(t)) + t for t in texts) + tail


def src(text, vertex=True):
    g = text.encode()
    return vertex, yp.glsl_hash(g, vertex), g


def text_export(sources, end=True):
    out = b"//@@ yexp-glsl 1\n"
    for v, h, g in sources:
        out += b"//@@ %s %016x %d\n" % (b"vs" if v else b"ps", h, len(g)) + g + b"\n"
    if end:
        out += b"//@@ end %d\n" % len(sources)
    return out


def wgs1(sources):
    return b"WGS1" + b"".join(yp.wgs1_record(v, h, g) for v, h, g in sources)


class PackTest(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.mkdtemp(prefix="yexp_pack_test.")
        self.tool = os.path.join(self.t, "fake_dksh_cache")
        with open(self.tool, "w") as f:
            f.write(FAKE_TOOL)
        os.chmod(self.tool, os.stat(self.tool).st_mode | stat.S_IEXEC)
        self.log = os.path.join(self.t, "tool.log")
        os.environ["FAKE_LOG"] = self.log
        os.environ.pop("FAKE_UAM", None)
        os.environ["FAKE_HASHER"] = ""
        self.corpus = os.path.join(self.t, "corpus")
        self.cache = os.path.join(self.t, "cache")
        self.rig = os.path.join(self.t, "runs", "r1")
        self.hw = os.path.join(self.t, "hwlogs", "run2")
        os.makedirs(self.rig)
        os.makedirs(self.hw)
        self.A = src("void main() { a; }")
        self.B = src("void main() { b; }", False)
        self.C = src("void main() { c; }")
        self.F = src("void main() { FAILME; }")
        self.D = src("void main() { d; }", False)
        with open(os.path.join(self.rig, "shadercache_gl.bin"), "wb") as f:
            f.write(wgs1([self.A, self.B]))
        with open(os.path.join(self.rig, "yexp.log"), "w") as f:
            f.write("x [dk-want] vs %016x pack\n" % self.A[1])
        with open(os.path.join(self.hw, "yexp-glsl.txt"), "wb") as f:
            f.write(text_export([self.C, self.F, self.A]))
        with open(os.path.join(self.hw, "yexp.log"), "w") as f:
            f.write("[dk-want] vs %016x queued\n[dk-want] vs %016x compiled\n[dk-want] ps %016x queued\n"
                    "[dk-want] ps %016x queued\n" % (self.C[1], self.F[1], 0xDEAD, self.B[1]))

    def tearDown(self):
        shutil.rmtree(self.t)

    def ingest(self, *paths):
        return yp.main(["ingest", "--corpus", self.corpus] + list(paths))

    def build(self, out="out", *extra):
        o = os.path.join(self.t, out)
        rc = yp.main(["build", "--corpus", self.corpus, "--cache", self.cache, "--tool", self.tool, "--stamp",
                      "abc1234", "--out", o, "--jobs", "2"] + list(extra))
        self.assertEqual(rc, 0)
        with open(os.path.join(o, yp.PACK_NAME), "rb") as f:
            pack = f.read()
        with open(os.path.join(o, "manifest.json")) as f:
            return pack, json.load(f)

    def compiled_counts(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as f:
            return [int(x.split()[1]) for x in f if x.startswith("compile")]

    def test_ingest_union_and_skip(self):
        self.assertEqual(self.ingest(self.rig, self.hw), 0)
        with open(os.path.join(self.corpus, "sources.wgs1"), "rb") as f:
            hs = [h for _, h, _ in yp.wgs1_records(f.read())]
        self.assertEqual(sorted(hs), sorted([self.A[1], self.B[1], self.C[1], self.F[1]]))
        asked = yp.load_asked(os.path.join(self.corpus, "asked.tsv"))
        self.assertEqual(asked[self.A[1]][1:3], [0, 1])  # rig only
        self.assertEqual(asked[self.C[1]][1:3], [1, 0])  # hw only
        self.assertEqual(asked[self.B[1]][1:3], [1, 0])
        self.assertEqual(asked[self.C[1]][3], "queued")
        size = os.path.getsize(os.path.join(self.corpus, "sources.wgs1"))
        self.assertEqual(self.ingest(self.rig, self.hw), 0)  # same files: nothing new
        self.assertEqual(os.path.getsize(os.path.join(self.corpus, "sources.wgs1")), size)

    def test_ingest_drops_bad_hash(self):
        v, h, g = self.D
        with open(os.path.join(self.hw, "yexp-glsl-2.txt"), "wb") as f:
            f.write(text_export([(v, h ^ 1, g), self.D]))
        self.assertEqual(self.ingest(self.hw), yp.EXIT_DROPPED)
        with open(os.path.join(self.corpus, "sources.wgs1"), "rb") as f:
            hs = {h for _, h, _ in yp.wgs1_records(f.read())}
        self.assertNotIn(h ^ 1, hs)
        self.assertIn(h, hs)

    def test_text_cut_short_keeps_whole_sources(self):
        t = text_export([self.C, self.D], end=False)
        self.assertEqual([x[1] for x in yp.read_text_export(t[:-5])], [self.C[1]])
        self.assertEqual([x[1] for x in yp.read_text_export(t)], [self.C[1], self.D[1]])

    def test_build_pack_order_stamp_manifest(self):
        self.ingest(self.rig, self.hw)
        pack, man = self.build()
        uam, rs, end = yp.wdk1_walk(pack)
        self.assertEqual(uam, FAKE_UAM)
        # tiers: hw-asked (B ps, C vs; by hash), rig-asked (A), others; the failure is left out
        hw_sorted = sorted([self.B[1], self.C[1]])
        self.assertEqual([r[1] for r in rs], hw_sorted + [self.A[1]])
        self.assertEqual([r[0] for r in rs if r[1] == self.B[1]], [4])
        self.assertEqual(yp.read_stamp(pack, end), (3, FAKE_UAM, "abc1234", 0x100))
        self.assertEqual(man["strict_mul"], "off")
        self.assertEqual(len(pack) - end, yp.STAMP_SIZE)
        self.assertEqual(man["pack"]["shaders"], 3)
        self.assertEqual((man["pack"]["vs"], man["pack"]["ps"]), (2, 1))
        self.assertEqual(man["pack"]["sha256"], hashlib.sha256(pack).hexdigest())
        self.assertEqual(man["uam_id"], "%016x" % FAKE_UAM)
        self.assertEqual([f["hash"] for f in man["failures"]], ["%016x" % self.F[1]])
        self.assertEqual(man["failures"][0]["where"], "uam")
        miss = {m["hash"]: m["why"] for m in man["missing_asked"]}
        self.assertEqual(miss, {"%016x" % self.F[1]: "failed", "%016x" % 0xDEAD: "no source"})
        self.assertEqual(man["corpus"]["tiers"], {"hw": 3, "rig": 1, "run": 0, "cemu": 0})

    def test_incremental_and_deterministic(self):
        self.ingest(self.rig, self.hw)
        p1, _ = self.build("o1")
        self.assertEqual(sum(self.compiled_counts()), 4)
        p2, m2 = self.build("o2")
        self.assertEqual(sum(self.compiled_counts()), 4)  # nothing compiled again
        self.assertEqual(p1, p2)
        with open(os.path.join(self.hw, "yexp-glsl-2.txt"), "wb") as f:
            f.write(text_export([self.D]))
        self.ingest(self.hw)
        p3, m3 = self.build("o3")
        self.assertEqual(self.compiled_counts()[-1], 1)  # only the new source
        self.assertEqual(m3["pack"]["shaders"], 4)
        shutil.rmtree(self.cache)  # a fresh cache gives the same bytes
        p4, _ = self.build("o4")
        self.assertEqual(p3, p4)

    def test_cache_keyed_by_uam(self):
        self.ingest(self.rig, self.hw)
        self.build("o1")
        os.environ["FAKE_UAM"] = "%d" % 0x1111
        p, man = self.build("o2")
        self.assertEqual(sum(self.compiled_counts()), 8)  # another compiler: everything again
        self.assertEqual(yp.wdk1_walk(p)[0], 0x1111)
        self.assertEqual(man["uam_id"], "%016x" % 0x1111)

    def test_cache_cut_short_is_repaired(self):
        self.ingest(self.rig, self.hw)
        p1, _ = self.build("o1")
        rec = os.path.join(self.cache, "%016x" % FAKE_UAM, "records.wdk1")
        with open(rec, "r+b") as f:
            f.truncate(os.path.getsize(rec) - 7)
        p2, m2 = self.build("o2")
        self.assertEqual(p1, p2)
        self.assertEqual(self.compiled_counts()[-1], 1)

    def test_budget_cuts_tail_in_order(self):
        big = src("void main() { BIG; }")
        with open(os.path.join(self.rig, "yexp-glsl.txt"), "wb") as f:
            f.write(text_export([big]))
        self.ingest(self.rig, self.hw)
        full, mf = self.build("o1")
        _, rs, _ = yp.wdk1_walk(full)
        first3 = sum(yp.aligned(r[2]) for r in rs[:3])
        p, m = self.build("o2", "--budget-mib", "%.10f" % ((first3 + 1) / 1048576))
        self.assertEqual(m["pack"]["shaders"], 3)
        self.assertEqual(m["pack"]["left_out_by_budget"], mf["pack"]["shaders"] - 3)
        self.assertEqual([r[1] for r in yp.wdk1_walk(p)[1]], [r[1] for r in rs[:3]])

    def test_cemu_translated_once_and_last_tier(self):
        cemu = os.path.join(self.corpus, "cemu")
        os.makedirs(cemu)
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(wgs1([self.D, self.A]))
        with open(os.path.join(cemu, "cemu_programs.bin"), "wb") as f:
            f.write(b"WSP1")
        self.ingest(self.rig)
        p, man = self.build("o1")
        self.build("o2")
        with open(self.log) as f:
            self.assertEqual(sum(1 for x in f if x.startswith("translate")), 1)
        self.assertEqual([r[1] for r in yp.wdk1_walk(p)[1]][-1], self.D[1])  # cemu-only last
        self.assertEqual(man["corpus"]["tiers"]["cemu"], 1)
        _, m3 = self.build("o3", "--no-cemu")
        self.assertEqual(m3["corpus"]["from_cemu"], 0)

    def test_cemu_gs_programs_given_to_translate(self):
        """(gspack) corpus cemu/cemu_gs.bin goes to the tool's --gs; a new one translates again; none: no --gs"""
        cemu = os.path.join(self.corpus, "cemu")
        os.makedirs(cemu)
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(wgs1([self.D, self.A]))
        with open(os.path.join(cemu, "cemu_programs.bin"), "wb") as f:
            f.write(b"WSP1")
        self.ingest(self.rig)
        self.build("o0")
        gsp = os.path.join(cemu, "cemu_gs.bin")
        self.assertEqual(yp.corpus_paths(self.corpus)["gs"], gsp)
        with open(gsp, "wb") as f:
            f.write(b"G1")
        self.build("o1")
        self.build("o2")  # cached: not translated again
        with open(gsp, "wb") as f:
            f.write(b"G2")
        self.build("o3")
        with open(self.log) as f:
            self.assertEqual([x.split(None, 2)[2:] for x in f if x.startswith("translate")],
                             [[], ["gs=G1\n"], ["gs=G2\n"]])

    def test_check(self):
        self.ingest(self.rig, self.hw)
        pack, _ = self.build()
        ppath = os.path.join(self.t, "out", yp.PACK_NAME)
        nro = os.path.join(self.t, "x.nro")
        with open(nro, "wb") as f:
            f.write(b"\0" * 100 + b"YEXP-BUILD-STAMP:abc1234\0" + b"\0" * 10)
        self.assertEqual(yp.main(["check", nro, ppath]), 0)
        with open(nro, "wb") as f:
            f.write(b"YEXP-BUILD-STAMP:abc9999\0")
        self.assertEqual(yp.main(["check", nro, ppath]), 1)
        with open(nro, "wb") as f:
            f.write(b"no stamp here")
        self.assertEqual(yp.main(["check", nro, ppath]), 1)
        with open(nro, "wb") as f:
            f.write(b"YEXP-BUILD-STAMP:abc1234\0")
        _, rs, end = yp.wdk1_walk(pack)
        with open(ppath, "wb") as f:  # no trailer
            f.write(pack[:end])
        self.assertEqual(yp.main(["check", nro, ppath]), 1)
        with open(ppath, "wb") as f:  # a record lost, trailer kept
            f.write(pack[:16] + b"".join(r[3] for r in rs[1:]) + pack[end:])
        self.assertEqual(yp.main(["check", nro, ppath]), 1)

    def test_strict_mul_mode(self):
        cemu = os.path.join(self.corpus, "cemu")
        os.makedirs(cemu)
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(wgs1([self.D]))
        with open(os.path.join(cemu, "cemu_programs.bin"), "wb") as f:
            f.write(b"WSP1")
        self.ingest(self.rig)
        p, man = self.build("o1", "--strict-mul", "vs")
        self.assertEqual(man["strict_mul"], "vs")
        _, _, end = yp.wdk1_walk(p)
        self.assertEqual(yp.read_stamp(p, end)[3], 0x102)
        with open(self.log) as f:
            self.assertEqual([x.split()[1] for x in f if x.startswith("translate")], ["vs"])
        p2, man2 = self.build("o2", "--strict-mul", "1")  # another mode: translated again
        self.assertEqual(man2["strict_mul"], "all")
        with open(self.log) as f:
            self.assertEqual([x.split()[1] for x in f if x.startswith("translate")], ["vs", "all"])

    def test_console_manifests(self):
        hasher = os.path.join(self.t, "hasher")
        with open(hasher, "w") as f:
            f.write(FAKE_HASHER)
        os.chmod(hasher, 0o755)
        os.environ["FAKE_HASHER"] = hasher
        mtool = os.path.join(self.t, "mtool.py")
        with open(mtool, "w") as f:
            f.write(FAKE_MANIFEST_TOOL)
        game = os.path.join(self.t, "game")
        os.makedirs(game)
        hw3 = os.path.join(self.t, "hwlogs", "run3")
        os.makedirs(hw3)
        with open(os.path.join(hw3, "yexp-manifest.bin"), "wb") as f:  # cut short: the tail is dropped
            f.write(wsm1([b"VS one ", b"PS two "], tail=b"\x01\xff\x00\x00\x00"))
        with open(os.path.join(self.rig, "yexp-manifest.bin"), "wb") as f:
            f.write(wsm1([b"PS two ", b"VS three "]))
        with open(os.path.join(self.hw, "yexp-manifest.bin"), "wb") as f:
            f.write(b"WSM1" + struct.pack("<I", 9))  # another version: skipped
        self.assertEqual(self.ingest(self.rig, self.hw, hw3), 0)
        self.assertEqual(len(os.listdir(os.path.join(self.corpus, "manifests"))), 2)
        _, man0 = self.build("o0")  # no --game-dir: manifests unused
        self.assertEqual(man0["corpus"]["from_console_manifests"], 0)
        ex = ["--game-dir", game, "--manifest-tool", mtool]
        p, man = self.build("o1", *ex)
        self.assertEqual(man["corpus"]["console_manifest_variants"], 3)  # distinct records of both
        self.assertEqual(man["corpus"]["from_console_manifests"], 3)
        h1 = yp.glsl_hash(b"VS one off", True)
        self.assertIn(h1, {r[1] for r in yp.wdk1_walk(p)[1]})
        p2, man2 = self.build("o2", "--strict-mul", "all", *ex)  # the same manifests in another mode: other keys
        keys2 = {r[1] for r in yp.wdk1_walk(p2)[1]}
        self.assertIn(yp.glsl_hash(b"VS one all", True), keys2)
        self.assertNotIn(h1, keys2)
        self.build("o3", "--strict-mul", "all", *ex)  # cached
        with open(self.log) as f:
            self.assertEqual([x.strip() for x in f if x.startswith(("mtranslate", "programs"))],
                             ["programs", "mtranslate off", "programs", "mtranslate all"])
        with open(mtool, "a") as f:  # another program search: translated again, not the cached result
            f.write("# changed\n")
        self.build("o4", "--strict-mul", "all", *ex)
        with open(self.log) as f:
            self.assertEqual(sum(x.strip() == "programs" for x in f), 3)

    def test_unused_attribute_comments(self):
        old = b"void main()\n// skipped unused attribute for r3\r\n{}\n// skipped unused attribute for r12\n"
        v, h, rec = yp.canonical((True, yp.glsl_hash(old, True), yp.wgs1_record(True, yp.glsl_hash(old, True), old)))
        new = b"void main()\n{}\n"
        self.assertEqual((v, h, yp.wgs1_glsl(rec)), (True, yp.glsl_hash(new, True), new))
        same = (False, 5, yp.wgs1_record(False, 5, b"// skipped export\n"))
        self.assertIs(yp.canonical(same), same)
        # two sources that differ in the comments only are one shader, and an asked old hash follows it
        texts = [b"A\n// skipped unused attribute for r%d\nB\n" % i for i in (1, 2)]
        with open(os.path.join(self.rig, "yexp-glsl.txt"), "wb") as f:
            f.write(text_export([(True, yp.glsl_hash(t, True), t) for t in texts]))
        with open(os.path.join(self.rig, "yexp.log"), "w") as f:
            f.write("[dk-want] vs %016x queued\n" % yp.glsl_hash(texts[0], True))
        self.ingest(self.rig)
        p, man = self.build("o1")
        keys = [r[1] for r in yp.wdk1_walk(p)[1]]
        self.assertEqual(keys.count(yp.glsl_hash(b"A\nB\n", True)), 1)
        for t in texts:
            self.assertNotIn(yp.glsl_hash(t, True), keys)
        self.assertEqual(man["missing_asked"], [])

    def test_coverage(self):
        def rec(h, n):
            d = struct.pack("<BQI", 1, h, n)
            z = zlib.compress(d)
            return b"\x01" + struct.pack("<II", len(z), len(d)) + z
        m = b"WSM1" + struct.pack("<I", 1) + rec(1, 8) + rec(1, 8) + rec(2, 8) + rec(3, 8) + rec(4, 8)
        mp = os.path.join(self.t, "x.map")
        with open(mp, "w") as f:
            f.write("0 v 0000000000000000\n1 v 00000000000000aa\n2 v 0000000000000000\n3 v 00000000000000bb\n")
        named, un = yp.program_coverage([(m, mp)], {0xAA}, {(1, 8), (2, 8), (3, 8)})
        self.assertEqual(named, 4)
        self.assertEqual([(h, why.split()[0:2]) for h, _, why in un],
                         [(2, ["no", "variant"]), (3, ["translated,", "not"]), (4, ["no", "program"])])
        pp = os.path.join(self.t, "p.wsp1")
        yp.write_programs(pp, {(1, 3): b"abc", (2, 2): b"de"})
        self.assertEqual(yp.read_programs(pp), {(1, 3): b"abc", (2, 2): b"de"})
        with open(pp, "r+b") as f:
            f.truncate(os.path.getsize(pp) - 1)
        self.assertEqual(yp.read_programs(pp), {(1, 3): b"abc"})

    def test_manifest_text_roundtrip_and_refusals(self):
        for texts in ([], [b"x"], [b"VS one " * 40, b"PS two "], [bytes(range(256)) * 3]):
            d = wsm1(texts)
            t = yp.manifest_to_text(d)
            self.assertTrue(t.startswith(yp.MTEXT_MAGIC))
            self.assertEqual(yp.manifest_from_text(t), d)
            lines = t.split(b"\n")[2:-2]
            self.assertTrue(all(len(l) == 128 for l in lines[:-1]))
        d = wsm1([b"VS one " * 40, b"PS two "])
        t = yp.manifest_to_text(d)
        self.assertGreater(len(t.split(b"\n")), 6)
        tl = t.split(b"\n")
        hexs = b"".join(tl[2:-2])
        body = [hexs[:126]] + [hexs[i:i + 128] for i in range(126, len(hexs), 128)]
        self.assertEqual(len(body), len(tl) - 4)  # same line count, only the layout differs
        relaid = b"\n".join(tl[:2] + body + tl[-2:])
        bad = [
            t[:-1],                                                  # no final newline
            t[:len(t) // 2],                                         # cut short
            t.replace(b"records 2 ", b"records 3 "),                 # record count
            t.replace(b"bytes %d " % len(d), b"bytes %d " % (len(d) + 1)),
            t.replace(t.split(b"\n")[-2], t.split(b"\n")[-2] + b"0"),  # line count
            t.replace(b"yexp-manifest 1", b"yexp-manifest 2"),
            t.replace(t.split(b"\n")[3], t.split(b"\n")[3].upper()),   # upper-case hex
            t.replace(t.split(b"\n")[3], t.split(b"\n")[3][:-2]),      # a short line before the last
            relaid,                                                  # the same bytes, another line layout
            t.replace(t.split(b"\n")[4][:2], b"zz", 1),             # not hex
        ]
        sha = t.split(b"\n")[1][-64:]
        bad.append(t.replace(sha, (b"0" if sha[:1] != b"0" else b"1") + sha[1:]))  # sha256
        flipped = bytearray(d); flipped[20] ^= 1  # same frame, other bytes: the sha256 must catch it
        ft = yp.manifest_to_text(bytes(flipped)).split(b"\n")
        ft[1] = t.split(b"\n")[1]
        bad.append(b"\n".join(ft))
        bad.append(yp.manifest_to_text(wsm1([b"a"], tail=b"\x01\xff\x00\x00\x00")))  # not whole records
        for i, b in enumerate(bad):
            with self.assertRaises(ValueError, msg="case %d" % i):
                yp.manifest_from_text(b)

    def test_manifest_text_ingested_like_bin(self):
        hw4 = os.path.join(self.t, "hwlogs", "run4")
        os.makedirs(hw4)
        d = wsm1([b"VS one ", b"PS two "])
        with open(os.path.join(hw4, "yexp-manifest.txt"), "wb") as f:
            f.write(yp.manifest_to_text(d))
        hw5 = os.path.join(self.t, "hwlogs", "run5")
        os.makedirs(hw5)
        with open(os.path.join(hw5, "yexp-manifest.txt"), "wb") as f:  # damaged: skipped, the rest goes on
            f.write(yp.manifest_to_text(d)[:-9])
        self.assertEqual(self.ingest(hw4, hw5), 0)
        ms = os.listdir(os.path.join(self.corpus, "manifests"))
        self.assertEqual(len(ms), 1)
        with open(os.path.join(self.corpus, "manifests", ms[0]), "rb") as f:
            self.assertEqual(f.read(), d)

    def test_manifest_deterministic(self):
        self.ingest(self.rig, self.hw)
        o1 = os.path.join(self.t, "o1", "manifest.json")
        self.build("o1")
        self.build("o2")  # from the cache this time
        with open(o1, "rb") as f1, open(os.path.join(self.t, "o2", "manifest.json"), "rb") as f2:
            self.assertEqual(f1.read(), f2.read())

    def test_sources_cut_short_repaired(self):
        self.ingest(self.rig)
        sp = os.path.join(self.corpus, "sources.wgs1")
        with open(sp, "ab") as f:
            f.write(b"\x01\x01" + b"\x00" * 7)  # a record header cut short
        self.ingest(self.hw)
        with open(sp, "rb") as f:
            hs = {h for _, h, _ in yp.wgs1_records(f.read())}
        self.assertIn(self.C[1], hs)  # the later sources are readable

    def test_damaged_wgs1_source_dropped_not_crash(self):
        rec = bytearray(yp.wgs1_record(*self.D))
        rec[20] ^= 0xFF  # zlib data damaged
        with open(os.path.join(self.hw, "shadercache_gl.bin"), "wb") as f:
            f.write(b"WGS1" + bytes(rec))
        self.assertEqual(self.ingest(self.hw), yp.EXIT_DROPPED)

    def test_cache_files_damaged(self):
        self.ingest(self.rig, self.hw)
        p1, _ = self.build("o1")
        cd = os.path.join(self.cache, "%016x" % FAKE_UAM)
        with open(os.path.join(cd, "failures.tsv"), "a") as f:
            f.write("0123")  # a line cut short
        p2, _ = self.build("o2")
        self.assertEqual(p1, p2)
        with open(os.path.join(cd, "records.wdk1"), "wb") as f:
            f.write(b"WDK1")  # cut short inside the header
        p3, _ = self.build("o3")
        self.assertEqual(p1, p3)

    def test_cache_salt_separates(self):
        self.ingest(self.rig, self.hw)
        self.build("o1")
        self.build("o2", "--cache-salt", "s1")
        self.assertEqual(sum(self.compiled_counts()), 8)

    def test_glsl_hash_matches_runtime(self):
        # values of shaders_dk.cpp hash_bytes (seed 0x1111 vertex, 0x2222 pixel); test_yexp_pack.sh re-checks live code
        for text, vs, ps in (("void main() { a; }", 0xa7cd42ea80e00952, 0x20700c8494088266),
                             ("x", 0x001169000096dd6b, 0x00225a0001288eee),
                             ("0123456789abcdefXYZ", 0x132cff9d48f62ad3, 0x394177f095f2c42b)):
            self.assertEqual(yp.glsl_hash(text.encode(), True), vs)
            self.assertEqual(yp.glsl_hash(text.encode(), False), ps)

    def test_geometry_sources(self):
        # (YEXP_GS) WGS1 stage byte 2 / text "gs": seed 0x3333, kept as a GS through ingest, compiled as uam stage 3
        g = b"void main() { EmitVertex(); }"
        h = yp.glsl_hash(g, yp.WGS1_GS)
        self.assertNotIn(h, (yp.glsl_hash(g, True), yp.glsl_hash(g, False)))
        self.assertEqual(yp.glsl_hash(g, True), yp.glsl_hash(g, yp.WGS1_VS))
        self.assertEqual(yp.glsl_hash(g, False), yp.glsl_hash(g, yp.WGS1_PS))
        rec = yp.wgs1_record(yp.WGS1_GS, h, g)
        self.assertEqual(rec[1], 2)
        self.assertEqual(yp.wgs1_records(b"WGS1" + rec), [(2, h, rec)])
        self.assertEqual(yp.wgs1_glsl(rec), g)
        self.assertEqual(yp.wgs1_record(True, 5, b"x")[1], 1)  # (old callers: bools)
        self.assertEqual(yp.wgs1_record(False, 5, b"x")[1], 0)
        t = b"//@@ yexp-glsl 1\n//@@ gs %016x %d\n" % (h, len(g)) + g + b"\n//@@ end 1\n"
        self.assertEqual(yp.read_text_export(t), [(yp.WGS1_GS, h, g)])
        self.assertEqual(yp.STAGE_OF_WGS1[yp.WGS1_GS], yp.STAGE_GS)
        self.assertEqual(yp.STAGE_GS, 3)

    # (base/transstd) another title's runs share the HW log folders
    def other_title_run(self, name="pmcs1"):
        o = os.path.join(self.t, "hwlogs", name)
        os.makedirs(o)
        P = src("void main() { pmcs; }")
        with open(os.path.join(o, "yexp-glsl.txt"), "wb") as f:
            f.write(text_export([P, self.A]))  # A: also a Yoshi source (rig): stays
        with open(os.path.join(o, "yexp.log"), "w") as f:
            f.write("[yexp] game dir in effect: sdmc:/switch/nxport-pmcs/content\n[dk-want] vs %016x queued\n"
                    "[dk-want] vs %016x pack\n" % (P[1], self.A[1]))
        with open(os.path.join(o, "yexp-manifest.txt"), "wb") as f:
            f.write(yp.manifest_to_text(wsm1([b"VS pmcs "])))
        with open(os.path.join(self.hw, "yexp.log"), "a") as f:
            f.write("[yexp] game dir in effect: sdmc:/switch/nxport-yoshi/content\n")
        return o, P

    def corpus_hashes(self):
        with open(os.path.join(self.corpus, "sources.wgs1"), "rb") as f:
            return {h for _, h, _ in yp.wgs1_records(f.read())}

    def test_ingest_game_filter(self):
        o, P = self.other_title_run()
        nolog = os.path.join(self.t, "hwlogs", "nolog")  # a run log without the game-dir line: unknown, taken
        os.makedirs(nolog)
        Q = src("void main() { q; }")
        with open(os.path.join(nolog, "yexp-glsl.txt"), "wb") as f:
            f.write(text_export([Q]))
        with open(os.path.join(nolog, "yexp.log"), "w") as f:
            f.write("crashed early\n")
        self.assertEqual(self.ingest("--game-text", "nxport-yoshi", self.rig, self.hw, o, nolog), 0)
        hs = self.corpus_hashes()
        self.assertNotIn(P[1], hs)
        self.assertIn(Q[1], hs)
        self.assertTrue({self.A[1], self.B[1], self.C[1]} <= hs)  # the rig folder's log has no game line: taken
        self.assertNotIn(P[1], yp.load_asked(os.path.join(self.corpus, "asked.tsv")))
        self.assertFalse(os.path.exists(os.path.join(self.corpus, "manifests")))
        with open(os.path.join(self.corpus, "ingested.tsv")) as f:
            self.assertNotIn("pmcs1", f.read())  # skipped files are not marked done (a later run of the right title)

    def test_ingest_without_filter_takes_all(self):
        o, P = self.other_title_run()
        self.assertEqual(self.ingest(self.rig, self.hw, o), 0)
        self.assertIn(P[1], self.corpus_hashes())

    def test_ingest_rig_cache_without_log_taken(self):
        r2 = os.path.join(self.t, "runs", "r2", "cache")
        os.makedirs(r2)
        with open(os.path.join(r2, "shadercache_gl.bin"), "wb") as f:
            f.write(wgs1([self.D]))
        self.assertEqual(self.ingest("--game-text", "nxport-yoshi", r2), 0)
        self.assertIn(self.D[1], self.corpus_hashes())

    def test_purge_other(self):
        o, P = self.other_title_run()
        self.assertEqual(self.ingest(self.rig, self.hw, o), 0)  # the old way: Color Splash in the corpus
        self.assertIn(P[1], self.corpus_hashes())
        self.assertEqual(len(os.listdir(os.path.join(self.corpus, "manifests"))), 1)
        asked = yp.load_asked(os.path.join(self.corpus, "asked.tsv"))
        self.assertIn(P[1], asked)
        self.assertEqual(self.ingest("--game-text", "nxport-yoshi", "--purge-other", self.rig, self.hw, o), 0)
        hs = self.corpus_hashes()
        self.assertNotIn(P[1], hs)
        self.assertTrue({self.A[1], self.B[1], self.C[1], self.F[1]} <= hs)  # A is in both: kept
        asked = yp.load_asked(os.path.join(self.corpus, "asked.tsv"))
        self.assertNotIn(P[1], asked)
        self.assertIn(self.A[1], asked)
        self.assertEqual(os.listdir(os.path.join(self.corpus, "manifests")), [])
        with open(os.path.join(self.corpus, "sources.wgs1"), "rb") as f:
            d = f.read()
        end = []
        yp.wgs1_records(d, end)
        self.assertEqual(end[0], len(d))  # a whole file
        self.ingest("--game-text", "nxport-yoshi", "--purge-other", self.rig, self.hw, o)  # again: nothing more
        self.assertEqual(self.corpus_hashes(), hs)

    def test_purge_keeps_shared_manifest_and_backs_up(self):
        o, P = self.other_title_run()
        shutil.copyfile(os.path.join(o, "yexp-manifest.txt"), os.path.join(self.hw, "yexp-manifest.txt"))  # same bytes
        self.assertEqual(self.ingest(self.rig, self.hw, o), 0)
        self.assertEqual(self.ingest("--game-text", "nxport-yoshi", "--purge-other", self.rig, self.hw, o), 0)
        self.assertEqual(len(os.listdir(os.path.join(self.corpus, "manifests"))), 1)  # a Yoshi run has it too
        bak = os.listdir(os.path.join(self.corpus, "purged"))
        self.assertEqual(len(bak), 1)
        with open(os.path.join(self.corpus, "purged", bak[0], "sources.wgs1"), "rb") as f:
            self.assertIn(P[1], {h for _, h, _ in yp.wgs1_records(f.read())})  # the old corpus kept aside

    def test_purge_needs_game_text(self):
        with self.assertRaises(SystemExit):
            self.ingest("--purge-other", self.rig)

    def test_ingested_file_not_read_again(self):
        self.ingest(self.hw)
        with open(os.path.join(self.corpus, "ingested.tsv")) as f:
            n = sum(1 for _ in f)
        self.ingest(self.hw)
        with open(os.path.join(self.corpus, "ingested.tsv")) as f:
            self.assertEqual(sum(1 for _ in f), n)

    def test_budget_does_not_skip_ahead(self):
        # a big shader first in order, small ones after: once one does not fit, the rest are left out too (order kept)
        big = src("void main() { BIG; }")
        with open(os.path.join(self.hw, "yexp-glsl-2.txt"), "wb") as f:
            f.write(text_export([big]))
        with open(os.path.join(self.hw, "yexp-2.log"), "w") as f:
            pass
        with open(os.path.join(self.hw, "yexp.log"), "a") as f:
            f.write("[dk-want] vs %016x queued\n" % big[1])
        self.ingest(self.rig, self.hw)
        full, _ = self.build("o1")
        _, rs, _ = yp.wdk1_walk(full)
        i = [r[1] for r in rs].index(big[1])
        before = sum(yp.aligned(r[2]) for r in rs[:i])
        _, m = self.build("o2", "--budget-mib", "%.10f" % ((before + 300) / 1048576))
        self.assertEqual(m["pack"]["shaders"], i)
        self.assertEqual(m["pack"]["left_out_by_budget"], len(rs) - i)

    def test_old_translation_removed(self):
        cemu = os.path.join(self.corpus, "cemu")
        os.makedirs(cemu)
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(wgs1([self.D]))
        with open(os.path.join(cemu, "cemu_programs.bin"), "wb") as f:
            f.write(b"WSP1")
        self.ingest(self.rig)
        self.build("o1")
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(wgs1([self.D, self.C]))
        self.build("o2")
        self.assertEqual(len([x for x in os.listdir(self.cache) if x.startswith("translate-")]), 1)

    def test_stamp_trailer_layout(self):
        t = yp.stamp_trailer(7, 0xAABB, "s1+dcafe")
        self.assertEqual(len(t), yp.STAMP_SIZE)
        self.assertLess(len(t), yp.WDK1_RECORD_HEADER)
        self.assertEqual(t[:4], b"YXPS")
        self.assertEqual(struct.unpack_from("<IIIQ", t, 4), (1, 7, 0, 0xAABB))
        d = yp.wdk1_header(0xAABB) + t
        self.assertEqual(yp.read_stamp(d, 16), (7, 0xAABB, "s1+dcafe", 0))
        self.assertEqual(struct.unpack_from("<I", yp.stamp_trailer(1, 1, "x", 0x103), 12)[0], 0x103)
        self.assertIsNone(yp.read_stamp(d + b"x", 16))
        with self.assertRaises(SystemExit):
            yp.stamp_trailer(1, 1, "x" * yp.STAMP_TEXT)

    # ---- (yexpcanon) the semantic slot count of a Cemu vertex state
    def runtime_record(self, vertex, regs, fetch=b"FS", key=0x77):
        d = struct.pack("<BQIQBI", vertex, 0x1234, 64, 0x99, 0, len(fetch)) + fetch
        items = sorted((a, v) for a, v in regs.items() if v)
        d += struct.pack("<I", len(items)) + b"".join(struct.pack("<HI", a, v) for a, v in items) + struct.pack("<Q", key)
        z = zlib.compress(d)
        return b"\x01" + struct.pack("<II", len(z), len(d)) + z

    def test_semantic_counts(self):
        S0, CL = yp.SQ_VTX_SEMANTIC_0, yp.SQ_VTX_SEMANTIC_CLEAR
        self.assertEqual((S0, CL), (0xA0E0, 0xA238))  # runtime RegDefines.h
        self.assertIsNone(yp.semantic_counts({CL: 0xFFFFFFFC, S0: 0, S0 + 1: 1}))  # the runtime's mask: known
        self.assertIsNone(yp.semantic_counts({S0: 0}))  # no mask written (0): every slot counts, nothing to guess
        # unknown: 0 .. the run of distinct semantics from slot 0 (a repeat or 0xFF ends the table)
        self.assertEqual(yp.semantic_counts({CL: 0xFFFFFFFF, S0: 0, S0 + 1: 1, S0 + 2: 2, S0 + 3: 3}), [0, 1, 2, 3, 4])
        self.assertEqual(yp.semantic_counts({CL: 0xFFFFFFFF, S0: 4, S0 + 1: 7, S0 + 2: 4}), [0, 1, 2])
        self.assertEqual(yp.semantic_counts({CL: 0xFFFFFFFF, S0: 3, S0 + 1: 0xFF, S0 + 2: 5}), [0, 1])
        self.assertEqual(yp.semantic_counts({CL: 0xFFFFFFFF, S0: 0xFF}), [0])
        self.assertEqual(yp.semantic_counts({CL: 0xFFFFFFFF, S0 + 1: 0}), [0, 1])  # slot 0 = 0 (unset), slot 1 repeats it
        full = {CL: 0xFFFFFFFF}
        full.update({S0 + i: 0x40 + i for i in range(32)})
        self.assertEqual(yp.semantic_counts(full), list(range(33)))

    def test_record_roundtrip(self):
        regs = {0xA0E0: 5, 0xA238: 0xFFFFFFFF, 0x2000: 9}
        rec = self.runtime_record(1, regs)
        r = yp.parse_record(rec)
        self.assertEqual(r[:6], [1, 0x1234, 64, 0x99, 0, b"FS"])
        self.assertEqual(r[6], regs)
        self.assertEqual(r[7], struct.pack("<Q", 0x77))
        self.assertEqual(yp.parse_record(yp.pack_record(r)), r)

    def test_expand_semantic_counts(self):
        S0, CL = yp.SQ_VTX_SEMANTIC_0, yp.SQ_VTX_SEMANTIC_CLEAR
        unknown = self.runtime_record(1, {CL: 0xFFFFFFFF, S0: 0, S0 + 1: 1, S0 + 2: 0})
        known = self.runtime_record(1, {CL: 0xFFFFFFFE, S0: 0, S0 + 1: 1})
        pixel = self.runtime_record(0, {CL: 0xFFFFFFFF, S0: 0, S0 + 1: 1})  # a pixel record's slots are not its own
        m = b"WSM1" + struct.pack("<I", 1) + known + unknown + pixel
        out, added = yp.expand_semantic_counts(m)
        recs = [yp.parse_record(r) for r in yp.split_manifest(out[8:])]
        self.assertEqual(added, 2)
        self.assertEqual(out[:8], m[:8])
        self.assertEqual(len(recs), 5)
        self.assertEqual(recs[0][6], yp.parse_record(known)[6])  # as it was, in place
        self.assertEqual([r[6][CL] for r in recs[1:4]], [0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFC])  # counts 0, 1, 2
        for r in recs[1:4]:
            self.assertEqual({a: v for a, v in r[6].items() if a != CL}, {S0 + 1: 1})  # slots as they were (0: not stored)
            self.assertEqual(r[:6], yp.parse_record(unknown)[:6])
            self.assertEqual(r[7], yp.parse_record(unknown)[7])
        self.assertEqual(recs[4], yp.parse_record(pixel))
        full = {CL: 0xFFFFFFFF}
        full.update({S0 + i: 0x40 + i for i in range(32)})
        out32, _ = yp.expand_semantic_counts(b"WSM1" + struct.pack("<I", 1) + self.runtime_record(1, full))
        last = yp.parse_record(yp.split_manifest(out32[8:])[-1])[6]
        self.assertEqual(last.get(CL, 0), 0)  # count 32: nothing cleared (the mask word 0)
        # not a manifest, or a record of another layout: passed on unchanged
        self.assertEqual(yp.expand_semantic_counts(b"WGS1abc"), (b"WGS1abc", 0))
        odd = b"WSM1" + struct.pack("<I", 1) + b"\x01" + struct.pack("<II", 3, 3) + b"xyz"
        self.assertEqual(yp.expand_semantic_counts(odd), (odd, 0))

    def test_runtime_transform(self):
        V, CLIP = yp.PA_CL_VTE_CNTL, yp.PA_CL_CLIP_CNTL
        self.assertEqual((V, CLIP, yp.DX_CLIP_SPACE_DEF, yp.RUNTIME_VTE), (0xA206, 0xA204, 1 << 19, 0x43F))
        self.assertIsNone(yp.runtime_transform({V: 0x43F, CLIP: 0x80000}))  # the transform on: as the runtime draws it
        self.assertIsNone(yp.runtime_transform({V: 0x33F}))
        self.assertIsNone(yp.runtime_transform({CLIP: 0x80000}))  # no word recorded
        regs = {V: 0x300, CLIP: 0x490000, 0x1234: 7}
        self.assertEqual(yp.runtime_transform(regs), {V: 0x43F, CLIP: 0x410000, 0x1234: 7})
        self.assertEqual(regs, {V: 0x300, CLIP: 0x490000, 0x1234: 7})  # the state itself unchanged
        self.assertEqual(yp.runtime_transform({V: 0x33E}), {V: 0x43F, CLIP: 0})  # one scale off is enough

    def test_expand_runtime_states(self):
        S0, CL, V, CLIP = yp.SQ_VTX_SEMANTIC_0, yp.SQ_VTX_SEMANTIC_CLEAR, yp.PA_CL_VTE_CNTL, yp.PA_CL_CLIP_CNTL
        rect_vs = self.runtime_record(1, {CL: 0xFFFFFFFF, S0: 2, S0 + 1: 2, V: 0x300, CLIP: 0x80000})  # counts 0, 1
        rect_ps = self.runtime_record(0, {V: 0x300})
        plain = self.runtime_record(0, {V: 0x43F})
        m = b"WSM1" + struct.pack("<I", 1) + rect_vs + rect_ps + plain
        out, added = yp.expand_semantic_counts(m)  # without runtime states: only the counts
        self.assertEqual((len(yp.split_manifest(out[8:])), added), (4, 1))
        out, added = yp.expand_semantic_counts(m, runtime_states=True)
        recs = [yp.parse_record(r) for r in yp.split_manifest(out[8:])]
        self.assertEqual(added, 4)  # vs: its runtime form + one more count each; ps: its runtime form
        self.assertEqual([(r[0], r[6].get(V), r[6].get(CLIP, 0), r[6].get(CL)) for r in recs],
                         [(1, 0x300, 0x80000, 0xFFFFFFFF), (1, 0x300, 0x80000, 0xFFFFFFFE),
                          (1, 0x43F, 0, 0xFFFFFFFF), (1, 0x43F, 0, 0xFFFFFFFE),
                          (0, 0x300, 0, None), (0, 0x43F, 0, None), (0, 0x43F, 0, None)])
        self.assertEqual(yp.split_manifest(out[8:])[4], rect_ps)  # the original record kept as it was
        self.assertEqual(recs[5][7], yp.parse_record(rect_ps)[7])

    def test_cemu_manifest_expanded_for_translate(self):
        cemu = os.path.join(self.corpus, "cemu")
        os.makedirs(cemu)
        S0, CL = yp.SQ_VTX_SEMANTIC_0, yp.SQ_VTX_SEMANTIC_CLEAR
        m = b"WSM1" + struct.pack("<I", 1) + self.runtime_record(1, {CL: 0xFFFFFFFF, S0: 3, S0 + 1: 4, S0 + 2: 3}) + \
            self.runtime_record(0, {yp.PA_CL_VTE_CNTL: 0x300})
        with open(os.path.join(cemu, "cemu_manifest.bin"), "wb") as f:
            f.write(m)
        with open(os.path.join(cemu, "cemu_programs.bin"), "wb") as f:
            f.write(b"WSP1")
        seen = os.path.join(self.t, "seen.wsm1")
        with open(self.tool, "w") as f:  # a fake tool that keeps what it was given and makes no sources of it
            f.write("#!/usr/bin/env python3\nimport sys\na = sys.argv[1:]\n"
                    "open(%r, 'wb').write(open(a[1], 'rb').read()); open(a[3], 'wb').write(b'WGS1')\n"
                    "open(a[5], 'w').write('')\n" % seen)
        self.ingest(self.rig)
        translated = []
        P = yp.corpus_paths(self.corpus)
        a = yp.argparse.Namespace(no_cemu=False, strict_mul="off", tool=self.tool)
        os.makedirs(self.cache, exist_ok=True)
        yp.translate_cemu(a, P, self.cache, translated)
        with open(seen, "rb") as f:
            given = f.read()
        self.assertEqual(given, yp.expand_semantic_counts(m, runtime_states=True)[0])
        self.assertEqual(len(yp.split_manifest(given[8:])), 5)  # counts 0, 1, 2; the rect PS and its runtime form
        self.assertEqual(translated[0][0], given)  # the map's indices are the expanded manifest's
        self.assertEqual([x for x in os.listdir(self.cache) if x.endswith(".wsm1")], [])  # the input file removed


if __name__ == "__main__":
    unittest.main()
