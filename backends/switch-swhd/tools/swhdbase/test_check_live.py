#!/usr/bin/env python3
"""tools/swhdbase/check_live.py on made-up log lines."""
import contextlib
import io
import os
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_live as cl  # noqa: E402

PACK = "[dk-want] vs 0000000000000001 loaded-pack\n[dk-want] ps 0000000000000002 loaded-local\n" \
       "[dk-want] asked 2: ready 2, pending 0, failed 0\n[yexp] backend frames=9 shaders_compiled=0\n"


class CheckTest(unittest.TestCase):
    def run_on(self, *texts):
        with tempfile.TemporaryDirectory() as t:
            paths = []
            for i, text in enumerate(texts):
                paths.append(os.path.join(t, "%d.log" % i))
                with open(paths[-1], "w") as f:
                    f.write(text)
            with contextlib.redirect_stdout(io.StringIO()) as out:
                return cl.main(paths), out.getvalue()

    def test_pass(self):
        self.assertEqual(self.run_on(PACK)[0], 0)

    def test_live_keys(self):
        for state in ("queued", "compiled", "failed"):
            rc, out = self.run_on(PACK + "[dk-want] vs 00000000000000ab %s\n" % state)
            self.assertEqual(rc, 1)
            self.assertIn("live: vs 00000000000000ab %s" % state, out)

    def test_live_gs_key(self):  # (YEXP_GS) a geometry shader compiled live fails the gate too
        rc, out = self.run_on(PACK + "[dk-want] gs 00000000000000ef queued\n")
        self.assertEqual(rc, 1)
        self.assertIn("live: gs 00000000000000ef queued", out)

    def test_background_compiles(self):
        self.assertEqual(self.run_on(PACK + "[yexp] backend frames=9 shaders_compiled=3\n")[0], 1)

    def test_no_data(self):
        self.assertEqual(self.run_on("nothing\n")[0], 2)
        self.assertEqual(self.run_on("nothing\n", PACK + "[dk-want] ps 00000000000000cd queued\n")[0], 1)


if __name__ == "__main__":
    unittest.main()
