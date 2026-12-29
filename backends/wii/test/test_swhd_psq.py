# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""SWHD-form paired-single accesses (runtime/swhd/swhd_ppc.h), with and without WII_SWHD_PS_BYVALUE: against cpu.h's, bit
for bit (test/c/test_swhd_psq.c), mutants of them, and what a matrix-like function becomes in devkitA64's assembly
(test/c/swhd_psq_probe.c). Everything here is synthetic."""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
import test_recomp_swhd as base  # noqa: E402

RUNTIME = base.RUNTIME


class AccessorsTest(unittest.TestCase):
    ARMS = [[], ["-DWII_SWHD_PS_BYVALUE"], ["-DWII_SWHD_PS_BYVALUE", "-DWII_SWHD_MEM_INLINE", "-O2"]]

    def run_psq(self, flags, include_first=None):
        with tempfile.TemporaryDirectory() as folder:
            return base.run_c(HERE / "c/test_swhd_psq.c", Path(folder) / "psq", flags, include_first)

    def test_same_as_cpu_h(self):
        for flags in self.ARMS:
            with self.subTest(flags=flags):
                r = self.run_psq(flags)
                self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    def test_glue(self):
        with tempfile.TemporaryDirectory() as folder:
            r = base.run_c(HERE / "c/test_swhd_glue.c", Path(folder) / "glue", ["-DWII_SWHD_PS_BYVALUE"])
            self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])

    MUTANTS = [
        ("if (__builtin_expect(__builtin_isunordered(x, y), 0))", "if (x != x)"),
        ("if (__builtin_expect(__builtin_isunordered(x, y), 0))", "if (y != y)"),
        ("if (__builtin_expect(__builtin_isunordered(v0, v1), 0))", "if (v0 != v0)"),
        ("if (__builtin_expect(__builtin_isunordered(v0, v1), 0))", "if (v1 != v1)"),
        ("return bits & 0x7f800000u ? bits : bits & 0x80000000u;\n}\nstatic inline __attribute__((always_inline)) void psq_load_plain",
         "return bits;\n}\nstatic inline __attribute__((always_inline)) void psq_load_plain"),
        ("return bits & 0x7f800000u ? bits : bits & 0x80000000u;\n}\nstatic inline __attribute__((always_inline)) void psq_load_plain",
         "return bits & 0x7f800000u ? bits : 0;\n}\nstatic inline __attribute__((always_inline)) void psq_load_plain"),
        ("if (w) { *p0 = ppc_lfs_value(a); *p1 = 1.0; return; }", ""),
        ("if (w) { st32(ea, double_to_single_flushed(v0)); return; }", ""),
        ("v.second = w ? 1.0 :", "v.second ="),
        ("double factor = ps_power_of_two(-ps_scale((g >> 24) & 63));\n    PsPair v;", "double factor = ps_power_of_two(-ps_scale((g >> 8) & 63));\n    PsPair v;"),
        ("PSQ_GENERAL void psq_store_general(uint32_t g, double v0, double v1, uint32_t ea, int w) {\n    int type = g & 7;",
         "PSQ_GENERAL void psq_store_general(uint32_t g, double v0, double v1, uint32_t ea, int w) {\n    int type = (g >> 16) & 7;"),
        ("    st32(ea, a);\n    st32(ea + 4, b);", "    st32(ea + 4, b);\n    st32(ea, a);"),
    ]

    def test_mutants_are_caught(self):
        source = (RUNTIME / "swhd/swhd_ppc.h").read_text()
        for old, new in self.MUTANTS:
            with self.subTest(new=new[:70]), tempfile.TemporaryDirectory() as folder:
                self.assertIn(old, source)
                (Path(folder) / "swhd").mkdir()
                for h in (RUNTIME / "swhd").glob("*.h"):
                    text = source.replace(old, new, 1) if h.name == "swhd_ppc.h" else h.read_text()
                    (Path(folder) / "swhd" / h.name).write_text(text.replace('"../cpu.h"', f'"{RUNTIME / "cpu.h"}"'))
                r = self.run_psq(["-DWII_SWHD_PS_BYVALUE"], folder)
                self.assertNotEqual(r.returncode, 0, "survived: " + new)


@unittest.skipUnless(base.GCC, "needs devkitA64 (DEVKITPRO)")
class CodegenTest(unittest.TestCase):
    """A matrix-like function (test/c/swhd_psq_probe.c) as the Switch title is compiled."""

    def asm(self, *flags, whole=False):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / "probe.s"
            subprocess.run([str(base.GCC), "-S", "-O3", "-mcpu=cortex-a57", "-fPIC", "-w", "-fno-strict-aliasing", "-fwrapv",
                            "-ffp-contract=off", "-ffunction-sections", "-D__SWITCH__", "-DWII_SWHD_MEM_INLINE", f"-I{RUNTIME}",
                            f"-I{base.WII / 'platform/switch/include'}", *flags, str(HERE / "c/swhd_psq_probe.c"), "-o", str(out)],
                           check=True, capture_output=True, text=True)
            text = out.read_text()
        if whole:
            return text
        # GCC lays the likely path out first, up to the first return; hardware, NaNs and the general forms follow it.
        return re.search(r"^s_probe:\n(.*?^\tret)", text, re.S | re.M).group(1)

    def test_split_cold(self):
        # the second body leaves the function's hot section
        def hot(text):
            return len(re.findall(r"^\t[a-z]", text[text.index("\ns_probe:"):].split(".section\t.text.unlikely")[0], re.M))
        flags = ("-DWII_SWHD_PS_BYVALUE", "-DPROBE_PLAIN")
        together = self.asm(*flags, whole=True)
        apart = self.asm(*flags, "-freorder-blocks-and-partition", "-DWII_SWHD_SPLIT_COLD", whole=True)
        self.assertLess(hot(apart), 0.6 * hot(together), "%d -> %d" % (hot(together), hot(apart)))

    @staticmethod
    def stack(body):
        return len(re.findall(r"^\s+(?:ldr|str|ldp|stp|ldur|stur)\s.*\[sp", body, re.M))  # the frame's own among them

    def test_by_value_keeps_floats_in_registers(self):
        before, after = self.asm(), self.asm("-DWII_SWHD_PS_BYVALUE")
        self.assertLess(self.stack(after), self.stack(before) // 2, "%d -> %d" % (self.stack(before), self.stack(after)))

    def test_plain_has_no_gqr_test(self):
        at = "4320"  # offsetof(Cpu, spr[912])
        tested = self.asm("-DWII_SWHD_PS_BYVALUE")
        plain = self.asm("-DWII_SWHD_PS_BYVALUE", "-DPROBE_PLAIN")
        self.assertGreater(len(re.findall(at, tested)), 1)
        self.assertEqual(len(re.findall(at, plain)), 1)
        self.assertLess(len(plain.splitlines()), len(tested.splitlines()))


if __name__ == "__main__":
    unittest.main()
