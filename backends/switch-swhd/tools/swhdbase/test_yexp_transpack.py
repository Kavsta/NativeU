#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpshaderall) MPL-2.0. Unit tests of tools/swhdbase/yexp_transpack.py on synthetic data (no game
# data): WDT1 records, merge, output identity, gather (dedupe, title filter, Cemu SQ_CONFIG), pack-append (stamp kept).
#   python3 tools/swhdbase/test_yexp_transpack.py [-v]
#   YEXP_TRANSPACK_UNDER_TEST=<path>: test another copy (mutation checks).
import importlib.util
import os
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
UNDER_TEST = os.environ.get("YEXP_TRANSPACK_UNDER_TEST", os.path.join(HERE, "yexp_transpack.py"))
spec = importlib.util.spec_from_file_location("yexp_transpack", UNDER_TEST)
yt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(yt)
import yexp_pack as yp  # noqa: E402

N = yt.TEX_UNITS


def payload(key, vertex=1, base=0x1111, glsl=0xABCD, count=2, tail=0, extra=b"\x07" * 40):
    """a synthetic record payload in shaders_dk.cpp cache_dk_translation's layout (head, texture lists, the rest)"""
    p = struct.pack("<BQQIIQ", vertex, key, base, 3, 0, glsl) + bytes([0]) + struct.pack("<I", 1) + bytes([count])
    lst = bytearray(N)
    sam = bytearray(2 * N)
    for t in range(N):
        lst[t] = t if t < count else tail
        sam[2 * t] = sam[2 * t + 1] = (t if t < count else tail)
    return p + bytes(lst) + bytes(sam) + bytes(N) + extra


def record(vertex, h, regs, fetch=b"", compact=0, key=None):
    r = [vertex, h, 64, 0, compact, fetch, dict(regs), struct.pack("<Q", key) if key is not None else b""]
    return yp.pack_record(r)


def wsm1(records):
    return b"WSM1" + struct.pack("<I", yp.WSM1_VERSION) + b"".join(records)


class Records(unittest.TestCase):
    def test_round_trip(self):
        recs = [(1, payload(1)), (2, payload(2, vertex=0))]
        self.assertEqual(yt.trans_records(yt.trans_file(recs)), recs)

    def test_header(self):
        d = yt.trans_file([(5, payload(5))])
        self.assertEqual(d[:4], b"WDT1")
        self.assertEqual(struct.unpack_from("<I", d, 4)[0], 5)
        self.assertEqual(struct.unpack_from("<I", d, 8)[0], len(payload(5)))

    def test_other_version_refused(self):
        d = bytearray(yt.trans_file([(5, payload(5))]))
        d[4] = 4
        with self.assertRaises(ValueError):
            yt.trans_records(bytes(d))
        with self.assertRaises(ValueError):
            yt.trans_records(b"WGS1" + bytes(8))

    def test_cut_tail_ends(self):
        d = yt.trans_file([(1, payload(1)), (2, payload(2))])
        self.assertEqual([k for k, _ in yt.trans_records(d[:-3])], [1])

    def test_short_record_ends(self):  # a size below the loader's minimum: the loader stops there too
        d = yt.trans_file([(1, payload(1))]) + struct.pack("<I", 10) + bytes(10)
        self.assertEqual(len(yt.trans_records(d)), 1)

    def test_merge_first_wins_and_dedupes(self):
        a = [(1, payload(1, glsl=1)), (2, payload(2))]
        b = [(1, payload(1, glsl=9)), (3, payload(3))]
        out = yt.merge_records([a, b])
        self.assertEqual([k for k, _ in out], [1, 2, 3])
        self.assertEqual(out[0][1], payload(1, glsl=1))

    def test_output_ignores_key_and_unset_tail(self):
        self.assertEqual(yt.output_of(payload(1, tail=0)), yt.output_of(payload(2, tail=0xEE)))

    def test_output_keeps_listed_entries(self):
        a = bytearray(payload(1, count=2))
        b = bytearray(a)
        b[39 + 1] = 9  # entry 1 is below the count: a real difference
        self.assertNotEqual(yt.output_of(bytes(a)), yt.output_of(bytes(b)))

    def test_output_keeps_the_rest(self):
        self.assertNotEqual(yt.output_of(payload(1, extra=b"\1" * 40)), yt.output_of(payload(1, extra=b"\2" * 40)))
        self.assertNotEqual(yt.output_of(payload(1, base=1)), yt.output_of(payload(1, base=2)))

    def test_info_counts(self):
        recs = [(1, payload(1, tail=3)), (2, payload(2, tail=4)), (3, payload(3, vertex=0, glsl=7))]
        st = yt.info(recs)
        self.assertEqual((st["records"], st["vs"], st["ps"], st["outputs"], st["glsl"]), (3, 2, 1, 2, 2))


class Gather(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, rel, data):
        p = os.path.join(self.d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)
        return p

    def test_dedupe_across_files(self):
        r1, r2 = record(1, 10, {0xA1B3: 1}), record(0, 11, {0xA1B3: 2})
        self.write("a.wsm1", wsm1([r1, r2]))
        self.write("b/c.wsm1", wsm1([r2]))
        data, st = yt.gather([self.d])
        self.assertEqual(st["records"], 2)
        self.assertEqual(len(yp.split_manifest(data[8:])), 2)

    def test_text_manifest_title_filter(self):
        r1, r2 = record(1, 10, {1: 1}), record(1, 12, {1: 2})
        self.write("run1/yexp-manifest.txt", yp.manifest_to_text(wsm1([r1])))
        self.write("run1/yexp.log", b"[env] x: read OK; game dir in effect sdmc:/switch/nxport-yoshi/content\n")
        self.write("run2/yexp-manifest.txt", yp.manifest_to_text(wsm1([r2])))
        self.write("run2/yexp.log", b"[env] x: read OK; game dir in effect sdmc:/switch/nxport-pmcs/content\n")
        data, st = yt.gather([self.d], game_text=["nxport-yoshi"])
        self.assertEqual((st["records"], st["other_title"]), (1, 1))
        self.assertEqual(yp.split_manifest(data[8:]), [r1])
        _, st = yt.gather([self.d])
        self.assertEqual(st["records"], 2)

    def test_binary_manifest_title_filter(self):  # (base/transstd review)
        r1, r2 = record(1, 10, {1: 1}), record(1, 12, {1: 2})
        self.write("y/shader_manifest.bin", wsm1([r1]))
        self.write("y/yexp.log", b"game dir in effect sdmc:/switch/nxport-yoshi/content\n")
        self.write("p/shader_manifest.bin", wsm1([r2]))
        self.write("p/yexp.log", b"game dir in effect sdmc:/switch/nxport-pmcs/content\n")
        self.write("rig/cache/x.wsm1", wsm1([record(1, 14, {1: 3})]))  # no run log beside: taken
        _, st = yt.gather([self.d], game_text=["nxport-yoshi"])
        self.assertEqual((st["records"], st["other_title"]), (2, 1))

    def test_text_without_log_refused_when_filtering(self):
        self.write("r/yexp-manifest.txt", yp.manifest_to_text(wsm1([record(1, 1, {1: 1})])))
        _, st = yt.gather([self.d], game_text=["nxport-yoshi"])
        self.assertEqual(st["records"], 0)

    def test_unreadable_counted(self):
        self.write("x.wsm1", b"WSM1" + struct.pack("<I", 99))
        _, st = yt.gather([self.d])
        self.assertEqual(st["unreadable"], 1)

    def test_stable_order(self):
        rs = [record(1, h, {1: h}) for h in range(5)]
        self.write("a.wsm1", wsm1(rs))
        self.write("b.wsm1", wsm1(list(reversed(rs))))
        d1, _ = yt.gather([os.path.join(self.d, "a.wsm1")])
        d2, _ = yt.gather([os.path.join(self.d, "b.wsm1")])
        self.assertEqual(d1, d2)


class SqConfig(unittest.TestCase):
    def regs_of(self, rec):
        return yp.parse_record(rec)[6]

    def test_cemu_values_mapped(self):
        for cemu, want in ((0, 0x1B000008), (4, 0x1B00000C), (0xFFFFFFFF, 0x1B00000C)):
            regs = {yt.SQ_CONFIG: cemu} if cemu else {}
            out = self.regs_of(yt.runtime_sq_config(record(1, 1, {**regs, 0xA1B3: 5})))
            self.assertEqual(out[yt.SQ_CONFIG], want)
            self.assertEqual(out[0xA1B3], 5)

    def test_runtime_value_unchanged(self):
        r = record(0, 1, {yt.SQ_CONFIG: 0x1B00000C, 2: 3})
        self.assertEqual(yt.runtime_sq_config(r), r)

    def test_keeps_fetch_and_tail(self):
        r = record(1, 7, {yt.SQ_CONFIG: 4}, fetch=b"WWFS" + bytes(12), compact=1, key=0x1234)
        p = yp.parse_record(yt.runtime_sq_config(r))
        self.assertEqual((p[0], p[1], p[4], p[5], p[7]), (1, 7, 1, b"WWFS" + bytes(12), struct.pack("<Q", 0x1234)))


class PackAppend(unittest.TestCase):
    UAM = 0x4D6F1BDBC930CB02

    def rec(self, stage, h, n=16):
        hdr = bytes([stage]) + struct.pack("<Q", h) + bytes(64) + bytes(64) + bytes(4)
        return hdr + struct.pack("<I", n) + bytes([h & 0xFF]) * n

    def pack(self, recs, stamp="c0c8876", flags=0x102, uam=None):
        uam = uam or self.UAM
        return yp.wdk1_header(uam) + b"".join(recs) + yp.stamp_trailer(len(recs), uam, stamp, flags)

    def test_append_keeps_stamp(self):
        base = self.pack([self.rec(0, 1), self.rec(4, 2)])
        add = yp.wdk1_header(self.UAM) + self.rec(0, 3) + self.rec(0, 1)
        out, added = yt.pack_append(base, [add])
        self.assertEqual(added, 1)
        uam, recs, end = yp.wdk1_walk(out)
        self.assertEqual([r[1] for r in recs], [1, 2, 3])
        self.assertEqual(yp.read_stamp(out, end), (3, self.UAM, "c0c8876", 0x102))

    def test_failed_records_not_taken(self):
        out, added = yt.pack_append(self.pack([self.rec(0, 1)]), [yp.wdk1_header(self.UAM) + self.rec(0, 5, n=0)])
        self.assertEqual(added, 0)

    def test_same_hash_other_stage_taken(self):
        _, added = yt.pack_append(self.pack([self.rec(0, 1)]), [yp.wdk1_header(self.UAM) + self.rec(4, 1)])
        self.assertEqual(added, 1)

    def test_other_uam_refused(self):
        with self.assertRaises(ValueError):
            yt.pack_append(self.pack([self.rec(0, 1)]), [yp.wdk1_header(self.UAM ^ 1) + self.rec(0, 3)])

    def test_pack_without_trailer_refused(self):
        with self.assertRaises(ValueError):
            yt.pack_append(yp.wdk1_header(self.UAM) + self.rec(0, 1), [])

    def test_nothing_added_is_identical(self):
        base = self.pack([self.rec(0, 1)])
        self.assertEqual(yt.pack_append(base, [])[0], base)


# (base/transstd) the package step: a fake dksh_cache (transrec: one record per manifest record, keyed by its bytes;
# the env it saw and its arguments in FAKE_LOG; FAKE_RC: its exit code)
FAKE_TOOL = r"""#!/usr/bin/env python3
import hashlib, os, struct, sys
out, programs, manifest = sys.argv[2], sys.argv[3], sys.argv[4]
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write("%s strict=%s canon=%s pack=%s progs=%d%s\n" % (sys.argv[1], os.environ.get("YEXP_STRICT_MUL"),
            os.environ.get("YEXP_DK_CANON_FETCH"), sys.argv[sys.argv.index("--pack") + 1] if "--pack" in sys.argv else "",
            struct.unpack_from("<I", open(programs, "rb").read(), 4)[0],
            " gs=" + open(sys.argv[sys.argv.index("--gs") + 1]).read() if "--gs" in sys.argv else ""))
rc = int(os.environ.get("FAKE_RC", "0"))
d = open(manifest, "rb").read()
n = os.path.getsize(programs)
recs = []
i = 8
while i + 9 <= len(d):
    size = struct.unpack_from("<I", d, i + 1)[0]  # {u8 1, u32 packed, u32 size, zlib}
    key = int.from_bytes(hashlib.sha256(d[i:i + 9 + size] + bytes([n & 255])).digest()[:8], "little")
    recs.append(struct.pack("<BQQIIQ", 1, key, 1, 0, 0, key) + bytes(120))
    i += 9 + size
with open(out, "wb") as f:
    f.write(b"WDT1" + struct.pack("<I", 5) + b"".join(struct.pack("<I", len(p)) + p for p in recs))
sys.exit(rc)
"""
FAKE_MANIFEST_TOOL = r"""#!/usr/bin/env python3
import struct, sys
assert sys.argv[1] == "programs"
with open(sys.argv[4], "wb") as f:
    f.write(b"WSP1" + struct.pack("<I", 1) + struct.pack("<QI", 77, 4) + b"game")
"""


class Package(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name
        self.tool = self.script("dksh_cache", FAKE_TOOL)
        self.mtool = self.script("shader_manifest.py", FAKE_MANIFEST_TOOL)
        self.log = os.path.join(self.d, "tool.log")
        os.environ["FAKE_LOG"] = self.log
        os.environ.pop("FAKE_RC", None)
        self.pack = self.write("pkg/yexp-dkshcache.nxpak", b"WDK1 pack")
        self.cemu_p = os.path.join(self.d, "cemu.wsp1")
        yp.write_programs(self.cemu_p, {(5, 3): b"abc"})
        self.r1, self.r2 = record(1, 10, {1: 1}), record(1, 12, {1: 2})
        self.write("hw/run1/yexp-manifest.txt", yp.manifest_to_text(wsm1([self.r1])))
        self.write("hw/run1/yexp.log", b"[env] game dir in effect sdmc:/switch/nxport-yoshi/content\n")
        self.write("hw/run2/yexp-manifest.txt", yp.manifest_to_text(wsm1([self.r2])))
        self.write("hw/run2/yexp.log", b"[env] game dir in effect sdmc:/switch/nxport-pmcs/content\n")

    def tearDown(self):
        os.environ.pop("FAKE_RC", None)
        self.tmp.cleanup()

    def script(self, name, text):
        p = os.path.join(self.d, name)
        with open(p, "w") as f:
            f.write(text)
        os.chmod(p, 0o755)
        return p

    def write(self, rel, data):
        p = os.path.join(self.d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)
        return p

    def run_package(self, *extra, cache=True):
        out = os.path.join(self.d, "pkg", "yexp-dktrans.bin")
        args = ["package", "--tool", self.tool, "--pack", self.pack, "--out", out, "--cemu-programs", self.cemu_p,
                "--game-text", "nxport-yoshi"] + (["--cache", os.path.join(self.d, "cache")] if cache else []) + \
            list(extra) + [os.path.join(self.d, "hw")]
        self.assertEqual(yt.main(args), 0)
        with open(out, "rb") as f:
            return yt.trans_records(f.read())

    def calls(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as f:
            return f.read().split("\n")[:-1]

    def test_title_states_only_and_modes(self):
        recs = self.run_package()
        self.assertEqual(len(recs), 1)  # run2 is Color Splash's
        self.assertEqual(self.calls(), ["transrec strict=vs canon=0 pack=" + self.pack + " progs=1"])
        self.assertFalse(os.path.exists(os.path.join(self.d, "pkg", "yexp-dktrans.bin.tmp")))

    def test_cached_second_time(self):
        a = self.run_package()
        b = self.run_package()
        self.assertEqual(a, b)
        self.assertEqual(len(self.calls()), 1)

    def test_cache_keyed_by_modes_pack_and_tool(self):
        self.run_package()
        self.run_package("--canon", "1")
        self.run_package("--strict-mul", "off")
        self.assertEqual([c.split()[1:3] for c in self.calls()],
                         [["strict=vs", "canon=0"], ["strict=vs", "canon=1"], ["strict=off", "canon=0"]])
        with open(self.pack, "ab") as f:
            f.write(b"more")
        self.run_package()
        with open(self.tool, "a") as f:
            f.write("# another build\n")
        self.run_package()
        self.assertEqual(len(self.calls()), 5)
        self.write("hw/run3/yexp-manifest.txt", yp.manifest_to_text(wsm1([record(1, 30, {1: 9})])))  # a new state
        self.write("hw/run3/yexp.log", b"[env] game dir in effect sdmc:/switch/nxport-yoshi/content\n")
        self.run_package()
        self.assertEqual(len(self.calls()), 6)
        yp.write_programs(self.cemu_p, {(5, 3): b"abd"})  # other program bytes
        self.run_package()
        self.assertEqual(len(self.calls()), 7)

    def test_cemu_and_game_programs(self):
        cm = self.write("cemu.wsm1", wsm1([record(1, 20, {1: 3})]))
        recs = self.run_package("--cemu-manifest", cm, "--game-dir", self.d, "--manifest-tool", self.mtool)
        self.assertEqual(len(recs), 2)
        self.assertTrue(self.calls()[-1].endswith(" progs=2"))  # the game's program + the Cemu one

    def test_cemu_gs_given_and_keyed(self):
        """(gspack) --cemu-gs goes to transrec --gs and into the cache key; a missing file: no --gs, the old key"""
        self.run_package()
        self.run_package("--cemu-gs", os.path.join(self.d, "none.wgp1"))  # absent: the same key (cached)
        g = self.write("cemu_gs.wgp1", b"G1")
        self.run_package("--cemu-gs", g)
        self.run_package("--cemu-gs", g)  # cached
        self.write("cemu_gs.wgp1", b"G2")
        self.run_package("--cemu-gs", g)
        self.assertEqual([c.split(" ", 5)[5:] for c in self.calls()], [[], ["gs=G1"], ["gs=G2"]])

    def test_package_line_counts_gs_and_es(self):
        recs = [(k, bytes([st]) + k.to_bytes(8, "little") + bytes(60)) for k, st in ((1, 0), (2, 1), (3, 2), (4, 3), (5, 3))]
        i = yt.info(recs)
        self.assertEqual((i["vs"], i["ps"], i["gs"], i["es"]), (3, 1, 1, 2))  # an ES counts as a vertex shader too

    def test_no_programs_refused(self):
        with self.assertRaises(SystemExit):
            yt.main(["package", "--tool", self.tool, "--pack", self.pack, "--out", os.path.join(self.d, "o.bin"),
                     os.path.join(self.d, "hw")])

    def test_collision_or_failure_gives_no_file(self):
        for rc in ("2", "1"):
            os.environ["FAKE_RC"] = rc
            with self.assertRaises(SystemExit):
                self.run_package(cache=False)
            self.assertFalse(os.path.exists(os.path.join(self.d, "pkg", "yexp-dktrans.bin")))
            self.assertFalse(os.path.isdir(os.path.join(self.d, "cache")))


class PkgMeta(unittest.TestCase):
    def test_lines_and_env_check_reads_them(self):
        import hashlib
        try:
            import pkg_env_check  # the local build-host toolchain's reader: checked when present
        except ImportError:
            self.skipTest("pkg_env_check.py is not part of this tree")
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "yexp-dktrans.bin")
            self.assertEqual(yt.pkgmeta_lines(f, 0), ["dktrans_records=0"])  # missing
            with open(f, "wb") as o:
                o.write(b"WGS1....")
            self.assertEqual(yt.pkgmeta_lines(f, 0), ["dktrans_records=0"])  # not WDT1
            data = yt.trans_file([(1, payload(1)), (2, payload(2))])
            with open(f, "wb") as o:
                o.write(data)
            lines = yt.pkgmeta_lines(f, 1)
            self.assertEqual(lines, ["dktrans_records=2", "dktrans_canon=1",
                                     "dktrans_sha256=" + hashlib.sha256(data).hexdigest()])
            with open(os.path.join(d, "PKGMETA"), "w") as o:
                o.write("strict_mul=vs\n" + "\n".join(lines) + "\n")
            self.assertEqual(pkg_env_check.package_records(pkg_env_check.package_meta(d)), (2, "1"))


if __name__ == "__main__":
    unittest.main()
