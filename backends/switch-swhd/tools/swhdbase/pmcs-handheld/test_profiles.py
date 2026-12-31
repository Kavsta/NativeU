"""Offline regression checks with synthetic inputs only."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

from port_camera import camera_sources, CAMERA_SHA256
from port_lighting import bundle, inputs, SOURCE_SHA256

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import pmcs_movie_drain as audio


class ProfileTests(unittest.TestCase):
    def test_native_only(self):
        def settings(name):
            lines = (HERE / (name + ".env.example")).read_text().splitlines()
            values = dict(line.split("=", 1) for line in lines)
            self.assertEqual(len(values), len(lines))
            self.assertTrue(all(key.startswith("NATIVEU_") for key in values))
            return values
        native = settings("native720")
        dynamic = settings("handheld")
        self.assertEqual(native["NATIVEU_DK_UF_CACHE"], "1")
        self.assertEqual(native["NATIVEU_DYNAMIC_RES"], "0")
        self.assertEqual(dynamic["NATIVEU_DYNAMIC_RES"], "0.75")
        self.assertEqual(dynamic["NATIVEU_HANDHELD_FILTER"], "phase")
        self.assertNotIn("NATIVEU_DK_UF_CACHE", dynamic)

    def test_variants_require_matching_inputs(self):
        self.assertEqual(len(CAMERA_SHA256), 7)
        self.assertEqual(len(SOURCE_SHA256), 3)
        self.assertLess(SOURCE_SHA256.items(), CAMERA_SHA256.items())
        with self.assertRaises(ValueError):
            camera_sources({})
        with self.assertRaisesRegex(ValueError, "Unexpected shader"):
            camera_sources(dict.fromkeys(CAMERA_SHA256, "invalid"))

    def test_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "translated"
            key = "0000000000000001"
            source = {key: "synthetic"}
            data = bundle(source)
            file.write_bytes(data)
            expected = {key: hashlib.sha256(b"synthetic").hexdigest()}
            self.assertEqual(inputs(file, expected), source)
            file.write_bytes(data + data[4:])
            with self.assertRaisesRegex(ValueError, "duplicate"):
                inputs(file, expected)
            file.write_bytes(data[:-1])
            with self.assertRaisesRegex(ValueError, "truncated"):
                inputs(file, expected)

    def test_drain_guard_preserves_unmatched_units(self):
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "code_036.c"
            file.write_bytes(b"different revision")
            with self.assertRaises(ValueError):
                audio.apply(file)
            link = file.with_suffix(".link")
            link.symlink_to(file)
            with self.assertRaisesRegex(ValueError, "regular"):
                audio.apply(link)
            self.assertEqual(file.read_bytes(), b"different revision")


if __name__ == "__main__":
    unittest.main()
