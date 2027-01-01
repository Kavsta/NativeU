#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# (yoshi-post-1231) Mutation check of runtime/tools/yexp_postcut_test.cpp: each mutation breaks one rule of
# runtime/src/gfx/deko/postcut.h in a temporary copy (the tree is never touched); the test must fail for every one.
# Usage: tools/swhdbase/mutate_postcut.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MUTATIONS = [
    ("word: any value on", 'return v && !strcmp(v, "1");', "return v && *v;"),
    ("word: prefix on", 'return v && !strcmp(v, "1");', "return v && v[0] == '1';"),
    ("mirror: word ignored", "return word && src && src == tvNoted;", "return src && src == tvNoted;"),
    ("mirror: any buffer", "return word && src && src == tvNoted;", "return word && src && tvNoted;"),
    ("mirror: null src", "return word && src && src == tvNoted;", "return word && src == tvNoted;"),
    ("pick: 31 frames", "constexpr uint64_t kRecent = 30;", "constexpr uint64_t kRecent = 31;"),
    ("pick: 29 frames", "constexpr uint64_t kRecent = 30;", "constexpr uint64_t kRecent = 29;"),
    ("pick: mirror lasts", "mirrorFrame && mirrorFrame == frame && mirrorFrame > copyFrame", "mirrorFrame && frame - mirrorFrame <= kRecent && mirrorFrame > copyFrame"),
    ("pick: mirror >= copy", "mirrorFrame == frame && mirrorFrame > copyFrame", "mirrorFrame == frame && mirrorFrame >= copyFrame"),
    ("pick: mirror order ignored", "mirrorFrame && mirrorFrame == frame && mirrorFrame > copyFrame", "mirrorFrame && mirrorFrame == frame"),
    ("pick: mirror never", "if (mirrorFrame && mirrorFrame == frame", "if (false && mirrorFrame == frame"),
    ("pick: old copy after mirror", "    if (mirrorFrame > copyFrame) return PadPick::kNone;\n", ""),
    ("pick: old mirror shows tv", "if (mirrorFrame > copyFrame) return PadPick::kNone;", "if (mirrorFrame > copyFrame) return PadPick::kTv;"),
    ("gap: own frame", "&& frame > mirrorFrame;", "&& frame >= mirrorFrame;"),
    ("gap: copy ignored", "return mirrorFrame && mirrorFrame > copyFrame && frame > mirrorFrame;", "return mirrorFrame && frame > mirrorFrame;"),
    ("gap: never", "return mirrorFrame && mirrorFrame > copyFrame && frame > mirrorFrame;", "return false;"),
    ("gap: no mirror", "return mirrorFrame && mirrorFrame > copyFrame && frame > mirrorFrame;", "return mirrorFrame >= copyFrame && frame > mirrorFrame;"),
    ("keep: any frame", "return mirrorFrame && mirrorFrame == frame; }", "return mirrorFrame != 0; }"),
    ("keep: never", "return mirrorFrame && mirrorFrame == frame; }", "return false; }"),
    ("keep: no mirror", "return mirrorFrame && mirrorFrame == frame; }", "return mirrorFrame == frame; }"),
    ("pick: copy valid ignored", "if (copyValid && copyFrame", "if (copyFrame"),
    ("pick: copy zero", "if (copyValid && copyFrame && frame", "if (copyValid && frame"),
    ("pick: copy age", "frame - copyFrame <= kRecent) return PadPick::kKeep;", "frame - copyFrame < kRecent) return PadPick::kKeep;"),
    ("plain: word ignored", "return word && fsr == 0", "return fsr == 0"),
    ("plain: fsr ignored", "return word && fsr == 0 &&", "return word && fsr != 1 &&"),
    ("plain: encode ignored", "&& !encode &&", "&&"),
    ("plain: srgb ignored", "&& !srgb &&", "&&"),
    ("plain: contrast ignored", "grade[1] == 1.0f && ", ""),
    ("plain: saturation ignored", "grade[2] == 1.0f && ", ""),
    ("plain: gamma ignored", " && grade[3] == 1.0f;", ";"),
    ("plain: exposure required", "grade && grade[1] == 1.0f", "grade && grade[0] == 1.0f && grade[1] == 1.0f"),
]
TARGETS = [
    ("runtime/src/gfx/deko/postcut.h", "src/gfx/deko/postcut.h", "runtime/tools/yexp_postcut_test.cpp", "tools/yexp_postcut_test.cpp", MUTATIONS),
]


def run(header, hrel, test, trel):
    d = tempfile.mkdtemp(prefix="postcut_mut_")
    try:
        os.makedirs(os.path.dirname(os.path.join(d, hrel)))
        os.makedirs(os.path.join(d, "tools"))
        with open(os.path.join(d, hrel), "w") as f: f.write(header)
        shutil.copy(os.path.join(ROOT, test), os.path.join(d, trel))
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-fsanitize=address,undefined",
                            os.path.join(d, trel), "-o", exe], capture_output=True, text=True)
        if c.returncode: return "build failed"
        r = subprocess.run([exe], capture_output=True, text=True, timeout=120)
        return "pass" if r.returncode == 0 else "fail"
    except subprocess.TimeoutExpired:
        return "fail"
    finally:
        shutil.rmtree(d)


def main():
    killed = total = 0
    for header, hrel, test, trel, muts in TARGETS:
        src = open(os.path.join(ROOT, header)).read()
        base = run(src, hrel, test, trel)
        if base != "pass":
            print(f"{test}: the unmutated test does not pass: {base}")
            return 2
        for name, old, new in muts:
            if src.count(old) != 1:
                print(f"MUTATION NOT APPLICABLE ({src.count(old)} matches): {name}")
                return 2
            r = run(src.replace(old, new), hrel, test, trel)
            ok = r != "pass"
            killed += ok
            total += 1
            print(f"{'killed ' if ok else 'SURVIVED'} {name} ({r})")
    print(f"{killed}/{total} killed")
    return 0 if killed == total else 1


if __name__ == "__main__":
    sys.exit(main())
