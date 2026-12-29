#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER: new file of the Yoshi Switch base.
"""The headless (null renderer) build has no audio_out.cpp: scbl/stubs.cpp must define every audio:: function that the
yexp sources call (a missing one is a link error only the headless macOS build sees; master_volume was one).

  test_headless_audio.py [repo-root]
"""
import pathlib
import re
import sys


def block(stubs):
    """the text of the headless `namespace audio { ... }` block of scbl/stubs.cpp"""
    m = re.search(r"^namespace audio \{$(.*?)^\}  // namespace audio$", stubs, re.M | re.S)
    return m[1] if m else ""


def missing(header, stubs, sources):
    """names declared in audio_out.h, called as audio::name( in the sources, without a stub body"""
    declared = set(re.findall(r"^[\w:<>\s\*&]+?\b(\w+)\([^;{]*\);", header, re.M))
    called = {n for s in sources for n in re.findall(r"\baudio::(\w+)\s*\(", s)}
    body = block(stubs)
    return sorted(n for n in called & declared if not re.search(r"\b%s\([^;{]*\)\s*\{" % n, body))


def main(root):
    src = pathlib.Path(root) / "runtime/src"
    sources = [p.read_text(errors="replace") for p in sorted((src / "yexp").rglob("*.cpp"))]
    header = (src / "audio_out.h").read_text()
    stubs = (src / "scbl/stubs.cpp").read_text()
    bad = missing(header, stubs, sources)
    assert block(stubs), "no headless audio block in scbl/stubs.cpp"
    # the check itself: it must see master_volume as called, and fail without its stub
    cut = re.sub(r"^float master_volume\(\).*\n", "", stubs, flags=re.M)
    assert missing(header, cut, sources) == ["master_volume"], missing(header, cut, sources)
    if bad:
        print("FAIL: no headless stub for audio::" + ", audio::".join(bad))
        return 1
    print("headless audio stubs: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parents[2]))
