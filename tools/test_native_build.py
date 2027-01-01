"""Synthetic headers and command routing. No disc, network or compiler required."""
from contextlib import ExitStack, redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_build as build


class NativeBuildTest(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.enterContext(patch.object(build, "BUILD", self.root / "outputs"))

    def file(self, name, data=b""):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path

    def test_wii_launcher_creates_cache_dirs(self):
        # The launcher must create the native-code and shader cache folders before the runtime opens them.
        mk = build.LAUNCH.index('mkdir -p "$WII_RECOMP_CACHE" "$WII_RECOMP_SHADER_CACHE"')
        self.assertGreater(mk, build.LAUNCH.index('WII_RECOMP_CACHE='))
        self.assertLess(mk, build.LAUNCH.index('exec "$bin/wii-recomp"'))

    def test_wii_containers(self):
        for name, data in [
            ("test.RVZ", b"RVZ\x01".ljust(112, b"\0") + build.WII_MAGIC),
            ("test.iso", bytes(24) + build.WII_MAGIC),
            ("test.wbfs", b"WBFS"),
        ]:
            with self.subTest(name=name):
                path = self.file(name, data)
                self.assertEqual(build.identify(path), ("wii", path))

    def test_extracted(self):
        self.file("sys/main.dol")
        with self.assertRaisesRegex(ValueError, "boot.bin"):
            build.identify(self.root)
        self.file("sys/boot.bin", b"ABCD01".ljust(24, b"\0") + build.WII_MAGIC)
        self.file("sys/fst.bin")
        self.file("tmd.bin")
        self.assertEqual(build.disc_id(self.root), "ABCD01")
        self.assertEqual(build.identify(self.root), ("wii", self.root))

    def test_wua_profile_and_code_staging(self):
        archive = self.file("game.WUA", bytes(144) + bytes.fromhex("169f52d6"))
        self.assertEqual(build.identify(archive), ("wiiu", archive))
        with self.assertRaises(ValueError):
            build.identify(self.file("bad.wua", bytes(160)))
        source = self.file("private/code/game.rpx", b"\x7fELF")
        digest = build.tomllib.loads(build.MP10.read_text())["target"]["sha256"]
        layers = ("0005000010162D00_v0", "0005000e10162D00_v32")
        metadata = build.regions.Metadata(layers[0][:16], version=32, base_version=0)
        for key, expected in [(digest, ["extract-rpx", "extract-code"]), ("0" * 64, ["extract-rpx"])]:
            with patch.object(build, "run"), patch.object(build, "sha256", return_value=key), \
                 patch.object(build.native_archive, "inspect", return_value=(layers, metadata, key)), \
                 patch.object(build.subprocess, "check_output", return_value=f"{source}\n") as invoke:
                self.assertEqual(build.resolve_wua(archive, None, 2, Path("/opt/homebrew")),
                                 (source, layers, metadata, key))
                calls = invoke.call_args_list
                self.assertEqual([c.args[0][1] for c in calls], expected)
                for call in calls:
                    env = call.kwargs["env"]
                    self.assertEqual(env["NWIIU_WUA_TITLE"], layers[0])
                    self.assertEqual(env["NWIIU_WUA_UPDATE"], layers[1])
                    self.assertEqual(env["NWIIU_WUA_RPX_SHA256"], key)

    def test_wiiu_save_key(self):
        rpx = self.file("local/code/game.rpx", b"version one")
        digest = build.sha256(rpx)
        self.assertEqual(build.rpx_identity(rpx, digest)[0], digest[:20])
        meta = self.file("local/meta/meta.xml",
                         b"<menu><title_id>000500001234ABCD</title_id></menu>")
        key = build.rpx_identity(rpx, digest)[0]
        self.assertEqual(key, "title-000500001234abcd")
        rpx.write_bytes(b"version two")
        self.assertEqual(build.rpx_identity(rpx, build.sha256(rpx))[0], key)
        meta.write_text("<menu><title_id>0005000e1234abcd</title_id></menu>")
        self.assertEqual(build.rpx_identity(rpx, digest)[0], key)
        meta.write_text("<menu><title_id>000500001234ABCE</title_id></menu>")
        self.assertNotEqual(build.rpx_identity(rpx, digest)[0], key)
        meta.write_text("<menu><title_id>../other</title_id></menu>")
        with self.assertRaises(ValueError):
            build.rpx_identity(rpx, digest)[0]

    def test_archive_pins_selected_layer_to_save_identity(self):
        source = self.file("input.wua")
        runner = self.file("runner", b"fake")
        app = self.root / "Pinned.app"
        key = "title-000500001234abcd"
        with patch.object(build, "run"), patch.object(
                build.subprocess, "check_output", return_value="000500001234ABCD_v32\n"):
            build.package(app, "wiiu", key, runner, source, Path("/opt/homebrew"),
                          identity="000500001234ABCD_v32")
            self.assertEqual((app / "Contents/Resources/NWIIU_WUA_TITLE").read_text(),
                             "000500001234ABCD_v32\n")
            with self.assertRaisesRegex(ValueError, "WUA title changed"):
                build.package(self.root / "Other.app", "wiiu", "title-000500001234abce",
                              runner, source, Path("/opt/homebrew"), identity="000500001234ABCD_v32")
            with self.assertRaisesRegex(ValueError, "WUA title changed"):
                build.package(self.root / "Swapped.app", "wiiu", key, runner, source,
                              Path("/opt/homebrew"), identity="000500001234ABCD_v16")

    def test_replaced_title_cannot_reuse_packaged_save(self):
        source = self.file("swapped/code/title.rpx", b"identical bytes")
        meta = self.file("swapped/meta/meta.xml",
                         b"<menu><title_id>000500001234abcd</title_id></menu>")
        app = self.root / "test.app"
        data = self.root / "must-not-exist"
        with patch.object(build, "run"):
            build.package(app, "wiiu", "title-000500001234abcd",
                          self.file("runner", b"fake"), source, Path("/opt/homebrew"),
                          identity=build.rpx_identity(source, "")[1])
        self.assertEqual((app / "Contents/Resources/meta.source").read_text(), "meta.xml\n")
        meta.write_text("<menu><title_id>000500001234abce</title_id></menu>")
        result = build.subprocess.run(["/bin/bash", app / "Contents/MacOS/Launch"],
            env={"NWIIU_USER_DIR": str(data), "PATH": "/usr/bin:/bin"},
            capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("metadata changed", result.stderr)
        self.assertFalse(data.exists())

    def test_training_shares_only_its_own_cache(self):
        source = self.file("game.rpx", b"game")
        config = self.file("game.toml", b'target_prefix="game"')
        args = source, config, 2, self.root
        scope = self.file("scope", b"02000000")
        capture = self.file("capture", b"raw")
        with patch.object(build, "compile_wiiu", side_effect=lambda path, *a, **kw: path):
            normal = build.wiiu(*args, fast=True)
            train = build.wiiu(*args, fast=True, edge_sources=scope)
            self.assertNotEqual(normal, train)
            self.assertEqual(train, build.wiiu(*args, fast=True, edge_sources=scope, edge_profile=capture))
            scope.write_bytes(b"02000004")
            self.assertNotEqual(train, build.wiiu(*args, fast=True, edge_sources=scope))
            with self.assertRaises(ValueError):
                build.wiiu(*args, fast=True, edge_profile=capture)
            with self.assertRaises(ValueError):
                build.wiiu(*args, fast=True, edge_sources=scope, thin=True)
            with self.assertRaises(ValueError):
                build.wiiu(*args, edge_sources=scope)

    def test_incremental_mtimes_follow_bytes(self):
        import os
        stable, changed = self.file("block_a.cpp", b"a"), self.file("block_b.cpp", b"b")
        for p in (stable, changed):
            os.utime(p, (1, 1))
        previous = build.generated_state(stable.parent)
        stable.write_bytes(b"a")
        changed.write_bytes(b"c")
        build.restore_unchanged(stable.parent, previous)
        self.assertEqual(stable.stat().st_mtime, 1)
        self.assertGreater(changed.stat().st_mtime, 1)

    def test_wiiu(self):
        source = self.file("code/Example.RPX", b"\x7fELF")
        self.assertEqual(build.identify(self.root), ("wiiu", source))
        self.file("code/other.rpx", b"\x7fELF")
        with self.assertRaises(ValueError):
            build.identify(self.root)
        self.assertEqual(build.identify(source), ("wiiu", source))

    def test_invalid_headers(self):
        for name in ["bad.rvz", "bad.wbfs", "bad.iso", "bad.rpx", "unknown"]:
            with self.subTest(name=name), self.assertRaises(ValueError):
                build.identify(self.file(name, b"RVZ\x01"))

    def test_existing_app_is_preserved(self):
        marker = self.file("Existing.app/Contents/marker", b"keep")
        with self.assertRaises(ValueError):
            build.package(self.root / "Existing.app", None, None, None, None, None, False)
        self.assertEqual(marker.read_bytes(), b"keep")

    @patch.dict(build.os.environ, {"NWIIU_NATIVE_REGIONS": "0"})
    def test_wiiu_commands(self):
        source = self.file("code/demo.rpx", b"\x7fELF")
        config = self.file("demo.toml", b'target_prefix = "demo"')
        def create_files(command, **kwargs):
            if "nwiiu-recompile" in command:
                generator = command[2] / "nWiiURecomp/nwiiu-recompile"
                generator.parent.mkdir(parents=True, exist_ok=True)
                generator.write_bytes(b"generator")
            elif "--config" in command:
                command[-1].mkdir(exist_ok=True)
                (command[-1] / "program.cmake").touch()

        with patch.object(build, "run", side_effect=create_files) as run:
            output = build.wiiu(source, config, 2, Path("/opt/homebrew"))
            commands = [call.args[0] for call in run.call_args_list]
            run.reset_mock()
            self.assertEqual(build.wiiu(source, config, 2, Path("/opt/homebrew")), output)
            self.assertFalse(any("--config" in c.args[0] for c in run.call_args_list))
            partial = build.wiiu(source, config, 2, Path("/opt/homebrew"), self.file("pcs", b"02000000"))
            self.assertNotEqual(partial, output)
            with patch.dict(build.os.environ, {"NWIIU_NATIVE_REGIONS": "1"}):
                run.reset_mock()
                regions = build.wiiu(source, config, 2, Path("/opt/homebrew"))
                self.assertNotEqual(regions, output)
                self.assertTrue(any("--config" in c.args[0] for c in run.call_args_list))
            self.assertEqual(build.wiiu(source, config, 2, Path("/opt/homebrew")), output)
        self.assertEqual(output.name, "demo-native")
        self.assertEqual(commands[2][1:4], ["--config", config, source])
        self.assertIn("-DNWIIU_GENERATED_PREFIX=demo", commands[3])
        self.assertIn(output.name, commands[-1])

    @patch.dict(build.os.environ, {"NWIIU_CHAIN_LEAVES": "0"})
    def test_fast_generation_is_separate(self):
        source = self.file("game.rpx")
        config = self.file("game.toml", b'target_prefix = "game"')
        digest = build.tomllib.loads(build.MP10.read_text())["target"]["sha256"]
        with patch.object(build, "run") as run, patch.object(build, "sha256", return_value=digest):
            normal = build.wiiu(source, config, 2, Path("/opt/homebrew"))
            run.reset_mock()
            fast = build.wiiu(source, config, 2, Path("/opt/homebrew"), fast=True)
            self.assertNotEqual(normal, fast)
            generator = run.call_args_list[2]
            for option in ("--chain-blocks", "--batch-accounting", "--lean-guard"):
                self.assertIn(option, generator.args[0])
            self.assertEqual(generator.kwargs["env"]["NWIIU_NATIVE_REGIONS"], "1")
            run.reset_mock()
            build.wiiu(source, build.MP10, 2, Path("/opt/homebrew"), fast=True)
            command = run.call_args_list[2].args[0]
            self.assertIn("--chain-blocks", command)
            self.assertNotIn("--lean-guard", command)
            self.assertNotIn("--batch-accounting", command)
            run.reset_mock()
            with patch.dict(build.os.environ, {"NWIIU_CHAIN_LEAVES": "1"}):
                build.wiiu(source, build.MP10, 2, Path("/opt/homebrew"), fast=True)
            self.assertIn("--batch-accounting", run.call_args_list[2].args[0])

    def test_ir_build_isolation(self):
        source = self.file("game.rpx", b"test")
        config = self.file("test.toml", b'target_prefix = "game"')
        raw = self.root / "raw profiles"
        profile = self.file("game.profdata", b"version 1")
        args = source, config, 2, Path("/opt/homebrew")
        with patch.object(build, "compile_wiiu", side_effect=lambda path, *a, **kw: path) as compile:
            with patch.dict(build.os.environ, {"NWIIU_PAIR_SPANS": "0"}):
                plain = build.wiiu(*args)
            with patch.dict(build.os.environ, {"NWIIU_PAIR_SPANS": "1"}):
                self.assertNotEqual(plain, build.wiiu(*args))
            with patch.dict(build.os.environ, {"NWIIU_COPY_LOOPS": "0"}):
                normal = build.wiiu(*args)
            with patch.dict(build.os.environ, {"NWIIU_COPY_LOOPS": "1"}):
                self.assertNotEqual(normal, build.wiiu(*args))
            self.assertFalse(compile.call_args.kwargs["extra_flags"])
            train = build.wiiu(*args, train=raw)
            self.assertTrue(raw.is_dir())
            self.assertEqual(compile.call_args.kwargs["extra_flags"],
                             ["-DNWIIU_PGO=gen-ir", f"-DNWIIU_PGO_PROFILE={raw.resolve()}"])
            first = build.wiiu(*args, profile=profile, thin=True)
            self.assertEqual(compile.call_args.kwargs["extra_flags"],
                             ["-DNWIIU_PGO=use-ir", f"-DNWIIU_PGO_PROFILE={profile.resolve()}",
                              "-DNWIIU_LTO=thin"])
            profile.write_bytes(b"version 2")
            second = build.wiiu(*args, profile=profile, thin=True)
            self.assertEqual(len({normal, train, first, second, build.wiiu(*args, thin=True)}), 5)
            with self.assertRaises(ValueError):
                build.wiiu(*args, train=raw, profile=profile)
            with self.assertRaises(ValueError):
                build.wiiu(*args, profile=raw)

    def test_wiiu_launch_environment(self):
        source = self.file("game.rpx")
        runner = self.file("fake", b"#!/bin/bash\nenv\n")
        runner.chmod(0o755)
        data = self.root / "private data"
        env = {"PATH": "/bin:/usr/bin", "NWIIU_USER_DIR": str(data),
               "NWIIU_SHADER_TRACE": "0", "NWIIU_SHADER_DUMP": "old",
               "NWIIU_AUTO_A": "1", "NWIIU_AUTO_START": "1", "NWIIU_GPU_DRAW_TRACE": "1",
               "NWIIU_TEX_PRELOAD": "0", "NWIIU_MUTE": "1"}
        def launch(app, **options):
            build.subprocess.run([app / "Contents/MacOS/Launch"],
                                 env={**env, **options}, check=True)
            return dict(line.split("=", 1) for line in (data / "latest.log").read_text().splitlines()
                        if line.startswith("NWIIU_"))
        with patch.object(build, "run"):
            digest = build.tomllib.loads(build.MP10.read_text())["target"]["sha256"]
            compat = build.package(self.root / "compat.app", "wiiu", "demo", runner,
                                   source, Path("/opt/homebrew"), fast_digest=digest,
                                   compatibility=True)
        values = launch(compat)
        for key, value in build.COMPAT_FAST_DEFAULTS.items():
            self.assertEqual(values["NWIIU_" + key], value)
        for key in ("SHADER_CACHE_DIR", "SWAP_PACE", "FPS_CAP", "COUNTRY_ID",
                    "DEPTH_ONLY_PASS", "POLY_OFFSET", "DOT_MODIFIERS", "LATTE_TRIG_TURNS"):
            self.assertNotIn("NWIIU_" + key, values)
        override = launch(compat, NWIIU_PREPARED_SUBMIT="serial", NWIIU_PREPARED_UPLOADS="0",
                          NWIIU_PACE_VSYNC_SLEEP="0", NWIIU_GUEST_CLOCK="0",
                          NWIIU_FS_READ_BULK="0",
                          NWIIU_MEMCPY_FAST="0")
        for key in ("FS_READ_BULK", "MEMCPY_FAST", "GUEST_CLOCK"):
            self.assertEqual(values["NWIIU_" + key], "1")
            self.assertEqual(override["NWIIU_" + key], "0")
        self.assertEqual(override["NWIIU_PACE_VSYNC_SLEEP"], "0")
        self.assertEqual(override["NWIIU_PREPARED_SUBMIT"], "serial")
        self.assertEqual(override["NWIIU_PREPARED_UPLOADS"], "0")
        for index, digest in enumerate((None, "a"*64, build.DR_LUIGI_US, digest)):
            with patch.object(build, "run"):
                app = build.package(self.root / f"game{index}.app", "wiiu", "demo",
                                    runner, source, Path("/opt/homebrew"), fast_digest=digest)
            values = launch(app)
            for key in ("SHADER_TRACE", "SHADER_DUMP", "AUTO_A", "AUTO_START", "GPU_DRAW_TRACE"):
                self.assertNotIn("NWIIU_" + key, values)
            self.assertEqual(values["NWIIU_MUTE"], "1")
            self.assertEqual(values["NWIIU_TEX_PRELOAD"], "0")
            self.assertNotIn("NWIIU_PREPARED_UPLOADS", values)
            self.assertNotIn("NWIIU_FPS_CAP", values)
            self.assertEqual("NWIIU_SYSTEM_REGION" in values, digest == build.DR_LUIGI_US)
            self.assertEqual(values.get("NWIIU_STARVE_GUARD_MS"), "24" if digest else None)
            self.assertEqual(values.get("NWIIU_TEX_SAMPLE_C"), "2" if digest else None)
            for option in ("NWIIU_TEX_R16", "NWIIU_TEX_ARRAY", "NWIIU_RT_MIP", "NWIIU_CUBE", "NWIIU_TEX_SNORM", "NWIIU_TEX_OFFSETS", "NWIIU_SCAN_RGB10_TABLE",
                           "NWIIU_MSL_SCALAR_REGS", "NWIIU_TEX_SIG_FAST", "NWIIU_LATTE_TRIG_TURNS"):
                self.assertEqual(values.get(option), "1" if digest else None)
            if digest:
                threaded = launch(app, NWIIU_THREADED_FAST="1")
                self.assertEqual(threaded["NWIIU_RENDER_THREAD"], "1")
                self.assertEqual(threaded["NWIIU_RENDER_THREAD_SNAP"], "2")
                self.assertEqual(threaded["NWIIU_SCAN_ASYNC"], "4")
                self.assertEqual(threaded["NWIIU_HOST_THREADS"], "0")
                self.assertEqual(threaded["NWIIU_RENDER_THREAD_YIELD"], "1")
                self.assertEqual(threaded["NWIIU_SPLIT_IDLE_SLEEP"], "1")
                self.assertNotIn("NWIIU_SPLIT_IDLE_SLEEP", values)
                self.assertEqual(threaded["NWIIU_METAL_PARALLEL_STAGES"], "1")
                self.assertNotIn("NWIIU_METAL_PARALLEL_STAGES", values)
                self.assertNotIn("NWIIU_VSYNC_GRACE_US", threaded)
                self.assertNotIn("NWIIU_RT_COLOR_ARRAY", threaded)
                self.assertNotIn("NWIIU_FPS_CAP", threaded)
                self.assertEqual(values["NWIIU_SCAN_ASYNC"], "1")
                self.assertEqual(values["NWIIU_DEPTH_SAMPLE_FIX"], "1")
                self.assertEqual(values["NWIIU_QUEUED_VSYNC_US"], "4000")
                self.assertEqual(values["NWIIU_HEAP_MIRROR_DELTA"], "1")
                full = launch(app, NWIIU_HEAP_MIRROR_FULL="1")
                self.assertNotIn("NWIIU_HEAP_MIRROR_DELTA", full)
                original = launch(app, NWIIU_DEPTH_SAMPLE_FIX="0", NWIIU_QUEUED_VSYNC_US="0", NWIIU_HEAP_MIRROR_DELTA="0",
                                  NWIIU_SCAN_ASYNC="1")
                self.assertEqual(original["NWIIU_DEPTH_SAMPLE_FIX"], "0")
                self.assertEqual(original["NWIIU_QUEUED_VSYNC_US"], "0")
                self.assertEqual(original["NWIIU_HEAP_MIRROR_DELTA"], "0")
                self.assertEqual(original["NWIIU_SCAN_ASYNC"], "1")
                self.assertEqual(values["NWIIU_SHADER_CACHE_DIR"], str(data / "shaders" / digest))
                self.assertEqual(values["NWIIU_SWAP_PACE"], "1")
                self.assertEqual(values["NWIIU_TEX_COMP_FAST"], "1")
                self.assertEqual(values["NWIIU_DEPTH_ONLY_PASS"], "1")
                self.assertEqual(values["NWIIU_POLY_OFFSET"], "2")
                self.assertEqual(values["NWIIU_DOT_MODIFIERS"], "1")
                custom = launch(app, NWIIU_DEPTH_ONLY_PASS="0", NWIIU_POLY_OFFSET="1",
                                NWIIU_DOT_MODIFIERS="0", NWIIU_TEX_SAMPLE_C="1",
                                NWIIU_LATTE_TRIG_TURNS="0",
                                NWIIU_CUBE="0", NWIIU_TEX_SNORM="0",
                                NWIIU_STARVE_GUARD_MS="0", NWIIU_TEX_R16="0", NWIIU_TEX_ARRAY="0", NWIIU_RT_MIP="0",
                                NWIIU_SCAN_RGB10_TABLE="0", NWIIU_MSL_SCALAR_REGS="0",
                                NWIIU_TEX_SIG_FAST="0", NWIIU_RENDER_THREAD_YIELD="0",
                                NWIIU_THREADED_FAST="1", NWIIU_SCAN_ASYNC="0",
                                NWIIU_METAL_PARALLEL_STAGES="0", NWIIU_SPLIT_IDLE_SLEEP="0")
                self.assertEqual(custom["NWIIU_CUBE"], "0")
                self.assertEqual(custom["NWIIU_TEX_SNORM"], "0")
                self.assertEqual(custom["NWIIU_RT_MIP"], "0")
                self.assertEqual(custom["NWIIU_TEX_R16"], "0")
                self.assertEqual(custom["NWIIU_TEX_ARRAY"], "0")
                self.assertEqual(custom["NWIIU_STARVE_GUARD_MS"], "0")
                self.assertEqual(custom["NWIIU_SCAN_RGB10_TABLE"], "0")
                self.assertEqual(custom["NWIIU_MSL_SCALAR_REGS"], "0")
                self.assertEqual(custom["NWIIU_TEX_SIG_FAST"], "0")
                self.assertEqual(custom["NWIIU_SCAN_ASYNC"], "0")
                self.assertEqual(custom["NWIIU_RENDER_THREAD_YIELD"], "0")
                self.assertEqual(custom["NWIIU_SPLIT_IDLE_SLEEP"], "0")
                self.assertEqual(custom["NWIIU_METAL_PARALLEL_STAGES"], "0")
                self.assertNotIn("NWIIU_RENDER_THREAD", values)
                self.assertEqual(custom["NWIIU_TEX_SAMPLE_C"], "1")
                self.assertEqual(custom["NWIIU_DOT_MODIFIERS"], "0")
                self.assertEqual(custom["NWIIU_LATTE_TRIG_TURNS"], "0")
                self.assertEqual(custom["NWIIU_DEPTH_ONLY_PASS"], "0")
                self.assertEqual(custom["NWIIU_POLY_OFFSET"], "1")
            else:
                self.assertNotIn("NWIIU_SHADER_CACHE_DIR", values)
                self.assertNotIn("NWIIU_DEPTH_ONLY_PASS", values)
                self.assertNotIn("NWIIU_POLY_OFFSET", values)
                self.assertNotIn("NWIIU_DOT_MODIFIERS", values)
            if digest == "a" * 64:
                for selector in ("NWIIU_PROFILE", "NWIIU_TITLE_CONFIG", "NWIIU_SHADER_RECIPE",
                                 "NWIIU_PREWARM_LIST", "NWIIU_SHADER_LIST"):
                    with self.subTest(selector=selector):
                        self.assertNotIn("NWIIU_LATTE_TRIG_TURNS", launch(app, **{selector: "1"}))
                opted_in = launch(app, NWIIU_SHADER_RECIPE="new.toml", NWIIU_LATTE_TRIG_TURNS="1")
                self.assertEqual(opted_in["NWIIU_LATTE_TRIG_TURNS"], "1")
                no_list = launch(app, NWIIU_SHADER_LIST="0", NWIIU_PREWARM_LIST="0")
                self.assertEqual(no_list["NWIIU_LATTE_TRIG_TURNS"], "1")
            debug = launch(app, NWIIU_KEEP_DIAGNOSTICS="1", NWIIU_SHADER_CACHE_DIR="/private")
            self.assertEqual(debug["NWIIU_SHADER_TRACE"], "0")
            self.assertEqual(debug["NWIIU_SHADER_CACHE_DIR"], "/private")
        with patch.object(build, "run"):
            app = build.package(self.root / "multipass.app", "wiiu", "demo", runner,
                                source, Path("/opt/homebrew"), fast_digest=build.SONIC_BOOM_US_V16)
        preset = {"NWIIU_CONTEXT_REGS": "1", "NWIIU_POS_INVARIANT": "2", "NWIIU_FETCH4": "1"}
        self.assertLessEqual(preset.items(), launch(app).items())
        off = dict.fromkeys(preset, "0")
        self.assertLessEqual(off.items(), launch(app, **off).items())
        for selector in ("NWIIU_PROFILE", "NWIIU_TITLE_CONFIG", "NWIIU_SHADER_RECIPE",
                         "NWIIU_PREWARM_LIST", "NWIIU_SHADER_LIST"):
            self.assertFalse(preset.keys() & launch(app, **{selector: "1"}).keys())
        for key in preset:
            self.assertNotIn(key, build.fast_launch_settings("a" * 64))
            self.assertNotIn(key, build.fast_launch_settings(build.SONIC_BOOM_US_V16,
                                                              profile=self.root / "custom.toml"))
        custom_profile = build.fast_launch_settings("a" * 64, profile=self.root / "custom.toml")
        for option in ("DEPTH_SAMPLE_FIX", "QUEUED_VSYNC_US", "HEAP_MIRROR_DELTA", "STARVE_GUARD_MS", "TEX_SAMPLE_C", "TEX_R16", "TEX_ARRAY", "RT_MIP", "CUBE", "TEX_SNORM", "TEX_OFFSETS", "SCAN_RGB10_TABLE",
                       "MSL_SCALAR_REGS", "TEX_SIG_FAST", "RENDER_THREAD_YIELD", "LATTE_TRIG_TURNS"):
            self.assertNotIn("NWIIU_" + option, custom_profile)
        with self.assertRaises(ValueError):
            build.fast_launch_settings("not-a-digest")

    def test_fast_recipe_is_revision_bound_and_respects_overrides(self):
        title, revision, digest = next(k for k, v in build.FAST_RECIPES.items()
                                       if v == "kirby-us-v16")
        record = dict(profile="generic.toml", title_id=title, version=revision,
                      rpx_sha256=digest)
        res = self.root / "app bundle" / "Resources"
        for changes in (dict(title_id="00050000101abc01"), dict(version=15),
                        dict(profile="other.toml"), dict(rpx_sha256="a"*64)):
            self.assertFalse(build.package_fast_recipe(res, {**record, **changes}, digest))
        self.assertFalse(res.exists())
        settings = build.fast_launch_settings(digest) + "\n" + build.package_fast_recipe(res, record, digest)
        directory = res / "recipes/kirby-us-v16"
        self.assertEqual({p.name for p in directory.iterdir()},
                         {"profile.toml", "recipe.nwpl", "recipe.nwsg"})
        def launch(**extra):
            env = dict(PATH="/usr/bin:/bin", bin=str(res.parent / "MacOS"),
                       data=str(self.root), **extra)
            return build.subprocess.check_output(
                ["/bin/bash", "-eu", "-c", settings + '\nprintf "%s" "${NWIIU_SHADER_RECIPE-}"'],
                env=env, text=True)
        self.assertEqual(Path(launch()).resolve(), (directory / "profile.toml").resolve())
        self.assertEqual(launch(NWIIU_SHADER_RECIPE="mine"), "mine")
        def presentation(**overrides):
            env = dict(PATH="/usr/bin:/bin", bin=str(res.parent / "MacOS"),
                       data=str(self.root), **overrides)
            return build.subprocess.check_output(
                ["/bin/bash", "-eu", "-c", settings +
                 '\nprintf "%s " "$NWIIU_UPSCALE" "$NWIIU_UPSCALE_SCALE" '
                 '"$NWIIU_AUDIO_WALL_CLOCK" "$NWIIU_AUDIO_BUFFER_MS"'],
                env=env, text=True).split()
        self.assertEqual(presentation(), ["metalfx", "2", "1", "64"])
        self.assertEqual(presentation(NWIIU_UPSCALE="off", NWIIU_UPSCALE_SCALE="3",
                                      NWIIU_AUDIO_WALL_CLOCK="0", NWIIU_AUDIO_BUFFER_MS="0"),
                         ["off", "3", "0", "0"])
        for key, value in (("SHADER_LIST", "0"), ("PREWARM_LIST", "custom"),
                           ("SHADER_SCAN", "0"), ("TEX_OFFSETS", "0"), ("SPI_MAP", "2"),
                           ("TITLE_CONFIG", "custom"), ("SHADER_PREWARM", "0")):
            with self.subTest(key=key):
                self.assertEqual(launch(**{"NWIIU_" + key: value}), "")
    def test_shared_speed_sets_match_launcher(self):
        # wp6: env_profile.h nativeu-fast / nativeu-threaded carry the launcher's speed rows.
        import re
        header = (build.ROOT / "nWiiURuntime/include/runtime/env_profile.h").read_text()

        def block(name):
            text = re.search(r"// BEGIN " + name + r" launcher rows.*?// END " + name + " launcher rows",
                             header, re.S).group(0)
            rows = {}
            names = re.search(r"for \(const char\* k :\s*\{(.*?)\}\)", text, re.S)
            if names:
                rows.update(dict.fromkeys(re.findall(r'"([A-Z0-9_]+)"', names.group(1)), "1"))
            for key, value in re.findall(r'v\.emplace_back\("NWIIU_([A-Z0-9_]+)", "([^"]*)"\)', text):
                rows[key] = value
            return rows

        fast = block("nativeu-fast")
        self.assertTrue(fast)
        for key, value in fast.items():
            self.assertEqual(build.FAST_DEFAULTS.get(key), value, key)
        # Every launcher row the shared set leaves out is a correctness / pacing gate, kept per title.
        gates = {"SWAP_PACE", "PACE_VSYNC_SLEEP", "DL_PATCH_SHADERS", "RT_DIRECT_SAMPLE", "SURFACE_CACHE",
                 "GPU_COPY", "RT_FORMATS", "SAMPLER_STATE", "RASTER_STATE", "STATE_REGS", "ALPHA_TEST",
                 "VTX_INT", "SPI_MAP", "SHADER_MASK", "EXPORT_BURST", "TEX_SRGB", "SCAN_SRGB",
                 "COMP_REPLICATE", "INSTANCE_FETCH", "DEPTH_ONLY_PASS", "POLY_OFFSET", "DOT_MODIFIERS"}
        self.assertEqual(set(build.FAST_DEFAULTS) - set(fast), gates)
        self.assertEqual(block("nativeu-threaded"), build.THREADED_FAST_DEFAULTS)

    def test_fast_preset_profile_skips_launcher_defaults(self):
        yoshi = build.ROOT / "configs/yoshi-eu-v16.toml"
        if not yoshi.is_file():
            self.skipTest("per-game config not in this checkout")
        self.assertEqual(build.packaged_variant(yoshi).fast_preset, "yoshi-fast")
        self.assertEqual(build.fast_launch_settings("a" * 64, profile=yoshi), "")
        tphd = build.ROOT / "configs/tphd-eu-v81.toml"
        if tphd.is_file():
            self.assertIn("NWIIU_GMEM_FAST", build.fast_launch_settings("a" * 64, profile=tphd))

    def test_yoshi_app_bundles_list_and_prewarm_sidecar(self):
        yoshi = build.ROOT / "configs/yoshi-eu-v16.toml"
        if not (build.ROOT / "configs/yoshi-eu-v16/yoshi-eu-v16.nwpl").is_file():
            self.skipTest("shipped Yoshi list not in this checkout")
        resources = self.root / "yoshi-resources"
        build.package_title_config(yoshi, resources)
        for name in ("nwpl", "nwsg", "nwpr"):
            source = build.ROOT / "configs/yoshi-eu-v16" / f"yoshi-eu-v16.{name}"
            self.assertEqual((resources / "configs/yoshi-eu-v16" / source.name).read_bytes(), source.read_bytes())

    def test_mp10_routing(self):
        source = self.file("code/tenst.rpx", b"synthetic")
        self.assertEqual(build.wiiu_profile(build.sha256(source)), build.ROOT / "configs/generic.toml")
        with self.assertRaises(ValueError):
            build.wiiu_profile(build.sha256(source), build.MP10)
        digest = build.tomllib.loads(build.MP10.read_text())["target"]["sha256"]
        self.assertEqual(build.wiiu_profile(digest), build.MP10)
        custom = self.root / "custom.toml"
        self.assertEqual(build.wiiu_profile(digest, custom), custom)
        for partial in (False, True):
            work = self.root / str(partial)
            work.mkdir()
            with patch.object(build, "run") as run, patch.object(build, "sha256", return_value=digest):
                build.compile_wiiu(work, source, build.MP10, 2, Path("/opt/homebrew"),
                                   self.root / "pcs" if partial else None)
                commands = [call.args[0] for call in run.call_args_list]
                self.assertEqual("-DNWIIU_MP10_COMPAT=ON" in commands[0], not partial)
                for configure in (commands[0], commands[3]):
                    self.assertEqual(f"-DNWIIU_MP10_CODE_DIR={source.parent}" in configure,
                                     not partial)
                self.assertEqual("--chain-blocks" in commands[2], not partial)
                self.assertEqual("--only-functions" in commands[2], partial)

    def test_color_splash_revision_and_first_visit_catalog(self):
        config = build.COLOR_SPLASH
        title = "000500001f600b00"
        digest = "6c6369eaf984994ac64cde79b4244a4622bab5dc153e0e07a4fe5f5d60d7f7b2"
        self.assertEqual(build.wiiu_profile(digest), config)
        self.assertEqual(build.wiiu_profile(digest, title_id=title.upper()), config)
        self.assertEqual(build.wiiu_profile(digest, config, title), config)
        self.assertEqual(build.wiiu_save_key(digest, profile=config), "title-" + title)
        with self.assertRaisesRegex(ValueError, "title ID"):
            build.wiiu_profile(digest, title_id="000500001f600a00")
        for selected in (config, None):
            with self.assertRaisesRegex(ValueError, "pinned"):
                build.wiiu_profile("1" * 64, selected, title)
        with self.assertRaisesRegex(ValueError, "pinned"):
            build.wiiu_profile("1" * 64, title_id="000500001f600a00")
        # The default app uses only first-visit metadata.
        resources = self.root / "Resources"
        resources.mkdir()
        build.package_title_config(config, resources)
        directory = resources / "configs/color-splash"
        catalog = {
            "color-splash.nwpl": "5457871588f19e80acc7ac5358c296b8fb936372d538cba7d77043b9f6f0caf8",
            "color-splash.nwsg": "f5f1861bd91910f9e353ec14f55b5abcd0ed27fa8c76c282ed03ddd8d2833cf9",
            "color-splash.nwvr": "e9017c43ef949305a2062a80fb1d795efc156d5a2fc3957a937ba44c790444a5",
        }
        self.assertEqual({p.name for p in directory.iterdir()}, set(catalog) | {"live-allow.tsv"})
        for name, expected in catalog.items():
            self.assertEqual(build.sha256(directory / name), expected)
        self.assertFalse(any(line.strip() and not line.startswith("#")
                             for line in (directory / "live-allow.tsv").read_text().splitlines()))
        self.assertTrue((resources / "SplashComp-LICENSE.txt").is_file())

    def test_color_splash_extended_catalog_is_opt_in(self):
        config = build.COLOR_SPLASH
        release = dict(system_region=4, system_language=1, country_id=110,
                       title_id="000500001F600B00", rpx_sha256=build.splash_target()["sha256"], version=0)
        self.assertIn("/v0-extended}", build.locale_settings(release, splash_extended=True))
        self.assertIn("/v0}", build.locale_settings(release))
        resources = self.root / "Resources"
        resources.mkdir()
        build.package_title_config(config, resources, splash_extended=True)
        directory = resources / "configs/color-splash"
        catalog = {
            "color-splash.nwpl": "42a5b9bca0eb49f4108b26fd4c3e0e2a8ad149ab7552e9eb39362e534fe841a8",
            "color-splash.nwsg": "2c656d04b548e18b81f5a9d38e5a64a045a4e1d9328c5dbf7960659373bcfd96",
            "color-splash.nwvr": "79a35278ef2f73332da7bc5fec477a512f5ea9f4d004fbd3ac4db6e760097e49",
            "color-splash.nwpr": "9518130e1e1c6461386bf5ed57c9ac9bfce2639e56ade6263724cf1cdb1a6b16",
        }
        self.assertEqual({p.name for p in directory.iterdir()}, set(catalog) | {"live-allow.tsv"})
        for name, expected in catalog.items():
            self.assertEqual(build.sha256(directory / name), expected)
        self.assertFalse(any(line.strip() and not line.startswith("#")
                             for line in (directory / "live-allow.tsv").read_text().splitlines()))
        self.assertTrue((resources / "SplashComp-LICENSE.txt").is_file())

    def test_color_splash_usa_uses_its_own_hook_without_eu_catalog(self):
        title = "000500001f600a00"
        digest = "0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc"
        meta = build.regions.Metadata(title, 16, "WUP-P-CNFE", 2)
        selected = build.select_release(digest, meta)
        config = selected.profile
        self.assertEqual(config.name, "color-splash-us-v16.toml")
        with self.assertRaisesRegex(ValueError, "EU v0"):
            build.package_title_config(config, self.root / "forbidden", splash_extended=True)
        self.assertEqual(selected.region, 2)
        self.assertEqual(build.wiiu_save_key(digest, profile=config), "title-" + title)
        self.assertEqual(build.tomllib.loads(config.read_text())["hle_hooks"], {
            "0233C690": "Lz11Loop(src=r4,skip=8,cur=r30,dst=r29,len=r31,exit=0233CA68)"})
        with self.assertRaisesRegex(ValueError, "title ID"):
            build.wiiu_profile(digest, title_id="000500001f600b00")
        with self.assertRaisesRegex(ValueError, "version"):
            build.select_release(digest, build.regions.Metadata(title, 0))
        with self.assertRaisesRegex(ValueError, "pinned"):
            build.wiiu_profile(digest, build.COLOR_SPLASH)
        runner = self.file("runner", b"#!/bin/bash\nenv\n")
        runner.chmod(0o755)
        source = self.file("USA/code/main.rpx", b"fixture")
        app = self.root / "USA Trial.app"
        data = self.root / "private"
        fixture_digest = build.sha256(source)
        record = build.release_record(selected, meta, fixture_digest, source)
        with patch.object(build, "run"):
            build.package(app, "wiiu", "title-" + title, runner, source, Path("/opt/homebrew"),
                          title_config=config, fast_digest=fixture_digest, release=record)
        resources = app / "Contents/Resources"
        self.assertEqual(list((resources / "configs").iterdir()), [resources / "configs" / config.name])
        self.assertTrue((resources / "SplashComp-LICENSE.txt").is_file())
        env = dict(PATH="/bin:/usr/bin", HOME=str(self.root), NWIIU_USER_DIR=str(data),
                   NWIIU_SHADER_RECIPE="eu.toml", NWIIU_SHADER_LIST="1", NWIIU_PREWARM_LIST="eu.nwpl",
                   NWIIU_SHADER_CACHE_DIR="other", NWIIU_SHADER_CACHE="1")
        build.subprocess.run([app / "Contents/MacOS/Launch"], env=env, check=True)
        settings = dict(line.split("=", 1) for line in (data / "latest.log").read_text().splitlines()
                        if line.startswith("NWIIU_"))
        self.assertEqual(settings["NWIIU_SYSTEM_REGION"], "2")
        self.assertEqual(settings["NWIIU_PROFILE"], "color-splash-fast")
        self.assertEqual(settings["NWIIU_FPS_CAP"], "30")
        for name in ("SHADER_CACHE", "SHADER_LIST", "PREWARM_LIST", "SHADER_PREWARM", "SHADER_OPT_CACHE"):
            self.assertEqual(settings["NWIIU_" + name], "0")
        self.assertNotIn("NWIIU_SHADER_RECIPE", settings)
        self.assertNotIn("NWIIU_SHADER_CACHE_DIR", settings)

    def test_color_splash_app_auto_config_and_overrides(self):
        runner = self.file("runner", b"#!/bin/bash\nenv\nprintf 'arg %s\\n' \"$@\"\n")
        runner.chmod(0o755)
        source = self.file("EU/code/main.rpx", b"fixture")
        title = "000500001f600b00"
        digest = build.sha256(source)
        self.file("EU/code/app.xml", f"<app><title_id>{title}</title_id></app>".encode())
        data = self.root / "private data"
        app = self.root / "Splash Trial.app"
        target = dict(sha256=digest, title_id=title)
        original = build.regions._bundled
        def fixture_target(path):
            variant, expected = original(path)
            return variant, digest if path == build.COLOR_SPLASH else expected
        with patch.object(build, "splash_target", return_value=target), patch.object(build, "run"), \
             patch.object(build.regions, "_bundled", side_effect=fixture_target):
            self.assertEqual(build.rpx_metadata(source), (title, build.sha256(source.parent / "app.xml"), "app.xml"))
            config = build.wiiu_profile(digest, title_id=title)
            build.package(app, "wiiu", "title-" + title, runner, source, Path("/opt/homebrew"),
                          title_config=config, fast_digest=digest)
        launch = app / "Contents/MacOS/Launch"
        font = self.file("font file.ttf", b"font")
        self.file("Library/Application Support/nWiiURecomp/dsu-server.txt", b"127.0.0.1:26760")
        mappings = self.file("Library/Application Support/nWiiURecomp/controllers.txt")
        env = dict(PATH="/bin:/usr/bin", NWIIU_USER_DIR=str(data), HOME=str(self.root),
                   NWIIU_SHARED_FONT=str(font), NWIIU_AUTO_A="1", NWIIU_PAD_SCRIPT="test.pad")

        def launch_env(**overrides):
            build.subprocess.run([launch, "discard"], env={**env, **overrides}, check=True)
            log = (data / "latest.log").read_text()
            self.assertIn("arg --shared-font\narg " + str(font), log)
            self.assertNotIn("arg discard", log)
            return dict(line.split("=", 1) for line in log.splitlines() if line.startswith("NWIIU_"))

        defaults = launch_env()
        self.assertEqual(defaults["NWIIU_PROFILE"], "color-splash-fast")
        self.assertEqual(defaults["NWIIU_SHADER_CACHE_DIR"], str(data / "shaders" / digest))
        self.assertEqual(defaults["NWIIU_CONTROLLER_MAPPINGS"], str(mappings))
        self.assertEqual(defaults["NWIIU_DSU_SERVER"], "127.0.0.1:26760")
        self.assertEqual(defaults["NWIIU_FPS_CAP"], "30")
        self.assertEqual(defaults["NWIIU_SHADER_PREWARM_HOLD"], "1")
        self.assertEqual(defaults["NWIIU_DRC_PRESENT"], "1")
        for flag in ("AUTO_A", "PAD_SCRIPT", "DOT_MODIFIERS", "HOST_THREADS", "ASYNC_RENDER", "MUTE"):
            self.assertNotIn("NWIIU_" + flag, defaults)
        custom = launch_env(NWIIU_SWAP_PACE="0", NWIIU_DSU_SERVER="", NWIIU_SHADER_CACHE="0",
                            NWIIU_DRC_PRESENT="0", NWIIU_KEEP_DIAGNOSTICS="1")
        self.assertNotIn("NWIIU_DRC_PRESENT", custom)
        self.assertEqual(custom["NWIIU_PAD_SCRIPT"], "test.pad")
        self.assertNotIn("NWIIU_FPS_CAP", custom)
        self.assertEqual(custom["NWIIU_DSU_SERVER"], "")
        self.assertEqual(custom["NWIIU_SHADER_CACHE"], "0")
        source.write_bytes(b"changed revision")
        result = build.subprocess.run([launch], env=env, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"executable changed", result.stderr)

    def tphd_profiles(self):
        digest = "28922198517578c9261ac0b0b04a586252033d3bbcf7980b79e37638775b12a9"
        us = self.file("game/configs/tphd-us-v81.toml",
                       (f'[target]\ntitle_id = "000500001019E500"\nsha256 = "{digest}"\n'
                        '[shader_list]\nlist = "configs/tphd-eu-v81/test.nwpl"\n'
                        'signatures = "configs/tphd-eu-v81/test.nwsg"\n'
                        'allow = "configs/tphd-eu-v81/live-allow.tsv"\n').encode())
        eu = self.file("game/configs/tphd-eu-v81.toml",
                       f'[target]\ntitle_id = "000500001019E600"\nsha256 = "{digest}"\n'.encode())
        self.file("game/configs/tphd-eu-v81/test.nwpl", b"list metadata")
        self.file("game/configs/tphd-eu-v81/test.nwsg", b"signature metadata")
        self.file("game/configs/tphd-eu-v81/test.nwvr", b"variant metadata")
        self.file("game/configs/tphd-eu-v81/test.nwtr", b"translate-only metadata")
        self.file("game/configs/tphd-eu-v81/live-allow.tsv", b"allow metadata")
        return us, eu, digest

    def test_shipping_tphd_profiles(self):
        us, eu = build.tphd_profiles()
        digest = build.tphd_target(us)["sha256"]
        self.assertEqual(digest, build.tphd_target(eu)["sha256"])
        for profile in (us, eu):
            title = build.tphd_target(profile)["title_id"]
            self.assertEqual(build.wiiu_profile(digest, title_id=title), profile)
        bundled = build.package_title_config(us, self.root / "resources")
        config = build.tomllib.loads(bundled.read_text())
        gates = config["env_profile"]["tphd"]
        self.assertEqual(gates["NWIIU_SHADER_OPTIMIZE"], "1")
        self.assertEqual(gates["NWIIU_SHADER_OPT_CACHE"], "1")
        self.assertEqual(gates["NWIIU_TEX_SAMPLE_C"], "1")
        self.assertNotIn("NWIIU_STARVE_GUARD_MS", gates)
        for key in ("list", "signatures", "allow"):
            self.assertTrue((self.root / "resources" / config["shader_list"][key]).is_file())

    def test_tphd_region_profile_routing(self):
        us, eu, digest = self.tphd_profiles()
        with ExitStack() as stack:
            stack.enter_context(patch.object(build, "TPHD_US", us))
            stack.enter_context(patch.object(build, "TPHD_EU", eu))
            self.assertEqual(build.wiiu_profile(digest, title_id="000500001019E500"), us)
            self.assertEqual(build.wiiu_profile(digest, title_id="000500001019E600"), eu)
            self.assertEqual(build.wiiu_profile(digest, title_id="0005000e1019e500"), us)
            executable = self.file("identified/code/Zelda.rpx", b"same RPX")
            metadata = self.file("identified/meta/meta.xml",
                                 b"<menu><title_id>000500001019E500</title_id></menu>")
            title, _, _ = build.rpx_metadata(executable, digest)
            self.assertEqual(build.wiiu_profile(digest, title_id=title), us)
            metadata.write_text("<menu><title_id>000500001019E600</title_id></menu>")
            title, _, _ = build.rpx_metadata(executable, digest)
            self.assertEqual(build.wiiu_profile(digest, title_id=title), eu)
            with self.assertRaisesRegex(ValueError, "does not match title ID"):
                build.wiiu_profile(digest, us, title)
            with self.assertRaisesRegex(ValueError, "supply metadata or an explicit regional --config"):
                build.wiiu_profile(digest)
            with self.assertRaisesRegex(ValueError, "matching title metadata or use a custom --config"):
                build.wiiu_profile(digest, title_id="000500001234abcd")
            self.assertEqual(build.wiiu_profile("0" * 64, title_id="000500001019E500"),
                             build.ROOT / "configs/generic.toml")
            self.assertEqual(build.wiiu_profile("0" * 64, title_id="000500001234abcd"),
                             build.ROOT / "configs/generic.toml")
            self.assertEqual(build.wiiu_profile(digest, us), us)
            self.assertEqual(build.wiiu_profile(digest, eu), eu)
            with self.assertRaisesRegex(ValueError, "does not match title ID"):
                build.wiiu_profile(digest, us, "000500001019E600")
            with self.assertRaisesRegex(ValueError, "pinned RPX revision"):
                build.wiiu_profile("0" * 64, us)
            mislabeled = self.file("mislabeled/tphd-us-v81.toml",
                                   f'[target]\ntitle_id = "000500001019E600"\nsha256 = "{digest}"\n'.encode())
            with patch.object(build, "TPHD_US", mislabeled):
                with self.assertRaisesRegex(ValueError, "Invalid pinned Twilight Princess HD v81 target"):
                    build.wiiu_profile(digest, mislabeled, "000500001019E600")
            custom = self.file("custom.toml", b'target_prefix = "custom"')
            self.assertEqual(build.wiiu_profile(digest, custom), custom)

    def test_tphd_update_only_rpx_is_rejected(self):
        us, eu, _ = self.tphd_profiles()
        with ExitStack() as stack:
            stack.enter_context(patch.object(build, "TPHD_US", us))
            stack.enter_context(patch.object(build, "TPHD_EU", eu))
            source = self.file("update-only/code/Zelda.rpx", b"update RPX")
            self.file("update-only/code/app.xml",
                      b"<app><title_id>0005000E1019E500</title_id></app>")
            self.file("update-only/meta/meta.xml",
                      b"<menu><title_id>000500001019E500</title_id></menu>")
            with self.assertRaisesRegex(ValueError, "base content/Shaders.pack.gz is missing"):
                build.rpx_metadata(source)
            self.file("update-only/content/Shaders.pack.gz", b"base shader pack")
            self.assertEqual(build.rpx_metadata(source)[0], "000500001019E500")

    def test_tphd_app_metadata_fallback_and_region_cross_check(self):
        us, eu, digest = self.tphd_profiles()
        with ExitStack() as stack:
            stack.enter_context(patch.object(build, "TPHD_US", us))
            stack.enter_context(patch.object(build, "TPHD_EU", eu))
            source = self.file("app-fallback/code/Zelda.rpx", b"shared RPX")
            app_xml = self.file("app-fallback/code/app.xml",
                                b"<app><title_id>0005000E1019E500</title_id></app>")
            self.file("app-fallback/content/Shaders.pack.gz", b"base content")

            fallback = build.rpx_metadata(source, digest)
            self.assertEqual(fallback[0], "0005000E1019E500")
            self.assertEqual(fallback[2], "app.xml")
            self.assertEqual(build.wiiu_profile(digest, title_id=fallback[0]), us)

            self.file("app-fallback/meta/meta.xml",
                      b"<menu><title_id>000500001019E500</title_id></menu>")
            self.assertEqual(build.rpx_metadata(source, digest)[2], "meta.xml")
            app_xml.write_text("<app><title_id>0005000E1019E600</title_id></app>")
            with self.assertRaisesRegex(ValueError, "title IDs disagree"):
                build.rpx_metadata(source, digest)

            fallback_source = self.file("package-check/code/Zelda.rpx", b"shared RPX")
            app_xml = self.file("package-check/code/app.xml",
                                b"<app><title_id>0005000E1019E500</title_id></app>")
            self.file("package-check/content/Shaders.pack.gz", b"base content")
            identity = build.rpx_identity(fallback_source, digest)
            app = self.root / "TPHD USA.app"
            original_sha256 = build.sha256
            def fake_sha256(path):
                return digest if Path(path).resolve() == fallback_source.resolve() else original_sha256(path)

            with patch.object(build, "run"), patch.object(build, "sha256", side_effect=fake_sha256):
                build.package(app, "wiiu", identity[0], self.file("runner", b"#!/bin/bash\nenv\n"),
                              fallback_source, Path("/opt/homebrew"), identity=identity[1],
                              identity_path="app.xml")
            self.assertEqual((app / "Contents/Resources/meta.source").read_text(), "app.xml\n")
            app_xml.write_text("<app><title_id>0005000E1019E600</title_id></app>")
            rejected = build.subprocess.run([app / "Contents/MacOS/Launch"],
                env={"NWIIU_USER_DIR": str(self.root / "private saves"), "PATH": "/usr/bin:/bin"},
                capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn("metadata changed", rejected.stderr)

    def test_unrelated_malformed_optional_metadata_is_ignored_by_inspect(self):
        source = self.file("unrelated/code/game.rpx", b"\x7fELF" + bytes(64))
        self.file("unrelated/code/app.xml", b"<app><title_id>")
        self.file("unrelated/meta/meta.xml", b"<menu><title_id>")
        digest = build.sha256(source)
        self.assertIsNone(build.rpx_metadata(source, digest))
        output = StringIO()
        with patch.object(sys, "argv", ["native_build.py", str(source), "--inspect"]):
            with redirect_stdout(output):
                build.main()
        self.assertIn("Profile generic.toml", output.getvalue())

    def test_tphd_bare_rpx_saves_and_packaged_profile(self):
        us, eu, digest = self.tphd_profiles()
        runner = self.file("runner", b"#!/bin/bash\nenv\n")
        runner.chmod(0o755)
        source = self.file("bare/Zelda.rpx", b"shared RPX")
        with ExitStack() as stack:
            stack.enter_context(patch.object(build, "TPHD_US", us))
            stack.enter_context(patch.object(build, "TPHD_EU", eu))
            us_key = build.wiiu_save_key(digest, profile=us)
            eu_key = build.wiiu_save_key(digest, profile=eu)
            self.assertEqual(us_key, "title-000500001019e500")
            self.assertEqual(eu_key, "title-000500001019e600")
            self.assertNotEqual(us_key, eu_key)
            self.assertEqual(build.wiiu_save_key(digest), digest[:20])
            self.assertEqual(build.wiiu_save_key(digest, "000500001019e500", eu), us_key)

            app = self.root / "Twilight Princess HD USA.app"
            with patch.object(build, "run"):
                build.package(app, "wiiu", us_key, runner, source,
                              Path("/opt/homebrew"), title_config=us)
            resources = app / "Contents/Resources"
            self.assertFalse((resources / "meta.sha256").exists())
            self.assertFalse((resources / "NWIIU_TITLE_CONFIG").exists())
            self.assertEqual((resources / "configs/tphd-eu-v81/test.nwpl").read_bytes(),
                             b"list metadata")
            self.assertEqual((resources / "configs/tphd-eu-v81/test.nwsg").read_bytes(),
                             b"signature metadata")
            self.assertEqual((resources / "configs/tphd-eu-v81/test.nwvr").read_bytes(),
                             b"variant metadata")
            self.assertEqual((resources / "configs/tphd-eu-v81/test.nwtr").read_bytes(),
                             b"translate-only metadata")
            self.assertEqual((resources / "configs/tphd-eu-v81/live-allow.tsv").read_bytes(),
                             b"allow metadata")
            moved_app = self.root / "moved" / app.name
            moved_app.parent.mkdir()
            app.rename(moved_app)
            launch = moved_app / "Contents/MacOS/Launch"
            data = self.root / "private data"

            def launch_env(**overrides):
                env = {"PATH": "/bin:/usr/bin", "NWIIU_USER_DIR": str(data)}
                env.update(overrides)
                build.subprocess.run([launch], env=env, check=True, capture_output=True)
                return dict(line.split("=", 1) for line in (data / "latest.log").read_text().splitlines()
                            if line.startswith("NWIIU_"))

            defaults = launch_env()
            self.assertEqual(defaults["NWIIU_PROFILE"], "tphd")
            expected_config = moved_app / "Contents/MacOS/../Resources/configs/tphd-us-v81.toml"
            self.assertEqual(defaults["NWIIU_TITLE_CONFIG"], str(expected_config))
            self.assertEqual(defaults["NWIIU_SHADER_CACHE_DIR"],
                             str(data / "shaders" / digest))
            custom = launch_env(NWIIU_PROFILE="custom", NWIIU_TITLE_CONFIG="/private/profile.toml",
                                NWIIU_KPAD_PRO="0")
            self.assertEqual(custom["NWIIU_PROFILE"], "custom")
            self.assertEqual(custom["NWIIU_TITLE_CONFIG"], "/private/profile.toml")
            self.assertEqual(custom["NWIIU_KPAD_PRO"], "0")
            self.assertIn(f"WiiU/{us_key}", launch.read_text())

            fast_app = self.root / "Twilight Princess HD USA Fast.app"
            with patch.object(build, "run"):
                build.package(fast_app, "wiiu", us_key, runner, source,
                              Path("/opt/homebrew"), fast_digest=digest, title_config=us)
            fast_data = self.root / "fast private data"
            build.subprocess.run([fast_app / "Contents/MacOS/Launch"],
                                 env={"PATH": "/bin:/usr/bin", "NWIIU_USER_DIR": str(fast_data)},
                                 check=True, capture_output=True)
            fast_values = dict(line.split("=", 1) for line in (fast_data / "latest.log").read_text().splitlines()
                               if line.startswith("NWIIU_"))
            self.assertEqual(fast_values["NWIIU_DOT_MODIFIERS"], "0")
            self.assertNotIn("NWIIU_LATTE_TRIG_TURNS", fast_values)
            build.subprocess.run([fast_app / "Contents/MacOS/Launch"],
                                 env={"PATH": "/bin:/usr/bin", "NWIIU_USER_DIR": str(fast_data),
                                      "NWIIU_DOT_MODIFIERS": "1"},
                                 check=True, capture_output=True)
            fast_override = dict(line.split("=", 1) for line in (fast_data / "latest.log").read_text().splitlines()
                                 if line.startswith("NWIIU_"))
            self.assertEqual(fast_override["NWIIU_DOT_MODIFIERS"], "1")

    def test_bundled_wii_sources(self):
        for name in ("LICENSE", "CREDITS.md", "recomp/tools/add_game.py",
                     "recomp/translate/emit.py", "recomp/runtime/gx_vertex.c",
                     "recomp/runtime/data/font_japanese.bin"):
            self.assertTrue((build.WII / name).is_file(), name)

    def test_wii_build_isolation(self):
        disc = self.root / "disc"
        self.file("disc/sys/main.dol")
        self.file("disc/sys/boot.bin", b"TEST01".ljust(24, b"\0") + build.WII_MAGIC)
        self.file("disc/sys/fst.bin")
        self.file("disc/tmd.bin")
        asset = self.file("disc/files/test", b"original")

        def make_image(command, cwd, env):
            self.assertEqual(command[1], build.WII / "recomp/tools/add_game.py")
            self.assertEqual(Path(env["WII_RECOMP_WORK_DIR"]), cwd)
            self.assertEqual((cwd / "recomp/runtime").resolve(), build.WII / "recomp/runtime")
            for name in ("games/TEST01.wrd", "recomp/build/wii-recomp"):
                target = cwd / name
                target.parent.mkdir(exist_ok=True)
                target.touch()

        args = SimpleNamespace(app=None, jobs=2)
        with patch.object(build, "run", side_effect=make_image):
            first = build.wii(disc, args, Path("/opt/homebrew"))
            asset.write_bytes(b"modified")
            second = build.wii(disc, args, Path("/opt/homebrew"))
            self.assertNotEqual(first, second)
            self.assertTrue(first.is_file() and second.is_file())

    def test_lock(self):
        with build.locked(self.root):
            with self.assertRaisesRegex(ValueError, "Another build"):
                with build.locked(self.root):
                    self.fail("Second writer acquired lock")

    def test_package_launchers(self):
        runner = self.file("runner", b"fake")
        for platform in ("wii", "wiiu"):
            source = self.file("TEST01.wrd" if platform == "wii" else "test $file/code/test.rpx")
            app = self.root / (platform + " app.app")
            with patch.object(build, "run"):
                build.package(app, platform, "TEST01", runner, source,
                              Path("/opt/homebrew"), platform == "wii")
            resources = app / "Contents/Resources"
            launcher = (app / "Contents/MacOS/Launch").read_text()
            self.assertNotIn("@ID@", launcher)
            self.assertNotIn("@BREW@", launcher)
            if platform == "wii":
                self.assertTrue((resources / source.name).is_file())
                self.assertTrue((resources / "controls.ini").is_file())
                controls = (resources / "controls.ini").read_text()
                for player in range(1, 5):  # every pad held sideways, not player 1's alone
                    self.assertIn(f"[player{player}]\nattachment = none\nsideways = yes\n", controls)
                self.assertIn("[playerN] section", launcher)
                self.assertIn("WII_RECOMP_USER_DIR", launcher)
            else:
                self.assertEqual((resources / "input.txt").read_text().strip(), str(source.resolve()))
                self.assertNotIn(str(source), launcher)
                self.assertIn("NWIIU_USER_DIR", launcher)

    def test_wii_title_profile_packaging(self):
        configs = self.root / "configs"
        self.file("configs/wii-demo/title.toml", b'display_name = "Demo Blocks"\ndisc_ids = ["TEST01"]\nmac_scale = 3\n')
        self.file("configs/wii-demo/mac-controls.ini", b"[pads]\njoin = press\n")
        self.file("configs/wii-other/title.toml", b'display_name = "Other"\n')
        self.file("configs/smne01/title.toml", b'disc_ids = ["TEST01"]\n')  # not a wii-* folder: ignored
        profile = build.wii_title_profile("TEST01", configs)
        self.assertEqual(profile, configs / "wii-demo/title.toml")
        self.assertIsNone(build.wii_title_profile("NONE01", configs))
        name, controls, defaults = build.wii_packaging(profile)
        self.assertEqual(name, "Demo Blocks")
        self.assertEqual(controls, configs / "wii-demo/mac-controls.ini")
        self.assertEqual(defaults, {"WII_RECOMP_SCALE": "3"})
        self.assertEqual(build.wii_packaging(None), (None, None, {}))
        self.assertEqual(build.wii_packaging(configs / "wii-other/title.toml"), ("Other", None, {}))

        runner = self.file("runner", b"fake")
        source = self.file("TEST01.wrd")
        app = self.root / "demo.app"
        with patch.object(build, "run"):
            build.package(app, "wii", "TEST01", runner, source, Path("/opt/homebrew"),
                          title=build.window_title.format_title(name), controls=controls, launch_defaults=defaults)
        resources = app / "Contents/Resources"
        self.assertEqual((resources / "controls.ini").read_text(), "[pads]\njoin = press\n")
        launcher = (app / "Contents/MacOS/Launch").read_text()
        self.assertIn('if [[ -z "${WII_RECOMP_SCALE+x}" ]]; then export WII_RECOMP_SCALE=3; fi\n', launcher)
        self.assertIn("export WII_RECOMP_WINDOW_TITLE='NativeU - Demo Blocks'", launcher)
        self.assertLess(launcher.index("WII_RECOMP_SCALE=3"), launcher.index('exec "$bin/wii-recomp"'))
        with patch.object(build, "run"):  # --sideways still wins over the profile's controls
            build.package(self.root / "side.app", "wii", "TEST01", runner, source, Path("/opt/homebrew"), True,
                          controls=controls)
        self.assertIn("sideways = yes", (self.root / "side.app/Contents/Resources/controls.ini").read_text())

    def test_wii_title_profile_errors(self):
        configs = self.root / "configs"
        self.file("configs/wii-a/title.toml", b'disc_ids = ["TEST01"]\n')
        self.file("configs/wii-b/title.toml", b'disc_ids = ["TEST01"]\n')
        with self.assertRaisesRegex(ValueError, "more than one"):
            build.wii_title_profile("TEST01", configs)
        self.file("configs/wii-b/title.toml", b'disc_ids = "TEST01"\n')
        with self.assertRaisesRegex(ValueError, "list of disc IDs"):
            build.wii_title_profile("TEST01", configs)
        for bad in (b"mac_scale = 9\n", b'mac_scale = "3; rm"\n', b"mac_scale = true\n"):
            self.file("configs/wii-c/title.toml", bad)
            with self.assertRaisesRegex(ValueError, "mac_scale"):
                build.wii_packaging(configs / "wii-c/title.toml")
        self.file("configs/wii-c/title.toml", b'mac_scale = "5/2"\n')
        self.assertEqual(build.wii_packaging(configs / "wii-c/title.toml")[2], {"WII_RECOMP_SCALE": "5/2"})

    def test_repo_wii_profiles(self):
        # Boom Blox: the Mac app's controls (join = press, throw meter), scale 3 and its name, not the disc header's
        profile = build.wii_title_profile("RBKE69")
        self.assertEqual(profile, build.ROOT / "configs/wii-boom-blox/title.toml")
        name, controls, defaults = build.wii_packaging(profile)
        self.assertEqual(name, "Boom Blox")
        self.assertIn("join = press", controls.read_text())
        self.assertIn("throw = meter", controls.read_text())
        self.assertEqual(defaults, {"WII_RECOMP_SCALE": "3"})

    def test_inspect_only(self):
        source = self.file("disc.iso", bytes(24) + build.WII_MAGIC)
        with ExitStack() as stack:
            stack.enter_context(patch.object(build.sys, "argv", ["native_build.py", str(source), "--inspect"]))
            stack.enter_context(patch.object(build.os, "umask"))
            proc = stack.enter_context(patch.object(build, "subprocess"))
            build.main()
            self.assertFalse(proc.mock_calls)


if __name__ == "__main__":
    unittest.main()
