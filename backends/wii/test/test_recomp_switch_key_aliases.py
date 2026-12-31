"""The NativeU key standardisation (NATIVEU_WII_* / NATIVEU_WII_ENGINE_* in env.txt, NATIVEU_* in the SWHD env.txt)
keeps every word the runtimes read: a legacy key reads as itself, and its NativeU name reads as the legacy key.
Synthetic key lists from the sources only; no title data."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
WII = HERE.parent
PLATFORM = WII / "platform/switch/src"
RUNTIME = WII / "recomp/runtime"
SWHD = WII.parent / "switch-swhd/runtime/src"
PRESET = WII.parent.parent / "configs/wii-epic-yarn/env.txt"

# Words added 12-30/31 whose names the title profiles and run scripts use (Kirby smooth, recipes, log, boost).
OURS = ["NX_WII_SMOOTH", "NX_WII_SMOOTH_HOLD", "NX_WII_SMOOTH_MAX_SKIP", "NX_WII_CPU_BOOST", "NX_WII_SMOOTH_LOG",
        "WII_RECOMP_RECIPES_LATER", "WII_RECOMP_SMOOTH_HOLD", "WII_RECOMP_CPU_BOOST", "NX_WII_REMOTE_FRESH",
        "NX_WII_SHADER_PACK", "NX_WII_SHADER_FALLBACK", "NX_WII_MIX_WORKER", "NX_WII_AX_FX_FAST", "NX_WII_RAM_ALIGN_2M"]


def wii_keys():
    keys = set(OURS)
    for folder in (PLATFORM, RUNTIME):
        for source in folder.rglob("*.[ch]"):
            text = source.read_text(errors="replace")
            keys.update(re.findall(r'getenv\("((?:NX_WII|WII_RECOMP)_[A-Z0-9_]+)"\)', text))
            if source.name == "smooth.c":  # word("X") reads NX_WII_X, then WII_RECOMP_X
                for name in re.findall(r'\bword\("([A-Z0-9_]+)"\)', text):
                    keys.update({"NX_WII_" + name, "WII_RECOMP_" + name})
    return sorted(keys)


def run(source, flags, lines):
    with tempfile.TemporaryDirectory() as folder:
        program = Path(folder) / "program"
        subprocess.run([*flags, "-x", "c++" if "c++" in flags[0] else "c", "-", "-o", str(program)], input=source,
                       text=True, check=True, capture_output=True)
        return subprocess.run([str(program)], input="\n".join(lines) + "\n", text=True, check=True,
                              capture_output=True).stdout.splitlines()


WII_HARNESS = r'''#include "nx_env_line.h"
int main(void) {
  char line[512];
  while (fgets(line, sizeof line, stdin)) { line[strcspn(line, "\n")] = 0; puts(nx_env_runtime_name(line)); }
  return 0;
}'''

SWHD_HARNESS = r'''#include "nativeu_settings.h"
#include <iostream>
int main() { std::string key; while (std::getline(std::cin, key)) std::cout << nativeu::runtime_key(key) << '\n'; }'''


class WiiKeys(unittest.TestCase):
    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_legacy_and_nativeu_names_reach_the_same_key(self):
        keys = wii_keys()
        self.assertGreater(len(keys), 50)
        for word in OURS:
            self.assertIn(word, keys)
        aliases = [("NATIVEU_WII_" + k[len("NX_WII_"):]) if k.startswith("NX_WII_") else
                   ("NATIVEU_WII_ENGINE_" + k[len("WII_RECOMP_"):]) for k in keys]
        result = run(WII_HARNESS, ["clang", "-w", f"-I{PLATFORM}"], keys + aliases)
        self.assertEqual(result, keys + keys)

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_kirby_preset_gives_the_same_settings_as_before(self):
        lines = [l.strip() for l in PRESET.read_text().splitlines() if l.strip() and not l.startswith("#")]
        keys = [l.split("=", 1)[0] for l in lines]
        resolved = dict(zip(run(WII_HARNESS, ["clang", "-w", f"-I{PLATFORM}"], keys), (l.split("=", 1)[1] for l in lines)))
        self.assertEqual(resolved, {"NX_WII_MIX_WORKER": "1", "NX_WII_AX_FX_FAST": "1"})


class SwhdKeys(unittest.TestCase):
    @unittest.skipUnless(shutil.which("c++"), "needs a host C++ compiler")
    def test_yoshi_and_pmcs_words_unchanged(self):
        keys = set()
        for source in SWHD.rglob("*"):
            if source.suffix in {".cpp", ".c", ".h", ".hpp"}:
                keys.update(re.findall(r'"((?:YEXP|PMCS|SCBL|WWHD)_[A-Z0-9_]+)"', source.read_text(errors="replace")))
        # Words the Yoshi / Color Splash profiles set (12-31), present or not in this tree's sources.
        keys.update({"YEXP_PAD_MIRROR", "YEXP_PRESENT_PLAIN", "YEXP_DKSH_PACK", "YEXP_SHADER_SPEC", "YEXP_SO_FAST",
                     "YEXP_MUTEX_LEAN", "YEXP_PMCS_LZ", "YEXP_PMCS_SKIP_MOVIE", "PMCS_TV", "PMCS_PORT_SWAPS",
                     "SCBL_FSR", "SCBL_GAMEPAD", "WWHD_DK_FAST_DETILE_THICK", "WWHD_FPS", "WWHD_RES_SCALE"})
        keys = sorted(keys)
        result = run(SWHD_HARNESS, ["c++", "-std=c++17", f"-I{SWHD / 'yexp'}"], keys)
        self.assertEqual(result, keys)  # a legacy key is never renamed
        named = run(SWHD_HARNESS, ["c++", "-std=c++17", f"-I{SWHD / 'yexp'}"],
                    ["NATIVEU_AX_ELASTIC", "NATIVEU_LZ", "NATIVEU_TV", "NATIVEU_FSR", "NATIVEU_FPS"])
        self.assertEqual(named, ["YEXP_AX_ELASTIC", "YEXP_PMCS_LZ", "PMCS_TV", "SCBL_FSR", "WWHD_FPS"])


if __name__ == "__main__":
    unittest.main()
