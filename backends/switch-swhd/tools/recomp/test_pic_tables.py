# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""(pmcs-exp) `bl $+4; mflr` position-independent jump tables (analyze.is_pic_base / find_pic_jump_tables, ppc2c's
"bl $+4"), on synthetic words: the shape of Color Splash's 0205363C."""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402
import ppc2c  # noqa: E402

BASE = 0x02000000


def program(words):
    p = object.__new__(analyze.Program)
    p.words = words
    p.text_lo = BASE
    p.text_hi = BASE + 4 * len(words)
    p.jump_tables = {}
    return p


def b(frm, to):
    return 0x48000000 | ((to - frm) & 0x03FFFFFC)


class PicTables(unittest.TestCase):
    def shape(self, nop=True):
        w = [0x60000000] * 32
        w[0] = 0x48000005          # bl $+4
        w[1] = 0x7FE802A6          # mflr r31
        w[2] = 0x7C0903A6          # mtctr r0
        w[3] = 0x4E800420          # bctr
        t = 4
        if nop:
            w[4] = 0x60000000
            t = 5
        for k in range(3):
            w[t + k] = b(BASE + 4 * (t + k), BASE + 4 * 20)
        w[t + 3] = 0x4E800020      # blr
        return program(w), BASE + 4 * t

    def test_pic_base(self):
        p, _ = self.shape()
        self.assertTrue(p.is_pic_base(BASE))
        self.assertFalse(p.is_pic_base(BASE + 4))

    def test_table_after_nop(self):
        p, t = self.shape(nop=True)
        p.find_pic_jump_tables()
        self.assertEqual(p.jump_tables, {BASE + 12: (t, 3)})

    def test_table_direct(self):
        p, t = self.shape(nop=False)
        p.find_pic_jump_tables()
        self.assertEqual(p.jump_tables, {BASE + 12: (t, 3)})

    def test_two_tables_one_base(self):
        p, t = self.shape(nop=True)
        p.words[10] = 0x4E800420   # a second dispatch through the same base
        p.words[11] = b(BASE + 44, BASE + 4 * 22)
        p.words[12] = b(BASE + 48, BASE + 4 * 23)
        p.words[13] = 0x4E800020   # blr: the second table ends
        p.find_pic_jump_tables()
        self.assertEqual(p.jump_tables, {BASE + 12: (t, 3), BASE + 40: (BASE + 44, 2)})

    def test_entries_of_two_instructions(self):
        p, t = self.shape(nop=True)
        p.words[t - BASE >> 2:(t - BASE >> 2) + 4] = [0x7FC3F378, b(t + 4, BASE + 80), 0x7FC4F378, b(t + 12, BASE + 80)]
        p.words[(t - BASE >> 2) + 4] = 0x4E800020
        p.find_pic_jump_tables()
        self.assertEqual(p.jump_tables, {BASE + 12: (t, 4)})

    def test_no_base_no_table(self):
        p, _ = self.shape()
        p.words[0] = 0x60000000
        p.find_pic_jump_tables()
        self.assertEqual(p.jump_tables, {})

    def test_bl_next_is_not_a_call(self):
        class Ctx:
            imm_override = {}
            def call(self, addr, tgt):
                raise AssertionError("called")
        self.assertEqual(ppc2c.translate(BASE, 0x48000005, Ctx()), "c->lr = 0x%08Xu;" % (BASE + 4))


if __name__ == "__main__":
    unittest.main()
