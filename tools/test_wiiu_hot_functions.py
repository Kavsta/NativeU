"""Synthetic selector tests. No game files or compiler needed."""
from pathlib import Path
import hashlib
import json
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wiiu_hot_functions as hot


class SelectionTests(unittest.TestCase):
    funcs = [
        {"start": "0x100", "end": "0x108", "instruction_count": 2},
        {"start": "0x108", "end": "0x10c", "instruction_count": 1},
    ]

    def test_exclusive_end_and_recent_scene(self):
        counts = {0x104: 24, 0x108: 5, 0x110: 1000000}
        self.assertEqual(hot.select(self.funcs, counts, 10), {0x100: 24})
        self.assertEqual(hot.select(self.funcs, counts, 10, {0x104: 23}),
                         {0x100: 24, 0x108: 5})
        with self.assertRaises(ValueError):
            hot.select(self.funcs, counts, 10, {0x104: 30})
        with self.assertRaises(ValueError):
            hot.select(self.funcs, {}, 10)

    def test_partial_build_keeps_native_functions_without_recounting(self):
        with tempfile.TemporaryDirectory() as tmp:
            prior = Path(tmp) / "prior"
            prior.write_text("100 5000000000\n")
            kept = hot.selection_starts(prior)
            self.assertEqual(hot.select(self.funcs, {0x108: 12}, 10, keep=kept),
                             {0x100: 0, 0x108: 12})
            with self.assertRaises(ValueError):
                hot.select(self.funcs, {0x108: 12}, 10, keep={0x104})
            for bad in ("100 -5", "105 1", "100 4\n100 4"):
                prior.write_text(bad)
                with self.assertRaises(ValueError):
                    hot.selection_starts(prior)

    def test_file_format_digest_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            rpx, manifest, profile, out = [Path(tmp) / name for name in
                                            ("demo", "manifest", "pcs", "output")]
            rpx.write_bytes(b"test")
            digest = hashlib.sha256(rpx.read_bytes()).hexdigest()
            manifest.write_text(json.dumps({"target": {"sha256": digest}, "functions": self.funcs}))
            for invalid in ("100 1\n100 1", "104 -1", "103 100", "100000000 1"):
                profile.write_text(invalid)
                with self.assertRaises(ValueError):
                    hot.histogram(profile)
            profile.write_text("104 24\n108 5\n")
            args = ["selector", *map(str, (rpx, manifest, profile, out))]
            with patch.object(sys, "argv", args):
                hot.main()
                self.assertEqual(out.read_text(), "00000100 24\n")
                with self.assertRaises(SystemExit):
                    hot.main()
                out.unlink()
                rpx.write_bytes(b"different")
                with self.assertRaises(SystemExit):
                    hot.main()
                self.assertFalse(out.exists())


if __name__ == "__main__":
    unittest.main()
