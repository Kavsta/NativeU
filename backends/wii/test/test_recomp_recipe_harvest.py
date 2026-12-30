"""wii_recipe_harvest.py (kirbyplay1230): the console's recipe harvest text back into shaders.bin, on synthetic
records; and the console's writer (nx_wii_recipe_harvest) and this reader agree on the format."""
import importlib.util
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
TOOL = HERE.parent / "platform/switch/tools/wii_recipe_harvest.py"
PLATFORM = HERE.parent / "platform/switch/src"
RUNTIME = HERE.parent / "recomp/runtime"


def load():
    spec = importlib.util.spec_from_file_location("wii_recipe_harvest", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def header(size=8, title=1):
    return b"WRSR" + (1).to_bytes(4, "little") + size.to_bytes(4, "little") + title.to_bytes(4, "little") + bytes(16)


WRITER = r'''
#include <stdio.h>
#include <string.h>
#include "nx_wii.h"
void nx_wii_log(const char *format, ...) { (void)format; }
int main(int count, char **arguments) {
  unsigned char header[32] = "WRSR", record[600];
  header[4] = 1; header[8] = 600 & 255; header[9] = 600 >> 8;
  for (int i = 0; i < 500; i++) {
    for (int j = 0; j < 600; j++) record[j] = (unsigned char)(i * 7 + j + (i % 3 == 0 ? 0 : i));
    if (nx_wii_recipe_harvest(arguments[1], "root", header, 32, record, 600)) return 1;
  }
  return 0;
}
'''


class RecipeHarvest(unittest.TestCase):
    def setUp(self):
        self.tool = load()

    def test_records_merge_once_in_order_with_base_first(self):
        h = header()
        base = h + b"A" * 8 + b"B" * 8
        text = f"H {h.hex()}\nR {(b'B' * 8).hex()}\nR {(b'C' * 8).hex()}\nR {(b'C' * 8).hex()}\n"
        data, read, new, torn = self.tool.merge(base, [text])
        self.assertEqual(data, h + b"A" * 8 + b"B" * 8 + b"C" * 8)
        self.assertEqual((read, new, torn), (3, 1, 0))

    def test_torn_and_wrong_lines_are_skipped(self):
        h = header()
        text = f"H {h.hex()}\nR {(b'D' * 8).hex()}\nR {(b'E' * 7).hex()}\nR zz\nX 00\nR {(b'F' * 8).hex()[:-3]}"
        data, read, new, torn = self.tool.merge(b"", [text])
        self.assertEqual(data, h + b"D" * 8)
        self.assertEqual((read, new, torn), (1, 1, 4))

    def test_records_before_a_header_and_files_without_one(self):
        data, read, new, torn = self.tool.merge(b"", [f"R {(b'D' * 8).hex()}\n"])
        self.assertEqual((data, read, torn), (b"", 0, 1))

    def test_another_title_is_refused(self):
        text_a = f"H {header(title=1).hex()}\nR {(b'D' * 8).hex()}\n"
        text_b = f"H {header(title=2).hex()}\nR {(b'E' * 8).hex()}\n"
        with self.assertRaises(ValueError):
            self.tool.merge(b"", [text_a, text_b])
        with self.assertRaises(ValueError):
            self.tool.merge(header(title=2) + b"Z" * 8, [text_a])

    def test_record_size_comes_from_the_header(self):
        h = header(size=3)
        data, read, new, torn = self.tool.merge(b"", [f"H {h.hex()}\nR 010203\nR {(b'D' * 8).hex()}\n"])
        self.assertEqual(data, h + bytes([1, 2, 3]))
        self.assertEqual(torn, 1)

    def test_main_reads_run_folders(self):
        with tempfile.TemporaryDirectory() as folder:
            run = Path(folder) / "runs_kirby-1"
            run.mkdir()
            h = header()
            (run / "recipes-harvest-00.txt").write_text(f"H {h.hex()}\nR {(b'G' * 8).hex()}\n")
            (run / "recipes-harvest-01.txt").write_text(f"H {h.hex()}\nR {(b'H' * 8).hex()}\n")
            (run / "kirby.log").write_text("R not this\n")
            out = Path(folder) / "shaders.bin"
            self.assertEqual(self.tool.main([str(out), str(run)]), 0)
            self.assertEqual(out.read_bytes(), h + b"G" * 8 + b"H" * 8)
            empty = Path(folder) / "empty.txt"
            empty.write_text("")
            self.assertEqual(self.tool.main([str(Path(folder) / "none.bin"), str(empty)]), 1)

    def test_several_title_data_files_merge(self):
        """A player build writes no harvest files: the title data's shaders.bin of several sessions merge with --base."""
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            h = header()
            one, two = folder / "one.bin", folder / "two.bin"
            one.write_bytes(h + b"A" * 8 + b"B" * 8)
            two.write_bytes(h + b"B" * 8 + b"C" * 8 + b"D" * 3)  # A torn last record is left out.
            out = folder / "shaders.bin"
            self.assertEqual(self.tool.main([str(out), "--base", str(one), "--base", str(two)]), 0)
            self.assertEqual(out.read_bytes(), h + b"A" * 8 + b"B" * 8 + b"C" * 8)
            other = folder / "other.bin"
            other.write_bytes(header(title=2) + b"E" * 8)
            self.assertEqual(self.tool.main([str(out), "--base", str(one), "--base", str(other)]), 2)  # Another title.
            zero = folder / "zero.bin"
            zero.write_bytes(header(size=0))
            self.assertEqual(self.tool.main([str(out), "--base", str(zero)]), 2)  # No record size: refused, no loop.
            self.assertEqual(self.tool.main([str(out), "--base", str(one), "--base", str(zero)]), 2)  # Second place too.
            short = folder / "short.bin"
            short.write_bytes(h[:20])
            self.assertEqual(self.tool.main([str(out), "--base", str(one), "--base", str(short)]), 2)
            self.assertEqual(self.tool.main([str(out), "--base", str(folder / "missing.bin")]), 2)
            self.assertEqual(self.tool.bin_as_text(b"short"), "")
            with self.assertRaises(SystemExit):
                self.tool.main([str(out)])  # Nothing to read.

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_console_writer_round_trip(self):
        """nx_wii_recipe_harvest's own output, in several chunks, reads back to the same records."""
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / "writer.c").write_text(WRITER)
            run = folder / "run"
            run.mkdir()
            subprocess.run(["clang", "-w", "-O1", f"-I{PLATFORM}", f"-I{RUNTIME}", str(folder / "writer.c"), str(PLATFORM / "nx_portable.c"),
                            "-o", str(folder / "writer")], check=True, capture_output=True, text=True)
            subprocess.run([str(folder / "writer"), str(run)], check=True)
            files = sorted(run.glob("recipes-harvest-*.txt"))
            self.assertEqual(len(files), 3)  # 500 lines of 1203 bytes pass 256 KiB twice.
            for f in files:
                self.assertTrue(f.read_text().startswith("H 57525352"))
            data, read, new, torn = self.tool.merge(b"", [f.read_text() for f in files])
            self.assertEqual((read, torn), (500, 0))
            want = [bytes((i * 7 + j + (0 if i % 3 == 0 else i)) & 255 for j in range(600)) for i in range(500)]
            unique = list(dict.fromkeys(want))
            self.assertEqual(data[32:], b"".join(unique))
            self.assertEqual(new, len(unique))


if __name__ == "__main__":
    unittest.main()
