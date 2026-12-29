"""Synthetic Git repositories only: switch_swhd_sync.py replay / check / pins."""
import os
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
        self.assertEqual(p["YOSHI_TREE"], run(self.src, "rev-parse", f"{self.first}^{{tree}}"))
        self.assertEqual(p["BASE_TREE"], run(self.src, "rev-parse", f"{self.base}^{{tree}}"))


if __name__ == "__main__":
    unittest.main()
