"""nxlayout: tools/nx_hw_layout.py (HW-sample .text layout of the NRO). Synthetic data only.

Unit part: sample -> symbol -> input-section mapping, buckets, waits, veneers, file round trip, order-file text.
Link part (needs devkitA64: $NX_DKA64_BIN or the workspace devkitpro-root; skipped without it): a small aarch64 ELF
linked with GNU ld --section-ordering-file exactly as platform/switch/CMakeLists.txt does: the HW-hot blocks and
runtime / libc functions land at the front, contiguous, hottest bucket first; the negative control (old order file,
no layout) leaves them scattered behind cold code.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import nx_hw_layout as L  # noqa: E402

NM = """0000000000000000 0000000000000010 T _start
0000000000001000 0000000000000100 T nwii_t0_recomp_02000000_p
0000000000001000 0000000000000100 T recomp_02000000_p
0000000000001100 0000000000000080 T nwii_t1_recomp_02000040_p
0000000000001100 0000000000000080 T recomp_02000040_p
0000000000001180 0000000000000040 t nwii_t1_recomp_02000040_p.cold
0000000000002000 0000000000000200 T recomp_02000080_p
0000000000002000 0000000000000200 t recomp_02000080_p.localalias
0000000000003000 0000000000000014 T recomp_02000080
0000000000003020 000000000000000c t __recomp_02000080_p_veneer
0000000000004000 0000000000000300 T _ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm
0000000000005000 0000000000000200 T memcpy
0000000000006000 T svcWaitProcessWideKeyAtomic
0000000000006010 0000000000000100 T _ZN4nwii7runtime4wgen10note_writeEjmNS1_6SourceE.isra.0
"""

TSV = """#window 300 100 10 300 base=0x8000000 failures=0 dropped=0/0 zero=0/0
#ticks guest 40
guest\t0x1010\t40\t400
guest\t0x2004\t30\t300
guest\t0x3004\t1\t10
guest\t0x3024\t3\t30
guest\t0x4010\t10\t100
guest\t0x5000\t10\t100
guest\t0x6004\t500\t500
guest\t0x1184\t5\t50
guest\t!0x10\t5\t50
render\t0x6020\t4\t1000
#window 600 10 0 300 base=0x8000000 failures=0
guest\t0x1104\t2\t1000
"""


class Mapping(unittest.TestCase):
    def setUp(self):
        self.syms = L.Symbols(L.parse_nm(NM.splitlines()))

    def test_lookup_prefers_plain_names(self):
        self.assertEqual(self.syms.lookup(0x1010), "recomp_02000000_p")
        self.assertEqual(self.syms.lookup(0x2004), "recomp_02000080_p")
        self.assertIsNone(self.syms.lookup(0x2300), "past a sized symbol = not that symbol")

    def test_section_names(self):
        s = L.section_names("recomp_02000000_p")
        self.assertIn(".text.hot.nwii_t0_recomp_02000000_p", s)
        self.assertIn(".text.recomp_02000000_p", s)
        self.assertIn(".text.recomp_02000000", s, "the 20-byte entry thunk follows its body")
        self.assertEqual(L.section_names("nwii_t1_recomp_02000040_p.cold"),
                         [".text.unlikely.nwii_t1_recomp_02000040_p"])
        self.assertEqual(L.section_names("__recomp_02000080_p_veneer"), [])
        self.assertEqual(L.section_names("memcpy"), [".text.memcpy", ".text.hot.memcpy"])
        self.assertEqual(L.section_names("recomp_02000080_p.localalias")[3], ".text.recomp_02000080_p")

    def test_rank_drops_waits_and_veneers(self):
        samples = L.parse_prof(TSV, ("guest",))
        self.assertNotIn(0x10, samples, "'!' rows are failed reads")
        ranked, waits, unmapped = L.rank(samples, self.syms)
        names = [n for n, _ in ranked]
        self.assertEqual(names[0], "recomp_02000000_p")
        self.assertEqual(waits, ["svcWaitProcessWideKeyAtomic"])
        self.assertNotIn("svcWaitProcessWideKeyAtomic", names)
        self.assertEqual(unmapped, 3, "veneer samples are not ranked")
        self.assertIn("nwii_t1_recomp_02000040_p.cold", names)

    def test_window_and_kind_filter(self):
        self.assertEqual(sum(L.parse_prof(TSV, ("guest",), 600, 600).values()), 2)
        self.assertEqual(sum(L.parse_prof(TSV, ("render",)).values()), 4)

    def test_buckets(self):
        ranked = [("a", 50), ("b", 30), ("c", 15), ("d", 4), ("e", 1)]
        self.assertEqual(L.buckets(ranked, [0.5, 0.9, 0.99]), [["a"], ["b", "c"], ["d"]])
        self.assertEqual(L.buckets(ranked, [1.0]), [["a", "b", "c", "d", "e"]])

    def test_file_round_trip(self):
        import io
        f = io.StringIO()
        L.write_layout([["recomp_02000000_p"], ["memcpy"]], ["svcWaitProcessWideKeyAtomic"], [0.5, 0.9], f)
        lb = L.read_layout(f.getvalue())
        self.assertEqual(len(lb), 2)
        self.assertEqual(lb[0][0], ".text.svcWaitProcessWideKeyAtomic")
        self.assertIn(".text.hot.nwii_t0_recomp_02000000_p", lb[0])
        self.assertEqual(lb[1], [".text.memcpy", ".text.hot.memcpy"])
        with self.assertRaises(ValueError):
            L.read_layout("bucket 0\n  .text.x\n")
        with self.assertRaises(ValueError):
            L.read_layout("# nx_hw_layout v1\nbucket 0\n  .text.x) *(.data\n")

    def test_order_file_off_equals_old_cmake_text(self):
        hs = "  *(SORT_BY_NAME(.text.hot.nwii_t0_*))\n"
        self.assertEqual(L.order_file([], ""),
                         ".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n}\n")
        self.assertEqual(L.order_file([], hs),
                         ".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n" + hs +
                         "  *libnwiiu_runtime.a:*(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n}\n")
        on = L.order_file([[".text.a"], [".text.b"]], hs)
        self.assertLess(on.index(".text.a"), on.index(".text.b"))
        self.assertLess(on.index(".text.b"), on.index("SORT_BY_NAME"))
        self.assertIn("  EXCLUDE_FILE(*block_*.cpp.o*) *(", on)

    def test_cli_build(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        nm, tsv, out = (os.path.join(d, x) for x in ("a.nm", "prof.tsv", "hw.txt"))
        open(nm, "w").write(NM)
        open(tsv, "w").write(TSV)
        self.assertEqual(L.main(["build", tsv, "--nm", nm, "-o", out, "--cover", "0.5,1"]), 0)
        lb = L.read_layout(open(out).read())
        self.assertIn(".text.hot.nwii_t0_recomp_02000000_p", lb[0])
        self.assertEqual(L.main(["build", tsv, "--nm", nm, "-o", out, "--kinds", "nothing"]), 2)


TARGET_NM = """0000000000001000 0000000000000100 T recomp_02000000_p
0000000000004000 0000000000000300 T _ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm.lto_priv.0
0000000000004300 0000000000000040 t _ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm.part.0.cold
0000000000005000 0000000000000200 T memcpy
0000000000006010 0000000000000100 T _ZN4nwii7runtime4wgen10note_writeEjmNS1_6SourceE
0000000000006110 0000000000000100 T _ZN4nwii7runtime4wgen10note_writeEjmNS1_6SourceE.constprop.1
0000000000007000 0000000000000010 t __memcpy_veneer
0000000000008000 0000000000000100 T _ZN4nwii7runtime4wgen10note_readEj
"""


class Retarget(unittest.TestCase):
    """nxpgo: names ranked in the -Os build that ran, linked into an O2+LTO build (clone / lto_priv names)."""

    def setUp(self):
        self.rt = L.Retarget(L.parse_nm(TARGET_NM.splitlines()))

    def test_base_name(self):
        self.assertEqual(L.base_name("f.isra.0.lto_priv.3"), "f")
        self.assertEqual(L.base_name("f.constprop.12"), "f")
        self.assertEqual(L.base_name("f.cold"), "f.cold", ".cold is a split part, not a clone")
        self.assertEqual(L.base_name("memcpy"), "memcpy")

    def test_lto_and_clone_names(self):
        ld = "_ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm"
        self.assertEqual(self.rt.names(ld), [ld + ".lto_priv.0"], "the .cold part stays out")
        nw = "_ZN4nwii7runtime4wgen10note_writeEjmNS1_6SourceE"
        self.assertEqual(self.rt.names(nw + ".isra.0"), [nw, nw + ".constprop.1"],
                         "an -Os clone maps to every variant of the function in the target")

    def test_passthrough(self):
        self.assertEqual(self.rt.names("recomp_02000080_p"), ["recomp_02000080_p"], "blocks keep their names")
        self.assertEqual(self.rt.names("gone_fn"), ["gone_fn"], "no target variant: name kept")
        self.assertEqual(self.rt.names("x_p.cold"), ["x_p.cold"])
        self.assertEqual(self.rt.names("memcpy"), ["memcpy"])

    def test_negative_control_without_retarget(self):
        """Without the target nm the -Os name is not a section of the LTO build: it would not move."""
        import io
        ld = "_ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm"
        f = io.StringIO()
        L.write_layout([[ld]], [], [1.0], f)
        self.assertNotIn(".text." + ld + ".lto_priv.0", L.read_layout(f.getvalue())[0])
        f = io.StringIO()
        L.write_layout([[ld]], [], [1.0], f, retarget=self.rt)
        self.assertIn(".text." + ld + ".lto_priv.0", L.read_layout(f.getvalue())[0])

    def test_duplicates_only_in_first_bucket(self):
        import io
        nw = "_ZN4nwii7runtime4wgen10note_writeEjmNS1_6SourceE"
        f = io.StringIO()
        L.write_layout([[nw + ".isra.0"], [nw]], [], [0.5, 1.0], f, retarget=self.rt)
        lb = L.read_layout(f.getvalue())
        self.assertIn(".text." + nw, lb[0])
        self.assertEqual(lb[1], [])

    def test_cli_target_nm(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        nm, tnm, tsv, out = (os.path.join(d, x) for x in ("a.nm", "t.nm", "prof.tsv", "hw.txt"))
        open(nm, "w").write(NM)
        open(tnm, "w").write(TARGET_NM)
        open(tsv, "w").write(TSV)
        self.assertEqual(L.main(["build", tsv, "--nm", nm, "--target-nm", tnm, "-o", out, "--cover", "1"]), 0)
        text = open(out).read()
        self.assertIn("retargeted", text.splitlines()[0])
        secs = L.read_layout(text)[0]
        self.assertIn(".text._ZN4nwii7runtime8Executor13lean_dispatchERNS0_10CPUContextEmRm.lto_priv.0", secs)
        self.assertIn(".text.hot.nwii_t0_recomp_02000000_p", secs)

def find_dka64():
    env = os.environ.get("NX_DKA64_BIN")
    cands = [env] if env else []
    here = os.path.dirname(os.path.abspath(__file__))
    for up in range(2, 9):
        root = os.path.abspath(os.path.join(here, *([".."] * up)))
        cands.append(os.path.join(root, "tools/devkitpro-root/devkitpro/devkitA64/bin"))
        cands.append(os.path.join(root, "work/tools/devkitpro-root/devkitpro/devkitA64/bin"))
    cands.append("/opt/devkitpro/devkitA64/bin")
    cands.append(os.path.expanduser("~/fast/nx/root/opt/devkitpro/devkitA64/bin"))
    for c in cands:
        if c and os.path.exists(os.path.join(c, "aarch64-none-elf-gcc")):
            return c
    return None


SHARD_C = "\n".join(
    ["#define HOT __attribute__((hot,used))", "#define F __attribute__((used))"] +
    # tier-0 bodies (hot attr -> .text.hot.nwii_t0_*), one HW-hot, the rest cold on HW
    ["HOT void nwii_t0_recomp_0200%04X_p(void){__asm__ volatile(\".rept 64\\nnop\\n.endr\");}" % (i * 4)
     for i in range(8)] +
    # untiered blocks: 7 of them sit between the HW-hot ones in input order
    ["F void recomp_0300%04X_p(void){__asm__ volatile(\".rept 256\\nnop\\n.endr\");}" % (i * 4) for i in range(8)])
RUNTIME_C = ("__attribute__((used)) void rt_hot(void){__asm__ volatile(\".rept 32\\nnop\\n.endr\");}\n"
             "__attribute__((used)) void rt_cold(void){__asm__ volatile(\".rept 32\\nnop\\n.endr\");}\n")
LIBC_C = ("__attribute__((used)) void fake_memcpy(void){__asm__ volatile(\".rept 16\\nnop\\n.endr\");}\n"
          "__attribute__((used)) void fake_cold(void){__asm__ volatile(\".rept 4096\\nnop\\n.endr\");}\n")
CRT0_S = ".section .crt0,\"ax\"\n.global _start\n_start:\n b .\n"
HOT_SECTIONS = "  *(SORT_BY_NAME(.text.hot.nwii_t0_*))\n"
HW_HOT = ["recomp_03000014_p", "nwii_t0_recomp_02000010_p", "rt_hot", "fake_memcpy", "recomp_03000004_p"]


@unittest.skipUnless(find_dka64(), "devkitA64 not found (set NX_DKA64_BIN)")
class Link(unittest.TestCase):
    def setUp(self):
        self.bin = find_dka64()
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        j = lambda *p: os.path.join(self.d, *p)  # noqa: E731
        self.j = j
        os.makedirs(j("CMakeFiles", "nx_recompiled.dir"))
        for name, text in (("shard.c", SHARD_C), ("rt.c", RUNTIME_C), ("libc.c", LIBC_C), ("crt0.s", CRT0_S)):
            open(j(name), "w").write(text)
        gcc, ar = os.path.join(self.bin, "aarch64-none-elf-gcc"), os.path.join(self.bin, "aarch64-none-elf-ar")
        cc = [gcc, "-Os", "-fno-ipa-icf", "-ffunction-sections", "-c"]
        subprocess.run(cc + [j("shard.c"), "-o", j("CMakeFiles", "nx_recompiled.dir", "block_0000.cpp.obj")],
                       check=True)
        subprocess.run(cc + [j("rt.c"), "-o", j("rt.o")], check=True)
        subprocess.run(cc + [j("libc.c"), "-o", j("libc.o")], check=True)
        subprocess.run([gcc, "-c", j("crt0.s"), "-o", j("crt0.o")], check=True)
        subprocess.run([ar, "rcs", j("libnwiiu_runtime.a"), j("rt.o")], check=True)
        subprocess.run([ar, "rcs", j("libfakec.a"), j("libc.o")], check=True)

    def link(self, order_text, out):
        order = self.j(out + ".ld")
        open(order, "w").write(order_text)
        gcc = os.path.join(self.bin, "aarch64-none-elf-gcc")
        # shards after the archives on the command line, as in the NRO link (objects of nx_recompiled first there;
        # the order file, not the input order, must decide)
        subprocess.run([gcc, "-nostdlib", "-Wl,-e,_start", "-Wl,--no-warn-rwx-segments",
                        "-Wl,-u,rt_hot", "-Wl,-u,rt_cold", "-Wl,-u,fake_memcpy", "-Wl,-u,fake_cold",
                        "-Wl,--section-ordering-file," + order, self.j("crt0.o"),
                        self.j("CMakeFiles", "nx_recompiled.dir", "block_0000.cpp.obj"),
                        self.j("libnwiiu_runtime.a"), self.j("libfakec.a"), "-o", self.j(out)], check=True)
        nm = subprocess.run([os.path.join(self.bin, "aarch64-none-elf-nm"), "-n", self.j(out)],
                            capture_output=True, text=True, check=True).stdout
        return {p[2]: int(p[0], 16) for p in (line.split() for line in nm.splitlines()) if len(p) == 3}

    def hw_layout(self):
        nm_text = "".join("%016x %016x T %s\n" % (0x1000 * (i + 1), 0x100, n) for i, n in enumerate(HW_HOT))
        open(self.j("ran.nm"), "w").write(nm_text)
        tsv = "#window 100 1 1 1 base=0x0\n" + "".join(
            "guest\t0x%x\t%d\t1\n" % (0x1000 * (i + 1) + 4, 100 - 10 * i) for i in range(len(HW_HOT)))
        open(self.j("prof.tsv"), "w").write(tsv)
        self.assertEqual(L.main(["build", self.j("prof.tsv"), "--nm", self.j("ran.nm"), "--cover", "0.4,1",
                                 "-o", self.j("hw.txt")]), 0)
        return L.read_layout(open(self.j("hw.txt")).read())

    def test_hot_symbols_front_contiguous_in_bucket_order(self):
        lb = self.hw_layout()
        a = self.link(L.order_file(lb, HOT_SECTIONS), "on.elf")
        start = a["_start"]
        hot = [a[n] for n in HW_HOT]
        # bucket 0 (cover 0.4: the first two symbols) before bucket 1
        self.assertLess(max(hot[:2]), min(hot[2:]), "bucket 0 ahead of bucket 1")
        # all HW-hot code right behind crt0, before every cold symbol
        cold = [a[n] for n in a if (n.startswith(("nwii_t0_recomp_", "recomp_03")) and n not in HW_HOT)
                or n in ("rt_cold", "fake_cold")]
        self.assertLess(max(hot), min(cold), "HW-hot code ahead of all cold code")
        self.assertLess(start, min(hot))
        self.assertLess(max(hot) - min(hot), 0x1000, "HW-hot set packed in one 4 KB page")
        # the tier statement still packs the rest of tier 0 before the runtime and the other libs; shards last
        t0_cold = [a[n] for n in a if n.startswith("nwii_t0_recomp_") and n not in HW_HOT]
        self.assertLess(max(t0_cold), a["rt_cold"])
        self.assertLess(a["rt_cold"], a["fake_cold"])
        self.assertLess(a["fake_cold"], min(a[n] for n in a if n.startswith("recomp_03") and n not in HW_HOT),
                        "non-shard code (libc) ahead of the untiered shard code")

    def test_negative_control_old_order(self):
        a = self.link(L.order_file([], HOT_SECTIONS), "off.elf")
        hot_untiered = [a["recomp_03000014_p"], a["recomp_03000004_p"]]
        t0_cold = [a[n] for n in a if n.startswith("nwii_t0_recomp_") and n not in HW_HOT]
        self.assertGreater(min(hot_untiered), max(t0_cold), "without the layout untiered HW-hot blocks trail tier 0")
        self.assertGreater(a["recomp_03000014_p"] - a["recomp_03000004_p"], 0x400,
                           "and sit apart, with cold blocks between them")
        self.assertGreater(a["fake_memcpy"], a["recomp_03000014_p"], "libc behind the shards (veneer distance)")

    def test_off_order_text_links_identically(self):
        a1 = self.link(L.order_file([], HOT_SECTIONS), "off1.elf")
        old = (".text : {\n  KEEP (*(.crt0))\n  KEEP (*(.text.nwii_fault_entry))\n" + HOT_SECTIONS +
               "  *libnwiiu_runtime.a:*(.text.unlikely .text.unlikely.* .text.hot .text.hot.* .text .text.*)\n}\n")
        a2 = self.link(old, "off2.elf")
        self.assertEqual(a1, a2)
        self.assertEqual(open(self.j("off1.elf"), "rb").read(), open(self.j("off2.elf"), "rb").read())


LTO_A = ("static __attribute__((noinline,used)) void hotfn(void){__asm__ volatile(\".rept 32\\nnop\\n.endr\");}\n"
         "__attribute__((used)) void rt_a(void){hotfn();}\n"
         "__attribute__((used)) void rt_cold1(void){__asm__ volatile(\".rept 2048\\nnop\\n.endr\");}\n")
LTO_B = ("static __attribute__((noinline,used)) void hotfn(void){__asm__ volatile(\".rept 64\\nnop\\n.endr\");}\n"
         "__attribute__((used)) void rt_b(void){hotfn();}\n"
         "__attribute__((used)) void rt_cold2(void){__asm__ volatile(\".rept 2048\\nnop\\n.endr\");}\n")


@unittest.skipUnless(find_dka64(), "devkitA64 not found (set NX_DKA64_BIN)")
class LtoLink(unittest.TestCase):
    """nxpgo: samples from an -Os build (plain names) lay out an O2+LTO link (ltrans units, `.lto_priv.N` names).
    -ffunction-sections must be on the LINK line (CMAKE_CXX_FLAGS carries it in the NRO link): ltrans units do not
    inherit it from the compile, and without it every LTO function sits in one `.text` that no name can move."""

    def setUp(self):
        self.bin = find_dka64()
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        self.j = lambda *p: os.path.join(self.d, *p)  # noqa: E731
        self.gcc = os.path.join(self.bin, "aarch64-none-elf-gcc")
        for name, text in (("a.c", LTO_A), ("b.c", LTO_B), ("crt0.s", CRT0_S)):
            with open(self.j(name), "w") as f:
                f.write(text)
        for c in ("a", "b"):
            subprocess.run([self.gcc, "-O2", "-flto=auto", "-ffat-lto-objects", "-ffunction-sections", "-c",
                            self.j(c + ".c"), "-o", self.j(c + ".o")], check=True)
            subprocess.run([self.gcc, "-Os", "-ffunction-sections", "-c", self.j(c + ".c"),
                            "-o", self.j(c + ".os.o")], check=True)
        subprocess.run([self.gcc, "-c", self.j("crt0.s"), "-o", self.j("crt0.o")], check=True)

    def link(self, objs, order_text, out, lto=True, fsec=True):
        order = self.j(out + ".ld")
        with open(order, "w") as f:
            f.write(order_text)
        cmd = [self.gcc, "-nostdlib", "-Wl,-e,_start", "-Wl,--no-warn-rwx-segments", "-Wl,-u,rt_a", "-Wl,-u,rt_b",
               "-Wl,-u,rt_cold1", "-Wl,-u,rt_cold2", "-Wl,--section-ordering-file," + order]
        if lto:
            cmd += ["-O2", "-flto=auto"]
        if fsec:
            cmd += ["-ffunction-sections"]
        subprocess.run(cmd + [self.j("crt0.o")] + [self.j(o) for o in objs] + ["-o", self.j(out)], check=True)
        nm = subprocess.run([os.path.join(self.bin, "aarch64-none-elf-nm"), "-n", "-S", self.j(out)],
                            capture_output=True, text=True, check=True).stdout
        with open(self.j(out + ".nm"), "w") as f:
            f.write(nm)
        return {p[-1]: int(p[0], 16) for p in (line.split() for line in nm.splitlines()) if len(p) >= 3}

    def layout(self, target_nm):
        # the -Os build "ran": rt_b and hotfn hot, the rest never sampled
        ran = self.link(["a.os.o", "b.os.o"], L.order_file([]), "ran.elf", lto=False)
        tsv = "#window 100 1 1 1 base=0x0\nguest\t0x%x\t90\t1\nguest\t0x%x\t10\t1\n" % (ran["rt_b"], ran["hotfn"])
        with open(self.j("prof.tsv"), "w") as f:
            f.write(tsv)
        args = ["build", self.j("prof.tsv"), "--nm", self.j("ran.elf.nm"), "--cover", "1", "-o", self.j("hw.txt")]
        if target_nm:
            args += ["--target-nm", target_nm]
        self.assertEqual(L.main(args), 0)
        with open(self.j("hw.txt")) as f:
            return L.read_layout(f.read())

    def test_lto_names_move_to_front(self):
        base = self.link(["a.o", "b.o"], L.order_file([]), "base.elf")
        priv = sorted(n for n in base if n.startswith("hotfn.lto_priv."))
        self.assertEqual(len(priv), 2, "the clashing statics are renamed by LTO")
        a = self.link(["a.o", "b.o"], L.order_file(self.layout(self.j("base.elf.nm"))), "on.elf")
        cold = min(a["rt_cold1"], a["rt_cold2"])
        for n in priv + ["rt_b"]:
            self.assertLess(a[n], cold, n + " ahead of the cold LTO functions")
        self.assertGreater(base["rt_b"], min(base["rt_cold1"], base["rt_cold2"]), "base: rt_b behind cold code")

    def test_negative_control_no_retarget(self):
        """Without --target-nm the plain -Os name `hotfn` is no section of the LTO link: the hotfn bodies stay put."""
        a = self.link(["a.o", "b.o"], L.order_file(self.layout(None)), "on.elf")
        cold = min(a["rt_cold1"], a["rt_cold2"])
        self.assertLess(a["rt_b"], cold, "plain names still move")
        self.assertTrue(any(a[n] > cold for n in a if n.startswith("hotfn.lto_priv.")),
                        "a renamed hot static stays behind cold code")

    def test_link_needs_function_sections(self):
        a = self.link(["a.o", "b.o"], L.order_file([]), "nofs.elf", fsec=False)
        b = self.link(["a.o", "b.o"], L.order_file(self.layout(self.j("nofs.elf.nm"))), "nofs2.elf", fsec=False)
        self.assertEqual(a, b, "no -ffunction-sections at link: one .text per ltrans unit, the order file is inert")

if __name__ == "__main__":
    unittest.main()
