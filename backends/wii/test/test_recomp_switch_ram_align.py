"""NX_WII_RAM_ALIGN_2M (platform/switch/src/nx_guest_memory.c): the word's arithmetic, lifted from the source and
run on the host (the mapping itself needs Horizon), and that nothing changes without the word."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent / "platform/switch/src/nx_guest_memory.c"


class RamAlign(unittest.TestCase):
    def setUp(self):
        self.text = SOURCE.read_text()

    def test_off_unless_the_word_is_exactly_1(self):
        self.assertIn('align_2m = big && !strcmp(big, "1");', self.text)
        self.assertIn("size_t slack = align_2m ? BIG_BLOCK : 0;", self.text)
        # The window only moves under the word, and a part's line is the page's without it.
        self.assertRegex(self.text, r"if \(align_2m\) \{\n    at = \(void \*\)")
        self.assertRegex(self.text, r"size_t line = align_2m && ")

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_alignment_arithmetic(self):
        line = re.search(r"size_t line = (.*?);", self.text).group(1)
        rounding = re.search(r"at = \(void \*\)\((.*?)\);\n", self.text).group(1)
        program = f"""
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
enum {{ BIG_BLOCK = 0x200000 }};
static size_t line_for(int align_2m, uint32_t rounded) {{ return {line}; }}
static uintptr_t start_for(uintptr_t found) {{ void *at = (void *)found; return (uintptr_t)({rounding}); }}
int main(void) {{
  int bad = 0;
  bad |= line_for(0, 24u << 20) != 0x1000 || line_for(0, 64u << 20) != 0x1000;       /* word off: as before */
  bad |= line_for(1, 24u << 20) != BIG_BLOCK || line_for(1, 64u << 20) != BIG_BLOCK; /* MEM1, MEM2 */
  bad |= line_for(1, 0x4000) != 0x1000 || line_for(1, 0x201000) != 0x1000;           /* small or uneven parts */
  for (uintptr_t found = 0x10000000; found < 0x10000000 + 3 * BIG_BLOCK; found += 0x1000) {{
    uintptr_t start = start_for(found);
    bad |= start < found || start - found >= BIG_BLOCK || (start & (BIG_BLOCK - 1));  /* inside the slack, on a line */
  }}
  puts(bad ? "FAILED" : "ok");
  return bad;
}}
"""
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "t.c"
            source.write_text(program)
            subprocess.run(["clang", "-w", str(source), "-o", str(Path(folder) / "t")], check=True)
            ran = subprocess.run([str(Path(folder) / "t")], capture_output=True, text=True)
            self.assertEqual(ran.returncode, 0, ran.stdout)



class CodeRegionError(unittest.TestCase):
    def test_failed_permission_moves_the_pages_back_before_free(self):
        # (review 12-31) a code-region map whose permission step fails must not free heap the window still maps
        text = SOURCE.read_text()
        part = text[text.index("static int map_part("):text.index("void guest_memory_reserve(void)")]
        perm = part.index("svcSetProcessMemoryPermission(")
        back = part.index("svcUnmapProcessCodeMemory(self, (u64)(guest_window + at), (u64)source, rounded)")
        kept = part.index("their heap is kept", back)
        self.assertLess(perm, back)
        self.assertLess(back, part.index("free(source);"))
        self.assertIn("return -1;", part[back:kept + 120])  # unmap failed: return before the free


if __name__ == "__main__":
    unittest.main()
