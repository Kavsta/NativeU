#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base yexpshaderall) licence TBD by USER. Unit tests of tools/swhdbase/yexp_transpack.py on synthetic data (no game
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


if __name__ == "__main__":
    unittest.main()
