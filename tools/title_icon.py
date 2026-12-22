#!/usr/bin/env python3
"""Title icon for the Mac app and the Switch game browser, from the user's own game files.

  title_icon.py make <title-dir|code/x.rpx|iconTex.tga> <outdir> [--name N --author A]
      -> outdir/icon.png (1024), icon.icns, icon_256.jpg (HOME menu / hbmenu, needs sips or magick)
  title_icon.py app <Some.app> <outdir>
      copies icon.icns into Contents/Resources, sets CFBundleIconFile, re-signs ad hoc
  title_icon.py nro <in.nro> <out.nro> <icon_256.jpg> [--name N --author A]
      replaces the icon (and optionally the NACP title/author) in an existing NRO's asset section

Local build outputs only: never commit or ship the generated images.
"""
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import native_icon as ni


def find_tga(src):
    src = Path(src)
    if src.is_file() and src.suffix.lower() == ".tga":
        return src
    for base in (src, src.parent, src.parent.parent):
        if base.is_dir():
            for cand in (base / "meta" / "iconTex.tga", base / "iconTex.tga"):
                if cand.is_file():
                    return cand
    for cand in sorted(src.rglob("iconTex.tga")) if src.is_dir() else []:
        return cand
    raise ni.IconError(f"no iconTex.tga under {src}")


def to_jpeg(png, jpg, size=256):
    """256x256 baseline JPEG; alpha is flattened on black by the converter."""
    if shutil.which("sips"):
        cmd = ["sips", "-s", "format", "jpeg", "-s", "formatOptions", "95", "-z", str(size), str(size), str(png), "--out", str(jpg)]
    elif shutil.which("magick"):
        cmd = ["magick", str(png), "-resize", f"{size}x{size}", "-background", "black", "-alpha", "remove", "-quality", "95", str(jpg)]
    else:
        raise ni.IconError("need sips or magick for the JPEG")
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)


def make(src, out):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    w, h, rgba = ni.tga_decode(find_tga(src).read_bytes())
    png = ni.png_encode(1024, 1024, ni.scale(w, h, rgba, 1024))
    (out / "icon.png").write_bytes(png)
    (out / "icon.icns").write_bytes(ni.icns_encode(w, h, rgba))
    sq = ni.png_encode(256, 256, ni.scale(w, h, rgba, 256))
    (out / "icon_256.png").write_bytes(sq)
    to_jpeg(out / "icon_256.png", out / "icon_256.jpg")
    (out / "icon_256.png").unlink()


def app(bundle, out):
    bundle = Path(bundle)
    res = bundle / "Contents" / "Resources"
    res.mkdir(parents=True, exist_ok=True)
    shutil.copy2(Path(out) / "icon.icns", res / "AppIcon.icns")
    plist = bundle / "Contents" / "Info.plist"
    for verb in ("Set :CFBundleIconFile AppIcon", "Add :CFBundleIconFile string AppIcon"):
        r = subprocess.run(["/usr/libexec/PlistBuddy", "-c", verb, str(plist)], capture_output=True)
        if r.returncode == 0:
            break
    subprocess.run(["codesign", "--force", "--deep", "-s", "-", str(bundle)], check=True, capture_output=True)
    subprocess.run(["touch", str(bundle)], check=True)


def set_nacp_text(nacp, name, author):
    nacp = bytearray(nacp)
    for lang in range(16):
        at = lang * 0x300
        if name:
            nacp[at:at + 0x200] = name.encode()[:0x1ff].ljust(0x200, b"\0")
        if author:
            nacp[at + 0x200:at + 0x300] = author.encode()[:0xff].ljust(0x100, b"\0")
    return bytes(nacp)


def nro_set_icon(src, dst, jpg, name=None, author=None):
    """NRO0 header size at 0x18; an ASET block (icon, nacp, romfs) may follow the image."""
    data = Path(src).read_bytes()
    if data[0x10:0x14] != b"NRO0":
        raise ni.IconError("not an NRO")
    size = struct.unpack_from("<I", data, 0x18)[0]
    icon = Path(jpg).read_bytes()
    if icon[:2] != b"\xff\xd8":
        raise ni.IconError("icon is not a JPEG")
    nacp, romfs = b"", b""
    if data[size:size + 4] == b"ASET":
        _, io, isz, no, nsz, ro, rsz = struct.unpack_from("<IQQQQQQ", data, size + 4)
        nacp = data[size + no:size + no + nsz]
        romfs = data[size + ro:size + ro + rsz]
    if (name or author) and len(nacp) == 0x4000:
        nacp = set_nacp_text(nacp, name, author)
    off = 0x38
    io, no = off, off + len(icon)
    ro = no + len(nacp)
    block = b"ASET" + struct.pack("<IQQQQQQ", 0, io, len(icon), no, len(nacp), ro if romfs else 0, len(romfs))
    Path(dst).write_bytes(data[:size] + block + icon + nacp + romfs)


def main(argv):
    opts, args, i = {}, [], 1
    while i < len(argv):
        if argv[i] in ("--name", "--author") and i + 1 < len(argv):
            opts[argv[i][2:]] = argv[i + 1]; i += 2
        else:
            args.append(argv[i]); i += 1
    try:
        if len(args) == 3 and args[0] == "make":
            make(args[1], args[2])
        elif len(args) == 3 and args[0] == "app":
            app(args[1], args[2])
        elif len(args) == 4 and args[0] == "nro":
            nro_set_icon(args[1], args[2], args[3], opts.get("name"), opts.get("author"))
        else:
            print(__doc__); return 2
    except (ni.IconError, OSError, subprocess.CalledProcessError, struct.error) as e:
        print(f"title_icon: {e}", file=sys.stderr); return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
