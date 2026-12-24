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

    # ---- SRC drift (b1 2026-12-22: a failed apply left SRC half-applied; every later build of every
    # title computed a shard identity of no real tree and was refused "SHARD IDENTITY CHANGED") ----
    def _members(self, ov):
        members, nm = {}, None
        with tarfile.open(ov) as tf:
            for ti in tf:
                d = tf.extractfile(ti).read()
                if ti.name == ".wb/NEW.manifest":
                    nm = wbh.parse_manifest(d.decode())
                elif not ti.name.startswith(".wb/"):
                    members[ti.name] = d
        return members, nm

    def test_failed_apply_rolls_back_bytes_and_mtimes(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        apply_overlay_file(src, self.overlay({}, BASE)[0])
        man = saved_manifest(src)
        hdr = os.path.join(src, "nWiiURuntime/include/runtime/execution_image.h")
        for p in BASE:
            os.utime(os.path.join(src, p), (1000, 1000))
        with open(os.path.join(src, "CMakeLists.txt"), "wb") as fh:   # drift the overlay does not touch -> verify fails
            fh.write(b"edited on the box\n")
        os.utime(os.path.join(src, "CMakeLists.txt"), (1000, 1000))
        new = dict(BASE)
        new["nWiiURuntime/include/runtime/execution_image.h"] = b"// other branch\n"
        new["docs/added.md"] = b"x\n"
        ov, _ = self.overlay(man, new)
        with open(ov, "rb") as fh, self.assertRaises(SystemExit):
            wbh.apply_overlay(src, fh)
        with open(hdr, "rb") as fh:
            self.assertEqual(fh.read(), BASE["nWiiURuntime/include/runtime/execution_image.h"])
        self.assertEqual(int(os.stat(hdr).st_mtime), 1000)
        self.assertFalse(os.path.exists(os.path.join(src, "docs/added.md")))
        self.assertEqual(saved_manifest(src), man)

    def test_genid_reports_src_drift_in_the_shard_closure_only(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        apply_overlay_file(src, self.overlay({}, BASE)[0])
        self.assertEqual(wbh.genid(src)["drift"], [])
        write_tree(src, {"nWiiURuntime/src/gx2_runtime.cpp": b"int drift;\n"})   # not in the closure
        self.assertEqual(wbh.genid(src)["drift"], [])
        hdr = "nWiiURuntime/include/runtime/execution_image.h"
        write_tree(src, {hdr: b"// drifted\n"})
        self.assertEqual(wbh.genid(src)["drift"], [hdr])
        # the same file coming from an overlay is the overlay's content, not drift
        members, nm = self._members(self.overlay({}, BASE)[0])
        self.assertEqual(wbh.genid(src, members, None, nm)["drift"], [])

    def test_full_overlay_repairs_drift_without_new_mtimes(self):
        src = os.path.join(self.td, "s")
        os.makedirs(src)
        apply_overlay_file(src, self.overlay({}, BASE)[0])
        g0 = wbh.genid(src)["genid"]
        mt = os.path.join(src, ".wb", "manifest.tsv")
        os.utime(mt, (2000, 2000))
        for p in BASE:
            os.utime(os.path.join(src, p), (1500, 1500))
        hdr = "nWiiURuntime/include/runtime/execution_image.h"
        write_tree(src, {hdr: b"// left by a failed apply\n"})          # new mtime (now)
        self.assertNotEqual(wbh.genid(src)["genid"], g0)
        ov, st = self.overlay({}, BASE)                                    # --old-manifest EMPTY: full overlay
        self.assertEqual(st["added"], len(BASE))
        members, nm = self._members(ov)
        g = wbh.genid(src, members, None, nm)
        self.assertEqual((g["genid"], g["drift"]), (g0, []))               # identity of the real tree: no refusal
        r = apply_overlay_file(src, ov)
        self.assertEqual((r["repaired"], r["unchanged"]), (1, len(BASE) - 1))
        self.assertEqual(int(os.stat(os.path.join(src, hdr)).st_mtime), 2000)   # recorded time, not now
        self.assertEqual(int(os.stat(os.path.join(src, "CMakeLists.txt")).st_mtime), 1500)  # untouched
        self.assertEqual(wbh.genid(src)["genid"], g0)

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

    def test_prefix_and_title_names(self):
        cfg = os.path.join(self.td, "t.toml")
        with open(cfg, "w") as fh:
            fh.write('title = "x"\ntarget_prefix = "yoshi-eu"\n')
        self.assertEqual(wbh.target_prefix(cfg), "yoshi-eu")
        r = subprocess.run([sys.executable, "-I", HELPER, "prefix", "--config", cfg], capture_output=True, text=True)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "yoshi-eu"))
        with open(cfg, "w") as fh:
            fh.write('target_prefix = "Bad Prefix"\n')
        self.assertRaises(ValueError, wbh.target_prefix, cfg)
        r = subprocess.run([sys.executable, "-I", HELPER, "prefix", "--config", cfg + ".missing"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)
        for good in ("wwhd", "tphd-us", "yoshi-eu-v16"):
            self.assertEqual(subprocess.run([sys.executable, "-I", HELPER, "title", good]).returncode, 0)
        for bad in ("", "Yoshi", "a b", "../x", "-x", "x;rm"):
            self.assertEqual(subprocess.run([sys.executable, "-I", HELPER, "title", bad], capture_output=True).returncode, 2)

    @unittest.skipUnless(shutil.which("shasum"), "publish needs shasum")
    def test_build_mac_register_status_publish_any_title(self):
        # the build-Mac side runs with a fake HOME: data-driven title, prefix from its profile, local sha-named publish
        home = os.path.join(self.td, "home dir")
        tools = os.path.join(self.td, "tools")
        os.makedirs(tools)
        for f in ("wiiu_build.sh", "wiiu_build_helper.py"):
            shutil.copy(os.path.join(ROOT, "tools", f), os.path.join(tools, f))
        wb = os.path.join(home, "wb")
        write_tree(os.path.join(wb, "src"), {"configs/newgame-eu-v3.toml": b'target_prefix = "newgame"\n'})
        rpx = os.path.join(self.td, "game", "code", "x.rpx")
        os.makedirs(os.path.dirname(rpx))
        with open(rpx, "wb") as fh:
            fh.write(b"not a real rpx")
        env = dict(os.environ, HOME=home, WB_ROOT="wb", WB_BIN="bin")

        def r(*a):
            return subprocess.run(["bash", os.path.join(tools, "wiiu_build.sh"), "__r", *a], capture_output=True, text=True, env=env, timeout=30)
        self.assertEqual(r("register", "Bad", "", "", "", "").returncode, 2)
        self.assertNotEqual(r("register", "newgame", "configs/newgame-eu-v3.toml", rpx + ".missing", "", "").returncode, 0)
        out = r("register", "newgame", "configs/newgame-eu-v3.toml", rpx, "--chain-blocks --lean-guard", "NWIIU_NATIVE_REGIONS=1")
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn("prefix=newgame", out.stdout)
        st = r("status")
        self.assertIn("[newgame] config=configs/newgame-eu-v3.toml prefix=newgame", st.stdout)
        self.assertIn("rpx=" + rpx, st.stdout)
        self.assertIn("export=%s/export/newgame (missing)" % wb, st.stdout)
        # re-register keeps the other keys, the conf stays one line per key
        self.assertEqual(r("register", "newgame", "", "", "--chain-blocks", "").returncode, 0)
        with open(os.path.join(wb, "state", "newgame.conf")) as fh:
            conf = fh.read()
        self.assertEqual(sorted(l.split("=")[0] for l in conf.splitlines()), ["CONFIG", "GENENV", "GENOPTS", "RPX"])
        self.assertIn("GENOPTS=--chain-blocks\n", conf)
        # publish: nothing built yet -> refused; then a recorded stripped binary is cloned as TITLE-native-SHA8
        self.assertNotEqual(r("publish", "newgame").returncode, 0)
        exe = os.path.join(wb, "build", "newgame", "newgame $version-native")
        os.makedirs(os.path.dirname(exe))
        with open(exe, "wb") as fh:
            fh.write(b"binary")
        sha = subprocess.run(["shasum", "-a", "256", exe], capture_output=True, text=True).stdout.split()[0]
        with open(os.path.join(wb, "state", "newgame.last"), "w") as fh:
            fh.write("EXE=%s\nSHA256=%s\n" % (exe, sha))
        p = r("publish", "newgame")
        self.assertEqual(p.returncode, 0, p.stderr)
        pub = os.path.join(home, "bin", "newgame-native-" + sha[:8])
        with open(pub, "rb") as fh:
            self.assertEqual(fh.read(), b"binary")
        self.assertTrue(os.access(pub, os.X_OK))
        self.assertIn("already published", r("publish", "newgame").stdout)
        with open(pub, "wb") as fh:
            fh.write(b"changed after publish")
        self.assertEqual(r("publish", "newgame").returncode, 3)
        os.remove(pub)
        self.assertEqual(r("publish", "newgame").returncode, 3)
        with open(pub, "wb") as fh:
            fh.write(b"unverified")
        # a binary that changed after the build is refused (no .verified written)
        os.remove(pub + ".verified")
        os.remove(pub)
        with open(exe, "wb") as fh:
            fh.write(b"tampered")
        self.assertEqual(r("publish", "newgame").returncode, 3)
        self.assertFalse(os.path.exists(pub + ".verified"))

    @unittest.skipUnless(shutil.which("zstd") and shutil.which("shasum"),
                         "dry-run integration needs zstd and shasum")
    @unittest.skipUnless(subprocess.run(["git", "-C", ROOT, "rev-parse", "--git-dir"], capture_output=True).returncode == 0,
                         "dry-run integration builds a git ref (source tree is not a git checkout, e.g. a builder overlay tree)")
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
                ["bash", script, "build", "newgame-eu", "--repo", ROOT,
                 "--old-manifest", old_manifest, "--dry-run"],
                capture_output=True, text=True, env=env, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("dry-run: stop before upload", result.stdout)


if __name__ == "__main__":
    unittest.main()
