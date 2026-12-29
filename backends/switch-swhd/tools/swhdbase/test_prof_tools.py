#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""(swhd-base, base/cpuprof; licence TBD by USER) prof_text.py and evtrace_batches.py on synthetic data.
  python3 -I tools/swhdbase/test_prof_tools.py        (PROF_ROUNDTRIP_DIR=<dir with sample.bin / sample.txt from
  test_prof_text.cpp> adds the C++ -> Python byte-for-byte round trip)"""
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import evtrace_batches as ev  # noqa: E402
import prof_text as pt  # noqa: E402

BASE = 0x8500000
TEXT = ("YEXPPROFT1 2\ngame\nrender\nbase 8500000\n"
        "0 1010 40 g2bf3b64\n0 2010\n0 2010\n0 1010\n1 x7100001000 3000\n1 3000\n1\n"
        "5 ab54a0 a\n")  # (frames that start with the hex digit a are offsets, not the whole-value form)


class ProfText(unittest.TestCase):
    def test_parse_values(self):
        tags, base, recs = pt.parse(TEXT)
        self.assertEqual(tags, ["game", "render"])
        self.assertEqual(base, BASE)
        self.assertEqual(recs[0], (0, [BASE + 0x1010, BASE + 0x40, pt.GUEST_TAG | 0x02BF3B64]))
        self.assertEqual(recs[4], (1, [0x7100001000, BASE + 0x3000]))
        self.assertEqual(recs[6], (1, []))
        self.assertEqual(recs[7], (5, [BASE + 0xAB54A0, BASE + 0xA]))
        self.assertEqual(len(recs), 8)

    def test_to_bin_bytes(self):
        b = pt.to_bin(*pt.parse(TEXT))
        head = b"WWHDSAMP1 2\ngame\nrender\nbase 8500000\n"
        self.assertTrue(b.startswith(head))
        body = b[len(head):]
        self.assertEqual(body[:8], struct.pack("<II", 0, 3))
        self.assertEqual(struct.unpack_from("<3Q", body, 8), (BASE + 0x1010, BASE + 0x40, (1 << 63) | 0x02BF3B64))
        self.assertEqual(body[-24:], struct.pack("<IIQQ", 5, 2, BASE + 0xAB54A0, BASE + 0xA))
        self.assertEqual(len(body), 8 * 8 + 8 * (3 + 1 + 1 + 1 + 2 + 1 + 0 + 2))

    def test_bad_files(self):
        for bad in ("", "WWHDSAMP1 1\ngame\nbase 0\n", "YEXPPROFT1 x\n", "YEXPPROFT1 2\ngame\nbase 0\n",
                    "YEXPPROFT1 1\ngame\nbass 0\n", "YEXPPROFT1 0\nbase 0\n0 zz\n", "YEXPPROFT1 0\nbase 0\nq 10\n",
                    "YEXPPROFT1 0\nbase 0\n0 g8000000000000000\n", "YEXPPROFT1 0\nbase 0\n0 x10000000000000000\n",
                    "YEXPPROFT1 0\nbase 0\n4294967296 10\n", "YEXPPROFT1 0\nbase 0\n0" + " 10" * 65 + "\n"):
            with self.assertRaises(pt.Bad, msg=repr(bad)):
                pt.parse(bad)
        pt.parse("YEXPPROFT1 0\nbase 0\n0" + " 10" * 64 + "\n")  # the longest record

    def test_summary(self):
        tags, base, recs = pt.parse(TEXT)
        sym = ([0x1000, 0x2000, 0x3000], ["f_02C0EEC4", "memcpy", "svcWaitSynchronization"])
        s = pt.summary(tags, base, recs, sym, wall_ms=200.0, swaps=10, top=5)
        # game: 4 samples, none waiting -> 20 ms/frame busy; two leaves at 50 % = 10 ms/f each
        self.assertIn("== game: 4 samples, in a kernel wait 0.0%, busy 100.0% = 20.00 ms/frame of 20.00", s)
        self.assertIn("    50.00%  10.000 ms/f  f_02C0EEC4", s)
        self.assertIn("    50.00%  10.000 ms/f  memcpy", s)
        self.assertNotIn("==", s.split("== render")[1])  # (the record of thread 5 has no tag: left out)
        # render: the empty record has no leaf; 1 of 2 in the wait stub, the other outside the executable
        self.assertIn("== render: 2 samples, in a kernel wait 50.0%, busy 50.0% = 10.00 ms/frame of 20.00", s)
        self.assertNotIn("svcWaitSynchronization", s)
        self.assertIn("    50.00%  10.000 ms/f  abs_7100001000", s)  # outside the executable: not its last symbol
        s2 = pt.summary(tags, base, recs)
        self.assertIn("(no symbols: every sample counts as busy)", s2)
        self.assertIn("+1010", s2)

    def test_nm_forms(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "nm.txt")
            with open(p, "w") as f:
                f.write("0000000000002000 000000000000005c T memcpy\n0000000000001000 T f_02C0EEC4\n"
                        "0000000003a57438 0000000000000008 B ppc_mem_base_var\n         U undefined\n")
            self.assertEqual(pt.read_nm(p), ([0x1000, 0x2000], ["f_02C0EEC4", "memcpy"]))

    def test_cli_and_cpp_round_trip(self):
        with tempfile.TemporaryDirectory() as d:
            src, out = os.path.join(d, "p.txt"), os.path.join(d, "p.samples")
            with open(src, "w") as f:
                f.write(TEXT)
            pt.main(["to-bin", src, out])
            with open(out, "rb") as f:
                self.assertEqual(f.read(), pt.to_bin(*pt.parse(TEXT)))
        rt = os.environ.get("PROF_ROUNDTRIP_DIR")
        if rt:
            with open(os.path.join(rt, "sample.txt")) as f:
                text = f.read()
            with open(os.path.join(rt, "sample.bin"), "rb") as f:
                self.assertEqual(pt.to_bin(*pt.parse(text)), f.read())


def trace(overlap):
    """two frames of 20 ms; per frame 2 batches. Main M continues workers A and B, waits at the rendezvous 1.0 ms,
    then polls 0.2 ms. A works 400 us from 100 us after its continue; B the same (overlap) or after A (serial)."""
    M, A, B = 0x60100100, 0x6018A300, 0x60140A00
    L = ["# scbl event trace: ns kind thread object lr", "T %08X 1 16 " % M, "T %08X 0 16 {SYS Thread Default 0}" % A,
         "T %08X 2 16 {SYS Thread Default 2}" % B]
    cpu = {A: 5000, B: 9000}
    def e(ns, kind, th, obj=0, lr=0):
        L.append("%d %s %08X %08X %08X" % (ns, kind, th, obj, lr))
    # the first U of each worker (inside the first frame, before its batches) gives the CPU clock's start
    e(1_500_000, "U", A, A, cpu[A])
    e(1_500_000, "U", B, B, cpu[B])
    for frame in range(3):
        f0 = 1_000_000 + frame * 20_000_000
        e(f0, "F", M)
        if frame == 2:
            break
        for batch in range(2):
            t = f0 + 2_000_000 + batch * 5_000_000
            e(t, "C", M, A)
            e(t + 10_000, "C", M, B)
            e(t + 50_000, "R", M, 0x1000, 0x500)
            a0 = t + 100_000
            b0 = a0 if overlap else a0 + 400_000
            for w, w0, used in ((A, a0, 400), (B, b0, 300)):
                e(w0, "u", w, w)
                e(w0 + 10_000, "Q", w, 0, 0)
                e(w0 + 30_000, "q", w, 0, 0)
                e(w0 + 400_000, "R", w, 0x1000, 0x502)
                e(w0 + 420_000, "r", w, 0x1000, 1)
                cpu[w] += used
                e(w0 + 450_000, "U", w, w, cpu[w])
            e(t + 1_050_000, "r", M, 0x1000, 1)
            e(t + 1_150_000, "I", M, A, 7)
            e(t + 1_250_000, "I", M, B, 3)
    return "\n".join(L) + "\n"


class Batches(unittest.TestCase):
    def numbers(self, overlap):
        threads, events = ev.parse(trace(overlap))
        return threads, ev.analyse(threads, events)

    def test_side_by_side(self):
        threads, r = self.numbers(True)
        self.assertEqual(r["main"], 0x60100100)
        self.assertEqual(r["frames"], 2)
        self.assertEqual(r["span_ns"], 40_000_000)
        self.assertEqual((r["rdv_n"], r["rdv_ns"]), (4, 4_000_000))
        # the last batch's poll has no next C inside the frames: 3 joins of 200 us; every I's misses count
        self.assertEqual((r["joins"], r["poll_ns"], r["poll_miss"]), (3, 600_000, 40))
        a, b = r["workers"][0x6018A300], r["workers"][0x60140A00]
        self.assertEqual((a["batches"], a["work_ns"], a["own_rdv_ns"], a["tail_ns"], a["core_ns"]), (4, 1_600_000, 80_000, 120_000, 80_000))
        self.assertEqual((a["wake_n"], a["wake_ns"]), (4, 400_000))
        self.assertEqual((b["wake_n"], b["wake_ns"]), (4, 360_000))  # B's continue is 10 us later
        self.assertEqual((a["cpu_us"], a["cpu_n"], a["cpu_wall_ns"]), (1600, 4, 4 * 430_000))
        self.assertEqual(b["cpu_us"], 1200)
        self.assertAlmostEqual(r["overlap"], 1.0)
        s = ev.text(threads, r)
        self.assertIn("frames 2, 20.00 ms each", s)
        self.assertIn("main rdv: 2.0 waits/frame, 2.000 ms/frame (1000 us each)", s)
        self.assertIn("main join poll: 0.300 ms/frame over 1.5 joins/frame, 20.0 polls/frame", s)
        self.assertIn("worker 6018A300 {SYS Thread Default 0}: 2.0 batches/frame, wake 100 us each, work 0.800 ms/frame, "
                      "CPU 0.800 ms/frame, cpu/wall 0.93, own rdv wait 0.040, tail 0.060, core waits 0.040 ms/frame", s)
        self.assertIn("cpu/wall 0.70", s)  # B: 300 us of CPU per 430 us
        self.assertIn("overlap of the first two workers' work: 100% of the shorter one", s)

    def test_one_after_the_other(self):
        threads, r = self.numbers(False)
        self.assertAlmostEqual(r["overlap"], 0.0)
        self.assertEqual(r["workers"][0x60140A00]["wake_ns"], 4 * 490_000)
        self.assertIn("overlap of the first two workers' work: 0%", ev.text(threads, r))

    def test_cpu_clock_wraps(self):
        t = trace(True).replace("U 6018A300 6018A300 00001388", "U 6018A300 6018A300 FFFFFF00")
        threads, events = ev.parse(t)
        # the first batch's delta wraps: (0x1518 - 0xFFFFFF00) mod 2^32 = 0x1618
        self.assertEqual(ev.analyse(threads, events)["workers"][0x6018A300]["cpu_us"], 0x1618 + 1200)

    def test_main_is_the_swapping_thread_and_whole_frames_only(self):
        A = 0x6018A300
        # a worker with more records than the main thread, and a rendezvous wait of the main thread after the last swap
        extra = "".join("%d Q %08X 0 0\n%d q %08X 0 0\n" % (1_600_000 + i, A, 1_600_000 + i, A) for i in range(200))
        extra += "41500000 R 60100100 00001000 00000500\n41900000 r 60100100 00001000 00000001\n"
        threads, events = ev.parse(trace(True) + extra)
        r = ev.analyse(threads, events)
        self.assertEqual(r["main"], 0x60100100)
        self.assertEqual((r["frames"], r["rdv_n"], r["rdv_ns"]), (2, 4, 4_000_000))

    def test_intersect(self):
        self.assertEqual(ev.intersect([(0, 10), (20, 30)], [(5, 25)]), 10)
        self.assertEqual(ev.intersect([(0, 10)], [(10, 20)]), 0)
        self.assertEqual(ev.intersect([], [(0, 5)]), 0)
        self.assertEqual(ev.intersect([(0, 4), (6, 9)], [(1, 2), (3, 7), (8, 20)]), 1 + 1 + 1 + 1)

    def test_no_frames_and_junk(self):
        self.assertIsNone(ev.analyse(*ev.parse("# nothing\nT 60100100 1 16 \n")))
        self.assertIn("no frames", ev.text({}, None))
        threads, events = ev.parse("garbage line\n12 F 60100100 0 0\n12 FF 1 2 3\nxx F 1 2 3\n40 F 60100100 0 0\n")
        self.assertEqual(len(events), 2)
        self.assertEqual(ev.analyse(threads, events)["frames"], 1)


if __name__ == "__main__":
    unittest.main()
