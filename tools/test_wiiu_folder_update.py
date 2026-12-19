"""Extracted Wii U layer tests with synthetic inputs only."""
from pathlib import Path
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from io import StringIO
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_build as builder
import wiiu_folder_update
from wiiu_region import read_metadata
from wiiu_folder_update import select_update


class FolderUpdateTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.work = Path(work.name)
        self.cache = self.work / "output"
        self.base = self.layer("base", "0005000012345678", 16)
        self.patch = self.layer("patch", "0005000e12345678", 288)
        self.rpx = self.base / "code/Test.rpx"
        (self.base / "content/fallback").write_text("base")
        (self.patch / "content/new").write_text("new")

    def layer(self, name, title, version, rpx_bytes=None):
        root = self.work / name
        for folder in ("code", "content", "meta"):
            (root / folder).mkdir(parents=True)
        if rpx_bytes is None:
            rpx_bytes = b"\x7fELF" + name.encode()
        (root / "code/Test.rpx").write_bytes(rpx_bytes)
        (root / "code/app.xml").write_text(
            f"<app><version>16</version><title_id>{title}</title_id>"
            f"<title_version>{version:04X}</title_version></app>")
        (root / "meta/meta.xml").write_text(
            f"<menu><title_id>00050000{title[8:]}</title_id>"
            f"<title_version>{version}</title_version></menu>")
        (root / "content/common").write_text(name)
        return root

    def test_newest_and_isolated_snapshots(self):
        older = self.layer("old", "0005000e12345678", 32)
        (older / "content/not-in-current").touch()
        view = select_update(self.rpx, [self.patch, older])
        output = view.stage(self.cache)
        self.assertEqual(view.version, 288)
        self.assertEqual(output.read_bytes(), b"\x7fELFpatch")
        self.assertFalse(output.samefile(self.patch / "code/Test.rpx"))
        self.assertEqual(builder.rpx_identity(output, builder.sha256(output))[0],
                         builder.rpx_identity(self.rpx, builder.sha256(self.rpx))[0])
        content = output.parent.parent / "content"
        self.assertEqual({p.name:p.read_text() for p in content.iterdir()},
                         {"fallback":"base", "new":"new", "common":"patch"})
        self.assertEqual(output, view.stage(self.cache))
        (self.patch / "content/common").write_text("other")
        newer = select_update(self.rpx, [self.patch]).stage(self.cache)
        self.assertNotEqual(output, newer)
        self.assertEqual((content / "common").read_text(), "patch")
        self.assertEqual((self.base / "content/common").read_text(), "base")
        newer.write_text("corrupt")
        with self.assertRaisesRegex(ValueError, "Modified"):
            select_update(self.rpx, [self.patch]).stage(self.cache)

    def test_content_only_and_read_only_inspection(self):
        (self.patch / "code/Test.rpx").unlink()
        self.assertEqual(select_update(self.rpx, [self.patch]).executable, self.rpx)
        with patch.object(builder, "BUILD", self.cache), patch.object(
                sys, "argv", ["builder", str(self.base), "--update", str(self.patch), "--inspect"]):
            builder.main()
        self.assertFalse(self.cache.exists())

    def test_content_only_retains_effective_release_after_staging(self):
        (self.patch / "code/Test.rpx").unlink()
        for root in (self.base, self.patch):
            menu = root / "meta/meta.xml"
            menu.write_text(menu.read_text().replace(
                "</menu>", "<product_code>WUP-P-ABCE</product_code><region>2</region></menu>"))
        view = select_update(self.rpx, [self.patch])
        output = view.stage(self.cache)
        self.assertEqual(output.read_bytes(), self.rpx.read_bytes())
        self.assertEqual(view.metadata.base_version, 16)
        self.assertEqual(view.metadata.version, 288)
        # The merged directory carries the update's menu and app XML. Its
        # original base version is available only on the original selection.
        effective = read_metadata(output.parent.parent, strict=True)
        self.assertEqual(effective.title_id, view.metadata.title_id)
        self.assertEqual(effective.version, view.metadata.version)
        self.assertEqual(effective.region_mask, view.metadata.region_mask)
        self.assertEqual(effective.product_code, view.metadata.product_code)
        self.assertEqual(builder.rpx_identity(output, builder.sha256(output))[0],
                         "title-" + view.metadata.title_id)
        self.assertEqual(read_metadata(self.base, strict=True).version, 16)

    def test_inspect_does_not_treat_update_as_standalone_title(self):
        with patch.object(builder, "rpx_metadata", side_effect=AssertionError("bare patch")), \
             patch.object(sys, "argv", ["builder", str(self.base), "--update", str(self.patch), "--inspect"]):
            builder.main()

    def test_region_aware_overlay(self):
        menu = self.base / "meta/meta.xml"
        patch = self.patch / "meta/meta.xml"
        base_xml = menu.read_text()
        patch_xml = patch.read_text()
        product = "<product_code>WUP-P-TEST</product_code>"
        menu.write_text(base_xml.replace("</menu>", product + "<region>00000006</region></menu>"))
        # Updates often provide only one of these metadata fields.
        patch.write_text(patch_xml.replace("</menu>", "<region>2</region></menu>"))
        view = select_update(self.rpx, [self.patch])
        self.assertEqual(view.metadata.title_id, view.title)
        self.assertEqual(view.metadata.base_version, 16)
        self.assertEqual(view.metadata.version, 288)
        self.assertEqual(view.metadata.product_code, "WUP-P-TEST")
        self.assertEqual(view.metadata.region_mask, 2)
        for field in ("<region>1</region>", "<product_code>WUP-P-FAKE</product_code>"):
            patch.write_text(patch_xml.replace("</menu>", field + "</menu>"))
            with self.assertRaisesRegex(ValueError, "region mask|product code"):
                select_update(self.rpx, [self.patch])

    def test_foreign_duplicate_older_or_incomplete(self):
        foreign = self.layer("foreign", "0005000e12340000", 32)
        older = self.layer("older", "0005000e12345678", 15)
        equal = self.layer("equal", "0005000e12345678", 16)
        for updates in ([foreign], [self.patch, self.patch], [older], [self.base], []):
            with self.assertRaises(ValueError):
                select_update(self.rpx, updates)
        self.assertEqual(select_update(self.rpx, [equal]).version, 16)
        (self.patch / "code/app.xml").unlink()
        with self.assertRaises(ValueError):
            select_update(self.rpx, [self.patch])
        (self.patch / "code/app.xml").write_text(
            "<app><title_id>0005000E12345678</title_id></app>"
        )
        with self.assertRaisesRegex(ValueError, "missing title_version"):
            select_update(self.rpx, [self.patch])

    def test_reject_links_and_collisions(self):
        link = self.patch / "content/linked"
        link.symlink_to(self.rpx)
        with self.assertRaisesRegex(ValueError, "Symlink"):
            select_update(self.rpx, [self.patch])
        link.unlink()
        app = self.patch / "code/app.xml"
        app_bytes = app.read_bytes()
        app.unlink()
        app.symlink_to(self.base / "code/app.xml")
        with self.assertRaisesRegex(ValueError, "linked Wii U metadata"):
            select_update(self.rpx, [self.patch])
        app.unlink()
        app.write_bytes(app_bytes)
        executable_link = self.base / "code/linked.rpx"
        executable_link.symlink_to(self.rpx)
        with self.assertRaisesRegex(ValueError, "regular RPX"):
            select_update(executable_link, [self.patch])
        executable_link.unlink()
        (self.patch / "content/FALLBACK").touch()
        with self.assertRaisesRegex(ValueError, "collision"):
            select_update(self.rpx, [self.patch])

    def test_file_directory_collisions_are_rejected(self):
        (self.base / "content/replace-dir/child").parent.mkdir()
        (self.base / "content/replace-dir/child").write_text("base child")
        (self.patch / "content/replace-dir").write_text("update file")
        (self.base / "content/replace-file").write_text("base file")
        (self.patch / "content/replace-file/child").parent.mkdir()
        (self.patch / "content/replace-file/child").write_text("update child")

        with self.assertRaisesRegex(ValueError, "File/directory collision"):
            select_update(self.rpx, [self.patch])

    def test_inspect_uses_base_tphd_rpx_when_update_has_no_rpx(self):
        title = "000500001019e500"
        base = self.layer("tphd-base", title, 16)
        update = self.layer("tphd-update", "0005000e1019e500", 81)
        (update / "code/Test.rpx").unlink()
        digest = builder.profile_target(builder.TPHD_US)["sha256"]
        output = StringIO()
        with patch.object(builder, "sha256", return_value=digest), \
             patch.object(builder, "BUILD", self.cache), \
             patch.object(sys, "argv", [
                 "native_build.py", str(base / "code/Test.rpx"),
                 "--update", str(update), "--inspect",
             ]), redirect_stdout(output):
            builder.main()
        self.assertIn(builder.TPHD_US.name, output.getvalue())
        self.assertFalse((self.cache / "updates").exists())

    def test_source_tree_changes_after_selection_are_rejected(self):
        view = select_update(self.rpx, [self.patch])
        (self.base / "content/new-after-selection").write_text("new")
        with self.assertRaisesRegex(ValueError, "changed after update selection"):
            view.stage(self.cache)

    def test_plain_copy_fallback_and_input_symlinks(self):
        view = select_update(self.rpx, [self.patch])
        with patch.object(wiiu_folder_update, "_clonefile", return_value=False):
            output = view.stage(self.cache)
        self.assertEqual(output.read_bytes(), b"\x7fELFpatch")

        alias = self.work / "patch-link"
        alias.symlink_to(self.patch, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, "symlink"):
            select_update(self.rpx, [alias])


if __name__ == "__main__":
    unittest.main()
