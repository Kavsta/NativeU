"""Texture decoding: the fast loops (NX_WII_TEX_FAST=1) and the worker's share (NX_WII_TEX_WORKER=1) give the
plain loops' bytes, for every format and odd sizes, and each way of breaking them is caught."""
import os
import platform
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_recomp_io_worker import HERE, RUNTIME, SANITIZERS, runtime_for_asan

SOURCES = ["gx_hash.c", "worker.c", "tex_worker.c", "gx_tint.c"]
FAST = platform.machine() in ("arm64", "aarch64")


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class TextureDecode(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.folder = Path(cls.temporary.name)

    def build(self, name, *flags, runtime=RUNTIME, optimise="-O2"):
        program = self.folder / name
        subprocess.run(["clang", str(HERE / "c/test_texture_decode.c"), *(str(runtime / source) for source in SOURCES), "-w", optimise, "-g",
                        "-fwrapv", "-fno-strict-aliasing", f"-I{runtime}", f"-I{HERE}", "-lpthread", *flags, "-o", str(program)],
                       check=True, capture_output=True, text=True)
        return program

    def run_c(self, program, seed=1, timeout=300, **words):
        env = {k: v for k, v in os.environ.items() if not k.startswith("NX_WII_")}
        return subprocess.run([program, "check", str(seed)], capture_output=True, text=True, timeout=timeout, env={**env, **words})

    def good(self, program, seed=1, **words):
        result = self.run_c(program, seed, **words)
        self.assertEqual(result.returncode, 0, result.stdout[-1500:] + result.stderr[-3000:])
        return result

    def test_every_way_gives_the_same_bytes(self):
        program = self.build("plain")
        for seed in (1, 2, 3):
            result = self.good(program, seed, NX_WII_TEX_WORKER="1")
            helped = int(result.stderr.split(" of them the worker's")[0].split()[-1])
            self.assertGreater(helped, 0)
        self.assertNotIn("worker", self.good(program).stderr)  # Without the word there is none.

    def test_thread_sanitizer(self):
        self.good(self.build("tsan", *SANITIZERS["thread"]), NX_WII_TEX_WORKER="1")

    def test_address_sanitizer(self):
        self.good(self.build("asan", *SANITIZERS["address"], runtime=runtime_for_asan(self.folder), optimise="-O1"), NX_WII_TEX_WORKER="1")

    MUTANTS = {
        "565 rounded, not cut": ("gx_texture_fast.h", "#define F(v) (v) * 255 / 31", "#define F(v) ((v) * 255 + 15) / 31"),
        "green rounded": ("gx_texture_fast.h", "#define S(v) (v) * 255 / 63", "#define S(v) ((v) * 255 + 31) / 63"),
        "alpha of three bits": ("gx_texture_fast.h", "3 * 255 / 7, 4", "3 * 36, 4"),
        "CMPR mixed by thirds": ("gx_texture_fast.h", "vaddq_u8(rows23.val[1], channel)", "vaddq_u8(rows23.val[0], channel)"),
        "CMPR colors compared as signed": ("gx_texture_fast.h", "vcgt_u16(vget_low_u16(ends), vget_low_u16(others))",
                                           "vcgt_s16(vreinterpret_s16_u16(vget_low_u16(ends)), vreinterpret_s16_u16(vget_low_u16(others)))"),
        "CMPR equal colors taken for four": ("gx_texture_fast.h", "vcgt_u16(vget_low_u16(ends)", "vcge_u16(vget_low_u16(ends)"),
        "CMPR see-through made black": ("gx_texture_fast.h", "vshr_n_u16(vadd_u16(triple, vadd_u16(b, b)), 3), average)",
                                        "vshr_n_u16(vadd_u16(triple, vadd_u16(b, b)), 3), vdup_n_u16(0))"),
        "I4 pixels swapped": ("gx_texture_fast.h", "fast_grey_row(vzip1_u8(high, low), to);", "fast_grey_row(vzip1_u8(low, high), to);"),
        "an edge tile written whole": ("gx_texture_fast.h", "uint32_t columns = width - x < tw ? width - x : tw,", "uint32_t columns = tw,"),
        "RGBA8's halves swapped": ("gx_texture_fast.h", "{1, 16, 17, 0, 3,", "{0, 16, 17, 1, 3,"),
        "a run from the wrong place": ("gx_texture.c", "(size_t)index * job->run_bytes", "(size_t)(index & ~4u) * job->run_bytes"),
        "a run of rows short": ("gx_texture.c", "rows = left < job->run_rows ? left : job->run_rows;", "rows = left < job->run_rows ? left & ~1u : job->run_rows;"),
        "the picture taken before the worker's run is done": ("tex_worker.c", "memory_order_acquire) != count) {", "memory_order_acquire) + 1 < count) {"),
        "a run taken twice": ("tex_worker.c", "run(job, next);", "run(job, next ? next - 1 : 0);"),
        "the last run left out": ("tex_worker.c", "line_of(++image, 0, count)", "line_of(++image, 0, count - (count > 5))"),
    }

    def test_mutants_are_caught(self):
        for number, (what, (name, old, new)) in enumerate(self.MUTANTS.items()):
            if name == "gx_texture_fast.h" and not FAST:
                continue
            with self.subTest(what):
                moved = self.folder / f"mutant{number}"
                moved.mkdir()
                for path in RUNTIME.iterdir():
                    (moved / path.name).symlink_to(path)
                text = (RUNTIME / name).read_text()
                self.assertEqual(text.count(old), 1)
                (moved / name).unlink()
                (moved / name).write_text(text.replace(old, new))
                program = self.build(f"program{number}", runtime=moved)
                try:
                    self.assertNotEqual(self.run_c(program, timeout=30, NX_WII_TEX_WORKER="1").returncode, 0)
                except subprocess.TimeoutExpired:
                    pass  # Waits for good on a run nobody takes.


if __name__ == "__main__":
    unittest.main()
