#!/usr/bin/env python3
"""Turn a game's own icon into PNG / AppIcon.icns for the Dock.

Wii U: <title>/meta/iconTex.tga (TGA).  Wii: opening.bnr (IMET -> U8 -> icon.bin
-> U8 -> TPL, first image).  Everything is read from the user's own game files at
build or start time; nothing here carries game content.

  native_icon.py wiiu <rpx> <out.png>      icon next to a Wii U code/ folder
  native_icon.py wii <opening.bnr> <out.png>
  native_icon.py icns <in.png> <out.icns>
"""
import struct
import sys
import zlib
from pathlib import Path


class IconError(ValueError):
    pass


# ---------------------------------------------------------------- PNG / scale
def png_encode(width, height, rgba):
    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))
    stride = width * 4
    raw = b"".join(b"\0" + bytes(rgba[y * stride:(y + 1) * stride]) for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def png_decode(data):
    """Minimal decoder for 8-bit RGBA/RGB non-interlaced PNG (what png_encode writes)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise IconError("not a PNG")
    pos, idat, header = 8, b"", None
    while pos < len(data):
        size, tag = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        pos += 12 + size
        if tag == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat += body
    width, height, depth, color, _, _, interlace = header
    if depth != 8 or color not in (2, 6) or interlace:
        raise IconError("unsupported PNG")
    bpp = 4 if color == 6 else 3
    raw = zlib.decompress(idat)
    rows, prev = [], bytearray(width * bpp)
    for y in range(height):
        base = y * (width * bpp + 1)
        kind, line = raw[base], bytearray(raw[base + 1:base + 1 + width * bpp])
        for i in range(len(line)):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if kind == 1: line[i] = (line[i] + a) & 255
            elif kind == 2: line[i] = (line[i] + b) & 255
            elif kind == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    if bpp == 3:
        out = bytearray()
        for line in rows:
            for x in range(width):
                out += line[x * 3:x * 3 + 3] + b"\xff"
        return width, height, bytes(out)
    return width, height, b"".join(bytes(line) for line in rows)


def scale(width, height, rgba, size):
    """Bilinear resize to size x size on a transparent square canvas (aspect kept)."""
    if width == height == size:
        return bytes(rgba)
    ratio = min(size / width, size / height)
    nw, nh = max(1, round(width * ratio)), max(1, round(height * ratio))
    ox, oy = (size - nw) // 2, (size - nh) // 2
    out = bytearray(size * size * 4)
    for y in range(nh):
        fy = min(max((y + 0.5) / ratio - 0.5, 0), height - 1)
        y0 = int(fy); y1 = min(y0 + 1, height - 1); wy = fy - y0
        for x in range(nw):
            fx = min(max((x + 0.5) / ratio - 0.5, 0), width - 1)
            x0 = int(fx); x1 = min(x0 + 1, width - 1); wx = fx - x0
            at = ((oy + y) * size + ox + x) * 4
            for c in range(4):
                top = rgba[(y0 * width + x0) * 4 + c] * (1 - wx) + rgba[(y0 * width + x1) * 4 + c] * wx
                bot = rgba[(y1 * width + x0) * 4 + c] * (1 - wx) + rgba[(y1 * width + x1) * 4 + c] * wx
                out[at + c] = int(top * (1 - wy) + bot * wy + 0.5)
    return bytes(out)


def icns_encode(width, height, rgba):
    """icns with PNG payloads: ic07 128, ic08 256, ic09 512."""
    parts = b""
    for tag, size in ((b"ic07", 128), (b"ic08", 256), (b"ic09", 512)):
        png = png_encode(size, size, scale(width, height, rgba, size))
        parts += tag + struct.pack(">I", len(png) + 8) + png
    return b"icns" + struct.pack(">I", len(parts) + 8) + parts


# ------------------------------------------------------------------------ TGA
def tga_decode(data):
    if len(data) < 18:
        raise IconError("short TGA")
    idlen, cmtype, kind, cmstart, cmlen, cmbits = struct.unpack("<BBBHHB", data[:8])
    width, height, bits, desc = struct.unpack("<HHBB", data[12:18])
    if kind not in (1, 2, 3, 9, 10, 11) or not width or not height:
        raise IconError(f"unsupported TGA type {kind}")
    pos = 18 + idlen
    palette = None
    if cmtype:
        step = (cmbits + 7) // 8
        palette = []
        for i in range(cmlen):
            palette.append(_tga_pixel(data[pos + i * step:pos + (i + 1) * step], cmbits))
        pos += cmlen * step
    step = (bits + 7) // 8
    count = width * height
    if kind >= 9:
        raw = bytearray()
        while len(raw) < count * step:
            if pos >= len(data):
                raise IconError("truncated TGA")
            head = data[pos]; pos += 1
            n = (head & 127) + 1
            if head & 128:
                raw += data[pos:pos + step] * n; pos += step
            else:
                raw += data[pos:pos + n * step]; pos += n * step
        raw = bytes(raw)
    else:
        raw = data[pos:pos + count * step]
    if len(raw) < count * step:
        raise IconError("truncated TGA")
    pixels = []
    for i in range(count):
        chunk = raw[i * step:(i + 1) * step]
        if palette is not None:
            pixels.append(palette[chunk[0] - cmstart])
        else:
            pixels.append(_tga_pixel(chunk, bits, gray=kind in (3, 11)))
    out = bytearray()
    top_down = bool(desc & 0x20)
    for y in range(height):
        sy = y if top_down else height - 1 - y
        for x in range(width):
            if desc & 0x10:
                px = pixels[sy * width + (width - 1 - x)]
            else:
                px = pixels[sy * width + x]
            out += bytes(px)
    return width, height, bytes(out)


def _tga_pixel(raw, bits, gray=False):
    if gray:
        return (raw[0], raw[0], raw[0], raw[1] if bits == 16 else 255)
    if bits == 32:
        return (raw[2], raw[1], raw[0], raw[3])
    if bits == 24:
        return (raw[2], raw[1], raw[0], 255)
    if bits in (15, 16):
        v = raw[0] | raw[1] << 8
        return (_e5(v >> 10), _e5(v >> 5), _e5(v), 255)
    if bits == 8:
        return (raw[0], raw[0], raw[0], 255)
    raise IconError(f"unsupported TGA depth {bits}")


def _e5(v):
    v &= 31
    return v << 3 | v >> 2


# --------------------------------------------------------- Nintendo LZ77 / U8
def lz77_decompress(data):
    """Wii 'LZ77' (type 0x10) payload, with or without the 4-byte LZ77 magic."""
    pos = 4 if data[:4] == b"LZ77" else 0
    if data[pos] != 0x10:
        raise IconError("unsupported LZ77 type")
    size = int.from_bytes(data[pos + 1:pos + 4], "little")
    pos += 4
    out = bytearray()
    while len(out) < size and pos < len(data):
        flags = data[pos]; pos += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if flags & (0x80 >> bit):
                b0, b1 = data[pos], data[pos + 1]; pos += 2
                length, disp = (b0 >> 4) + 3, ((b0 & 15) << 8 | b1) + 1
                for _ in range(length):
                    out.append(out[-disp])
            else:
                out.append(data[pos]); pos += 1
    return bytes(out)


def u8_files(data):
    """{path: bytes} for every file in a U8 archive."""
    if data[:4] != b"U\xaa8-":
        raise IconError("not a U8 archive")
    root, _size, data_off = struct.unpack(">III", data[4:16])
    count = struct.unpack(">I", data[root + 8:root + 12])[0]
    table = root + count * 12
    def entry(i):
        kind_name, off, size = struct.unpack(">III", data[root + i * 12:root + i * 12 + 12])
        return kind_name >> 24, kind_name & 0xFFFFFF, off, size
    def name(off):
        end = data.index(b"\0", table + off)
        return data[table + off:end].decode("latin-1")
    files, stack = {}, [("", count)]
    for i in range(1, count):
        while len(stack) > 1 and i >= stack[-1][1]:
            stack.pop()
        kind, noff, off, size = entry(i)
        path = (stack[-1][0] + "/" if stack[-1][0] else "") + name(noff)
        if kind:
            stack.append((path, size))
        else:
            files[path] = data[off:off + size]
    return files


def unwrap(data):
    """Strip IMD5 and LZ77 wrappers until a U8 archive (or raw TPL) is left."""
    for _ in range(4):
        if data[:4] == b"IMD5":
            data = data[32:]
        elif data[:4] == b"LZ77" or (data[:1] == b"\x10" and data[:4] != b"U\xaa8-"):
            data = lz77_decompress(data)
        else:
            break
    return data


# ------------------------------------------------------------------------ TPL
def _rgb5a3(v):
    if v & 0x8000:
        return (_e5(v >> 10), _e5(v >> 5), _e5(v), 255)
    a = (v >> 12) & 7
    e4 = lambda n: (n & 15) * 17
    return (e4(v >> 8), e4(v >> 4), e4(v), a * 36 + (a >> 1))  # 3-bit alpha to 8


def _rgb565(v):
    r, g, b = v >> 11 & 31, v >> 5 & 63, v & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255)


def _tiles(data, width, height, bw, bh, bytes_per_tile, decode):
    """Fill an image from tiled blocks; decode(block_bytes, put(x, y, px))."""
    out = bytearray(width * height * 4)
    pos = 0
    for ty in range(0, height, bh):
        for tx in range(0, width, bw):
            block = data[pos:pos + bytes_per_tile]
            pos += bytes_per_tile
            if len(block) < bytes_per_tile:
                raise IconError("truncated TPL image")
            def put(x, y, px, tx=tx, ty=ty):
                if tx + x < width and ty + y < height:
                    out[((ty + y) * width + tx + x) * 4:((ty + y) * width + tx + x) * 4 + 4] = bytes(px)
            decode(block, put)
    return bytes(out)


def tpl_image(data, fmt, width, height, palette=None):
    if fmt == 0:  # I4
        def d(b, put):
            for y in range(8):
                for x in range(8):
                    n = b[y * 4 + x // 2]
                    v = (n >> 4 if x % 2 == 0 else n & 15) * 17
                    put(x, y, (v, v, v, v))
        return _tiles(data, width, height, 8, 8, 32, d)
    if fmt == 1:  # IA4
        def d(b, put):
            for y in range(4):
                for x in range(8):
                    n = b[y * 8 + x]
                    i = (n & 15) * 17
                    put(x, y, (i, i, i, (n >> 4) * 17))
        return _tiles(data, width, height, 8, 4, 32, d)
    if fmt == 2:  # I8
        def d(b, put):
            for y in range(4):
                for x in range(8):
                    v = b[y * 8 + x]
                    put(x, y, (v, v, v, v))
        return _tiles(data, width, height, 8, 4, 32, d)
    if fmt == 3:  # IA8
        def d(b, put):
            for y in range(4):
                for x in range(4):
                    a, i = b[(y * 4 + x) * 2], b[(y * 4 + x) * 2 + 1]
                    put(x, y, (i, i, i, a))
        return _tiles(data, width, height, 4, 4, 32, d)
    if fmt in (4, 5):
        conv = _rgb565 if fmt == 4 else _rgb5a3
        def d(b, put):
            for y in range(4):
                for x in range(4):
                    put(x, y, conv(struct.unpack(">H", b[(y * 4 + x) * 2:(y * 4 + x) * 2 + 2])[0]))
        return _tiles(data, width, height, 4, 4, 32, d)
    if fmt == 6:  # RGBA8: AR half then GB half per 4x4 tile
        def d(b, put):
            for y in range(4):
                for x in range(4):
                    i = (y * 4 + x) * 2
                    put(x, y, (b[i + 1], b[32 + i], b[32 + i + 1], b[i]))
        return _tiles(data, width, height, 4, 4, 64, d)
    if fmt in (8, 9) and palette:
        if fmt == 8:
            def d(b, put):
                for y in range(8):
                    for x in range(8):
                        n = b[y * 4 + x // 2]
                        put(x, y, palette[(n >> 4) if x % 2 == 0 else n & 15])
            return _tiles(data, width, height, 8, 8, 32, d)
        def d(b, put):
            for y in range(4):
                for x in range(8):
                    put(x, y, palette[b[y * 8 + x]])
        return _tiles(data, width, height, 8, 4, 32, d)
    if fmt == 14:  # CMPR: 8x8 tile of four 4x4 DXT1-like blocks
        def d(b, put):
            for q in range(4):
                blk = b[q * 8:q * 8 + 8]
                c0, c1 = struct.unpack(">HH", blk[:4])
                p0, p1 = _rgb565(c0), _rgb565(c1)
                if c0 > c1:
                    cols = [p0, p1,
                            tuple((2 * a + b2) // 3 for a, b2 in zip(p0, p1)),
                            tuple((a + 2 * b2) // 3 for a, b2 in zip(p0, p1))]
                    cols[2] = cols[2][:3] + (255,); cols[3] = cols[3][:3] + (255,)
                else:
                    cols = [p0, p1, tuple((a + b2) // 2 for a, b2 in zip(p0, p1))[:3] + (255,), (0, 0, 0, 0)]
                for y in range(4):
                    row = blk[4 + y]
                    for x in range(4):
                        put((q % 2) * 4 + x, (q // 2) * 4 + y, cols[(row >> (6 - 2 * x)) & 3])
        return _tiles(data, width, height, 8, 8, 32, d)
    raise IconError(f"unsupported TPL format {fmt}")


def tpl_decode(data, index=0):
    if data[:4] != b"\x00\x20\xaf\x30":
        raise IconError("not a TPL")
    count, table = struct.unpack(">II", data[4:12])
    if index >= count:
        raise IconError("no such TPL image")
    img_off, pal_off = struct.unpack(">II", data[table + index * 8:table + index * 8 + 8])
    height, width, fmt, off = struct.unpack(">HHII", data[img_off:img_off + 12])
    palette = None
    if pal_off:
        entries, _, _, pfmt, poff = struct.unpack(">HBBII", data[pal_off:pal_off + 12])
        conv = {0: lambda v: (v >> 8 & 255,) * 3 + (v & 255,), 1: _rgb565, 2: _rgb5a3}[pfmt]
        palette = [conv(struct.unpack(">H", data[poff + i * 2:poff + i * 2 + 2])[0]) for i in range(entries)]
    return width, height, tpl_image(data[off:], fmt, width, height, palette)


# ------------------------------------------------------------- banner / title
def _cstr(raw):
    return raw.split(b"\0", 1)[0].decode("latin-1")


def brlyt_compose(layout, tpls):
    """Flatten a BRLYT's picture panes over its canvas: (w, h, rgba) or None.

    Handles pane nesting (pas1/pae1), origin, scale, pane alpha and the usual
    colour(_C) + alpha(_A) texture pair of a material. Rotation, vertex colours and
    animations are ignored: enough for the frame-0 look of a channel icon.
    """
    if layout[:4] != b"RLYT":
        return None
    hdr, count = struct.unpack(">HH", layout[12:16])
    pos, textures, mats = hdr, [], []
    canvas = None
    stack = [(0.0, 0.0, 1.0, 1.0, 255)]
    panes, last = [], stack[0]
    for _ in range(count):
        tag, size = struct.unpack(">4sI", layout[pos:pos + 8])
        body = layout[pos + 8:pos + size]
        if tag == b"lyt1":
            canvas = struct.unpack(">ff", body[4:12])
        elif tag == b"txl1":
            n = struct.unpack(">H", body[:2])[0]
            for i in range(n):
                off = struct.unpack(">I", body[4 + i * 8:8 + i * 8])[0]
                textures.append(_cstr(body[4 + off:]))
        elif tag == b"mat1":
            n = struct.unpack(">H", body[:2])[0]
            for off in struct.unpack(">%dI" % n, body[4:4 + 4 * n]):
                mat = layout[pos + off:pos + size]
                flags = struct.unpack(">I", mat[0x3C:0x40])[0]
                maps = flags & 3
                idx = [struct.unpack(">H", mat[0x40 + 4 * k:0x42 + 4 * k])[0] for k in range(maps)]
                mats.append(idx)
        elif tag == b"pas1":
            stack.append(last)
        elif tag == b"pae1":
            if len(stack) > 1:
                stack.pop()
        elif tag in (b"pan1", b"pic1", b"bnd1", b"wnd1", b"txt1"):
            flags, origin, alpha = body[0], body[1], body[2]
            tx, ty, _tz, _rx, _ry, _rz, sx, sy, w, h = struct.unpack(">10f", body[0x1C:0x44])
            px, py, psx, psy, palpha = stack[-1]
            cx, cy = px + tx * psx, py + ty * psy
            cur = (cx, cy, psx * sx, psy * sy, palpha * alpha // 255)
            last = cur
            if tag == b"pic1" and flags & 1 and body[0x54 + 0:0x54 + 2]:
                material = struct.unpack(">H", body[0x54:0x56])[0]
                panes.append((cur, origin, w, h, material))
        pos += size
    if not canvas or not panes:
        return None
    cw, ch = int(round(canvas[0])), int(round(canvas[1]))
    out = bytearray(cw * ch * 4)

    def tex(index):
        if index >= len(textures) or textures[index] not in tpls:
            return None
        return tpls[textures[index]]
    for (cx, cy, sx, sy, alpha), origin, w, h, material in panes:
        if material >= len(mats) or not mats[material]:
            continue
        color = tex(mats[material][0])
        mask = tex(mats[material][1]) if len(mats[material]) > 1 else None
        if color is None:
            continue
        w, h = w * abs(sx), h * abs(sy)
        left = cx - (0, w / 2, w)[origin % 3]
        top = cy + (0, h / 2, h)[origin // 3]  # y up: origin row 0 is the top edge
        for y in range(max(0, int(ch / 2 - top)), min(ch, int(ch / 2 - top + h) + 1)):
            v = (y + 0.5 - (ch / 2 - top)) / h
            if not 0 <= v < 1:
                continue
            for x in range(max(0, int(cw / 2 + left)), min(cw, int(cw / 2 + left + w) + 1)):
                u = (x + 0.5 - (cw / 2 + left)) / w
                if not 0 <= u < 1:
                    continue
                r, g, b, a = _sample(color, u, v)
                if mask:
                    a = _sample(mask, u, v)[0]
                a = a * alpha // 255
                at = (y * cw + x) * 4
                da = out[at + 3]
                oa = a + da * (255 - a) // 255
                if oa:
                    for c, src in enumerate((r, g, b)):
                        out[at + c] = (src * a + out[at + c] * da * (255 - a) // 255) // oa
                out[at + 3] = oa
    return crop_opaque(cw, ch, bytes(out))


def crop_opaque(width, height, rgba):
    """Trim fully transparent borders."""
    rows = [y for y in range(height) if any(rgba[(y * width + x) * 4 + 3] for x in range(width))]
    cols = [x for x in range(width) if any(rgba[(y * width + x) * 4 + 3] for y in range(height))]
    if not rows:
        return width, height, rgba
    x0, x1, y0, y1 = cols[0], cols[-1] + 1, rows[0], rows[-1] + 1
    out = b"".join(rgba[(y * width + x0) * 4:(y * width + x1) * 4] for y in range(y0, y1))
    return x1 - x0, y1 - y0, out


def _sample(image, u, v):
    width, height, rgba = image
    x, y = min(int(u * width), width - 1), min(int(v * height), height - 1)
    return rgba[(y * width + x) * 4:(y * width + x) * 4 + 4]


def wii_banner_rgba(bnr):
    """Frame-0 icon of a Wii opening.bnr (or a bare icon.bin / banner.bin)."""
    data = bnr
    if b"IMET" in data[:0x80]:
        # The IMET header ends by 0x640; the archive follows, maybe behind IMD5/LZ77.
        for at in (0x600, 0x620, 0x640, 0x660):
            if data[at:at + 4] in (b"U\xaa8-", b"IMD5", b"LZ77"):
                data = data[at:]
                break
        else:
            raise IconError("no archive after IMET")
    data = unwrap(data)
    files = u8_files(data)
    for want in ("meta/icon.bin", "icon.bin", "meta/banner.bin", "banner.bin"):
        if want in files:
            inner = u8_files(unwrap(files[want]))
            tpls = {}
            for name, blob in inner.items():
                if name.lower().endswith(".tpl"):
                    try:
                        tpls[name.rsplit("/", 1)[-1]] = tpl_decode(blob)
                    except IconError:
                        pass
            for name, blob in sorted(inner.items()):
                if name.lower().endswith(".brlyt"):
                    try:
                        composed = brlyt_compose(blob, tpls)
                    except (struct.error, IndexError, ValueError):
                        composed = None
                    if composed:
                        return composed
            if tpls:  # no usable layout: the largest image
                return max(tpls.values(), key=lambda t: t[0] * t[1])
    raise IconError("no icon image in banner")


def wiiu_icon_rgba(rpx):
    """iconTex.tga beside a Wii U code folder (rpx = .../code/x.rpx)."""
    rpx = Path(rpx)
    for tga in (rpx.parent.parent / "meta" / "iconTex.tga", rpx.parent / "meta" / "iconTex.tga"):
        if tga.is_file():
            return tga_decode(tga.read_bytes())
    raise IconError("no iconTex.tga")


def write_png(rgba_image, out):
    width, height, rgba = rgba_image
    Path(out).write_bytes(png_encode(width, height, rgba))


def main(argv):
    if len(argv) != 4 or argv[1] not in ("wiiu", "wii", "icns"):
        print(__doc__)
        return 2
    try:
        if argv[1] == "wiiu":
            write_png(wiiu_icon_rgba(argv[2]), argv[3])
        elif argv[1] == "wii":
            write_png(wii_banner_rgba(Path(argv[2]).read_bytes()), argv[3])
        else:
            Path(argv[3]).write_bytes(icns_encode(*png_decode(Path(argv[2]).read_bytes())))
    except (IconError, OSError, struct.error, IndexError, ValueError) as error:
        print(f"icon: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
