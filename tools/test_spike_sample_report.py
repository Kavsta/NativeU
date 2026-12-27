import contextlib
import io
import os
import tempfile
import unittest
from pathlib import Path

try:
    from . import spike_sample_report as ssr
except ImportError:
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import spike_sample_report as ssr


class SpikeSampleReportTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        d = Path(folder.name)
        self.exe = d / 'runner'
        self.exe.write_text('x')
        self.sample = d / 'spike_sample.txt'
        # nm cache next to the sample (newer than the exe, so nm is not run)
        nm = Path(str(self.sample) + '.nm')
        nm.write_text('0000000100000000 T _main\n'
                      '0000000100001000 T _recomp_02000100\n'
                      '0000000100002000 T _recomp_02000200\n'
                      '0000000100003000 T _wait_helper\n')
        os.utime(self.exe, (1, 1))
        self.funcs = d / 'funcs.txt'
        self.funcs.write_text('02000100\n')
        self.syms = d / 'syms.txt'
        self.syms.write_text('C00052A8 0 GX2DrawDone\n')
        # 2 spike frames of 30 ms (frames 5, 9), 8 normal frames; us=1000
        self.sample.write_text(
            '# spikesample slide=0 us=1000 thresh_ms=20.0 frames=10 spike_frames=2 spike_ms=60 normal_ms=133 '
            'samples=40 spike_samples=20 dropped=0\n'
            'F 5 30.00\nF 9 300.00\n'
            # spike: 6 samples guest block 02000200 (function 02000100), 4 waiting in DrawDone (pc in a system
            # library, first runner frame = _wait_helper), frame 9 = 10 samples of DrawDone
            'S 100002010 0 100000010 01000000 6 00000000 00000000 5\n'
            'S 1f0000000 0 100003010 01000000 4 C00052A8 02000300 5\n'
            'S 1f0000000 0 100003010 01000000 10 C00052A8 02000300 9\n'
            'A 100002010 0 100000010 01000000 22 00000000 00000000 0\n'
            'A 1f0000000 0 100003010 01000000 18 C00052A8 02000300 0\n')

    def run_report(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = ssr.main([str(self.sample), str(self.exe), '--funcs', str(self.funcs),
                           '--rpx-syms', str(self.syms), *extra])
        self.assertEqual(rc, 0)
        return out.getvalue()

    def test_attribution_and_ms(self):
        text = self.run_report('--import-detail')
        # 20 spike samples over 2 spike frames = 10 ms; normal (40-20)/8 = 2.5 ms
        self.assertIn('spike 10.00 normal 2.50', text)
        self.assertIn('fn_02000100', text)
        self.assertIn('import:GX2DrawDone @syslib<-_wait_helper', text)
        # per-frame table lists both spike frames with their ms
        self.assertRegex(text, r'\n\s+5\s+30\.0\s+10\.0\s+fn_02000100 6\.0')
        self.assertRegex(text, r'\n\s+9\s+300\.0\s+10\.0\s+import:GX2DrawDone')

    def test_max_ms_drops_long_frames(self):
        text = self.run_report('--max-ms', '100')
        self.assertIn('left out 1 spike frames > 100 ms: 300', text)
        # frame 5 only: 10 samples over 1 spike frame; normal stays (40-20)/8 (frame 9 leaves A too)
        self.assertIn('spike 10.00 normal 2.50', text)
        self.assertNotRegex(text, r'\n\s+9\s+300\.0')


    def test_thread_filter(self):
        # lock60c: render-thread rows (FFFFFFFE) are selected or left out by --thread
        with open(self.sample, 'a') as f:
            f.write('S 100003010 0 0 FFFFFFFE 8 00000000 00000000 5\n'
                    'A 100003010 0 0 FFFFFFFE 8 00000000 00000000 0\n')
        text = self.run_report('--thread', 'FFFFFFFE')
        self.assertIn('runtime:wait_helper', text)
        self.assertNotIn('fn_02000100', text)
        self.assertIn('spike 4.00 normal 0.00', text)
        text = self.run_report('--thread', '-FFFFFFFE')
        self.assertNotIn('runtime:wait_helper', text)
        self.assertIn('spike 10.00 normal 2.50', text)


if __name__ == '__main__':
    unittest.main()
