"""NativeU window/bundle titles from synthetic profiles, meta.xml and disc headers."""
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_build as build
import window_title as wt


class WindowTitleTest(unittest.TestCase):
    def test_format(self):
        self.assertEqual(wt.format_title("Yoshi's Woolly World"), "NativeU - Yoshi's Woolly World")
        self.assertEqual(wt.format_title("NativeU - X"), "NativeU - X")
        self.assertEqual(wt.format_title("  A \n B "), "NativeU - A B")
        self.assertEqual(wt.format_title(None), "NativeU")
        self.assertEqual(wt.format_title(""), "NativeU")

    def test_profile_name(self):
        self.assertEqual(wt.profile_name('project_name = "Paper Mario: Color Splash (USA)"'),
                         "Paper Mario: Color Splash")
        self.assertEqual(wt.profile_name('project_name = "Mario Party 10 (USA)"\ndisplay_name = "MP10"'), "MP10")
        self.assertEqual(wt.profile_name('project_name = "Twilight Princess HD"'), "Twilight Princess HD")
        self.assertIsNone(wt.profile_name('project_name = "Generic Wii U Title"'))
        self.assertIsNone(wt.profile_name('target_prefix = "x"'))

    def test_meta_longname(self):
        xml = b"<menu><longname_ja></longname_ja><longname_en>Yoshi's\nWoolly World</longname_en></menu>"
        self.assertEqual(wt.meta_longname(xml), "Yoshi's Woolly World")
        self.assertEqual(wt.meta_longname(b"<menu><longname_de>Spiel</longname_de></menu>"), "Spiel")
        self.assertIsNone(wt.meta_longname(b"<menu/>"))
        self.assertIsNone(wt.meta_longname(b"not xml"))

    def test_disc_name_and_fallback(self):
        header = b"RSBE01" + bytes(0x1a) + b"Wii Sports\0" + bytes(0x40)
        self.assertEqual(wt.wii_disc_name(header), "Wii Sports")
        self.assertIsNone(wt.wii_disc_name(bytes(0x60)))
        self.assertEqual(wt.resolve(None, fallback="RSBE01"), "NativeU - RSBE01")
        self.assertEqual(wt.resolve("", "Name"), "NativeU - Name")

    def test_shell_export_is_quoted(self):
        line = wt.shell_default_export("NWIIU_WINDOW_TITLE", "NativeU - Bob's $(rm -rf x)")
        self.assertIn("'NativeU - Bob'\"'\"'s $(rm -rf x)'", line)
        with self.assertRaises(ValueError):
            wt.shell_default_export("bad name", "x")

    def test_build_helpers(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "game/code").mkdir(parents=True)
            (root / "game/meta").mkdir()
            rpx = root / "game/code/a.rpx"
            rpx.write_bytes(b"\x7fELF")
            (root / "game/meta/meta.xml").write_text("<menu><longname_en>Yoshi's Woolly World</longname_en></menu>")
            self.assertEqual(build.wiiu_window_title(None, rpx, "title-1"), "NativeU - Yoshi's Woolly World")
            cfg = root / "p.toml"
            cfg.write_text('project_name = "Wind Waker HD"')
            self.assertEqual(build.wiiu_window_title(cfg, rpx, "title-1"), "NativeU - Wind Waker HD")
            (root / "game/meta/meta.xml").unlink()
            self.assertEqual(build.wiiu_window_title(None, rpx, "title-1"), "NativeU - title-1")
            iso = root / "g.iso"
            iso.write_bytes(b"GALE01" + bytes(0x1a) + b"Melee\0" + bytes(0x80))
            self.assertEqual(build.wii_window_title(iso, "GALE01"), "NativeU - Melee")
            rvz = root / "g.rvz"
            rvz.write_bytes(bytes(0x70) + b"GALE01" + bytes(0x1a) + b"Melee RVZ\0" + bytes(0x80))
            self.assertEqual(build.wii_window_title(rvz, "GALE01"), "NativeU - Melee RVZ")
            blank = root / "b.iso"
            blank.write_bytes(bytes(0x100))
            self.assertEqual(build.wii_window_title(blank, "ABCD01"), "NativeU - ABCD01")


if __name__ == "__main__":
    unittest.main()
