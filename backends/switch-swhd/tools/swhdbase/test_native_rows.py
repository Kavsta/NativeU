#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (base/spikes) Tests of tools/swhdbase/native_rows.py on synthetic gen reports and nm output (no game data, no ELF).
import os, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import native_rows as n  # noqa: E402

# the real report's shape (recomp.py report.txt of a generated tree; addresses are code places, no game data)
ROWS = ("  g3d_resdic_find          02C44910\n  g3d_resdic_find_index    02C449F0\n  g3d_resdic_find_data     02C44A64\n"
        "  cxx_string_compare_pos   020224C8\n  gf_heap_free             02BC0024\n  gf_heap_alloc            02BBFCF4\n"
        "  gf_heap_init             02BBFC3C\n  gf_heap_clear            02BBFC8C\n")
ON = ("build: YOSHI (title 0005000010184E00)\nfunctions: 82885\nnative library (nativelib.py): on, 19 rows\n" + ROWS
      + "raw lfs->stfs copies (rawstore.py): 131078, stores of single results: 48082\n")
NOHEAP = ON.replace("02BC0024", "-").replace("02BBFCF4", "-").replace("02BBFC3C", "-").replace("02BBFC8C", "-")
NONE_PLACED = "native library (nativelib.py): on, 19 rows\n" + "".join(
    l[:27] + "-\n" for l in ROWS.splitlines())
OLDLIB = "native library (nativelib.py): on, 5 rows\n" + "".join(l + "\n" for l in ROWS.splitlines()[:4])
MISSING = ON.replace("raw lfs", "  MISSING title row gf_heap_hdr at 02BBFED0 (its code differs from the row's shape)\nraw lfs")
OLD = "build: YOSHI (title 0005000010184E00)\nfunctions: 82885\nhooks left out for the Switch: 0\n"
TITLE = ("# c\n02C43CC8 g3d_resdic_bit   # no body\n02C44910 g3d_resdic_find\n02BC0024 gf_heap_free  # x\n"
         "02BBFED0 gf_heap_hdr\n")
NM = ("000000000007db40 00000000000007ec t f_02BC0024\n"
      "000000000007e340 00000000000007ec t f_02BC0024_game\n"
      "000000000007f000 0000000000000100 T f_02C44910_game\n"
      "0000000000080000 0000000000000100 t f_02C44910_game.localalias\n"
      "0000000000081000 0000000000000040 T yexp_hx_free\n"
      "0000000003993140 0000000000000040 B yexp_nl_state\n"
      "0000000000082000 0000000000000040 T f_02bc0024_game\n"
      "0000000000083000 0000000000000040 T yexp_hx_free_helper\n")


class NativeRowsTest(unittest.TestCase):
    def test_report(self):
        st, rows, miss = n.parse_report(ON)
        self.assertEqual((st, len(rows), miss), ("on", 8, []))
        self.assertEqual(rows["gf_heap_free"], ["02BC0024"])
        self.assertEqual(n.parse_report(OLD), (None, {}, []))
        self.assertEqual(n.parse_report("native library (nativelib.py): off\n"), ("off", {}, []))
        self.assertEqual(n.parse_report(NOHEAP)[1]["gf_heap_free"], [])
        self.assertEqual(n.parse_report(MISSING)[2], ["gf_heap_hdr"])
        two = ON.replace("020224C8", "020010FC 02012994")
        self.assertEqual(n.parse_report(two)[1]["cxx_string_compare_pos"], ["020010FC", "02012994"])
        # lines after the block are not rows
        self.assertNotIn("late_row", n.parse_report(ON + "  late_row  02000000\n")[1])

    def test_title_rows_and_bodies(self):
        p = self.gen(None) + "/native.txt"
        with open(p, "w") as f:
            f.write(TITLE)
        self.assertEqual(n.title_rows(p), ["g3d_resdic_bit", "g3d_resdic_find", "gf_heap_free", "gf_heap_hdr"])
        b = n.body_rows()
        self.assertIn("gf_heap_free", b)
        self.assertNotIn("gf_heap_hdr", b)

    def test_nm(self):
        self.assertEqual(n.nm_counts(NM), (2, 1))
        self.assertEqual(n.nm_counts("000000000007db40 t f_02BC0024_game\n"), (1, 0))  # nm without -S
        self.assertEqual(n.nm_counts(""), (0, 0))
        self.assertEqual(n.nm_counts("0000000000081000 U yexp_hx_free\n"), (0, 0))  # undefined: not linked
        # (yoshispikes2) the alloc row's entry: heapidx 2, only with the free index
        self.assertEqual(n.nm_counts("1 T yexp_hx_free\n2 T yexp_hx_alloc\n"), (0, 2))
        self.assertEqual(n.nm_counts("2 T yexp_hx_alloc\n"), (0, 0))
        self.assertEqual(n.nm_counts("1 T yexp_hx_free\n2 U yexp_hx_alloc\n"), (0, 1))

    def gen(self, text):
        d = tempfile.mkdtemp()
        self.addCleanup(lambda: __import__("shutil").rmtree(d))
        if text is not None:
            with open(os.path.join(d, "report.txt"), "w") as f:
                f.write(text)
        return d

    def test_gen_check(self):
        self.assertEqual(n.gen_check(self.gen(ON), 1)[0], 0)
        self.assertIn("8 placed", n.gen_check(self.gen(ON), 1)[1])
        for bad in (NONE_PLACED, MISSING, "native library (nativelib.py): off\n" + ROWS):
            self.assertEqual(n.gen_check(self.gen(bad), 1)[0], 1, bad[:60])
        want = ["g3d_resdic_bit", "g3d_resdic_find", "gf_heap_free", "gf_heap_hdr"]
        bodies = {"g3d_resdic_find", "gf_heap_free"}
        self.assertEqual(n.gen_check(self.gen(ON), 1, want, bodies)[0], 0)
        for bad in (NOHEAP, OLDLIB):  # the heap rows not placed / a gen from before them
            rc, msg = n.gen_check(self.gen(bad), 1, want, bodies)
            self.assertEqual(rc, 1)
            self.assertIn("gf_heap_free", msg)
        self.assertEqual(n.gen_check(self.gen(NOHEAP), 1)[0], 0)  # without the title's list: some rows placed
        self.assertEqual(n.gen_check(self.gen(OLD), 1)[0], 1)
        self.assertIn("NATIVE ROWS MISSING", n.gen_check(self.gen(OLD), 1)[1])
        self.assertEqual(n.gen_check(self.gen("native library (nativelib.py): off\n"), 1)[0], 1)
        self.assertEqual(n.gen_check(self.gen(None), 1)[0], 1)
        self.assertIn("has no report.txt", n.gen_check(self.gen(None), 1)[1])
        self.assertEqual(n.gen_check(self.gen(OLD), 0)[0], 0)
        self.assertEqual(n.gen_check(self.gen(None), 0)[0], 0)

    def cli(self, *a):
        r = subprocess.run([sys.executable, os.path.join(HERE, "native_rows.py")] + list(a), capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def test_cli(self):
        self.assertEqual(self.cli("gen", self.gen(OLD), "--expect", "1")[0], 1)
        g = self.gen(ON)
        rc, out = self.cli("gen", g, "--expect", "1")
        self.assertEqual(rc, 0, out)
        self.assertTrue(out.startswith("native rows in %s: 8 placed (" % g), out)
        tr = os.path.join(g, "native.txt")
        with open(tr, "w") as f:
            f.write(TITLE)
        self.assertEqual(self.cli("gen", g, "--expect", "1", "--title-rows", tr)[0], 0)
        h = self.gen(NOHEAP)
        self.assertEqual(self.cli("gen", h, "--expect", "1")[0], 0)
        self.assertEqual(self.cli("gen", h, "--expect", "1", "--title-rows", tr)[0], 1)
        self.assertEqual(self.cli("gen", h, "--title-rows", tr, "--expect", "1")[0], 1)
        self.assertEqual(self.cli("gen", h, "--title-rows")[0], 2)
        self.assertEqual(self.cli("gen", self.gen(OLD))[0], 0)
        self.assertEqual(self.cli("gen", self.gen(OLD), "--expect", "2")[0], 2)
        self.assertEqual(self.cli()[0], 2)
        with tempfile.NamedTemporaryFile("w", suffix=".nm", delete=False) as f:
            f.write(NM)
        self.addCleanup(os.remove, f.name)
        self.assertEqual(self.cli("--nm-output", f.name), (0, "native_fns=2 heapidx=1\n"))
        fake = os.path.join(os.path.dirname(f.name), "fake-nm-%d.sh" % os.getpid())
        with open(fake, "w") as g:
            g.write("#!/bin/sh\ncat '%s'\n" % f.name)
        os.chmod(fake, 0o755)
        self.addCleanup(os.remove, fake)
        self.assertEqual(self.cli("nm", fake, "scbl.elf"), (0, "native_fns=2 heapidx=1\n"))


if __name__ == "__main__":
    unittest.main()
