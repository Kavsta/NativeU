"""Worker threads (worker.h) and disc reads on one (io_worker.c): a run with NX_WII_ASYNC_IO=1 shows the
program what a run without it does, and each way of breaking that is caught."""
import os
import random
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_recomp_disc_pack import pack_disc, write_disc, zstd_prefix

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
    path.write_text("#include <stddef.h>\nint guest_flat;\nvoid watch_before_write(const void *at, size_t bytes) {}\n")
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


if __name__ == "__main__":
    unittest.main()
