import importlib.util
import tempfile
import unittest
from pathlib import Path

MODULE_PATH = Path(__file__).with_name("paired_runs.py")
SPEC = importlib.util.spec_from_file_location("paired_runs", MODULE_PATH)
paired_runs = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(paired_runs)


class PairedRunsTests(unittest.TestCase):
    def write_csv(self, text):
        path = tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", delete=False)
        self.addCleanup(lambda: Path(path.name).unlink(missing_ok=True))
        path.write(text)
        path.close()
        return path.name

    def test_pairs_by_sample_and_reports_candidate_minus_control(self):
        path = self.write_csv(
            "pair,condition,sample,value\n"
            "early,control,0,12\n early,candidate,0,10\n"
            "early,control,1,8\n early,candidate,1,10\n"
            "late,control,0,20\n late,candidate,0,15\n"
            "late,other,0,999\n")
        rows = paired_runs.paired_means(path, "control", "candidate")
        self.assertEqual(rows, [("early", 2, 0.0, 0.0), ("late", 1, -5.0, -5.0)])
        report = paired_runs.render(rows, "control", "candidate")
        self.assertIn("mean of pair means: -2.5", report)
        self.assertIn("pair wins/ties/losses: 1/1/0", report)

    def test_missing_duplicate_and_nonfinite_values_fail(self):
        cases = [
            "pair,condition,sample,value\na,control,0,1\n",
            "pair,condition,sample,value\na,control,0,1\na,control,0,2\na,candidate,0,1\n",
            "pair,condition,sample,value\na,control,0,nan\na,candidate,0,1\n",
        ]
        for text in cases:
            with self.subTest(text=text):
                with self.assertRaises(ValueError):
                    paired_runs.paired_means(self.write_csv(text), "control", "candidate")

    def test_malformed_rows_duplicate_headers_and_same_condition_fail(self):
        cases = [
            ("pair,condition,sample,value\na,control\n", "control", "candidate"),
            ("pair,condition,condition,sample,value\na,control,control,0,1\n", "control", "candidate"),
        ]
        for text, control, candidate in cases:
            with self.subTest(text=text):
                with self.assertRaises(ValueError):
                    paired_runs.paired_means(self.write_csv(text), control, candidate)
        with self.assertRaises(ValueError):
            paired_runs.paired_means(self.write_csv("pair,condition,sample,value\n"), "same", "same")


if __name__ == "__main__":
    unittest.main()
