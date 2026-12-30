#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yoshihub) MPL-2.0. Mutation check of the YEXP_CPU_COPY_TILES tests: each mutation breaks one rule of
# runtime/src/gfx/surface_tile_copy.h in a temporary copy (the tree is never touched); tools/swhdbase/test_tile_copy.sh
# must fail for every one. Usage: tools/swhdbase/mutate_tile_copy.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/gfx/surface_tile_copy.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_tile_copy.sh")
MUTATIONS = [
    ("run half a micro tile", "run = 64 * bytesPerElement;", "run = 32 * bytesPerElement;"),
    ("run too long", "run = 64 * bytesPerElement;", "run = 128 * bytesPerElement;"),
    ("tile width mask", "const uint32_t tw = w & ~7u,", "const uint32_t tw = w & ~3u,"),
    ("tile height mask", "th = h & ~7u;", "th = h & ~3u;"),
    ("tiles past the right edge", "const uint32_t tw = w & ~7u,", "const uint32_t tw = (w + 7) & ~7u,"),
    ("bottom edge rows lost", "for (uint32_t y = 0; y < h; y++)\n        for (uint32_t x = y < th ? tw : 0;",
     "for (uint32_t y = 0; y < th; y++)\n        for (uint32_t x = y < th ? tw : 0;"),
    ("right edge lost", "for (uint32_t x = y < th ? tw : 0; x < w; x++)", "for (uint32_t x = y < th ? w : 0; x < w; x++)"),
    ("tile step 4", "for (uint32_t x = 0; x < tw; x += 8) {", "for (uint32_t x = 0; x < tw; x += 4) {"),
    ("tiles not counted", "            tiles++;\n", "\n"),
    ("element bits", "const uint32_t bpp = bytesPerElement * 8,", "const uint32_t bpp = bytesPerElement * 4,"),
    ("source and destination swapped", "memcpy(dst + offset(d, x, y, bpp), src + offset(s, x, y, bpp), run);",
     "memcpy(dst + offset(s, x, y, bpp), src + offset(d, x, y, bpp), run);"),
    ("edge offsets of the source side", "memcpy(dst + offset(d, x, y, bpp), src + offset(s, x, y, bpp), bytesPerElement);",
     "memcpy(dst + offset(s, x, y, bpp), src + offset(s, x, y, bpp), bytesPerElement);"),
    ("slice ignored", "return element_offset(*s.info, s.tm, x, y, s.slice, bpp,", "return element_offset(*s.info, s.tm, x, y, 0, bpp,"),
    ("macro tiled as micro", "if (!Latte::TM_IsMacroTiled(tm))", "if (true)"),
    ("8-byte elements accepted", "bytesPerElement == 4;", "bytesPerElement == 4 || bytesPerElement == 8;"),
    ("3-byte elements accepted", "bytesPerElement == 1 || bytesPerElement == 2", "bytesPerElement == 1 || bytesPerElement == 2 || bytesPerElement == 3"),
    ("depth vs colour accepted", "size && s.depth == d.depth &&", "size &&"),
    ("multisampled source refused", "s.aa <= 3 && d.aa <= 3", "s.aa == 0 && d.aa <= 3"),
    ("multisampled destination refused", "s.aa <= 3 && d.aa <= 3", "s.aa <= 3 && d.aa == 0"),
    ("aa 4 source accepted", "s.aa <= 3 && d.aa <= 3", "s.aa <= 4 && d.aa <= 3"),
    ("aa 4 destination accepted", "s.aa <= 3 && d.aa <= 3", "s.aa <= 3 && d.aa <= 4"),
    ("source addressed per sample (macro tiled)", "return element_offset(*s.info, s.tm, x, y, s.slice, bpp, s.ci, s.depth);",
     "return Latte::TM_IsMacroTiled(s.tm) && s.aa ? LatteAddrLib::ComputeSurfaceAddrFromCoordMacroTiled(x, y, s.slice, 0, bpp, "
     "s.info->pitch, s.info->height, 1u << s.aa, s.tm, s.depth, 0, 0) : element_offset(*s.info, s.tm, x, y, s.slice, bpp, s.ci, s.depth);"),
    ("log: pair seen twice", "            if (pairs[i] == key) return false;", "            if (pairs[i] == key) return true;"),
    ("log: pair key drops the destination", "(uint64_t(src) << 32) | dst;", "(uint64_t(src) << 32);"),
    ("log: list never full", "        if (numPairs == kPairs) {", "        if (false) {"),
    ("log: window under a second", "return windowNs >= 1000000000ull;", "return windowNs >= 100000000ull;"),
    ("log: window length not kept", "        windowNs = nowNs - windowStartNs;\n", "        windowNs = 1000000000ull;\n        if (nowNs - windowStartNs < windowNs) return false;\n"),
    ("log: window never restarts", "        windowOpen = false;\n", "\n"),
    ("log: max not kept", "        if (copyMs > maxMs) maxMs = copyMs;", "        maxMs = copyMs;"),
    ("log: tiles not summed", "        tiles += copyTiles;", "        tiles = copyTiles;"),
    ("source tile mode not checked", "thin_tiled(s.tm) && thin_tiled(d.tm)", "thin_tiled(d.tm)"),
    ("destination tile mode not checked", "thin_tiled(s.tm) && thin_tiled(d.tm)", "thin_tiled(s.tm)"),
    ("thick 1D accepted", "case 2: case 4:", "case 2: case 3: case 4:"),
    ("2D thick accepted", "case 6: case 8:", "case 6: case 7: case 8:"),
    ("3B thin refused", "case 12: case 14: return true;", "case 12: return true;"),
    ("2D thin1 refused", "case 2: case 4: case 5:", "case 2: case 5:"),
    ("linear accepted", "case 2: case 4:", "case 0: case 2: case 4:"),
    ("word: any 0-prefix off", "return !(v && v[0] == '0' && v[1] == '\\0');", "return !(v && v[0] == '0');"),
    ("word: always on", "return !(v && v[0] == '0' && v[1] == '\\0');", "return true;"),
    ("word: default off", "return !(v && v[0] == '0' && v[1] == '\\0');", "return v && v[0] == '1';"),
    ("word read every call", "static const bool on = word_parse", "const bool on = word_parse"),
    ("word name wrong", 'getenv("YEXP_CPU_COPY_TILES")', 'getenv("YEXP_CPU_COPY_TILE")'),
]


def run(header):
    d = tempfile.mkdtemp(prefix="tilecopy_mut_")
    try:
        os.makedirs(os.path.join(d, "gfx"))
        with open(os.path.join(d, "gfx", "surface_tile_copy.h"), "w") as f:
            f.write(header)
        r = subprocess.run(["bash", TEST], env=dict(os.environ, TILE_COPY_HEADER_DIR=d), capture_output=True, text=True,
                           timeout=300)
        if r.returncode == 0:
            return "pass"
        return "build failed" if "test_tile_copy:" not in r.stdout and "FAIL" not in r.stdout else "fail"
    except subprocess.TimeoutExpired:
        return "fail"
    finally:
        shutil.rmtree(d)


def main():
    base = open(SRC).read()
    if run(base) != "pass":
        print("the unmutated header does not pass")
        return 1
    bad = 0
    for name, old, new in MUTATIONS:
        if base.count(old) != 1:
            print(f"MUTATION NOT APPLICABLE ({base.count(old)} matches): {name}")
            bad += 1
            continue
        got = run(base.replace(old, new))
        ok = got == "fail"
        print(f"{'killed ' if ok else 'SURVIVED'} {name} ({got})")
        bad += not ok
    print(f"{len(MUTATIONS) - bad}/{len(MUTATIONS)} mutants killed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
