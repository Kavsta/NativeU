"""Synthetic Git repositories only: switch_swhd_sync.py replay / check / pins."""
import os
import shutil
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import switch_swhd_sync as sync

ENV = dict(os.environ, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1",
           GIT_AUTHOR_NAME="Base", GIT_AUTHOR_EMAIL="base@example.invalid",
           GIT_COMMITTER_NAME="Tester", GIT_COMMITTER_EMAIL="tester@example.invalid")


def run(repo, *args, env=None):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True,
                          env=env or ENV).stdout.decode().strip()


def commit(repo, msg, author=None, files=None, delete=(), modes=None):
    for rel, data in (files or {}).items():
        p = repo / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data.encode() if isinstance(data, str) else data)
        p.chmod(0o755 if (modes or {}).get(rel) else 0o644)
    for rel in delete:
        (repo / rel).unlink()
    run(repo, "add", "-A")
    env = dict(ENV)
    if author:
        env.update(GIT_AUTHOR_NAME=author[0], GIT_AUTHOR_EMAIL=author[1], GIT_AUTHOR_DATE="2026-12-29T05:06:42+00:00")
    run(repo, "commit", "-q", "-m", msg, env=env)
    return run(repo, "rev-parse", "HEAD")


class SyncTest(unittest.TestCase):
    def setUp(self):
        self.tmp = TemporaryDirectory()
        t = Path(self.tmp.name)
        self.src, self.dest = t / "src", t / "dest"
        for r in (self.src, self.dest):
            r.mkdir()
            run(r, "init", "-q")
        os.environ.update({k: ENV[k] for k in ("GIT_CONFIG_GLOBAL", "GIT_CONFIG_NOSYSTEM",
                                                "GIT_COMMITTER_NAME", "GIT_COMMITTER_EMAIL")})
        self.base = commit(self.src, "base", files={"a.txt": "a\n", "b/c.cpp": "c\n", "keep.h": "k\n"})
        # the first imported state: a.txt changed, new.h added (executable script too)
        self.first = commit(self.src, "first", files={"a.txt": "a2\n", "new.h": "n\n", "s.sh": "#!/bin/sh\n"},
                            modes={"s.sh": True})
        ov = self.dest / "backends/switch-swhd"
        ov.mkdir(parents=True)
        (ov / "a.txt").write_text("a2\n")
        (ov / "new.h").write_text("n\n")
        (ov / "s.sh").write_text("#!/bin/sh\n")
        (ov / "s.sh").chmod(0o755)
        (ov / "README.md").write_text("not part of the source\n")
        (ov / "source-paths.txt").write_text("100644 a.txt\n100644 new.h\n100755 s.sh\n")
        commit(self.dest, "import")

    def tearDown(self):
        self.tmp.cleanup()

    def test_initial_import_in_sync(self):
        self.assertEqual(sync.check(self.src, self.first, self.base, self.dest), [])

    def test_preview_models_multiple_commits_without_writing(self):
        first = commit(self.src, "add", files={"dir/add.cpp": "add\n", "s.sh": "changed\n"})
        last = commit(self.src, "drop", delete=("dir/add.cpp",))
        before = run(self.dest, "rev-parse", "HEAD")
        preview = sync.replay(self.src, f"{self.first}..{last}", self.base, self.dest, dry=True)
        self.assertEqual([c for c, _ in preview], [first, last])
        self.assertEqual(preview[-1][1], ["drop dir/add.cpp"])
        self.assertEqual(run(self.dest, "status", "--porcelain"), "")
        self.assertEqual(run(self.dest, "rev-parse", "HEAD"), before)
        self.assertEqual(sync.replay(self.src, f"{self.first}..{last}", self.base, self.dest), preview)

    def test_replay_leaves_existing_work_alone(self):
        change = commit(self.src, "update", files={"a.txt": "updated\n"})
        before = run(self.dest, "rev-parse", "HEAD")
        (self.dest / "unrelated").write_text("keep")
        run(self.dest, "add", "unrelated")
        with self.assertRaisesRegex(ValueError, "staged"):
            sync.replay(self.src, f"{self.first}..{change}", self.base, self.dest)
        self.assertEqual(run(self.dest, "diff", "--cached", "--name-only"), "unrelated")
        run(self.dest, "restore", "--staged", "unrelated")
        target = self.dest / sync.OVERLAY / "a.txt"
        target.write_text("my edit")
        with self.assertRaisesRegex(ValueError, "overlay"):
            sync.replay(self.src, f"{self.first}..{change}", self.base, self.dest)
        self.assertEqual(target.read_text(), "my edit")
        self.assertEqual(run(self.dest, "rev-parse", "HEAD"), before)

    def test_replay_rejects_symlink_parent(self):
        folder = self.dest / "local"
        folder.mkdir()
        (self.dest / sync.OVERLAY / "subdir").symlink_to(folder, target_is_directory=True)
        commit(self.dest, "directory link")
        change = commit(self.src, "add", files={"subdir/a.h": "a"})
        with self.assertRaisesRegex(ValueError, "symlink"):
            sync.replay(self.src, f"{self.first}..{change}", self.base, self.dest)
        self.assertFalse((folder / "a.h").exists())

    def test_replay_keeps_author_and_message_and_tracks_paths(self):
        c1 = commit(self.src, "add d.h, modify c.cpp\n\nbody line", author=("Ann", "ann@example.invalid"),
                    files={"d.h": "d\n", "b/c.cpp": "c2\n"})
        c2 = commit(self.src, "revert a.txt to the base, drop new.h", author=("Bob", "bob@example.invalid"),
                    files={"a.txt": "a\n"}, delete=("new.h",))
        done = sync.replay(self.src, f"{self.first}..{c2}", self.base, self.dest)
        self.assertEqual([d[0] for d in done], [c1, c2])
        log = run(self.dest, "log", "-2", "--format=%an|%ae|%at|%s")
        self.assertEqual(log.splitlines(), [
            "Bob|bob@example.invalid|1798520802|revert a.txt to the base, drop new.h",
            "Ann|ann@example.invalid|1798520802|add d.h, modify c.cpp"])
        body = run(self.dest, "log", "-1", "--format=%B", "HEAD~1")
        self.assertIn("body line", body)
        self.assertIn(f"Switch-Source-Commit: {c1}", body)
        rows = sync.read_list(self.dest)
        self.assertEqual(rows, {"b/c.cpp": "100644", "d.h": "100644", "s.sh": "100755"})
        ov = self.dest / "backends/switch-swhd"
        self.assertFalse((ov / "a.txt").exists())
        self.assertFalse((ov / "new.h").exists())
        self.assertTrue((ov / "README.md").exists())
        self.assertEqual((ov / "b/c.cpp").read_text(), "c2\n")
        self.assertIn(f"source-commit {c2}", (ov / "SOURCE.txt").read_text())
        self.assertEqual(sync.check(self.src, c2, self.base, self.dest), [])
        listing = (ov / "source-paths.txt").read_text().splitlines()
        self.assertEqual(listing, sorted(listing, key=lambda s: s.split(" ", 1)[1].encode()))

    def test_cherry_picked_origin_named(self):
        c = commit(self.src, "x\n\n(cherry picked from commit 0123456789abcdef0123456789abcdef01234567)",
                   files={"x.h": "x\n"})
        sync.replay(self.src, f"{self.first}..{c}", self.base, self.dest)
        body = run(self.dest, "log", "-1", "--format=%B")
        self.assertIn(f"Switch-Source-Commit: 0123456789abcdef0123456789abcdef01234567 (export {c})", body)

    def test_mode_change_tracked(self):
        c = commit(self.src, "mode", files={"new.h": "n\n"}, modes={"new.h": True})
        sync.replay(self.src, f"{self.first}..{c}", self.base, self.dest)
        self.assertEqual(sync.read_list(self.dest)["new.h"], "100755")
        self.assertTrue(os.access(self.dest / "backends/switch-swhd/new.h", os.X_OK))
        self.assertEqual(sync.check(self.src, c, self.base, self.dest), [])

    def test_check_finds_drift(self):
        ov = self.dest / "backends/switch-swhd"
        (ov / "a.txt").write_text("edited in NativeU\n")
        issues = sync.check(self.src, self.first, self.base, self.dest)
        self.assertEqual(issues, ["content differs: a.txt"])
        (ov / "source-paths.txt").write_text("100644 a.txt\n100755 s.sh\n100644 keep.h\n")
        issues = sync.check(self.src, self.first, self.base, self.dest)
        self.assertIn("missing in overlay: new.h", issues)
        self.assertIn("listed but equal to the base (or absent) in source: keep.h", issues)

    def test_check_finds_mode_drift(self):
        (self.dest / "backends/switch-swhd/source-paths.txt").write_text("100644 a.txt\n100644 new.h\n100644 s.sh\n")
        self.assertEqual(sync.check(self.src, self.first, self.base, self.dest), ["mode 100644 != 100755: s.sh"])

    def test_dropped_subtree_leaves_no_folders(self):
        c1 = commit(self.src, "add a tool folder", files={"t/u/x.py": "x\n", "t/u/g/y.txt": "y\n"})
        c2 = commit(self.src, "remove it", delete=("t/u/x.py", "t/u/g/y.txt"))
        sync.replay(self.src, f"{self.first}..{c2}", self.base, self.dest)
        self.assertFalse((self.dest / "backends/switch-swhd/t").exists())
        self.assertTrue((self.dest / "backends/switch-swhd").is_dir())
        self.assertEqual(sync.check(self.src, c2, self.base, self.dest), [])

    def test_base_deletion_refused(self):
        c = commit(self.src, "delete a base file", delete=("keep.h",))
        with self.assertRaises(ValueError):
            sync.replay(self.src, f"{self.first}..{c}", self.base, self.dest)

    def test_unsafe_path_refused(self):
        with self.assertRaises(ValueError):
            sync.safe_rel("../escape")
        with self.assertRaises(ValueError):
            sync.safe_rel(".git/config")

    def test_pins(self):
        p = sync.pins(self.src, self.first, self.base)
        self.assertEqual(p["SHARED_TREE"], run(self.src, "rev-parse", f"{self.first}^{{tree}}"))
        self.assertEqual(p["BASE_TREE"], run(self.src, "rev-parse", f"{self.base}^{{tree}}"))


# Every path of the first Color Splash backend (backends/switch-pmcs runtime.patch + overlay.txt, NativeU d2cacb32 /
# 8f857d07) must still be carried by the shared Switch overlay after the merge into one tree. Moves are listed.
PMCS_PATCHED = """CMakeLists.txt runtime/src/audio_out.cpp runtime/src/gfx/deko/backend.cpp runtime/src/gfx/deko/capture.cpp
runtime/src/gfx/deko/dk.h runtime/src/gfx/deko/dk_draw.h runtime/src/gfx/deko/dk_surfaces.h runtime/src/gfx/deko/draw.cpp
runtime/src/gfx/deko/formats.cpp runtime/src/gfx/deko/surfaces.cpp runtime/src/gfx/deko/tex_check.h runtime/src/hle/ax.cpp
runtime/src/hle/coreinit_mem.cpp runtime/src/hle/fs.cpp runtime/src/platform/core_switch.cpp
runtime/src/platform/input_switch.cpp runtime/src/threads.cpp runtime/src/yexp/title_pmcs/pmcs_heaps.cpp
runtime/src/yexp/yexp_exit_switch.cpp runtime/src/yexp/yexp_fresh.h runtime/src/yexp/yexp_route.cpp
runtime/src/yexp/yexp_stats.cpp tools/swhdbase/test_tex_check.cpp""".split()
PMCS_ADDED = """docs/PMCS-HANDHELD.md runtime/src/gfx/deko/latte_components.h runtime/src/gfx/deko/native_snapshot.h
runtime/src/gfx/deko/shaders/detail_fsh.glsl runtime/src/gfx/deko/shaders/diagonal_fsh.glsl
runtime/src/gfx/deko/shaders/phase_fsh.glsl runtime/src/gfx/deko/shaders/softlimit_fsh.glsl runtime/src/hle/exp_fit.h
runtime/src/yexp/title_pmcs/dsp_block.h runtime/src/yexp/title_pmcs/h264_callback_slots.h
runtime/src/yexp/title_pmcs/h264_ffmpeg.h runtime/src/yexp/title_pmcs/lab_frames.cpp
runtime/src/yexp/title_pmcs/lab_frames.h runtime/src/yexp/title_pmcs/movie_assets.h
runtime/src/yexp/title_pmcs/pmcs_h264.cpp runtime/src/yexp/title_pmcs/pmcs_lz.h
tools/swhdbase/pmcs-handheld/check_dsp.cpp tools/swhdbase/pmcs-handheld/check_lz.cpp
tools/swhdbase/pmcs-handheld/check_movie.cpp tools/swhdbase/pmcs-handheld/check_native.cpp
tools/swhdbase/pmcs-handheld/first_visit.py tools/swhdbase/pmcs-handheld/first_visit_extract.cpp
tools/swhdbase/pmcs-handheld/first_visit_pack.py tools/swhdbase/pmcs-handheld/handheld.env.example
tools/swhdbase/pmcs-handheld/lease.cpp tools/swhdbase/pmcs-handheld/mac_to_dksh.py
tools/swhdbase/pmcs-handheld/native720.env.example tools/swhdbase/pmcs-handheld/port_camera.py
tools/swhdbase/pmcs-handheld/port_lighting.py tools/swhdbase/pmcs-handheld/route.txt
tools/swhdbase/pmcs-handheld/test_mac_to_dksh.py tools/swhdbase/pmcs-handheld/test_profiles.py
tools/swhdbase/pmcs-handheld/verify_component.cpp tools/swhdbase/pmcs_lz_hooks.py tools/swhdbase/pmcs_movie_drain.py
tools/swhdbase/pmcs_movie_hooks.py""".split()
# shared1 moved dsp_block.h; shared2 (titles/<t>/ profiles) moved the Color Splash-only files to titles/pmcs/src and the
# generic ones (H.264 decoder, recorder header) into the shared runtime
PMCS_MOVED = {"runtime/src/yexp/title_pmcs/dsp_block.h": "runtime/src/hle/dsp_block.h",
              "runtime/src/yexp/title_pmcs/pmcs_heaps.cpp": "titles/pmcs/src/pmcs_heaps.cpp",
              "runtime/src/yexp/title_pmcs/lab_frames.cpp": "titles/pmcs/src/lab_frames.cpp",
              "runtime/src/yexp/title_pmcs/movie_assets.h": "titles/pmcs/src/movie_assets.h",
              "runtime/src/yexp/title_pmcs/pmcs_lz.h": "titles/pmcs/src/pmcs_lz.h",
              "runtime/src/yexp/title_pmcs/lab_frames.h": "runtime/src/yexp/lab_frames.h",
              "runtime/src/yexp/title_pmcs/h264_callback_slots.h": "runtime/src/hle/h264_callback_slots.h",
              "runtime/src/yexp/title_pmcs/h264_ffmpeg.h": "runtime/src/hle/h264_ffmpeg.h",
              "runtime/src/yexp/title_pmcs/pmcs_h264.cpp": "runtime/src/hle/h264dec.cpp"}
BACKENDS = Path(__file__).resolve().parent.parent / "backends"


@unittest.skipUnless((BACKENDS / "switch-swhd/source-paths.txt").is_file(), "no NativeU backends folder")
class SharedTreeTest(unittest.TestCase):
    def carried(self):
        return {row.split(" ", 1)[1] for row in (BACKENDS / "switch-swhd/source-paths.txt").read_text().splitlines()}

    def test_color_splash_paths_carried(self):
        carried = self.carried()
        self.assertEqual(len(PMCS_PATCHED) + len(PMCS_ADDED), 59)
        missing = [p for p in PMCS_PATCHED + PMCS_ADDED if PMCS_MOVED.get(p, p) not in carried]
        self.assertEqual(missing, [])
        for rel in carried:
            self.assertTrue((BACKENDS / "switch-swhd" / rel).is_file(), rel)

    def test_color_splash_guide_matches_tree(self):
        # Only the relative link to the handheld tools differs between the two guide locations.
        guide = BACKENDS / "switch-pmcs/docs/PMCS-HANDHELD.md"
        source = BACKENDS / "switch-swhd/docs/PMCS-HANDHELD.md"
        path = "tools/swhdbase/pmcs-handheld/"
        self.assertTrue((guide.parent / "../../switch-swhd" / path).is_dir())
        self.assertEqual(guide.read_bytes(), source.read_bytes().replace(
            f"](../{path})".encode(), f"](../../switch-swhd/{path})".encode()))

    def test_shared_host_fixtures(self):
        # The source overlay is byte-for-byte upstream. Check that both fixture fixes still
        # apply and that losing a stub called only by a title trips the headless audio test.
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            scripts = root / "tools/swhdbase"
            scripts.mkdir(parents=True)
            for name in ("test_headless_audio.py", "test_yexp_pack.sh"):
                shutil.copy2(BACKENDS / "switch-swhd/tools/swhdbase" / name, scripts / name)
            patch = BACKENDS / "switch-pmcs/tests/shared-host-tests.patch"
            subprocess.run(["git", "apply", "--whitespace=error", patch], cwd=root, env=ENV, check=True)
            src = root / "runtime/src"
            title = root / "titles/pmcs/src"
            for folder in (src / "scbl", src / "yexp", title):
                folder.mkdir(parents=True)
            (src / "audio_out.h").write_text("float master_volume();\nvoid stats();\n")
            (src / "yexp/shared.cpp").write_text("audio::stats();")
            (title / "lab_frames.cpp").write_text("audio::master_volume();")
            stubs = src / "scbl/stubs.cpp"
            code = "namespace audio {\nvoid stats() {}\nfloat master_volume() { return 1; }\n}  // namespace audio\n"
            stubs.write_text(code)
            cmd = [sys.executable, "-I", "-B", scripts / "test_headless_audio.py"]
            subprocess.run(cmd, cwd=root, env=ENV, check=True, capture_output=True)
            for stub in ("void stats() {}", "float master_volume() { return 1; }"):
                stubs.write_text(code.replace(stub, ""))
                self.assertNotEqual(subprocess.run(cmd, cwd=root, env=ENV, capture_output=True).returncode, 0)
            subprocess.run(["git", "apply", "-R", patch], cwd=root, env=ENV, check=True)
            for path in scripts.iterdir():
                self.assertEqual(path.read_bytes(), (BACKENDS / "switch-swhd/tools/swhdbase" / path.name).read_bytes())

    def test_one_pinned_tree(self):
        text = (BACKENDS / "switch-pmcs/prepare.py").read_text()
        # the only patch prepare.py applies is an optional variant layer, on top of the verified shared tree
        self.assertEqual(text.count("runtime.patch\")"), text.count('layer / "runtime.patch")'))
        self.assertIn('SHARED_TREE = "', text)
        self.assertFalse((BACKENDS / "switch-pmcs/runtime.patch").exists())

    def test_variant_layers_fit_the_shared_tree(self):
        # Kavsta's player / clock-test layers: the lab variant is the shared tree, every layer patches paths of the
        # shared layout (not the pre-shared2 title_pmcs folder) and adds only files the shared tree does not carry
        import importlib.util
        spec = importlib.util.spec_from_file_location("prepare_v", BACKENDS / "switch-pmcs/prepare.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertEqual(mod.VARIANT_TREES["lab"], mod.SHARED_TREE)
        carried = {row.split(" ", 1)[1] for row in (BACKENDS / "switch-swhd/source-paths.txt").read_text().splitlines()}
        moved = set(PMCS_MOVED)
        for name in mod.VARIANT_TREES:
            if name == "lab":
                continue
            layer = BACKENDS / "switch-pmcs/variants" / name
            targets = [l.split(" b/", 1)[1] for l in (layer / "runtime.patch").read_text().splitlines()
                       if l.startswith("diff --git ")]
            self.assertTrue(targets, name)
            self.assertFalse(moved & set(targets), name)
            for rel in (layer / "overlay.txt").read_text().splitlines():
                self.assertNotIn(rel, carried, name)
                self.assertTrue((layer / rel).is_file(), rel)


@unittest.skipUnless((BACKENDS / "switch-pmcs/prepare.py").is_file(), "no NativeU backends folder")
class LocalOverlayTest(unittest.TestCase):
    """prepare.py --local-overlay: a developer's tools outside NativeU, added to an assembled tree, never replacing it"""
    def setUp(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location("prepare_mod", BACKENDS / "switch-pmcs/prepare.py")
        self.prep = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.prep)
        self.tmp = TemporaryDirectory()
        t = Path(self.tmp.name)
        self.ov, self.dest = t / "overlay", t / "tree"
        (self.ov / "tools").mkdir(parents=True)
        (self.ov / "tools/run.sh").write_text("#!/bin/sh\n")
        (self.ov / "tools/note.txt").write_text("n\n")
        (self.ov / "local-paths.txt").write_text("# local\n100755 tools/run.sh\n100644 tools/note.txt\n")
        (self.dest / "tools").mkdir(parents=True)
        (self.dest / "tools/kept.py").write_text("k\n")

    def tearDown(self):
        self.tmp.cleanup()

    def test_adds_with_modes(self):
        self.assertEqual(self.prep.apply_local_overlay(self.dest, self.ov), ["tools/run.sh", "tools/note.txt"])
        self.assertEqual((self.dest / "tools/run.sh").stat().st_mode & 0o777, 0o755)
        self.assertEqual((self.dest / "tools/note.txt").read_text(), "n\n")
        self.assertEqual((self.dest / "tools/kept.py").read_text(), "k\n")

    def test_never_replaces_the_tree(self):
        (self.ov / "tools/kept.py").write_text("evil\n")
        (self.ov / "local-paths.txt").write_text("100644 tools/kept.py\n")
        with self.assertRaises(ValueError):
            self.prep.apply_local_overlay(self.dest, self.ov)
        self.assertEqual((self.dest / "tools/kept.py").read_text(), "k\n")

    def test_unsafe_path_refused(self):
        (self.ov / "local-paths.txt").write_text("100644 ../escape.txt\n")
        with self.assertRaises(ValueError):
            self.prep.apply_local_overlay(self.dest, self.ov)


if __name__ == "__main__":
    unittest.main()
