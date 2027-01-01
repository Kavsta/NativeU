#!/usr/bin/env python3
"""Direct level entry on desktop hosts (runtime/goto_host.c, kirbymac-parity 12-31): WII_RECOMP_GOTO_STAGE.

Synthetic data only: a made-up stage table in a guest window the test maps itself, the repo's Kirby entry-hook
profile text (addresses and offsets, no game code)."""
import os
import platform
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
RUNTIME = HERE.parent / "recomp/runtime"
TRANSLATE = HERE.parent / "recomp/translate"
PROFILE = HERE.parent.parent.parent / "configs/wii-epic-yarn/goto.txt"

HARNESS = r"""
#include <sys/mman.h>
#include "goto_host.c"

void (*volatile wii_entry_hook)(Cpu *c, uint32_t address);
static const char profile_text[] = PROFILE_TEXT;
static int give_hook = 1, give_profile = 1;
void *title_symbol(const char *name) {
  if (!strcmp(name, "wii_entry_hook")) return give_hook ? (void *)&wii_entry_hook : 0;
  if (!strcmp(name, "wii_entry_hook_profile")) return give_profile ? (void *)profile_text : 0;
  return 0;
}
static void put(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(host(a), &v, 4); }
static uint32_t get(uint32_t a) { uint32_t v; memcpy(&v, host(a), 4); return __builtin_bswap32(v); }
static Cpu c;

int main(int argc, char **argv) {
  (void)argc;
  if (mmap(GUEST_BASE, 24u << 20, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0) != GUEST_BASE) return 90;
  // r13 = 0x80500000: the game work pointer at r13-0x2388, its table pointer at +0x5F8, 51 rows of 0x30.
  put(0x80500000u - 0x2388u, 0x80400000u);
  put(0x80400000u + 0x5F8u, 0x80410000u);
  for (uint32_t i = 0; i < 51; i++) {
    put(0x80410000u + i * 0x30u, 0x534E0000u | i);           // code word 'SN' + i
    put(0x80410000u + i * 0x30u + 4, i == 50 ? 0 : 100 + i); // stage number; the last row is a room (0)
  }
  c.r[13] = 0x80500000u;
  const char *mode = argv[1];
  if (!strcmp(mode, "off")) return goto_host_start() != 0 || wii_entry_hook != 0;
  if (!strcmp(mode, "nohook")) { give_hook = 0; return goto_host_start() != 0 || wii_entry_hook != 0; }
  if (!strcmp(mode, "noprofile")) { give_profile = 0; return goto_host_start() != 0 || wii_entry_hook != 0; }
  if (!strcmp(mode, "bad")) return goto_host_start() != 0 || wii_entry_hook != 0;
  if (goto_host_start() != 1 || !wii_entry_hook) return 2;
  if (!strcmp(mode, "code")) {
    c.r[3] = 0x534E0032u; c.r[4] = 1;            // a room (row 50, number 0): not a level, passed through
    wii_entry_hook(&c, 0x80058428u);
    if (c.r[3] != 0x534E0032u || c.r[4] != 1) return 3;
    c.r[3] = 0x534E0001u; c.r[4] = 1;            // the first level (101): swapped to row 37 (stage137)
    wii_entry_hook(&c, 0x80058428u);
    if (c.r[3] != 0x534E0025u || c.r[4] != 1) return 4;
    c.r[3] = 0x80300000u; put(0x80300000u + 0x14, 137);  // its own start config: logged only, not rewritten
    wii_entry_hook(&c, 0x8005857Cu);
    if (get(0x80300000u + 0x14) != 137) return 5;
    c.r[3] = 0x534E0002u; c.r[4] = 1;            // a later level: the swap was once
    wii_entry_hook(&c, 0x80058428u);
    if (c.r[3] != 0x534E0002u) return 6;
    return 0;
  }
  if (!strcmp(mode, "config")) {                 // no enter_code seen: the level's start config is rewritten
    for (uint32_t i = 0; i < 8; i++) put(0x80300000u + 4 * i, 0xAAAAAAAAu);
    put(0x80300000u + 0x14, 101);
    c.r[3] = 0x80300000u;
    wii_entry_hook(&c, 0x8005857Cu);
    if (get(0x80300000u + 0x10) != 37 || get(0x80300000u + 0x14) != 137 || get(0x80300000u + 0x18) != 2) return 7;
    if (get(0x80300000u) != 0) return 8;         // the rest of the 0x20 bytes as the game's builder leaves them: 0
    return 0;
  }
  return 99;
}
"""


def c_string(text):
    lines = [line for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    return "\n".join('"%s\\n"' % line.replace("\\", "\\\\").replace('"', '\\"') for line in lines)


@unittest.skipUnless(shutil.which("clang") and platform.machine() in ("arm64", "aarch64", "x86_64"), "needs clang")
class GotoHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):  # UBSan only: ASan's shadow and the fixed guest window clash
        cls.folder = tempfile.TemporaryDirectory()
        source = Path(cls.folder.name) / "t.c"
        source.write_text(HARNESS.replace("PROFILE_TEXT", c_string(PROFILE.read_text())))
        cls.program = Path(cls.folder.name) / "t"
        subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-O1", "-g", "-DWII_RECOMP_DEV",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", f"-I{RUNTIME}", str(source), "-o",
                        str(cls.program)], check=True, capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    def run_mode(self, mode, stage):
        env = {k: v for k, v in os.environ.items() if k not in ("WII_RECOMP_GOTO_STAGE", "NX_WII_GOTO_STAGE")}
        env["ASAN_OPTIONS"] = "detect_leaks=0"
        if stage is not None:
            env["WII_RECOMP_GOTO_STAGE"] = stage
        return subprocess.run([str(self.program), mode], capture_output=True, text=True, env=env)

    def test_off_by_default(self):
        r = self.run_mode("off", None)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("[goto]", r.stderr)

    def test_swaps_the_first_level_once(self):
        r = self.run_mode("code", "stage137")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("[goto] on: the first level started becomes stage137", r.stderr)
        self.assertIn("-> SN?% (stage137) section 1", r.stderr)

    def test_rewrites_a_start_config_with_the_section(self):
        r = self.run_mode("config", "stage137/2")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("start config now index 37 stage137 section 2", r.stderr)

    def test_switch_name_is_read_too(self):
        env = {k: v for k, v in os.environ.items() if k != "WII_RECOMP_GOTO_STAGE"}
        env.update(NX_WII_GOTO_STAGE="stage137", ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([str(self.program), "code"], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_refusals_leave_the_hook_unset(self):
        for mode, stage, why in (("nohook", "stage137", "doesn't export wii_entry_hook"),
                                 ("noprofile", "stage137", "without entry hooks"),
                                 ("bad", "stage13x", "want stageNNN")):
            r = self.run_mode(mode, stage)
            self.assertEqual(r.returncode, 0, (mode, r.stderr))
            self.assertIn(why, r.stderr)


class Wiring(unittest.TestCase):
    def test_console_calls_it_off_the_switch_only(self):
        main = (RUNTIME / "main.c").read_text()
        at = main.index("goto_host_start();")
        self.assertIn("#if defined(WII_RECOMP_DEV) && !defined(__SWITCH__)", main[at - 100:at])
        self.assertLess(main.index("smooth_start();"), at)
        self.assertLess(at, main.index("dispatch(entry);"))
        self.assertIn('#include "goto_host.h"', main)

    def test_whole_file_is_empty_on_the_switch(self):
        text = (RUNTIME / "goto_host.c").read_text()
        self.assertLess(text.index("#if defined(WII_RECOMP_DEV) && !defined(__SWITCH__)"), text.index("#include"))

    @unittest.skipUnless(shutil.which("clang") and shutil.which("nm"), "needs clang and nm")
    def test_a_release_build_has_none_of_it(self):
        with tempfile.TemporaryDirectory() as folder:
            object_file = str(Path(folder) / "goto_host.o")
            subprocess.run(["clang", "-w", "-c", str(RUNTIME / "goto_host.c"), f"-I{RUNTIME}", "-o", object_file], check=True)
            names = subprocess.run(["nm", object_file], check=True, capture_output=True, text=True).stdout
            self.assertNotIn("goto", names.replace(object_file, ""))
        build = (TRANSLATE / "build_file.py").read_text()
        self.assertIn('if os.environ.get("WII_RECOMP_DEV") == "1":', build)
        self.assertEqual(build.count("-DWII_RECOMP_DEV"), 1)

    def test_hook_pointer_is_exported_for_a_library_title(self):
        text = (TRANSLATE / "entryhooks.py").read_text()
        self.assertIn('visibility(\\"default\\"))) void (*volatile wii_entry_hook)', text)


if __name__ == "__main__":
    unittest.main()
