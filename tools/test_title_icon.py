"""Synthetic data only: TGA -> icns/jpg, NRO icon swap, NACP text."""
import shutil, struct, sys, unittest
from pathlib import Path
from tempfile import TemporaryDirectory
sys.path.insert(0, str(Path(__file__).resolve().parent))
import title_icon as ti
from test_native_icon import tga, RED, BLUE


class T(unittest.TestCase):
    def test_make(self):
        with TemporaryDirectory() as d:
            meta = Path(d, "title", "meta"); meta.mkdir(parents=True)
            (meta / "iconTex.tga").write_bytes(tga(2, 2, [[RED, BLUE], [BLUE, RED]]))
            ti.make(Path(d, "title"), Path(d, "out"))
            self.assertEqual(Path(d, "out/icon.icns").read_bytes()[:4], b"icns")
            self.assertEqual(Path(d, "out/icon.png").read_bytes()[:4], b"\x89PNG")
            if shutil.which("sips") or shutil.which("magick"):
                self.assertEqual(Path(d, "out/icon_256.jpg").read_bytes()[:2], b"\xff\xd8")

    def test_missing(self):
        with TemporaryDirectory() as d:
            with self.assertRaises(ti.ni.IconError):
                ti.find_tga(d)

    def test_nro(self):
        with TemporaryDirectory() as d:
            body = bytearray(0x100); body[0x10:0x14] = b"NRO0"; struct.pack_into("<I", body, 0x18, 0x100)
            nacp = bytes(0x4000)
            old = b"ASET" + struct.pack("<IQQQQQQ", 0, 0x38, 3, 0x3b, 0x4000, 0, 0) + b"OLD" + nacp
            Path(d, "a.nro").write_bytes(bytes(body) + old)
            Path(d, "i.jpg").write_bytes(b"\xff\xd8abcdef")
            ti.nro_set_icon(Path(d, "a.nro"), Path(d, "b.nro"), Path(d, "i.jpg"), "Game", "Me")
            out = Path(d, "b.nro").read_bytes()
            self.assertEqual(out[:0x100], bytes(body))
            _, io, isz, no, nsz, ro, rsz = struct.unpack_from("<IQQQQQQ", out, 0x104)
            self.assertEqual(out[0x100 + io:0x100 + io + isz], b"\xff\xd8abcdef")
            n = out[0x100 + no:0x100 + no + nsz]
            self.assertEqual((nsz, n[:5], n[0x200:0x202], n[15 * 0x300:15 * 0x300 + 4]), (0x4000, b"Game\0", b"Me", b"Game"))


if __name__ == "__main__":
    unittest.main()
