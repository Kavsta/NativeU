#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p9audio) licence TBD by USER. Mutation check of the audio health tests: each mutation below breaks one rule of
# runtime/src/audio_health.h in a temporary copy (the source tree is never touched); tools/swhdbase/test_audio_health.cpp
# must fail for every one ("build failed" counts as a survivor). Usage: tools/swhdbase/mutate_audio_health.py
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/audio_health.h")
TEST = os.path.join(ROOT, "tools/swhdbase/test_audio_health.cpp")
MUTATIONS = [
    ("max never raised", "while (x > cur && !v.compare_exchange_weak", "while (x < cur && !v.compare_exchange_weak"),
    ("min never lowered", "while (x < cur && !v.compare_exchange_weak(cur, x, std::memory_order_relaxed)) {}\n}\n\nconstexpr",
     "while (false && !v.compare_exchange_weak(cur, x, std::memory_order_relaxed)) {}\n}\n\nconstexpr"),
    ("underrun at equal", "if (have < want) {", "if (have <= want) {"),
    ("underrun frames wrong", "underrun_frames.fetch_add(want - have,", "underrun_frames.fetch_add(want,"),
    ("ring max not kept", "store_max(ring_max, have);", ""),
    ("ring min not kept", "store_min(ring_min, have);", ""),
    # (late_ns <= 0 -> < 0 is an equivalent mutant: a zero lateness raises no max and passes no threshold; not listed)
    ("late threshold", "if (late_ns > 3000000)", "if (late_ns >= 3000000)"),
    ("late max not kept", "store_max(ax_late_max_ns, uint64_t(late_ns));", ""),
    ("dry at equal", "if (gap_ns > queue_ns)", "if (gap_ns >= queue_ns)"),
    ("drained not counted", "if (extra) out_drained.fetch_add(extra,", "if (extra) out_drained.fetch_add(1,"),
    ("gap max not kept", "store_max(out_gap_max_ns, gap_ns);", ""),
    ("overrun as wake", "if (!slept) {", "if (false) {"),
    ("overrun max not kept", "if (late_ns > 0) store_max(ax_overrun_max_ns, uint64_t(late_ns));", ""),
    ("overrun not counted", "ax_overruns.fetch_add(1, std::memory_order_relaxed);", ""),
    ("take keeps overruns", "s.ax_overruns = ax_overruns.exchange(0,", "s.ax_overruns = ax_overruns.load("),
    ("take keeps pulls", "s.pulls = pulls.exchange(0,", "s.pulls = pulls.load("),
    ("take min not reset", "s.ring_min = ring_min.exchange(kNone,", "s.ring_min = ring_min.exchange(0,"),
    ("take keeps dry", "s.out_dry = out_dry.exchange(0,", "s.out_dry = out_dry.load("),
    ("take keeps late max", "s.ax_late_max_ns = ax_late_max_ns.exchange(0,", "s.ax_late_max_ns = ax_late_max_ns.load("),
    ("drain ignores word", "if (!drain || extra + 1 >= buffers) return extra;", "if (extra + 1 >= buffers) return extra;"),
    ("drain unbounded", "if (!drain || extra + 1 >= buffers) return extra;", "if (!drain) return extra;"),
    ("drain one short", "extra + 1 >= buffers", "extra + 2 >= buffers"),
    ("drain never asks", "if (!next_released(b)) return extra;", "return extra;"),
    ("drain counts none", "        ++extra;\n    }\n}", "    }\n}"),
    ("prio 1 ties the game sound threads", "return 0x2A;", "return 0x2B;"),
    ("prio low bound", "v >= 28 && v <= 43", "v >= 27 && v <= 43"),
    ("prio high bound", "v >= 28 && v <= 43", "v >= 28 && v <= 44"),
    ("prio trailing junk", "if (!end || *end || end == s) return 0;", "if (!end || end == s) return 0;"),
    ("prio 1x allowed", "if (s[0] == '1' && !s[1]) return 0x2A;", "if (s[0] == '1') return 0x2A;"),
    ("drain 00 off", "s[0] == '0' && !s[1]", "s[0] == '0'"),
    ("drain default off", "return !(s && s[0] == '0' && !s[1]);", "return s && !(s[0] == '0' && !s[1]);"),
]

def run(header):
    d = tempfile.mkdtemp(prefix="audiohealth_mut_")
    try:
        with open(os.path.join(d, "audio_health.h"), "w") as f: f.write(header)
        exe = os.path.join(d, "t")
        c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-w", "-I", d, TEST, "-o", exe],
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
