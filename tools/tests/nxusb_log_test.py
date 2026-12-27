import os, sys, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import nxusb_log as n


class Reader(unittest.TestCase):
    def test_splitter_handles_split_chunks_and_crlf(self):
        s = n.LineSplitter()
        self.assertEqual(s.feed(b"abc\nde"), ["abc"])
        self.assertEqual(s.feed(b"f\r\ngh"), ["def"])
        self.assertEqual(s.feed(b"i\n\n"), ["ghi", ""])
        self.assertEqual(s.feed("\xe4\n".encode()), ["\xe4"])

    def test_bench_row(self):
        row = "A,300,300,20.000,12.000,6.000,3.000,2.000,50.00,7.0,00ff00ff00ff00ff"
        self.assertEqual(n.bench_row("nxperf: " + row), row)
        self.assertEqual(n.bench_row("nxm1: beat instr=1"), None)
        self.assertEqual(n.bench_row("nxperf: bench tag=A every=300 swaps"), None)

    def test_header_field_count_matches_runtime(self):
        self.assertEqual(n.BENCH_HEADER.count(",") + 1, 11)


if __name__ == "__main__":
    unittest.main()
