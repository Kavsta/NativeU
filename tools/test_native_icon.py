"""Synthetic images only: TGA, TPL, U8/IMET, PNG/icns round trips."""
from pathlib import Path
from tempfile import TemporaryDirectory
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_icon as icon

RED, GREEN, BLUE, CLEAR = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (0, 0, 0, 0)


def tga(width, height, pixels, bits=32, top_down=False, rle=False):
    """pixels: rows top to bottom of (r, g, b, a)."""
    desc = 0x20 if top_down else 0
    rows = pixels if top_down else pixels[::-1]
    body = b""
    for row in rows:
        for r, g, b, a in row:
            body += bytes((b, g, r, a)) if bits == 32 else bytes((b, g, r))
    if rle:
        step = bits // 8
        packets = b""
        for i in range(0, len(body), step):
            packets += b"\x00" + body[i:i + step]
        body = packets
    return struct.pack("<BBBHHBHHHHBB", 0, 0, 10 if rle else 2, 0, 0, 0, 0, 0, width, height, bits, desc)[:18] + body


def u8(files):
    """Flat U8 archive (paths without directories are enough for the parser tests)."""
    names = b"\0"
    offsets = []
    for name in files:
        offsets.append(len(names))
        names += name.encode() + b"\0"
    nodes = 1 + len(files)
    table = 12 * nodes + len(names)
    data_off = (0x20 + table + 0x3F) // 0x40 * 0x40
    entries = struct.pack(">BBHII", 1, 0, 0, 0, nodes)
    blob, pos = b"", data_off
    for (name, payload), off in zip(files.items(), offsets):
        entries += struct.pack(">I", off) + struct.pack(">II", pos, len(payload))
        blob += payload.ljust((len(payload) + 3) // 4 * 4, b"\0")
        pos += (len(payload) + 3) // 4 * 4
    head = b"U\xaa8-" + struct.pack(">III", 0x20, table, data_off) + bytes(16)
    return head + entries + names + bytes(data_off - 0x20 - table) + blob


def tpl(width, height, fmt, data, palette=None):
    header = b"\x00\x20\xaf\x30" + struct.pack(">II", 1, 12)
    image_header = 0x14
    table = struct.pack(">II", image_header, 0)
    image = struct.pack(">HHII", height, width, fmt, image_header + 32) + bytes(20)
    return header + table + image + data


def rgb5a3_opaque(r, g, b):
    return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3)


class IconTest(unittest.TestCase):
    def test_tga_orientations_and_rle(self):
        rows = [[RED, GREEN], [BLUE, (9, 8, 7, 6)]]
        for kwargs in ({}, {"top_down": True}, {"rle": True}, {"bits": 24}):
            with self.subTest(**kwargs):
                w, h, rgba = icon.tga_decode(tga(2, 2, rows, **kwargs))
                self.assertEqual((w, h), (2, 2))
                expect = bytes(sum((list(p if kwargs.get("bits") != 24 else p[:3] + (255,)) for r in rows for p in r), []))
                self.assertEqual(rgba, expect)

    def test_tga_rejects_garbage(self):
        with self.assertRaises(icon.IconError):
            icon.tga_decode(b"short")

    def test_png_round_trip(self):
        rgba = bytes(RED + GREEN + BLUE + CLEAR)
        self.assertEqual(icon.png_decode(icon.png_encode(2, 2, rgba)), (2, 2, rgba))

    def test_icns_has_three_png_sizes(self):
        data = icon.icns_encode(2, 2, bytes(RED * 4))
        self.assertEqual(data[:4], b"icns")
        self.assertEqual(struct.unpack(">I", data[4:8])[0], len(data))
        tags, pos = [], 8
        while pos < len(data):
            tag, size = struct.unpack(">4sI", data[pos:pos + 8])
            tags.append(tag)
            self.assertEqual(data[pos + 8:pos + 16], b"\x89PNG\r\n\x1a\n")
            pos += size
        self.assertEqual(tags, [b"ic07", b"ic08", b"ic09"])

    def test_scale_keeps_aspect(self):
        out = icon.scale(2, 1, bytes(RED * 2), 4)  # wide image: letterboxed
        self.assertEqual(out[3], 0)                 # top row transparent
        self.assertEqual(out[(1 * 4 + 1) * 4 + 3], 255)

    def test_tpl_rgb5a3_and_rgba8(self):
        block = b"".join(struct.pack(">H", rgb5a3_opaque(*c[:3])) for c in [RED] * 16)
        w, h, rgba = icon.tpl_decode(tpl(4, 4, 5, block))
        self.assertEqual(tuple(rgba[:4]), RED)
        ar = b"".join(bytes((255, 10)) for _ in range(16))
        gb = b"".join(bytes((20, 30)) for _ in range(16))
        w, h, rgba = icon.tpl_decode(tpl(4, 4, 6, ar + gb))
        self.assertEqual(tuple(rgba[:4]), (10, 20, 30, 255))

    def test_tpl_rgb5a3_translucent(self):
        block = struct.pack(">H", 0x3FFF) * 16  # alpha 3, white
        _, _, rgba = icon.tpl_decode(tpl(4, 4, 5, block))
        self.assertEqual(tuple(rgba[:3]), (255, 255, 255))
        self.assertTrue(0 < rgba[3] < 255)

    def test_tpl_cmpr_two_colour_blocks(self):
        red, blue = 0xF800, 0x001F
        block = struct.pack(">HH", red, blue) + bytes((0b00000000, 0b01010101, 0b10101010, 0b11111111))
        data = block * 4
        w, h, rgba = icon.tpl_decode(tpl(8, 8, 14, data))
        px = lambda x, y: tuple(rgba[(y * 8 + x) * 4:(y * 8 + x) * 4 + 4])
        self.assertEqual(px(0, 0), RED)
        self.assertEqual(px(0, 1), BLUE)
        self.assertEqual(px(5, 4), RED)    # bottom-right block, row 0
        self.assertEqual(px(5, 5), BLUE)   # its row 1 is colour index 1

    def test_tpl_i8_and_ia8(self):
        _, _, rgba = icon.tpl_decode(tpl(8, 4, 2, bytes(range(32))))
        self.assertEqual(tuple(rgba[4:8]), (1, 1, 1, 1))
        _, _, rgba = icon.tpl_decode(tpl(4, 4, 3, bytes((200, 50)) * 16))
        self.assertEqual(tuple(rgba[:4]), (50, 50, 50, 200))

    def test_lz77(self):
        # literal 'a', then copy 7 bytes from distance 1
        stream = b"\x10" + (8).to_bytes(3, "little") + bytes((0b01000000,)) + b"a" + bytes(((7 - 3) << 4, 0))
        self.assertEqual(icon.lz77_decompress(stream), b"a" * 8)
        self.assertEqual(icon.lz77_decompress(b"LZ77" + stream), b"a" * 8)

    def test_u8_round_trip(self):
        files = {"a.txt": b"hello", "b.bin": b"world!!"}
        self.assertEqual(icon.u8_files(u8(files)), files)
        with self.assertRaises(icon.IconError):
            icon.u8_files(b"nope" * 8)

    def test_banner_with_imet_imd5_picks_icon_tpl(self):
        pixel = struct.pack(">H", rgb5a3_opaque(0, 255, 0)) * 16
        inner = u8({"icon_tex.tpl": tpl(4, 4, 5, pixel)})
        outer = u8({"icon.bin": b"IMD5" + bytes(28) + inner, "banner.bin": b"x"})
        banner = bytes(0x40) + b"IMET" + bytes(0x600 - 0x44) + outer
        w, h, rgba = icon.wii_banner_rgba(banner)
        self.assertEqual((w, h, tuple(rgba[:4])), (4, 4, GREEN))

    def test_banner_without_archive_is_an_error(self):
        with self.assertRaises(icon.IconError):
            icon.wii_banner_rgba(bytes(0x40) + b"IMET" + bytes(0x700))

    def test_wiiu_icon_found_beside_code_folder(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "code").mkdir()
            (root / "meta").mkdir()
            (root / "meta/iconTex.tga").write_bytes(tga(1, 1, [[RED]]))
            self.assertEqual(icon.wiiu_icon_rgba(root / "code/game.rpx")[:2], (1, 1))
            out = root / "icon.png"
            self.assertEqual(icon.main(["x", "wiiu", str(root / "code/game.rpx"), str(out)]), 0)
            self.assertEqual(icon.png_decode(out.read_bytes())[:2], (1, 1))
            self.assertEqual(icon.main(["x", "wiiu", str(root / "nope/deeper/game.rpx"), str(out)]), 1)

    def test_brlyt_compose_orders_and_masks(self):
        def pane(tag, name, x=0.0, y=0.0, w=4.0, h=4.0, extra=b""):
            body = bytes((1, 4, 255, 0)) + name.ljust(16, b"\0") + bytes(8)
            body += struct.pack(">10f", x, y, 0, 0, 0, 0, 1, 1, w, h) + extra
            return tag + struct.pack(">I", len(body) + 8) + body
        def pic(name, material, **kw):
            return pane(b"pic1", name, extra=bytes(16) + struct.pack(">HBB", material, 1, 0), **kw)
        def section(tag, body):
            return tag + struct.pack(">I", len(body) + 8) + body
        names = [b"c.tpl\0", b"a.tpl\0"]
        txl_offsets, blob = [], b""
        for n in names:
            txl_offsets.append(len(blob) + 8 * len(names))
            blob += n
        txl = struct.pack(">HH", len(names), 0) + b"".join(struct.pack(">II", o, 0) for o in txl_offsets) + blob
        def material(*maps):
            m = b"M".ljust(20, b"\0") + bytes(8 + 16 + 16) + struct.pack(">I", len(maps))
            return m + b"".join(struct.pack(">HBB", t, 0, 0) for t in maps) + bytes(40)
        mats = [material(0, 1), material(0)]
        base = 12 + 4 * len(mats) - 4 + 8
        mat_body, offs, pos = b"", [], 8 + 4 + 4 * len(mats)
        for m in mats:
            offs.append(pos)
            mat_body += m
            pos += len(m)
        mat1 = struct.pack(">HH", len(mats), 0) + b"".join(struct.pack(">I", o) for o in offs) + mat_body
        sections = [section(b"lyt1", struct.pack(">Bxxxff", 1, 4.0, 4.0)), section(b"txl1", txl),
                    section(b"mat1", mat1), pic(b"P1", 0, w=2.0, h=2.0), pic(b"P2", 1, w=4.0, h=4.0)]
        layout = b"RLYT" + struct.pack(">HHIHH", 0xFEFF, 8, 0, 16, len(sections)) + b"".join(sections)
        color = (1, 1, bytes(RED))
        mask = (1, 1, bytes((100, 100, 100, 100)))
        w, h, rgba = icon.brlyt_compose(layout, {"c.tpl": color, "a.tpl": mask})
        self.assertEqual((w, h), (4, 4))
        # centre pixel: P2 (opaque red) drawn first? order is file order -> P1 masked then P2 full
        self.assertEqual(tuple(rgba[(1 * 4 + 1) * 4:(1 * 4 + 1) * 4 + 4]), RED)


if __name__ == "__main__":
    unittest.main()
