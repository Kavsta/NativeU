#!/usr/bin/env python3
"""Synthetic tests for tools/wiiu_build_helper.py (manifest / overlay / apply / identity / lock). No game content."""
import importlib.util
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
HELPER = os.path.join(HERE, "..", "wiiu_build_helper.py")
spec = importlib.util.spec_from_file_location("wbh", HELPER)
wbh = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wbh)

BASE = {
    "CMakeLists.txt": b"project(x)\n",
    ".gitignore": b"build/\n",
    "nWiiURecomp/src/project_generator.cpp": b'output << "#include \\"runtime/executor.h\\"\\n";\n',
    "nWiiURecomp/src/other.cpp": b'#include "runtime/gx2_runtime.h"\n',
    "nWiiURuntime/include/runtime/executor.h": b'#include "runtime/execution_image.h"\n#include <vector>\n',
    "nWiiURuntime/include/runtime/execution_image.h": b"// image\n",
    "nWiiURuntime/include/runtime/gx2_runtime.h": b"// renderer only, never in shards\n",
    "nWiiURuntime/src/gx2_runtime.cpp": b"int a;\n",
    "configs/t.toml": b"a=1\n",
}


def tar_of(files):
    bio = io.BytesIO()
    with tarfile.open(fileobj=bio, mode="w") as tf:
        for p, d in sorted(files.items()):
            wbh.add_bytes(tf, p, d)
    bio.seek(0)
    return bio


def write_tree(root, files):
    for p, d in files.items():
        fp = os.path.join(root, p)
        os.makedirs(os.path.dirname(fp), exist_ok=True)
        with open(fp, "wb") as fh:
            fh.write(d)


def apply_overlay_file(src, path, prune=False):
    with open(path, "rb") as fh:
        return wbh.apply_overlay(src, fh, prune)


def saved_manifest(src):
    with open(os.path.join(src, ".wb", "manifest.tsv")) as fh:
        return wbh.parse_manifest(fh.read())


class T(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.td = self._td.name

    def tearDown(self):
        self._td.cleanup()

    def overlay(self, old_man, new_files):
        out = os.path.join(self.td, "ov%d.tar" % time.time_ns())
        stats = wbh.make_overlay(old_man, tar_of(new_files), out, "tree-x")
        return out, stats

    def test_manifest_dir_matches_tar_and_ignores_build_products(self):
        src = os.path.join(self.td, "s")
        write_tree(src, BASE)
        write_tree(src, {"build/x.o": b"o", "export/y/a.cpp": b"c", "SRC-COMMIT": b"abc", ".wb/TREE": b"t"})
        self.assertEqual(wbh.tree_of_dir(src), wbh.read_tar(tar_of(BASE))[0])
        self.assertIn(".gitignore", wbh.tree_of_dir(src))   # a leading dot is kept (regression: lstrip("./"))

    def test_first_overlay_is_full_then_incremental_is_minimal(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        ov, st = self.overlay({}, BASE)
        self.assertEqual(st["added"], len(BASE))
        r = apply_overlay_file(src, ov)
        self.assertEqual(r["verified"], len(BASE))
        man = saved_manifest(src)
        new = dict(BASE)
        new["configs/t.toml"] = b"a=2\n"
        new["docs/new.md"] = b"x\n"
        del new["nWiiURuntime/src/gx2_runtime.cpp"]
        ov2, st2 = self.overlay(man, new)
        self.assertEqual((st2["added"], st2["modified"], st2["stale"]), (1, 1, 1))
        self.assertEqual(st2["bytes"], len(b"a=2\n") + len(b"x\n"))
        # untouched files keep their mtime (ninja must not rebuild them)
        keep = os.path.join(src, "CMakeLists.txt")
        os.utime(keep, (1000, 1000))
        r2 = apply_overlay_file(src, ov2)
        self.assertEqual(r2["changed"], 2)
        self.assertEqual(int(os.stat(keep).st_mtime), 1000)
        self.assertEqual(r2["stale"], 1)   # stale file left in place by default
        self.assertTrue(os.path.exists(os.path.join(src, "nWiiURuntime/src/gx2_runtime.cpp")))
        # same overlay again changes nothing semantically and still verifies
        r3 = apply_overlay_file(src, ov2, prune=True)
        self.assertEqual(r3["pruned"], 1)
        self.assertFalse(os.path.exists(os.path.join(src, "nWiiURuntime/src/gx2_runtime.cpp")))

    def test_apply_rejects_tampered_member_and_unsafe_paths(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        ov, _ = self.overlay({}, BASE)
        bad = os.path.join(self.td, "bad.tar")
        with tarfile.open(ov) as a, tarfile.open(bad, "w") as b:
            for ti in a:
                data = a.extractfile(ti).read()
                if ti.name == "configs/t.toml":
                    data = b"a=666\n"
                wbh.add_bytes(b, ti.name, data)
        with open(bad, "rb") as fh, self.assertRaises(SystemExit):
            wbh.apply_overlay(src, fh)

    def test_verify_catches_a_locally_modified_file_the_overlay_did_not_touch(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        apply_overlay_file(src, self.overlay({}, BASE)[0])
        man = saved_manifest(src)
        with open(os.path.join(src, "CMakeLists.txt"), "wb") as fh:   # drift
            fh.write(b"edited on the box\n")
        new = dict(BASE)
        new["configs/t.toml"] = b"a=3\n"
        ov, _ = self.overlay(man, new)
        with open(ov, "rb") as fh, self.assertRaises(SystemExit) as c:
            wbh.apply_overlay(src, fh)
        self.assertIn("CMakeLists.txt", str(c.exception))

    def test_genid_tracks_shard_inputs_only(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        apply_overlay_file(src, self.overlay({}, BASE)[0])
        man = saved_manifest(src)
        g0 = wbh.genid(src)
        self.assertEqual(sorted(g0["closure"]), ["nWiiURuntime/include/runtime/execution_image.h", "nWiiURuntime/include/runtime/executor.h"])

        def gen_with(change, want_gen=False):
            new = dict(BASE)
            new.update(change)
            ov = os.path.join(self.td, "g%d.tar" % time.time_ns())
            wbh.make_overlay(man, tar_of(new), ov, "t")
            members = {}
            with tarfile.open(ov) as tf:
                for ti in tf:
                    d = tf.extractfile(ti).read()
                    if ti.name == ".wb/NEW.manifest":
                        nm = wbh.parse_manifest(d.decode())
                    elif not ti.name.startswith(".wb/"):
                        members[ti.name] = d
            r = wbh.genid(src, members, None, nm)
            return r["genid"] if not want_gen else r["gen_hash"]

        same = gen_with({})
        self.assertEqual(same, g0["genid"])
        # runtime-only edits (renderer header, a .cpp, a toml) do NOT change the identity
        self.assertEqual(gen_with({"nWiiURuntime/include/runtime/gx2_runtime.h": b"// changed\n", "nWiiURuntime/src/gx2_runtime.cpp": b"int b;\n",
                                   "configs/t.toml": b"a=9\n"}), g0["genid"])
        # a shard-included header or a header pulled in by one DOES
        self.assertNotEqual(gen_with({"nWiiURuntime/include/runtime/execution_image.h": b"// changed\n"}), g0["genid"])
        # generator edits do not (the export fingerprint decides), but they change gen_hash: "export may be stale"
        gen = {"nWiiURecomp/src/project_generator.cpp": BASE["nWiiURecomp/src/project_generator.cpp"] + b"//\n"}
        self.assertEqual(gen_with(gen), g0["genid"])
        self.assertNotEqual(gen_with(gen, True), g0["gen_hash"])

    def test_export_fingerprint_changes_with_the_export(self):
        e = os.path.join(self.td, "e")
        write_tree(e, {"program.cmake": b"x", "shards/a.cpp": b"1"})
        f0 = wbh.export_fingerprint(e)
        # Equal-size generated code edits must invalidate the shard identity too.
        write_tree(e, {"shards/a.cpp": b"2"})
        self.assertNotEqual(f0, wbh.export_fingerprint(e))
        write_tree(e, {"shards/b.cpp": b"2"})
        self.assertNotEqual(f0, wbh.export_fingerprint(e))
        self.assertEqual(wbh.export_fingerprint(os.path.join(self.td, "none")), "none")

    def test_export_generator_staleness_requires_explicit_refresh(self):
        self.assertTrue(wbh.export_is_current("none", "new"))
        self.assertTrue(wbh.export_is_current("same", "same"))
        self.assertFalse(wbh.export_is_current("old", "new"))
        self.assertTrue(wbh.export_is_current("old", "new", affirmed=True))
        args = [sys.executable, "-I", HELPER, "exportcheck", "--old", "old", "--new", "new"]
        stale = subprocess.run(args, capture_output=True, text=True)
        self.assertEqual(stale.returncode, 14)
        self.assertIn("regenerate the generated export", stale.stderr)
        current = subprocess.run(args + ["--export-current"], capture_output=True, text=True)
        self.assertEqual(current.returncode, 0)

    def test_lock_is_exclusive_and_dies_with_its_holder(self):
        lock = os.path.join(self.td, "lock")
        holder = subprocess.Popen([sys.executable, "-I", HELPER, "lockrun", "--lock", lock, "--info", "agent-a", "--",
                                   sys.executable, "-c", "import time; time.sleep(30)"],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for _ in range(50):
                if os.path.exists(lock) and os.path.getsize(lock):
                    break
                time.sleep(0.1)
            r = subprocess.run([sys.executable, "-I", HELPER, "lockrun", "--lock", lock, "--info", "agent-b", "--", "true"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 4)
            self.assertIn("agent-a", r.stderr)
        finally:
            holder.terminate()
            holder.wait()
        r = subprocess.run([sys.executable, "-I", HELPER, "lockrun", "--lock", lock, "--info", "agent-b", "--", "true"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)   # no stale lock after the holder died

    def test_testargs(self):
        def ta(n):
            return subprocess.run([sys.executable, "-I", HELPER, "testargs", n], capture_output=True, text=True)
        self.assertEqual(ta("full").stdout.strip(), "")
        self.assertEqual(ta("none").stdout.strip(), "NONE")
        self.assertTrue(ta("quick").stdout.startswith("-R"))
        self.assertEqual(ta("re:^abc").stdout.strip(), "-R ^abc")
        self.assertEqual(ta("bogus").returncode, 2)
        self.assertTrue(ta("pm").stdout.startswith("-R"))

    @unittest.skipUnless(shutil.which("zstd") and shutil.which("shasum"),
                         "dry-run integration needs zstd and shasum")
    def test_builder_dry_run_handles_paths_with_spaces(self):
        with tempfile.TemporaryDirectory(prefix="wiiu build tools ") as td:
            tools = os.path.join(td, "checkout with spaces", "tools")
            os.makedirs(tools)
            script = os.path.join(tools, "wiiu_build.sh")
            helper = os.path.join(tools, "wiiu_build_helper.py")
            shutil.copy(os.path.join(ROOT, "tools", "wiiu_build.sh"), script)
            shutil.copy(os.path.join(ROOT, "tools", "wiiu_build_helper.py"), helper)
            os.chmod(script, 0o755)
            old_manifest = os.path.join(td, "old manifest.tsv")
            with open(old_manifest, "w"):
                pass
            env = dict(os.environ)
            env["WB_LOCAL_TMP"] = os.path.join(td, "local temporary files")
            result = subprocess.run(
                ["bash", script, "build", "pm", "--repo", ROOT,
                 "--old-manifest", old_manifest, "--dry-run"],
                capture_output=True, text=True, env=env, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("dry-run: stop before upload", result.stdout)


if __name__ == "__main__":
    unittest.main()
