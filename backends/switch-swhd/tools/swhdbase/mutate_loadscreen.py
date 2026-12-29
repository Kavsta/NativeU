#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Mutation check of the YEXP_LOADSCREEN tests: each mutation below breaks one rule of
# runtime/src/yexp/yexp_loadscreen.h in a temporary copy (the source tree is never touched);
# tools/swhdbase/test_loadscreen.cpp must fail for every one. Usage: tools/swhdbase/mutate_loadscreen.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/yexp/yexp_loadscreen.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_loadscreen.cpp")
MUTATIONS = [
    ("word off by default", "return !(s && s[0] == '0' && s[1] == '\\0');", "return s && s[0] != '0';"),
    ("word 00 off", "return !(s && s[0] == '0' && s[1] == '\\0');", "return !(s && s[0] == '0');"),
    ("word ignored", "return !(s && s[0] == '0' && s[1] == '\\0');", "return true;"),
    ("short header taken", "if (!d || n < 18) return false;", "if (!d || n < 17) return false;"),
    ("type 0 taken", "if (base != 1 && base != 2 && base != 3) return false;", "if (base > 3) return false;"),
    ("width 0 taken", "if (!w || !h || w > kMaxDim || h > kMaxDim) return false;", "if (!h || w > kMaxDim || h > kMaxDim) return false;"),
    ("height 0 taken", "if (!w || !h || w > kMaxDim || h > kMaxDim) return false;", "if (!w || w > kMaxDim || h > kMaxDim) return false;"),
    ("width cap", "if (!w || !h || w > kMaxDim || h > kMaxDim) return false;", "if (!w || !h || w >= kMaxDim || h > kMaxDim) return false;"),
    ("height cap gone", "if (!w || !h || w > kMaxDim || h > kMaxDim) return false;", "if (!w || !h || w > kMaxDim) return false;"),
    ("mapped any depth", "base == 1 ? (bpp != 8 || cmtype != 1)", "base == 1 ? (cmtype != 1)"),
    # (dropping cmtype != 1 from the type-1 check is an equivalent mutant: a type-1 file without cmtype 1 has no
    # palette and the "else if (base == 1) return false" below refuses it. Kept as NativeU has it; not listed)
    ("true colour 8 taken", "!(bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32)", "!(bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32)"),
    ("grey 16 taken", ": bpp != 8)\n        return false;", ": bpp > 16)\n        return false;"),
    ("id not skipped", "size_t pos = 18 + idlen;", "size_t pos = 18;"),
    ("palette 8-bit entries", "if (!(cmbits == 15 || cmbits == 16 || cmbits == 24 || cmbits == 32)) return false;", ""),
    ("palette cut short taken", "if (pos + bytes > n) return false;", ""),
    ("palette first ignored", "uint8_t* o = &pal[size_t(cmfirst + i) * 3];", "uint8_t* o = &pal[size_t(i) * 3];"),
    ("palette 16 as 24", "            if (eb == 2) {\n                const uint32_t v = e[0] | (e[1] << 8);\n                o[0] = five(v >> 10), o[1] = five(v >> 5), o[2] = five(v);\n            } else {",
     "            if (false) {\n            } else {"),
    ("palette RGB order", "o[0] = e[2], o[1] = e[1], o[2] = e[0];", "o[0] = e[0], o[1] = e[1], o[2] = e[2];"),
    ("palette size 32", "const size_t eb = (cmbits + 7) / 8, bytes", "const size_t eb = 3, bytes"),
    ("raw short taken", "if (!rle && pos + total * px > n) return false;", ""),
    ("raw short by one", "if (!rle && pos + total * px > n) return false;", "if (!rle && pos + total * px > n + 1) return false;"),
    ("rle end taken", "if (pos >= n) return false;", "if (pos > n) return false;"),
    ("rle count", "const size_t cnt = (hdr & 127) + 1;", "const size_t cnt = (hdr & 127);"),
    ("rle overrun", "if (got + cnt > total) return false;", "if (got + cnt > total + 1) return false;"),
    ("rle run pixel missing", "if (pos + px > n) return false;", ""),
    ("rle raw short", "if (pos + cnt * px > n) return false;", ""),
    ("rle run flag", "if (hdr & 128) {", "if (hdr & 64) {"),
    ("origin flipped", "const bool top = (desc & 0x20) != 0", "const bool top = (desc & 0x20) == 0"),
    ("right ignored", "right = (desc & 0x10) != 0;", "right = false;"),
    ("index range", "if (i + 2 >= pal.size()) {", "if (i > pal.size()) {"),
    ("grey not spread", "o[0] = o[1] = o[2] = s[0];", "o[0] = s[0];"),
    ("16-bit red", "                const uint32_t v = s[0] | (s[1] << 8);\n                o[0] = five(v >> 10), o[1] = five(v >> 5), o[2] = five(v);\n            } else {\n                o[0] = s[2]",
     "                const uint32_t v = s[0] | (s[1] << 8);\n                o[0] = five(v >> 11), o[1] = five(v >> 5), o[2] = five(v);\n            } else {\n                o[0] = s[2]"),
    ("BGR kept", "o[0] = s[2], o[1] = s[1], o[2] = s[0];", "o[0] = s[0], o[1] = s[1], o[2] = s[2];"),
    ("alpha from file", "out.rgba.assign(total * 4, 255);", "out.rgba.assign(total * 4, 0);"),
    ("five scale", "return uint8_t((v & 31) * 255 / 31);", "return uint8_t((v & 31) * 8);"),
    ("fit no clamp", "    if (h > dh) {\n        h = dh;", "    if (false) {\n        h = dh;"),
    ("fit not centred x", "return {(dw - w) / 2, (dh - h) / 2, w, h};", "return {0, (dh - h) / 2, w, h};"),
    ("fit not centred y", "return {(dw - w) / 2, (dh - h) / 2, w, h};", "return {(dw - w) / 2, 0, w, h};"),
    ("fit min 1", "w = std::max<uint32_t>(w, 1), h = std::max<uint32_t>(h, 1);", ""),
    ("fit zero", "if (!sw || !sh || !dw || !dh) return {0, 0, dw, dh};", "if (!sw || !dw || !dh) return {0, 0, dw, dh};"),
    ("bar old place", "const uint32_t y = overPicture ? 664 : 344", "const uint32_t y = overPicture ? 664 : 664"),
    ("bar over picture", "const uint32_t y = overPicture ? 664 : 344", "const uint32_t y = overPicture ? 344 : 344"),
    ("bar thick", "h = overPicture ? 8 : 32;", "h = 32;"),
    ("bar x", "return {240 * dw / 1280,", "return {240,"),
    ("fill overflow", "std::min(done, t)", "done"),
    ("fill total 0", "const uint64_t t = std::max<uint64_t>(total, 1);", "const uint64_t t = total ? total : 1000;"),
    ("same_name case", "return strcasecmp(a, b) == 0;", "return strcmp(a, b) == 0;"),
    ("child direct only", "    if (stat(direct.c_str(), &st) == 0) return direct;", "    if (stat(direct.c_str(), &st) == 0) return {};"),
    ("override ignored", "if (override_ && *override_) return override_;", ""),
    ("empty override taken", "if (override_ && *override_) return override_;", "if (override_) return override_;"),
    ("wrong picture", 'find_child(meta, "bootTvTex.tga")', 'find_child(meta, "bootDrcTex.tga")'),
    ("empty file taken", "size > 0 && uint64_t(size)", "size >= 0 && uint64_t(size)"),
    ("start ignores word", "phase = on && havePicture ? Phase::Boot : Phase::Off;", "phase = havePicture ? Phase::Boot : Phase::Off;"),
    ("start ignores picture", "phase = on && havePicture ? Phase::Boot : Phase::Off;", "phase = on ? Phase::Boot : Phase::Off;"),
    ("finish from off", "        if (phase == Phase::Boot) phase = Phase::Hold;", "        if (phase != Phase::Done) phase = Phase::Hold;"),
    ("done shows again", "if (phase != Phase::Boot && phase != Phase::Hold) return false;", "if (phase == Phase::Off) return false;"),
    ("boot not drawn", "if (phase != Phase::Boot && phase != Phase::Hold) return false;", "if (phase != Phase::Hold) return false;"),
    ("game picture ignored", "        if (gamePicture) {\n            phase = Phase::Done;", "        if (false) {\n            phase = Phase::Done;"),
    ("done frame", "doneFrame = frame;", "doneFrame = frame + 1;"),
    ("held not counted", "++heldFrames;", ""),
    ("active done", "bool active() const { return phase == Phase::Boot || phase == Phase::Hold; }", "bool active() const { return phase != Phase::Off; }"),
    ("boot_picture hold", "bool boot_picture() const { return phase == Phase::Boot; }", "bool boot_picture() const { return phase != Phase::Off; }"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="loadscreen_mut_")
    try:
        with open(os.path.join(d, "yexp_loadscreen.h"), "w") as f: f.write(header)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w",
                            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", d, TEST, "-o", exe],
                           capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return "pass" if r.returncode == 0 else "fail"
    finally:
        shutil.rmtree(d)

base = open(SRC).read()
if run(base) != "pass": sys.exit("the unmutated source does not pass its tests")
survived = 0
for name, old, new in MUTATIONS:
    if base.count(old) != 1:
        print(f"STALE   {name}: pattern found {base.count(old)} times"); survived += 1; continue
    res = run(base.replace(old, new))
    ok = res == "fail"
    survived += not ok
    print(f"{'killed ' if ok else 'SURVIVED'} {name} ({res})")
print(f"{len(MUTATIONS) - survived} of {len(MUTATIONS)} mutations killed")
sys.exit(1 if survived else 0)
