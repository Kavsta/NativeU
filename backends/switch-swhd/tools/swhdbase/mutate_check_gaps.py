# SPDX-License-Identifier: MPL-2.0 (MPL-2.0)
"""Mutation check of check_gaps.py: each mutant must make test_check_gaps.py fail.
    python3 -I tools/swhdbase/mutate_check_gaps.py"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "check_gaps.py")).read()
MUTANTS = [
    ('"gx2_skip_so", "gx2_skip_gs"', '"gx2_skip_gs"'),
    ('"gx2_fmt_unsup", "gx2_pm4_unhandled"', '"gx2_fmt_unsup"'),
    ('"so_cpu_refused", "so_cpu_vdiff", "gs_not_ready"', '"so_cpu_refused", "so_cpu_vdiff"'),
    ('"unimpl_imports", "rect_refused", "so_cpu_reuse_vdiff")', '"unimpl_imports")'),
    ('if k in COUNTER_CLASSES and rate > 0:', 'if k in COUNTER_CLASSES and rate > 1:'),
    ('rep.add(k, scene, rate * n, rate)', 'rep.add(k, scene, rate, rate)'),
    ('n = max(swaps or frames, 1)', 'n = swaps or frames'),
    ('            frames, swaps, raw = 0, 0, {}\n            continue', '            continue'),
    ('row[1] = max(row[1], rate)', 'row[1] = rate'),
    ('row[0] += amount', 'row[0] = amount'),
    ('(k != "dk_translations" or booted)', 'True'),
    ('mark, stage, booted = m[1], "", True', 'mark, stage, booted = m[1], "", False'),
    ('scene = "%s:%s" % (mark, stage)', 'scene = stage'),
    ('            scene = mark\n            continue', '            continue'),
    ('if m2 and int(m2[1]):', 'if False:'),
    ('if not m[3].startswith("loaded-"):', 'if not m[3].startswith("loaded"):\n                pass\n            if False:'),
    ('            if int(m[1]):\n                rep.add("live"', '            if True:\n                rep.add("live"'),
    ('rep.add("unimpl", scene, int(m[1])', 'rep.add("unimpl", scene, 1'),
    ('(?!\\d+ problem)', ''),
    ('    ("prim", re.compile', '    ("standin", re.compile'),
    ('("standin", re.compile(r"\\[dk\\] (null texture): ")),', ''),
    ('|wait) skipped): ")),', ') skipped): ")),'),
    ('detail=m[1].strip()[:80])\n                break\n', 'detail=m[1].strip()[:80])\n'),
    ('bad = bad or not all_waived', 'bad = bad or all_waived'),
    ('    if not rep.windows:\n        return "NODATA", words', ''),
    ('    if bad:\n        return "FAIL", words\n    if not rep.windows', '    if not rep.windows'),
    ('    return "PASS", words\n', '    return "FAIL" if words else "PASS", words\n'),
    ('if details and all(text in d', 'if all(text in d'),
    ('all(text in d for d in details)', 'any(text in d for d in details)'),
    ('scene.startswith(w[len(cls) + 1:])', 'w[len(cls) + 1:] in scene'),
    ('if w.startswith(cls + "@")', 'if "@" in w'),
    ('if w.startswith(cls + ":")', 'if ":" in w'),
    ('all(waived(cls, sc, r[2], allowed)', 'any(waived(cls, sc, r[2], allowed)'),
    ('re.split(r"[:@]", w, 1)[0] not in CLASSES', 'w.split(":")[0] not in CLASSES'),
    ('            if m[3] == "failed":', '            if False:'),
    ('    ("fatal", re.compile(r"\\[dk\\] (deko3d error in \\S+)")),', ''),
    ('    ("dropped", re.compile(r"\\[gx2\\] (display list overflow) at")),', ''),
    ('(?:buffer|format|attribute offset)', '(?:buffer|format)'),
    ('("%.0f" % tot) if tot >= 1', '("%.0f" % tot) if tot >= 0'),
    ('n = sum(1 for w in words if not w.startswith("~"))', 'n = len(words)'),
    ('ln = ln.split("#", 1)[0].strip()', 'ln = ln.strip()'),
    ('allowed.add(ln.split()[0])', 'allowed.add(ln)'),
    ('        sys.exit(3)', '        sys.exit(1)'),
    ('return 1 if failed else 2 if empty else 0', 'return 2 if empty else 1 if failed else 0'),
    ('failed, empty = failed or state == "FAIL", empty or state == "NODATA"', 'failed, empty = state == "FAIL", empty or state == "NODATA"'),
    ('allowed.update(x for x in v.split(",") if x)', 'allowed.add(v)'),
    ('            rep.windows += 1\n            for k, v in KV.findall(m[2]):', '            for k, v in KV.findall(m[2]):'),
    ('                if k in COUNTER_CLASSES:\n                    rep.add(k, scene, int', '                if True:\n                    rep.add(k, scene, int'),
    ('int(float(v)) / max(int(m[1]), 1)', 'int(float(v))'),
    ('            rep.stub_table = True', '            pass'),
    ('"" if rep.stub_table else', '"" if True else'),
    ('n = max(swaps or frames, 1)', 'n = max(frames, 1)'),
    ('frames, swaps, raw = 0, 0, {}', 'frames, raw = 0, {}'),
    ('frames, swaps, raw = 0, 0, {}', 'frames, swaps = 0, 0'),
    ('                if k in raw:\n                    continue\n', ''),
    ('rep.add(k, scene, count, count / n)', 'rep.add(k, scene, count, count)'),
    ('if k in COUNTER_CLASSES}', '}'),
    ('    for k, (count, where) in raw.items():  # a log cut', '    for k, (count, where) in ():  # a log cut'),
    ('if name in WORK_STUBS:', 'if True:'),
    ('what = "calls=%d" if k.startswith("stub:") else "max_f=%.2f"', 'what = "max_f=%.2f"'),
    ('if name in WORK_STUBS:', 'if False:'),
    ('WORK_STUBS = ("GX2SetComputeShader", "GX2SetAAMode(MSAA)")', 'WORK_STUBS = ("GX2SetComputeShader",)'),
    ('WORK_STUBS = ("GX2SetComputeShader", "GX2SetAAMode(MSAA)")', 'WORK_STUBS = ("GX2SetAAMode(MSAA)",)'),
    ('            if int(m[2]):\n                stubs.append', '            if True:\n                stubs.append'),
    ('            rep.info.setdefault("stub:" + name, {})[where] = count', '            pass'),
    ('"dk_translations", "gx2_pm4_empty", "gx2_skip_benign")', '"dk_translations")'),
]


def main():
    killed = 0
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print(f"mutant {i}: pattern not unique/found: {a!r}")
            return 2
        d = tempfile.mkdtemp()
        try:
            open(os.path.join(d, "check_gaps.py"), "w").write(SRC.replace(a, b))
            shutil.copy(os.path.join(HERE, "test_check_gaps.py"), d)
            r = subprocess.run([sys.executable, "-I", os.path.join(d, "test_check_gaps.py")], capture_output=True)
            dead = r.returncode != 0
            killed += dead
            print(("killed  " if dead else "SURVIVED ") + f"{i}: {a.strip()!r} -> {b.strip()!r}")
        finally:
            shutil.rmtree(d)
    print(f"{killed}/{len(MUTANTS)} killed")
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
