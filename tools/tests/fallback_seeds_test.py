import json, os, sys, tempfile, unittest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import fallback_seeds as fs

MANIFEST = {"functions": [
    {"start": 0x02000000, "end": 0x02000040, "jump_table_targets": [0x02000020]},
    {"start": 0x02000080, "end": 0x020000C0, "jump_table_targets": []}],
    "sections": [{"address": "0x02000000", "type": 1, "flags": 6, "stored_size": 0x800, "decompressed_size": 0x1000}]}


class Seeds(unittest.TestCase):
    def write_log(self, text):
        fd, path = tempfile.mkstemp(); os.write(fd, text.encode()); os.close(fd); self.addCleanup(os.unlink, path)
        return path

    def test_classes_and_seeds(self):
        log = self.write_log("# pc\tkind\tentries\tsteps\n"
                             "02000000\tI\t5\t9\n"      # function start, already rooted
                             "02000020\tI\t7\t30\n"     # jump table target
                             "02000010\tI\t3\t4\n"      # inside function
                             "02000060\tI\t2\t2\n"      # gap between functions
                             "10000000\tI\t4\t4\n"      # outside code
                             "02000082\tI\t1\t1\n"      # unaligned
                             "02000040\tB\t9\t9\n")     # budget miss, never a seed
        layout = fs.Layout(MANIFEST)
        rows = fs.load_log([log])
        cl = {pc: c for pc, k, e, s, c in fs.classify_rows(rows, layout)}
        self.assertEqual(cl[0x02000000], "function_start")
        self.assertEqual(cl[0x02000020], "jump_table_target")
        self.assertEqual(cl[0x02000010], "inside_function")
        self.assertEqual(cl[0x02000060], "code_gap")
        self.assertEqual(cl[0x10000000], "outside_code")
        picked = fs.seeds(fs.classify_rows(rows, layout))
        self.assertEqual(sorted(picked), [0x02000010, 0x02000020, 0x02000060])
        self.assertEqual(fs.seeds(fs.classify_rows(rows, layout), min_entries=4), [0x02000020])

    def test_merge_logs_and_budget_kind_sticks(self):
        a = self.write_log("02000100\tI\t2\t5\n"); b = self.write_log("02000100\tB\t1\t1\n02000104\tI\t1\t1\n")
        rows = fs.load_log([a, b])
        self.assertEqual(rows[0x02000100], ("B", 3, 6))

    def test_main_writes_file(self):
        log = self.write_log("02000020\tI\t7\t30\n")
        fd, m = tempfile.mkstemp(); os.write(fd, json.dumps(MANIFEST).encode()); os.close(fd)
        out = m + ".seeds"; self.addCleanup(os.unlink, m); self.addCleanup(lambda: os.path.exists(out) and os.unlink(out))
        self.assertEqual(fs.main([log, "--manifest", m, "--out", out]), 0)
        self.assertIn("02000020 # jump_table_target entries=7", open(out).read())


if __name__ == "__main__":
    unittest.main()
