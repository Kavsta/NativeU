import tempfile
import unittest
from pathlib import Path

from swap_profile import load, summarize, load_ftr, ftr_summary


class SwapProfileTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.log = Path(folder.name) / 'run.log'
        self.probe = self.log.with_suffix('.probe')
        self.log.write_text(
            'SWAP-TIMING swap=2 ns=100 draws=10\n'
            'EXAMPLE-HOST 3 1\nEXAMPLE-PACE 3 7000000 3000000\n'
            'SWAP-TIMING swap=3 ns=10000100 draws=14\n'
            'EXAMPLE-HOST 4 0\nEXAMPLE-PACE 4 19000000 1000000\n'
            'SWAP-TIMING swap=4 ns=30000100 draws=16\n')
        self.probe.write_text('F 3 30 1 2 3 0 9\nR 3 draw 2 5000000 400\n'
                              'F 4 17 5 0 0 1 2\nT 0 0 thread 123\n')

    def test_timing_and_nested_rows(self):
        z = summarize(load(self.log, self.probe), 3, 4)
        self.assertEqual((z['frames'], z['draws'], z['focused']), (2, 6, 1))
        self.assertEqual((z['p95_ms'], z['mean_ms'], z['wait_ms']), (20, 15, 4))
        self.assertEqual(z['instructions'], [6, 2, 3])
        self.assertEqual(z['errors'], 1)
        self.assertEqual(z['counters']['draw']['ms_per_frame'], 2.5)
        self.assertEqual(z['histogram'], [11])

    def test_generic_frame_trace(self):
        self.log.write_text(
            'FTR swap=9 ms=19.50 rt_busy=11.25 rt_cmds=47 gwait=2.50 swap_ms=4.00 cost=1\n'
            'FTR swap=10 ms=20.50 rt_busy=9.25 rt_cmds=43 gwait=1.50 swap_ms=5.00\n')
        data = load_ftr(self.log)
        z = ftr_summary(data, 9, 10)
        self.assertEqual((z['fps'], z['render_commands'], z['unknown_focus']), (50, 90, 2))
        self.assertEqual(z['mean_render_busy_ms'], 10.25)
        self.assertEqual(z['mean_fence_wait_ms'], 2)
        with self.assertRaises(ValueError):
            ftr_summary(data, 8, 10)

    def test_plain_log_and_gaps(self):
        z = summarize(load(self.log), 3, 3)
        self.assertEqual(z['fps'], 100)
        self.assertNotIn('counters', z)
        for bounds in [(2, 4), (4, 3), (3, 5)]:
            with self.assertRaises(ValueError):
                summarize(load(self.log), *bounds)

    def test_partial_or_duplicate_trace(self):
        self.probe.write_text('F 3 30 1 2 3 0\n')
        with self.assertRaises(ValueError):
            summarize(load(self.log, self.probe), 3, 4)
        self.probe.write_text(self.probe.read_text() * 2)
        with self.assertRaises(ValueError):
            load(self.log, self.probe)


if __name__ == '__main__':
    unittest.main()
