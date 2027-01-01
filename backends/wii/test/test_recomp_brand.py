"""The NativeU branding of Wii titles: window and FPS line, start-up card, log, app bundle and NRO names."""
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
ROOT = HERE.parents[2]
RUNTIME = HERE.parent / "recomp/runtime"
sys.path.insert(0, str(HERE.parent / "recomp/tools"))
import brand_app  # noqa: E402
import window_title  # noqa: E402

NAMES = {"wii-epic-yarn": "NativeU - Kirby's Epic Yarn", "wii-boom-blox": "NativeU - Boom Blox"}
LAUNCH = '#!/bin/bash\nset -eu\nif [[ -z "${WII_RECOMP_WINDOW_TITLE+x}" ]]; then export WII_RECOMP_WINDOW_TITLE=old; fi\nexec true "$@"\n'


class Brand(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    @unittest.skipUnless(shutil.which("clang"), "needs clang")
    def test_title_strings(self):
        program = self.folder / "program"
        subprocess.run(["clang", str(HERE / "c/test_window_title.c"), "-o", str(program)], check=True,
                       capture_output=True, text=True)
        result = subprocess.run([str(program)], capture_output=True, text=True, timeout=20)
        self.assertEqual((result.returncode, result.stdout), (0, "ok\n"), result.stderr)

    def test_every_title_has_a_branded_name(self):
        for folder, wanted in NAMES.items():
            name = window_title.profile_name((ROOT / "configs" / folder / "title.toml").read_text())
            self.assertEqual(window_title.format_title(name), wanted)

    def test_runtime_uses_the_shared_title(self):
        window = (RUNTIME / "window.c").read_text()
        self.assertIn("wii_title(title, sizeof title);", window)
        self.assertRegex(window, r"glfwCreateWindow\([^;]*, title, 0, 0\)")
        self.assertIn('fprintf(stderr, "%s\\n", title);', window)  # The log's banner.
        self.assertIn('fprintf(stderr, "FPS %s\\n", line);', window)
        self.assertIn("glfwSetWindowTitle(window, line)", window)
        self.assertIn("window_title_frames(shown, seconds);", (RUNTIME / "gx_draw.c").read_text())
        card = (RUNTIME / "gx_metal.m").read_text()
        self.assertIn("wii_title(title, sizeof title);", card)
        self.assertIn("[heading drawAtPoint:", card)
        self.assertIn("card_title(vk.frame->staging.mapped + at, (int)width, (int)height, title);",
                      (RUNTIME / "gx_vulkan.c").read_text())
        for source in ("window.c", "controllers.c"):
            self.assertNotRegex((RUNTIME / source).read_text(), r'"[^"\n]*Wii Recomp')

    def test_switch_names(self):
        cmake = (HERE.parent / "platform/switch/CMakeLists.txt").read_text()
        self.assertIn('wii_display_name(_display_name "${NX_WII_DISPLAY_NAME}" "${NX_WII_TITLE_PROFILE}" "${NX_WII_NAME}")', cmake)
        self.assertRegex(cmake, r'nx_generate_nacp\([^)]*NAME "\$\{_display_name\}" AUTHOR "NativeU"')

    @unittest.skipUnless(shutil.which("cmake"), "needs cmake")
    def test_switch_menu_name(self):
        module = HERE.parent / "platform/switch/title_name.cmake"
        script = self.folder / "name.cmake"
        script.write_text(f'include("{module}")\nwii_display_name(name "${{GIVEN}}" "${{PROFILE}}" kirby)\nmessage("${{name}}")\n')
        profile = ROOT / "configs/wii-epic-yarn/title.toml"
        for given, path, wanted in (("", "", "NativeU - kirby"), ("", profile, NAMES["wii-epic-yarn"]), ("Mine", profile, "Mine")):
            run = subprocess.run(["cmake", f"-DGIVEN={given}", f"-DPROFILE={path}", "-P", str(script)],
                                 capture_output=True, text=True, timeout=30)
            self.assertEqual(run.stderr, wanted + "\n", run.stdout)

    def app(self):
        app = self.folder / "BoomBlox.app"
        (app / "Contents/MacOS").mkdir(parents=True)
        (app / "Contents/MacOS/Launch").write_text(LAUNCH)
        (app / "Contents/Info.plist").write_bytes(plistlib.dumps({"CFBundleName": "BoomBlox", "CFBundleExecutable": "Launch"}))
        return app

    def test_brand_app(self):
        app = self.app()
        profile = self.folder / "title.toml"
        profile.write_text('display_name = "Kirby\'s Epic Yarn"\n')
        for _ in range(2):  # Again changes nothing.
            brand_app.main([str(app), str(profile), "--no-sign"])
        plist = plistlib.loads((app / "Contents/Info.plist").read_bytes())
        self.assertEqual((plist["CFBundleName"], plist["CFBundleDisplayName"], plist["CFBundleExecutable"]),
                         (NAMES["wii-epic-yarn"], NAMES["wii-epic-yarn"], "Launch"))
        script = (app / "Contents/MacOS/Launch").read_text()
        self.assertEqual(len(re.findall("export WII_RECOMP_WINDOW_TITLE=", script)), 1)
        for preset, wanted in (({}, NAMES["wii-epic-yarn"]), ({"WII_RECOMP_WINDOW_TITLE": "mine"}, "mine")):
            run = subprocess.run(["bash", "-c", script.replace('exec true "$@"', 'echo "$WII_RECOMP_WINDOW_TITLE"')],
                                 capture_output=True, text=True, env={"PATH": "/usr/bin:/bin", **preset})
            self.assertEqual(run.stdout, wanted + "\n", run.stderr)

    def test_brand_app_changes_nothing_it_cannot_finish(self):
        app = self.app()
        (app / "Contents/MacOS/Launch").write_text("#!/bin/bash\n")
        before = (app / "Contents/Info.plist").read_bytes()
        with self.assertRaises(ValueError):
            brand_app.brand(app, ROOT / "configs/wii-boom-blox/title.toml")
        self.assertEqual((app / "Contents/Info.plist").read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
