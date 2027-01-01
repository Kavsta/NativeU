"""Exercise the real configuration boundary without title data."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

SHARED = Path(__file__).resolve().parents[2] / "switch-swhd"


class NativeKeys(unittest.TestCase):
    @unittest.skipUnless(shutil.which("c++"), "needs a host C++ compiler")
    def test_runtime_keys(self):
        settings = SHARED / "runtime/src/yexp"
        keys = set()
        families = {"WWHD": "ENGINE", "YEXP": "RUNTIME", "PMCS": "TITLE", "SCBL": "PLATFORM"}
        qualified = {}
        for source in (SHARED / "runtime/src").rglob("*"):
            if source.suffix in {".cpp", ".c", ".h", ".hpp"}:
                keys.update(re.findall(r'"WWHD_([A-Z0-9_]+)"', source.read_text()))
                for prefix, suffix in re.findall(r'"(WWHD|YEXP|PMCS|SCBL)_([A-Z0-9_]+)"', source.read_text()):
                    qualified[f"NATIVEU_{families[prefix]}_{suffix}"] = f"{prefix}_{suffix}"
        self.assertEqual({v.split("_")[0] for v in qualified.values()}, set(families))
        self.assertIn("FPS", keys)
        cases = {"NATIVEU_SAVE_DIR": "YEXP_SAVE_DIR", "NATIVEU_GAME_DIR": "YEXP_GAME_DIR",
                 "NATIVEU_STRICT_MUL": "YEXP_STRICT_MUL", "OTHER": "OTHER"}
        for suffix in sorted(keys):
            original = "WWHD_" + suffix
            alias = "NATIVEU_" + suffix
            if alias in cases:
                alias = "NATIVEU_ENGINE_" + suffix
            cases[original] = cases[alias] = original
        cases.update(qualified)
        cases.update({"NATIVEU_ALLOW_CORE3": "YEXP_CORE3",
                      "NATIVEU_ASYNC_COPY": "WWHD_DK_ASYNC_COPY",
                      "NATIVEU_ASYNC_COPY_CORE": "WWHD_DK_ASYNC_COPY_CORE",
                      "NATIVEU_CLOCK_EXCLUSIVE": "YEXP_CLOCK_EXCLUSIVE"})
        for suffix in ("GPU_MHZ", "CPU_MHZ", "PAD_POPUP", "PAD_POINTER", "TOUCH_ON_TV",
                       "EXPORT_SHADERS", "VPAD_TOUCH", "LOAD_BOOST", "SHADER_SPEC", "HUD_LOAD"):
            cases["NATIVEU_" + suffix] = "YEXP_" + suffix
        for key in ("NATIVEU_", "NATIVEU_RUNTIME_invalid", "YEXP_PAD_POPUP", "SCBL_STATS"):
            cases[key] = key
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test"
            subprocess.run(["c++", "-std=c++17", "-I", settings, "-x", "c++", "-", "-o", exe],
                           input=r'''#include "nativeu_settings.h"
#include <iostream>
int main() {
    std::string key;
    while (std::getline(std::cin, key)) std::cout << nativeu::runtime_key(key) << '\n';
}''', text=True, check=True)
            result = subprocess.check_output([exe], input="\n".join(cases), text=True)
            self.assertEqual(result.splitlines(), list(cases.values()))
