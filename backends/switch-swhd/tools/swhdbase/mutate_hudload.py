#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) Mutation check of yexp_hudload.h: every mutant must make test_hudload fail.
import pathlib, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "runtime/src/yexp/yexp_hudload.h"
MUTANTS = [
    ("atoi(v) != 0", "atoi(v) == 0"),
    ("d > (1ull << 62) ? -1", "d > (1ull << 63) ? -1"),
    ("dt <= 0 || di < 0) return -1", "dt < 0 || di < 0) return -1"),
    ("dt <= 0 || di < 0) return -1", "dt <= 0) return -1"),
    ("di >= dt ? 0", "di > dt + 5 ? 0"),
    ("double(dt - di) * 1000.0", "double(di) * 1000.0"),
    ("double(dt) + 0.5);\n}\n// The same", "double(dt));\n}\n// The same"),
    ("dt <= 0 || dr < 0) return -1", "dt <= 0) return -1"),
    ("dr >= dt ? 1000", "dr >= dt ? 999"),
    ("double(dr) * 1000.0", "double(dt - dr) * 1000.0"),
    ("if (sample < 0) return prev;", "if (sample < 0) return sample;"),
    ("prev < 0 ? sample :", "prev <= 0 ? sample :"),
    ("0.5 * (sample - prev)", "0.25 * (sample - prev)"),
    ("!start || !end ||", "!end ||"),
    ("end < start) return false", "end <= start) return false"),
    ("ticks = end - start;", "ticks = end;"),
    ("gpuMs < 0 || frameMs <= 0", "frameMs <= 0"),
    ("p > 100.0 ? 100.0 : p", "p"),
    ("now - startNs >= kWindowNs", "now - startNs > kWindowNs"),
    ("return frames && now", "return now"),
    ("/ 1e6 / double(frames)", "/ 1e6"),
    ("gpuMs / double(gpuFrames)", "gpuMs / double(frames)"),
    ("Window{now, 0, 0, 0}", "Window{now, frames, 0, 0}"),
    ("gpuFrames++;\n", "\n"),
    ("if (v < 0) return \"-\";", "if (v <= 0) return \"-\";"),
    ("i == 3 && v.core[i] < 0", "i == 2 && v.core[i] < 0"),
    ("v.coreFallback ? \"CPU OWN\" : \"CPU\"", "\"CPU\""),
    ("v.gpuUtilPct >= 0", "v.gpuUtilPct > 0"),
    ("number(\"%.0fMHZ\", v.gpuMhz)", "number(\"%.0fMHZ\", v.gpuMs)"),
    ("number(\"%.1f\", v.renderMs)", "number(\"%.1f\", v.mainMs)"),
    ("kGpuSlots = 8", "kGpuSlots = 2"),
    ("before >= kGpuSlots", "before > kGpuSlots"),
    ("before >= kGpuSlots", "before >= 1"),
]


def run(tree):
    exe = tree / "t"
    build = subprocess.run(["c++", "-std=c++20", "-I", str(tree), str(ROOT / "tools/swhdbase/test_hudload.cpp"), "-o", str(exe)],
                           capture_output=True, text=True)
    if build.returncode:
        return "build"
    return "pass" if subprocess.run([str(exe)], capture_output=True).returncode == 0 else "fail"


def main():
    text = SRC.read_text()
    with tempfile.TemporaryDirectory() as tmp:
        tree = pathlib.Path(tmp)
        (tree / "yexp").mkdir()
        dst = tree / "yexp/yexp_hudload.h"
        shutil.copy(SRC, dst)
        if run(tree) != "pass":
            sys.exit("the unmutated test does not pass")
        bad = 0
        for old, new in MUTANTS:
            if text.count(old) != 1:
                print(f"STALE ({text.count(old)} matches): {old!r}")
                bad += 1
                continue
            dst.write_text(text.replace(old, new))
            r = run(tree)
            if r != "fail":
                print(f"{'SURVIVED' if r == 'pass' else 'NO BUILD'}: {old!r} -> {new!r}")
                bad += 1
    print(f"mutate_hudload: {len(MUTANTS) - bad}/{len(MUTANTS)} killed")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
