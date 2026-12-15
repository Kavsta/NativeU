#!/usr/bin/env python3
"""Synthetic regressions for WUA title-layer metadata and packing."""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import textwrap
import unittest
import shlex


TOOLS = Path(__file__).resolve().parent
PACKER = TOOLS / "wiiu_pack_wua.sh"
spec = importlib.util.spec_from_file_location("wiiu_title_layer", TOOLS / "wiiu_title_layer.py")
title_layer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(title_layer)


FAKE_TOOL = textwrap.dedent(
    """\
    import hashlib
    import pathlib
    import sys
    import tarfile

    mode, *args = sys.argv[1:]
    if mode == "pack":
        source, output = args
        with tarfile.open(output, "w") as archive:
            archive.add(source, arcname=".", recursive=True)
    elif mode == "verify":
        with tarfile.open(args[0], "r:") as archive:
            archive.getmembers()
    elif mode == "sha256":
        archive_path, title = args
        with tarfile.open(archive_path, "r:") as archive:
            files = [(m, m.name.removeprefix("./")) for m in archive.getmembers()]
            members = [(m, name) for m, name in files
                       if m.isfile() and name.startswith(title + "/")]
            for member, name in sorted(members, key=lambda pair: pair[1][len(title) + 1:].encode()):
                rel = name[len(title) + 1:]
                data = archive.extractfile(member).read()
                print(f"{hashlib.sha256(data).hexdigest()}  ./{rel}")
    else:
        raise SystemExit(f"unknown fake tool mode: {mode}")
    """
)


def write_title(folder: Path, title_id: str, meta_id: str, meta_version: int,
                app_version: str | None = None, *, app: bool = True) -> None:
    (folder / "code").mkdir(parents=True)
    (folder / "content").mkdir()
    (folder / "meta").mkdir()
    (folder / "code" / "game.rpx").write_bytes(b"synthetic rpx")
    (folder / "content" / "asset.bin").write_bytes(b"synthetic content")
    (folder / "meta" / "meta.xml").write_text(
        f"<menu><title_id>{meta_id}</title_id>"
        f"<title_version>{meta_version}</title_version></menu>"
    )
    if app:
        version = f"<title_version>{app_version}</title_version>" if app_version else ""
        # The schema's <version> is deliberately unrelated to title version.
        (folder / "code" / "app.xml").write_text(
            f"<app><version>9999</version><title_id>{title_id}</title_id>"
            f"{version}</app>"
        )


class WuaPackTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="wua-layer-test-")
        self.root = Path(self.temp.name)
        self.fake_py = self.root / "fake_tool.py"
        self.fake_py.write_text(FAKE_TOOL)
        self.zarchive = self.root / "zarchive"
        self.reader = self.root / "nwiiu_wua"
        for path, mode in ((self.zarchive, "pack"), (self.reader, "")):
            command = " ".join(map(shlex.quote, (sys.executable, str(self.fake_py))))
            if mode:
                command += " " + shlex.quote(mode)
            path.write_text(f"#!/bin/sh\nexec {command} \"$@\"\n")
            path.chmod(0o755)

    def tearDown(self):
        self.temp.cleanup()

    def run_packer(self, output: Path, *folders: Path):
        return subprocess.run(
            [str(PACKER), "--zarchive", str(self.zarchive), "--wua-tool", str(self.reader),
             "--min-free-gb", "0", str(output), *(str(f) for f in folders)],
            cwd=self.root, text=True, capture_output=True, check=False,
        )

    def archive_names(self, path: Path):
        with tarfile.open(path, "r:") as archive:
            names = set()
            for member in archive.getmembers():
                rel = member.name.removeprefix("./").removesuffix("/")
                if rel and rel != ".":
                    names.add(rel.split("/", 1)[0])
            return names

    def test_update_uses_app_id_and_matches_hex_version(self):
        base = self.root / "base"
        update = self.root / "update"
        write_title(base, "000500001234ABCD", "000500001234ABCD", 16, "0010")
        write_title(update, "0005000E1234ABCD", "000500001234ABCD", 288, "0120")

        self.assertEqual(title_layer.read_layer(update), ("0005000e1234abcd", 288))
        output = self.root / "composed.wua"
        result = self.run_packer(output, base, update)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("title 000500001234abcd_v16", result.stdout)
        self.assertIn("title 0005000e1234abcd_v288", result.stdout)
        self.assertEqual(self.archive_names(output),
                         {"000500001234abcd_v16", "0005000e1234abcd_v288"})

    def test_meta_only_wua_folder_stays_compatible(self):
        legacy = self.root / "meta-only"
        write_title(legacy, "000500001234ABCD", "000500001234ABCD", 7, app=False)

        self.assertEqual(title_layer.read_layer(legacy), ("000500001234abcd", 7))
        output = self.root / "legacy.wua"
        result = self.run_packer(output, legacy)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.archive_names(output), {"000500001234abcd_v7"})

    def test_multiple_versions_have_distinct_archive_names(self):
        older = self.root / "v16"
        newer = self.root / "v17"
        write_title(older, "000500001234ABCD", "000500001234ABCD", 16, "0010")
        write_title(newer, "000500001234ABCD", "000500001234ABCD", 17, "0011")

        output = self.root / "versions.wua"
        result = self.run_packer(output, older, newer)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.archive_names(output), {
            "000500001234abcd_v16", "000500001234abcd_v17",
        })

    def test_unrelated_ids_are_rejected(self):
        folder = self.root / "mismatch"
        write_title(folder, "0005000E87654321", "000500001234ABCD", 288, "0120")
        with self.assertRaisesRegex(ValueError, "title_id mismatch"):
            title_layer.read_layer(folder)
        result = self.run_packer(self.root / "bad.wua", folder)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root / "bad.wua").exists())

    def test_hex_and_decimal_title_versions_must_agree(self):
        folder = self.root / "version-mismatch"
        write_title(folder, "0005000E1234ABCD", "000500001234ABCD", 288, "0121")
        with self.assertRaisesRegex(ValueError, "title_version mismatch"):
            title_layer.read_layer(folder)
        result = self.run_packer(self.root / "bad-version.wua", folder)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root / "bad-version.wua").exists())


if __name__ == "__main__":
    unittest.main()
