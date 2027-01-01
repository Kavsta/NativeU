"""Worker threads (worker.h) and disc reads on one (io_worker.c): a run with NX_WII_ASYNC_IO=1 shows the
program what a run without it does, and each way of breaking that is caught."""
import os
import random
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_recomp_disc_pack import THIRD_PARTY, library, pack_disc, write_disc

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
SOURCES = ["ios.c", "dvd.c", "di.c", "drive.c", "disc_pack.c", "title.c", "worker.c", "io_worker.c"]
SANITIZERS = {"thread": ["-fsanitize=thread"], "address": ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]}


def runtime_for_asan(folder):
    """The runtime with its guest window at 48 TiB: AddressSanitizer's shadow is over a Mac's usual place."""
    moved = folder / "runtime-asan"
    moved.mkdir()
    for path in RUNTIME.iterdir():
        (moved / path.name).symlink_to(path)
    header = moved / "guest_memory.h"
    text = header.read_text()
    header.unlink()
    header.write_text(text.replace("0x8000000000ull ", "0x300000000000ull "))
    return moved


def build(program, test, sources, *flags, replace=None, runtime=RUNTIME):
    """`replace`: {file name: (old, new)}, a mutant's changes."""
    paths = []
    for name in sources:
        path = runtime / name
        if replace and name in replace:
            old, new = replace[name]
            text = path.read_text()
            assert text.count(old) == 1, (name, old, text.count(old))
            path = program.parent / f"{program.name}_{name}"
            path.write_text(text.replace(old, new))
        paths.append(path)
    subprocess.run(["clang", str(HERE / "c" / test), *map(str, paths), "-w", "-O1", "-g", "-fwrapv", f"-I{runtime}", f"-I{HERE}",
                    "-lpthread", *flags, "-o", str(program)], check=True, capture_output=True, text=True)
    return program


def drive_stub(folder):
    """memory_watch.c wants the guest memory's own file; the tests watch nothing."""
    path = folder / "watch_stub.c"
    path.write_text("#include <stddef.h>\nint guest_flat;\nint guest_yoshi_mem;\nvoid watch_before_write(const void *at, size_t bytes) {}\n")
    return path


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class Queue(unittest.TestCase):
    def run_stress(self, *flags):
        with tempfile.TemporaryDirectory() as folder:
            program = build(Path(folder) / "queue", "test_worker.c", ["worker.c"], *flags)
            result = subprocess.run([program], capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr[-3000:])

    def test_order_wrap_and_sleep(self):
        self.run_stress()

    def test_thread_sanitizer(self):
        self.run_stress(*SANITIZERS["thread"])


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class AsyncReads(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.folder = Path(cls.temporary.name)
        noise = random.Random(5)
        cls.discs, cls.zstd_discs, cls.lz4_discs = [], [], []
        cls.zstd, cls.lz4 = library("zstd", "NX_CPAK_ZSTD"), library("lz4", "NX_CPAK_LZ4")
        if cls.zstd:
            os.environ.setdefault("NX_CPAK_ZSTD", cls.zstd)
        if cls.lz4:
            os.environ.setdefault("NX_CPAK_LZ4", cls.lz4)
        for number in range(2):  # Two discs laid out alike, with different bytes in every place.
            files = {"a/first.bin": noise.randbytes(700_000), "b/gap.bin": noise.randbytes(1_001), "c/long.bin": noise.randbytes(2_600_000),
                     "d/text.txt": (b"yarn %d " % number) * 90_000, "e/empty.bin": b"", "f/last.bin": noise.randbytes(300_000)}
            root = cls.folder / f"extracted{number}"
            cls.disc_bytes = write_disc(root, files, extras=False)
            cls.discs.append(pack_disc.pack(root, cls.folder / f"raw{number}", threads=2))
            if cls.zstd:
                cls.zstd_discs.append(pack_disc.pack(root, cls.folder / f"zstd{number}", zstd=True, chunk_kb=64, level=3, threads=2))
            if cls.lz4:
                cls.lz4_discs.append(pack_disc.pack(root, cls.folder / f"lz4{number}", lz4=True, chunk_kb=64, level=9, threads=2))
        cls.stub = drive_stub(cls.folder)
        cls.plain = cls.build("plain")

    @classmethod
    def build(cls, name, *flags, zstd=False, replace=None, runtime=RUNTIME):
        flags = [str(cls.stub), *flags]
        if zstd:  # The vendored decoders, as the consoles are built.
            flags += [str(THIRD_PARTY / "zstd/zstddeclib.c"), str(THIRD_PARTY / "lz4/lz4.c"), "-DWII_DISC_PACK_ZSTD", "-DWII_DISC_PACK_LZ4",
                      f"-I{THIRD_PARTY}/zstd", f"-I{THIRD_PARTY}/lz4"]
        return build(cls.folder / name, "test_io_worker.c", SOURCES, *flags, replace=replace, runtime=runtime)

    def run_c(self, program, seed, discs=None, timeout=90, **words):
        env = {k: v for k, v in os.environ.items() if not k.startswith("NX_WII_")}
        return subprocess.run([str(program), str(seed), *map(str, discs or self.discs), str(self.disc_bytes)], capture_output=True, text=True,
                              timeout=timeout, env={**env, **words})

    def good(self, *arguments, **words):
        result = self.run_c(*arguments, **words)
        self.assertEqual(result.returncode, 0, result.stdout[-1500:] + result.stderr[-3000:])
        self.assertTrue(result.stdout.endswith("ok\n"))
        return result

    def same(self, program, seed, **words):
        off = self.good(self.plain if "discs" not in words else program, seed, **{k: v for k, v in words.items() if k == "discs"})
        on = self.good(program, seed, NX_WII_ASYNC_IO="1", **words)
        self.assertEqual(off.stdout, on.stdout)
        self.assertIn("disc: reads on a worker", on.stderr)
        self.assertNotIn("disc: ", off.stderr)
        return off, on

    def test_the_program_sees_the_same(self):
        for seed in range(1, 5):
            for ahead in ("0", "128", "1024", "4096"):
                with self.subTest(seed=seed, ahead=ahead):
                    off, on = self.same(self.plain, seed, NX_WII_IO_AHEAD_KB=ahead)
        self.assertRegex(off.stdout, r"bad \d+: 2 0")  # The unreadable stretch was met, and reads beside it weren't.
        self.assertRegex(off.stdout, r"bad \d+: 1 ")
        self.assertIn("error 52100", off.stdout)

    def test_reading_ahead_is_used(self):
        on = self.good(self.plain, 1, NX_WII_ASYNC_IO="1")
        used = int(on.stderr.split("read ahead, ")[2 if "KiB read ahead\n" in on.stderr and on.stderr.count("read ahead, ") > 1 else 1].split()[0])
        self.assertGreater(used, 100)

    def test_other_values_of_the_word_leave_it_off(self):
        self.assertNotIn("disc: reads on a worker", self.good(self.plain, 1, NX_WII_ASYNC_IO="0").stderr)

    def test_compressed_packs(self):
        if not self.zstd:
            self.skipTest("needs libzstd")
        self.same(self.build("zstd", zstd=True), 7, discs=self.zstd_discs)

    def test_lz4_packs(self):
        if not self.lz4:
            self.skipTest("needs liblz4 for the packer")
        program = self.build("decoders", zstd=True)
        for seed in (3, 7):
            self.same(program, seed, discs=self.lz4_discs)
        # Decoding on the worker while another thread reads the counters (the log line's) as discs come and go.
        tsan = self.build("decoders_tsan", *SANITIZERS["thread"], zstd=True)
        for discs in (self.lz4_discs, self.zstd_discs or self.lz4_discs):
            self.same(tsan, 7, discs=discs, TEST_COUNTERS_THREAD="1")

    def test_thread_sanitizer(self):
        program = self.build("tsan", *SANITIZERS["thread"])
        for seed in (1, 2):
            self.same(program, seed)

    def test_address_sanitizer(self):
        self.same(self.build("asan", *SANITIZERS["address"], runtime=runtime_for_asan(self.folder)), 3)

    MUTANTS = {
        "marked done before the bytes are there": ("io_worker.c", "      ok = fill(&job);\n",
            "      dones[worker_queue_room(&done_queue)] = (Done){job.id, 1};\n      worker_queue_put(&done_queue);\n      ok = fill(&job);\n"
            "      if (ok) { worker_queue_took(&job_queue); continue; }\n"),
        "the interrupt raised by the worker": ("io_worker.c", "    worker_queue_put(&done_queue);\n", "    worker_queue_put(&done_queue);\n    { extern void raise_irq(int); raise_irq(0); }\n"),
        "read-ahead served from the wrong place": ("io_worker.c", "block->data + inside", "block->data"),
        "a stopped worker's read forgotten": ("io_worker.c", "    reading.ok = drive_read_quietly(reading.job.offset, reading.job.bytes, reading.job.out);\n",
            "    reading.ok = 1;\n"),
        "a stopped worker's read never answered": ("io_worker.c", "if (!reading.finished && left)", "if (0)"),
        "old disc's blocks kept": ("io_worker.c", "    if (job.kind == JOB_FLUSH) {\n      forget_ahead();", "    if (job.kind == JOB_FLUSH) {"),
        "the disc taken from under a read": ("io_worker.c", "  io_worker_settle();\n  if (atomic", "  return;\n  if (atomic"),
        "a request behind the ejected read left for the empty drive": ("io_worker.c", "  io_worker_settle();\n  if (atomic", "  if (reading.out) wait_for_read();\n  if (atomic"),
        "requests behind a read answered first": ("io_worker.c", "  if (!reading.out) return available()", "  if (!reading.out || rd32(request + 12) != 0x71) return available()"),
        "a failed read called good": ("io_worker.c", "      return 0;\n    }\n    done += step;", "    }\n    done += step;"),
        "the drive not busy while it reads": ("di.c", "        case READ_TAKEN: reading = 1; return;", "        case READ_TAKEN: reading = 1; control &= ~START; return;"),
        "the length moved on at once": ("di.c", "        case READ_TAKEN: reading = 1; return;", "        case READ_TAKEN: reading = 1; dma_length = 0; return;"),
        "reads handed over that nothing will finish": ("io_worker.c", "  if (!polled) return 0;\n", ""),
    }

    def test_mutants_are_caught(self):
        for number, (what, (name, old, new)) in enumerate(self.MUTANTS.items()):
            with self.subTest(what):
                program = self.build(f"mutant{number}", replace={name: (old, new)})
                caught = False
                for seed in (1, 2, 3):
                    try:
                        result = self.run_c(program, seed, timeout=30, NX_WII_ASYNC_IO="1")
                        caught = result.returncode != 0 or result.stdout != self.good(self.plain, seed).stdout
                    except subprocess.TimeoutExpired:
                        caught = True  # Never answered.
                    if caught:
                        break
                self.assertTrue(caught)


if __name__ == "__main__":
    unittest.main()
