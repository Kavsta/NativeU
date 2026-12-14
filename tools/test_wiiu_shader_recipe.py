import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import wiiu_shader_recipe as recipe


class RecipeTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        self.game = base / "game"
        (self.game / "code").mkdir(parents=True)
        (self.game / "content").mkdir()
        self.rpx = self.game / "code" / "app.rpx"
        self.rpx.write_bytes(b"test revision")
        self.out = base / "new"
        self.cache = base / "journal"
        self.cache.mkdir()
        (self.cache / "pipelines2.nwj").write_bytes(b"preserve this")
        self.args = argparse.Namespace(title_root=self.game, out=self.out, cache=self.cache,
                                       tools=base, root=None, threads=1)

    @staticmethod
    def fake_tool(args, **kwargs):
        result = ""
        if "--out" in args:
            args[args.index("--out") + 1].write_bytes(b"metadata")
        elif "--check-list" in args:
            assert "--drop-unresolved" in args and "--check-write" in args
            result = "check: index vs=1 ps_catalog=2"
            Path(args[args.index("--cache") + 1]).mkdir()
        else:
            result = "count=2 with_ids=2 with_ps_full=2"
        return subprocess.CompletedProcess(args, 0, result)

    def test_metadata_only_and_no_overwrite(self):
        with patch("subprocess.run", side_effect=self.fake_tool):
            self.assertEqual(recipe.create(self.args), self.out / "profile.toml")
            with self.assertRaises(ValueError):
                recipe.create(self.args)
        self.assertEqual({p.name for p in self.out.iterdir()}, {*recipe.FILES, "manifest.json"})
        self.assertEqual((self.cache / "pipelines2.nwj").read_bytes(), b"preserve this")
        self.assertNotIn(str(self.game), (self.out / "profile.toml").read_text())
        self.assertEqual(json.loads((self.out / "manifest.json").read_text())["records"], 2)

    def test_rejects_different_gate_revision_and_layout(self):
        with patch("subprocess.run", side_effect=self.fake_tool):
            recipe.create(self.args)
        recipe.verify(self.game, self.out)
        with patch.dict(os.environ, {"NWIIU_SPI_MAP": "different"}), self.assertRaises(ValueError):
            recipe.verify(self.game, self.out)
        self.rpx.write_bytes(b"another revision")
        with self.assertRaises(ValueError):
            recipe.verify(self.game, self.out)
        self.rpx.write_bytes(b"test revision")
        (self.out / "recipe.nwsg").write_bytes(b"changed signature")
        with self.assertRaises(ValueError):
            recipe.verify(self.game, self.out)

    def test_shader_id_gates_must_match(self):
        with patch.dict(os.environ, {"NWIIU_DOT_MODIFIERS": "1", "NWIIU_FETCH4": "1",
                                     "NWIIU_MUL_NONIEEE": "1"}):
            with patch("subprocess.run", side_effect=self.fake_tool):
                recipe.create(self.args)
            recipe.verify(self.game, self.out)
            for gate in ("DOT_MODIFIERS", "MUL_NONIEEE", "MUL_NONIEEE_OPS", "FETCH4",
                         "EXEC_STACK_FIT", "RT_COMP_MAP", "LATTE_TRIG_TURNS"):
                with self.subTest(gate=gate), patch.dict(os.environ, {"NWIIU_" + gate: "different"}):
                    with self.assertRaisesRegex(ValueError, "graphics environment"):
                        recipe.verify(self.game, self.out)

    def test_failed_scan_cannot_publish(self):
        with patch("subprocess.run", side_effect=subprocess.CalledProcessError(1, "merge")):
            with self.assertRaises(subprocess.CalledProcessError):
                recipe.create(self.args)
        self.assertFalse(self.out.exists())

    def test_invalid_roots_and_output(self):
        for root in ("/content", "unrelated", "content/../../private", 'content/"invalid'):
            with self.assertRaises(ValueError):
                recipe.profile([root])
        for path in (self.game / "new", self.cache / "new", self.out.parent / "configs"):
            self.args.out = path
            with self.assertRaises(ValueError):
                recipe.create(self.args)


if __name__ == "__main__":
    unittest.main()
