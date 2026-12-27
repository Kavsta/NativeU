import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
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
                                     "NWIIU_MUL_NONIEEE": "1", "NWIIU_LATTE_TRIG_TURNS": "1"}):
            with patch("subprocess.run", side_effect=self.fake_tool):
                recipe.create(self.args)
            recipe.verify(self.game, self.out)
            for legacy in (None, "0"):
                with patch.dict(os.environ):
                    if legacy is None:
                        del os.environ["NWIIU_LATTE_TRIG_TURNS"]
                    else:
                        os.environ["NWIIU_LATTE_TRIG_TURNS"] = legacy
                    with self.assertRaisesRegex(ValueError, "graphics environment"):
                        recipe.verify(self.game, self.out)
            for gate in ("DOT_MODIFIERS", "MUL_NONIEEE", "MUL_NONIEEE_OPS", "FETCH4",
                         "EXEC_STACK_FIT", "RT_COMP_MAP", "LATTE_TRIG_TURNS", "TEX_OFFSETS"):
                with self.subTest(gate=gate), patch.dict(os.environ, {"NWIIU_" + gate: "different"}):
                    with self.assertRaisesRegex(ValueError, "graphics environment"):
                        recipe.verify(self.game, self.out)

    def test_title_profile_gates_and_explicit_overrides(self):
        config = self.game / "title.toml"
        config.write_text(
            '[env_profile.base]\n'
            'NWIIU_MUL_NONIEEE = "1"\n'
            'NWIIU_TEX_SAMPLE_C = "1"\n'
            'NWIIU_SYSTEM_REGION = "49"\n'
            '[env_profile.demo]\n'
            'base = "base"\n'
            'NWIIU_FETCH4 = "1"\n'
        )
        recipe_path = self.game / "private" / "profile.toml"
        env = {"NWIIU_PROFILE": "demo", "NWIIU_TITLE_CONFIG": str(config),
               "NWIIU_SHADER_RECIPE": str(recipe_path),
               "NWIIU_MUL_NONIEEE": "0", "NWIIU_SYSTEM_REGION": "2"}
        with patch.dict(os.environ, env, clear=True):
            with patch("subprocess.run", side_effect=self.fake_tool):
                recipe.create(self.args)
            identity = json.loads((self.out / "manifest.json").read_text())["identity"]
            gates = identity["gates"]
            self.assertEqual(gates["PROFILE"], "demo")
            self.assertEqual(gates["MUL_NONIEEE"], "0")  # explicit override wins
            self.assertEqual(gates["TEX_SAMPLE_C"], "1")  # inherited TOML value
            self.assertEqual(gates["FETCH4"], "1")  # selected TOML value
            self.assertNotIn("SYSTEM_REGION", gates)
            self.assertNotIn(str(config), json.dumps(identity))
            self.assertNotIn(str(recipe_path), json.dumps(identity))
            recipe.verify(self.game, self.out)

        changed = {**env, "NWIIU_TEX_SAMPLE_C": "0"}
        with patch.dict(os.environ, changed, clear=True):
            with self.assertRaisesRegex(ValueError, "graphics environment"):
                recipe.verify(self.game, self.out)

    def test_comma_list_base_with_shared_speed_sets(self):
        config = self.game / "title.toml"
        config.write_text(
            '[env_profile.t]\n'
            'NWIIU_FETCH4 = "1"\n'
            '[env_profile.t-fast]\n'
            'base = "nativeu-fast, nativeu-threaded, t"\n'
        )
        env = {"NWIIU_PROFILE": "t-fast", "NWIIU_TITLE_CONFIG": str(config)}
        self.assertEqual(recipe._title_profile_gates(env), {"FETCH4": "1"})
        config.write_text('[env_profile.t-fast]\nbase = "nativeu-fast, missing"\n')
        self.assertEqual(recipe._title_profile_gates(env), {})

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

    def test_same_executable_different_regional_shader_inputs(self):
        for name in ("title.pack.gz", "effects.ptcl.lz", "area.szs", "ui.sharcfb"):
            (self.game / "content" / name).write_bytes(b"original")
        with patch("subprocess.run", side_effect=self.fake_tool):
            recipe.create(self.args)
        (self.game / "content/menu.txt").write_bytes(b"new text")
        recipe.verify(self.game, self.out)
        for path in (self.game / "content").iterdir():
            if path.suffix == ".txt":
                continue
            path.write_bytes(b"regional change")
            with self.assertRaisesRegex(ValueError, "shader assets"):
                recipe.verify(self.game, self.out)
            path.write_bytes(b"original")
        (self.game / "code/test.rpl").write_bytes(b"new module")
        with self.assertRaisesRegex(ValueError, "modules"):
            recipe.verify(self.game, self.out)

    def test_profile_scans_gzip_wrapped_pack_gfd(self):
        text = recipe.profile(["content"])
        self.assertIn('extensions = ["gsh", "pack", "ptcl"]', text)
        self.assertIn('compression = ["none", "lz11_wrapped", "gzip"]', text)
        self.assertIn('sharc_extensions = ["pack", "sarc", "szs", "sharcfb"]', text)


if __name__ == "__main__":
    unittest.main()
