import io, os, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import nx_prof_sym as p

NM = """0000000000001000 T recomp_02000000
0000000000001100 T recomp_02000040
0000000000002000 T nwii::runtime::GuestMemory::read32_slow(unsigned int, unsigned int) const
0000000000002100 t ___ZNK4nwii7runtime11GuestMemory11read32_slowEjj_veneer
0000000000003000 T nwii::runtime::Executor::lean_dispatch(nwii::runtime::CPUContext&, unsigned long, unsigned long&)
0000000000004000 T nwii::runtime::CafeCoreinit::register_os(nwii::runtime::CafeRuntime&)
0000000000005000 T memcpy
0000000000006000 b some_bss
0000000000007000 T nwii::runtime::WiiURenderer::live_service()
"""

TSV = """#window 300 100 10 300 base=0x8000000 failures=0 dropped=2/0 zero=1/0
#ticks guest 40
#ticks render 20
guest\t0x1010\t30\t300
guest\t0x2004\t25\t250
guest\t0x2104\t5\t50
guest\t0x3008\t20\t200
guest\t0x4010\t10\t100
guest\t0x5000\t5\t50
guest\t!0x10\t5\t50
render\t0x7010\t10\t1000
#window 600 10 0 300 base=0x8000000 failures=0
#ticks guest 50
guest\t0x1104\t10\t1000
"""


class ProfSym(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.tsv = os.path.join(d.name, "prof.tsv")
        with open(self.tsv, "w") as f:
            f.write(TSV)

    def test_parse_windows_and_extras(self):
        w = p.parse(self.tsv)
        self.assertEqual([x["swap"] for x in w], [300, 600])
        self.assertEqual(w[0]["extra"], {"base": "0x8000000", "failures": "0", "dropped": "2/0", "zero": "1/0"})
        self.assertEqual(w[0]["ticks"], {"guest": 40, "render": 20})
        self.assertEqual(len(w[0]["rows"]), 8)

    def test_nm_lookup_bisects_text_symbols_only(self):
        t = p.SymbolTable(NM.splitlines())
        self.assertEqual(t.lookup(0x1010), "recomp_02000000")
        self.assertEqual(t.lookup(0x1100), "recomp_02000040")
        self.assertEqual(t.lookup(0x6004), "memcpy")  # the bss symbol is not a function
        self.assertIsNone(t.lookup(0x10))
        names = p.symbolise_nm("x.elf", ["0x1010", "0x2104", "0x10"], "nm", table=t)
        self.assertEqual(names["0x2104"], "___ZNK4nwii7runtime11GuestMemory11read32_slowEjj_veneer")
        self.assertEqual(names["0x10"], "?0x10")

    def test_categories(self):
        self.assertEqual(p.category("recomp_02000000"), "generated")
        self.assertEqual(p.category("___ZNK4nwii7runtime11GuestMemory11read32_slowEjj_veneer"), "paged-store")
        self.assertEqual(p.category("nwii::runtime::Executor::run_slice(x)"), "dispatch")
        self.assertEqual(p.category("nwii::runtime::CafeCoreinit::register_os(x)"), "hle")
        self.assertEqual(p.category("memcpy"), "libc/kernel")
        self.assertEqual(p.category("nwii::runtime::WiiURenderer::live_service()"), "renderer")
        self.assertEqual(p.category("something_else"), "other")

    def test_report_rollup(self):
        w = p.parse(self.tsv)
        t = p.SymbolTable(NM.splitlines())
        addrs = sorted({pc for x in w for _, pc, _ in x["rows"] if not pc.startswith("!")})
        names = p.symbolise_nm("x.elf", addrs, "nm", table=t)
        out = io.StringIO()
        cats = p.report(w, names, 5, out=out)
        g = cats["guest"]
        self.assertEqual(g["generated"], 40)
        self.assertEqual(g["paged-store"], 30)
        self.assertEqual(g["dispatch"], 20)
        self.assertEqual(g["hle"], 10)
        self.assertEqual(g["libc/kernel"], 5)
        self.assertEqual(g["!abs"], 5)
        self.assertIn("dropped=2/0", out.getvalue())
        self.assertIn("categories: generated 36.4%", out.getvalue())


if __name__ == "__main__":
    unittest.main()
