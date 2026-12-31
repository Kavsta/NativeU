"""Run with python3 -B -m unittest test_fountain from this directory."""
import csv
from pathlib import Path
import tempfile
import unittest

from fountain import measure

ROOT = Path(__file__).resolve().parent.parent


class FountainTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.log = self.root / "yexp.log"
        self.log.write_text(
            "[route] swap 100: mark blue\n[route] swap 700: mark port\n"
            "GamePad screen: 1280x720\n0 unimplemented imports hit\n"
            "[exit] leaving: PMCS_PORT_COMPLETE\n[exit] last.txt: test status=ok exit=0 run=test\n"
            + "".join(f"gpu frame={i} period=30 busy_ms=23.0\n" for i in range(30, 1650, 30))
        )
        self.rows = [[i, i * 33333333, 1, 0, 1] for i in range(1650)]

    def run_score(self):
        with (self.root / "pmcs-frames.csv").open("w", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(("guest_swap", "ns", "scale", "movie", "picture"))
            writer.writerows(self.rows)
        return measure(self.root)

    def test_windows_and_units(self):
        result = self.run_score()
        self.assertEqual([r[1] for r in result], [76, 121, 72, 276])
        self.assertAlmostEqual(result[-1][2], 30, places=5)
        self.assertEqual(result[-1][6:8], (0, 23.0))

    def test_reject_malformed_windows(self):
        for field, value in enumerate((1499, 0, .75, 1, 0)):
            with self.subTest(field=field):
                old = self.rows[1500][field]
                self.rows[1500][field] = value
                with self.assertRaises(ValueError):
                    self.run_score()
                self.rows[1500][field] = old

    def test_reject_bad_exit(self):
        self.log.write_text(self.log.read_text().replace("exit=0", "exit=1"))
        with self.assertRaises(ValueError):
            self.run_score()

    def test_player_has_no_automation(self):
        lines = (ROOT / "variants/player/player.env.example").read_text().splitlines()
        cfg = dict(line.split("=", 1) for line in lines)
        self.assertEqual(len(lines), len(cfg))
        self.assertTrue(all(key.startswith("NATIVEU_") for key in cfg))
        self.assertEqual(cfg["NATIVEU_FPS"], "0")
        self.assertEqual(cfg["NATIVEU_SAVE_DIR"], "sdmc:/switch/pmcs-eu/save")
        self.assertEqual(cfg["NATIVEU_GAMEPAD"], "1")
        self.assertEqual(cfg["NATIVEU_SKIP_MOVIE"], "0")
        self.assertEqual(cfg["NATIVEU_DK_UF_CACHE"], "1")
        for key in cfg:
            self.assertFalse(key.startswith(("NATIVEU_ROUTE", "NATIVEU_EXIT", "NATIVEU_REMOTE",
                                             "NATIVEU_PORT_SWAPS", "NATIVEU_RUN_SHOTS", "NATIVEU_READY_CLOCK")))


if __name__ == "__main__":
    unittest.main()
