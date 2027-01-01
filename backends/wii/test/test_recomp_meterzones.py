# SPDX-License-Identifier: MPL-2.0
# (boomblox-meterzones-0102) the meter's parts + smooth marker, the gyro choices and the settings screen: their mutation
# check (mutate_meterzones.py; the C tests themselves run in test_recomp_ios_rare.py).
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class MeterZonesMutations(unittest.TestCase):
    def test_mutations_killed(self):
        result = subprocess.run([sys.executable, str(HERE / "mutate_meterzones.py")], capture_output=True, text=True, timeout=900)
        self.assertEqual(result.returncode, 0, result.stdout[-3000:])


if __name__ == "__main__":
    unittest.main()
