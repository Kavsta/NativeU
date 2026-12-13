import unittest

from rpl_profile import plan, relative_words


class RplProfileTests(unittest.TestCase):
    def test_exclude_imports_and_relocations_regardless_of_order(self):
        lines = ['rel 1004 1234', '1000 60000000', '1004 48000004', '1008 60000000',
                 'imp 1008 0 target', '100c 60000000', '1001 0', 'fff 0']
        self.assertEqual(relative_words(lines, 0x1000, 12), {0: 0x60000000})

    def test_stop_at_existing_entry_or_branch(self):
        words = {0: 0x60000000, 4: 0x60000000, 8: 0x4e800020, 12: 0x60000000}
        self.assertEqual(plan(words, {0: 7, 12: 2}, {4: 2}, 3, 8), {0: 1})
        for branch in [0x4e800420, 0x48000004, 0x41820004]:
            words[0] = branch
            self.assertEqual(plan(words, {0: 7, 4: 2}, {}, 3, 8), {0: 1})

    def test_join_and_priority(self):
        words = {i: 0x60000000 for i in range(0, 24, 4)}
        hits = {0: 19, 4: 30, 8: 30, 20: 12}
        self.assertEqual(plan(words, hits, {}, 1, 1), {4: 2})
        self.assertEqual(plan(words, hits, {}, 1, 3), {0: 1, 4: 2, 20: 1})

    def test_fall_then_rise_does_not_overlap(self):
        words = {0: 0x60000000, 4: 0x60000000, 8: 0x60000000}
        self.assertEqual(plan(words, {0: 10, 4: 1, 8: 5}, {}, 1, 8), {0: 2, 8: 1})

    def test_long_run(self):
        words = {i: 0x60000000 for i in range(0, 268, 4)}
        hits = dict.fromkeys(words, 5)
        self.assertEqual(plan(words, hits, {}, 1, 4), {0: 64, 256: 3})


if __name__ == '__main__':
    unittest.main()
