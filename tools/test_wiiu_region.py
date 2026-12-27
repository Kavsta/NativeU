"""Exercise regional routing against synthetic metadata and shipped profiles."""
from pathlib import Path
import sys
import tempfile
import tomllib
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from wiiu_region import (CONFIGS, DR_LUIGI_US, GENERIC, Metadata, merge_metadata,
                         read_metadata, resolve)


def digest(name):
    return tomllib.loads((CONFIGS / name).read_text())["target"]["sha256"]


class MetadataTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.menu = self.root / "meta/meta.xml"
        self.app = self.root / "code/app.xml"
        self.menu.parent.mkdir()
        self.app.parent.mkdir()

    def test_optional_fields_and_strict_mode(self):
        self.assertEqual(read_metadata(self.root), Metadata())
        self.menu.write_text("<menu>")
        self.assertEqual(read_metadata(self.root), Metadata())
        with self.assertRaises(ValueError):
            read_metadata(self.root, strict=True)
        self.menu.unlink()
        self.app.write_text("<app><title_id>000500001234ABCD</title_id>"
                            "<title_version>0010</title_version></app>")
        self.assertEqual(read_metadata(self.root, strict=True),
                         Metadata("000500001234abcd", 16, base_version=16))

    def test_menu_base_and_update_app(self):
        self.menu.write_text("<menu><title_id>0005000010176900</title_id>"
                             "<title_version>288</title_version>"
                             "<product_code>WUP-P-AGME</product_code>"
                             "<region>00000002</region></menu>")
        self.app.write_text("<app><title_id>0005000E10176900</title_id>"
                            "<title_version>0120</title_version></app>")
        self.assertEqual(read_metadata(self.root),
                         Metadata("0005000010176900", 288, "WUP-P-AGME", 2))

    def test_conflicting_fields(self):
        for key, a, b in (("title_id", "000500001234abcd", "000500001234abce"),
                          ("title_version", "16", "11"),
                          ("product_code", "WUP-P-TEST", "WUP-P-FAKE"),
                          ("region", "00000004", "00000002")):
            with self.subTest(key=key):
                self.menu.write_text(f"<menu><{key}>{a}</{key}></menu>")
                self.app.write_text(f"<app><{key}>{b}</{key}></app>")
                with self.assertRaisesRegex(ValueError, "mismatch"):
                    read_metadata(self.root)

    def test_invalid_or_duplicate(self):
        for item in ("<region>4</region><region>2</region>", "<region>xyz</region>",
                     "<region>100000000</region>", "<product_code>bad/value</product_code>",
                     "<title_version>0x10</title_version>", "<title_id>ABCD</title_id>"):
            with self.subTest(item=item):
                self.menu.write_text(f"<menu>{item}</menu>")
                with self.assertRaises(ValueError):
                    read_metadata(self.root)

    def test_matching_update_product_namespace(self):
        base = Metadata("000500001234abcd", 16, "WUP-P-ABCE", 2)
        patch = Metadata("0005000e1234abcd", 16, "WUP-U-ABCE", 2)
        self.assertEqual(merge_metadata(base, patch),
                         Metadata(base.title_id, 16, base.product_code, 2, 16))
        for bad in (Metadata(None, 16, patch.product_code, 2),
                    Metadata("0005000e1234abce", 16, patch.product_code, 2),
                    Metadata(base.title_id, 16, "WUP-U-ABCP", 2),
                    Metadata(base.title_id, 16, "WUP-X-ABCE", 2),
                    Metadata(base.title_id, 16, patch.product_code, 4)):
            with self.assertRaises(ValueError):
                merge_metadata(base, bad)

    def test_merged_identity(self):
        base = Metadata("000500001234abcd", 16, region_mask=6)
        update = Metadata("0005000E1234ABCD", 32, region_mask=2)
        self.assertEqual(merge_metadata(base, update),
                         Metadata(base.title_id, 32, region_mask=2, base_version=16))
        for bad in (Metadata("0005000e1234abce", 32), Metadata(base.title_id, 15),
                    Metadata(base.title_id, 32, region_mask=1)):
            with self.assertRaises(ValueError):
                merge_metadata(base, bad)


class RegionalVariantTest(unittest.TestCase):
    def test_mp10_hash_does_not_override_identity(self):
        us = CONFIGS / "mario-party-10-us.toml"
        h = digest(us.name)
        for config in (None, us):
            self.assertEqual(resolve(h, Metadata(), config).profile, us)
            for bad in (Metadata("00050000ffffffff"), Metadata(region_mask=4),
                        Metadata(product_code="WUP-P-ABAP")):
                with self.assertRaises(ValueError):
                    resolve(h, bad, config)

    def test_shared_rpx(self):
        h = digest("tphd-us-v81.toml")
        with self.assertRaisesRegex(ValueError, "supply metadata"):
            resolve(h, Metadata(region_mask=4))
        for suffix, region, path in (("e500", 2, "tphd-us-v81.toml"),
                                     ("e600", 4, "tphd-eu-v81.toml")):
            title = "000500001019" + suffix
            meta = Metadata(title, 81, region_mask=6)
            selection = resolve(h, meta)
            self.assertEqual(selection.title_id, title)
            self.assertEqual(selection.region, region)
            self.assertEqual(selection.profile, CONFIGS / path)
            unknown = resolve("f" * 64, Metadata(title, 82))
            self.assertEqual(unknown.profile, GENERIC)
            self.assertEqual(unknown.region, region)
            with self.assertRaisesRegex(ValueError, "version"):
                resolve(h, Metadata(title, 82))

    def test_address_hooks_fail_closed(self):
        for path, title in (("color-splash.toml", "000500001f600b00"),
                            ("wwhd-eu-v0.toml", "0005000010143600")):
            meta = Metadata(title, 0, region_mask=4)
            selection = resolve(digest(path), meta)
            self.assertEqual(selection.profile, CONFIGS / path)
            self.assertEqual(selection.region, 4)
            with self.assertRaisesRegex(ValueError, "pinned"):
                resolve("f" * 64, meta)
            with self.assertRaisesRegex(ValueError, "version"):
                resolve(digest(path), Metadata(title, 1))
            self.assertEqual(resolve("f" * 64, meta, Path("custom.toml")).profile,
                             Path("custom.toml"))

    def test_luigi_generic_profile(self):
        selection = resolve(DR_LUIGI_US, Metadata())
        self.assertEqual(selection.profile, GENERIC)
        self.assertEqual(selection.title_id, "0005000010152a00")
        self.assertEqual(selection.region, 2)
        with self.assertRaisesRegex(ValueError, "title ID"):
            resolve(DR_LUIGI_US, Metadata("00050000ffffffff"))

    def test_absent_title_config_is_no_candidate(self):
        # Title configs come with their game data; a checkout without one still resolves the others.
        missing = CONFIGS / "yoshi-eu-v16.toml.absent"
        profiles = (missing, CONFIGS / "tphd-us-v81.toml")
        selection = resolve(DR_LUIGI_US, Metadata(), profiles=profiles)
        self.assertEqual(selection.profile, GENERIC)
        tphd = CONFIGS / "tphd-us-v81.toml"
        self.assertEqual(resolve(digest("tphd-us-v81.toml"), Metadata(), profiles=profiles).profile, tphd)

    def test_masks_and_language_defaults(self):
        for mask, region in ((None, 4), (0, 4), (1, 1), (2, 2), (3, 2),
                             (4, 4), (6, 4), (0xFFFFFFFF, 4)):
            selection = resolve("0" * 64, Metadata(region_mask=mask))
            self.assertEqual(selection.region, region)
            self.assertEqual(selection.language, 0 if region == 1 else 1)
            self.assertEqual(selection.country, 49)
        with self.assertRaisesRegex(ValueError, "Unsupported"):
            resolve("0" * 64, Metadata(region_mask=0x20))

    def test_product_hint_never_enables_a_pinned_profile(self):
        for code, region in (("WUP-P-AGME", 2), ("WUP-P-ABCJ", 1), ("WUP-P-CNFP", 4)):
            selection = resolve("0" * 64, Metadata(product_code=code))
            self.assertEqual(selection.region, region)
            self.assertEqual(selection.profile, GENERIC)


if __name__ == "__main__":
    unittest.main()
