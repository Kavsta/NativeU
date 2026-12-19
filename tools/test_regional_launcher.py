"""Exercise the real launcher with synthetic local inputs and an environment recorder."""
from contextlib import redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_build as build
import native_archive as archive


class RegionalLauncherTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.game = self.root / "My Game"
        self.source = self.game / "code/game.rpx"
        self.menu = self.game / "meta/meta.xml"
        self.app = self.game / "code/app.xml"
        self.menu.parent.mkdir(parents=True)
        self.source.parent.mkdir()
        self.source.write_bytes(b"\x7fELFfixture")
        self.menu.write_text("<menu><title_id>0005000012345678</title_id>"
                             "<region>00000002</region><title_version>16</title_version></menu>")
        self.app.write_text("<app><title_id>0005000012345678</title_id>"
                            "<title_version>0010</title_version></app>")
        self.runner = self.root / "fixture"
        self.runner.write_text("#!/bin/bash\nenv\n")
        self.runner.chmod(0o755)
        self.bundle = self.root / "Test.app"
        self.user = self.root / "private"
        self.env = dict(PATH="/bin:/usr/bin", HOME=str(self.root), NWIIU_USER_DIR=str(self.user))

    def build_app(self, *options):
        args = ["native_build.py", str(self.game), "--app", str(self.bundle), *options]
        with patch.object(sys, "argv", args), patch.object(build, "run"), \
             patch.object(build, "wiiu", return_value=self.runner), \
             patch.object(build.subprocess, "check_output", return_value="/opt/homebrew\n"), \
             redirect_stdout(StringIO()):
            build.main()

    def launch(self, **extra):
        return subprocess.run([self.bundle / "Contents/MacOS/Launch"],
                              env={**self.env, **extra}, capture_output=True, text=True)

    def check_env(self, **extra):
        result = self.launch(**extra)
        self.assertEqual(result.returncode, 0, result.stderr)
        return dict(line.split("=", 1) for line in (self.user / "latest.log").read_text().splitlines()
                    if line.startswith("NWIIU_"))

    def test_defaults_and_override_boundaries(self):
        self.build_app("--language", "fr", "--country-id", "77", "--wiiu-fast")
        record = json.loads((self.bundle / "Contents/Resources/release.json").read_text())
        self.assertEqual(record["title_id"], "0005000012345678")
        self.assertEqual(record["version"], 16)
        self.assertNotIn(str(self.root), json.dumps(record))
        defaults = self.check_env()
        self.assertEqual(defaults["NWIIU_SYSTEM_REGION"], "2")
        self.assertEqual(defaults["NWIIU_COUNTRY_ID"], "77")
        self.assertEqual(defaults["NWIIU_SYSTEM_LANGUAGE"], "2")
        self.assertIn("/0005000012345678/", defaults["NWIIU_SHADER_CACHE_DIR"])
        self.assertTrue(defaults["NWIIU_SHADER_CACHE_DIR"].endswith("/v16"))
        valid = self.check_env(NWIIU_SYSTEM_REGION="1", NWIIU_SYSTEM_LANGUAGE="0",
                               NWIIU_COUNTRY_ID="255")
        invalid = self.check_env(NWIIU_SYSTEM_REGION="3", NWIIU_SYSTEM_LANGUAGE="12",
                                 NWIIU_COUNTRY_ID="256")
        for key, value in (("SYSTEM_REGION", "1"), ("SYSTEM_LANGUAGE", "0"), ("COUNTRY_ID", "255")):
            self.assertEqual(valid["NWIIU_" + key], value)
            self.assertEqual(invalid["NWIIU_" + key], defaults["NWIIU_" + key])
        self.assertEqual(valid["NWIIU_SHADER_CACHE_DIR"], defaults["NWIIU_SHADER_CACHE_DIR"])

    def test_changed_secondary_xml_and_executable_stop_before_save_access(self):
        self.build_app()
        for path in (self.app, self.menu, self.source):
            before = path.read_bytes()
            path.write_bytes(before + b" ")
            self.assertNotEqual(self.launch().returncode, 0)
            self.assertFalse(self.user.exists())
            path.write_bytes(before)

    def test_app_xml_only_with_console_override(self):
        self.menu.unlink()
        self.build_app("--system-region", "jpn")
        defaults = self.check_env()
        self.assertEqual(defaults["NWIIU_SYSTEM_REGION"], "1")
        self.assertEqual(defaults["NWIIU_SYSTEM_LANGUAGE"], "0")
        self.menu.write_text("<menu/>")
        self.assertIn("metadata changed", self.launch().stderr)

    def test_wii_variant_identity(self):
        for suffix, area in (("E", "USA"), ("P", "EUR"), ("J", "JPN"), ("K", "KOR")):
            code = f"TST{suffix}01"
            raw = (code.encode() + bytes([0, 2])).ljust(24, b"\0") + build.WII_MAGIC
            for ext, offset in (("iso", 0), ("rvz", 0x58)):
                path = self.root / ("game." + ext)
                path.write_bytes(bytes(offset) + raw)
                self.assertEqual(build.wii_release(path),
                                 dict(disc_id=code, disc_number=0, revision=2, console=area))

    def test_archive_overlay_and_wrong_physical_layer(self):
        layers = ("0005000012345678_v16", "0005000e12345678_v32")
        sha = build.sha256(self.source)

        def read(argv, stdout):
            layer, path = argv[-2:]
            if layer == layers[1] and path == "code/app.xml":
                return subprocess.CompletedProcess(argv, 3)
            if layer == layers[0]:
                stdout.write((self.game / path).read_bytes())
            else:
                stdout.write(b"<menu><title_id>0005000e12345678</title_id>"
                             b"<title_version>32</title_version></menu>")
            return subprocess.CompletedProcess(argv, 0)

        with patch.object(archive.subprocess, "check_output", side_effect=["\n".join(layers), sha]), \
             patch.object(archive.subprocess, "run", side_effect=read):
            selected, meta, digest = archive.inspect("tool", self.root / "game.wua")
            self.assertEqual(selected, layers)
            self.assertEqual(digest, sha)
            self.assertEqual(meta, build.regions.Metadata("0005000012345678", 32, None, 2, 16))
            self.app.write_text(self.app.read_text().replace("00050000", "0005000e"))
            with self.assertRaisesRegex(ValueError, "update metadata"):
                archive.read_layer("tool", self.root / "game.wua", layers[0])

    def test_archive_overrides_pinned_in_bundle(self):
        source = self.root / "game.wua"
        source.touch()
        layers = ("0005000012345678_v16",)
        meta = build.folder_metadata(self.source, strict=True)
        digest = build.sha256(self.source)
        selection = build.select_release(digest, meta)
        release = build.release_record(selection, meta, digest, source)
        with patch.object(build, "run"), patch.object(archive, "inspect", return_value=(layers, meta, digest)):
            build.package(self.bundle, "wiiu", "title-" + meta.title_id, self.runner, source,
                          Path("/opt/homebrew"), release=release, wua_layers=layers, identity=layers[0])
        env = self.check_env(NWIIU_WUA_TITLE="another", NWIIU_WUA_UPDATE="another",
                             NWIIU_WUA_RPX_SHA256="other")
        self.assertEqual(env["NWIIU_WUA_TITLE"], layers[0])
        self.assertEqual(env["NWIIU_WUA_UPDATE"], "none")
        self.assertEqual(env["NWIIU_WUA_RPX_SHA256"], digest)


if __name__ == "__main__":
    unittest.main()
