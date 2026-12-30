#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0: new file of the Yoshi Switch base.
"""The no-gaps gate on a run's log(s): nothing the game asked for may be skipped, stood in for or compiled live.

  check_gaps.py [--allow CLASS[,CLASS...]] [--allow-file F] [--table] yexp.log...

Reads the stats windows ("[yexp] backend frames=N ..." + "[yexp] work (per frame) k=v ...", and the raw counts of
"[yexp] gaps (window) k=N", which win over rate x frames, and of the exit's "[yexp] gaps (final) swaps=N ...") and the one-off log
lines of the deko3d backend / GX2 front end. A gap is one of these CLASSES (names are the counter names where one
exists):
  gx2_skip_so gx2_skip_gs gx2_skip_shader gx2_skip_unsup gx2_skip_other gx2_fmt_unsup gx2_pm4_unhandled
  so_cpu_refused so_cpu_vdiff gs_not_ready unimpl_imports rect_refused so_cpu_reuse_vdiff
                  counters, any window > 0 (printed per frame with 2 decimals: a rate under 0.005 reads 0)
  live            a shader not loaded from a cache ([dk-want] ... queued|compiled|failed), shaders_compiled > 0,
                  or draws skipped for a pending shader
  pack            the pack is not this NRO's (stamp / compiler mismatch: anything missing from it compiles live)
  failed          a shader that failed to translate or compile (its draws are skipped)
  prim            draws with an unsupported primitive type
  standin         a stand-in or a dropped operation: null texture, copy/blit/clear/CopySurface not done,
                  unsupported surface format, a backend exception, vertex data not fetched, a rescale or
                  mip chain not kept/used, a surface not written back for the CPU (PM4: gx2_pm4_unhandled)
  dropped         GX2 commands dropped: display list full / overflow / corrupt command, unknown patch type
  fatal           a deko3d error or an unimplemented instruction (the run ended)
  unimpl          the exit table names unimplemented imports
  stub            the exit's "[gx2-stub-table]" names a GX2 call answered without work that the game needed:
                  GX2SetComputeShader, GX2SetAAMode(MSAA). Every other stub is information: tessellated draws use
                  primitive types the renderer skips (prim / gx2_skip_unsup), geometry-shader draws without GS
                  support count gx2_skip_gs, and the game sets the GS ring buffers at start-up either way
A waiver is CLASS (the whole class), CLASS:TEXT (only the rows whose every detail contains TEXT, e.g. prim:17) or
CLASS@SCENE (only scenes starting with SCENE, e.g. gx2_skip_unsup@title).
Reported, never a gap: gx2_stub_calls, gx2_pm4_empty (packets that set nothing), gx2_skip_benign (no target or
empty scissor), dk_translations after the boot (records miss: decompiler
CPU time, the DKSH can still come from the pack), intentional skips (GamePad / TV picture only, AO pass).

Exit 0 = GAPS PASS, 1 = GAPS FAIL (an un-allowed gap, even in a log without a stats window), 2 = NO DATA (no
stats window and no gap), 3 = bad usage. One summary line per
log: "GAPS PASS|FAIL|NODATA <path>: class=total(where) ...". --table prints every gap per scene.
The scene of a window is the last "[route] ... mark NAME" (else the last stage file) before it; "boot" before any."""
import argparse
import re
import sys

COUNTER_CLASSES = ("gx2_skip_so", "gx2_skip_gs", "gx2_skip_shader", "gx2_skip_unsup", "gx2_skip_other",
                   "gx2_fmt_unsup", "gx2_pm4_unhandled", "so_cpu_refused", "so_cpu_vdiff", "gs_not_ready",
                   "unimpl_imports", "rect_refused", "so_cpu_reuse_vdiff")
LINE_CLASSES = ("live", "pack", "failed", "prim", "standin", "dropped", "unimpl", "fatal", "stub")
CLASSES = COUNTER_CLASSES + LINE_CLASSES
INFO_COUNTERS = ("gx2_stub_calls", "dk_translations", "gx2_pm4_empty", "gx2_skip_benign")
# stubs that mean missing work
WORK_STUBS = ("GX2SetComputeShader", "GX2SetAAMode(MSAA)")

BACKEND = re.compile(r"\[yexp\] backend frames=(\d+)")
WORK = re.compile(r"\[yexp\] work \(per frame\) (.*)")
KV = re.compile(r"([a-z0-9_]+)=(-?[0-9.]+)")
COMPILED = re.compile(r"\[yexp\] backend .*?\bshaders_compiled=(\d+)")
FINAL = re.compile(r"\[yexp\] gaps \(final\) swaps=(\d+)(.*)")
RAW = re.compile(r"\[yexp\] gaps \(window\) (.*)")
SWAPS = re.compile(r"\[yexp\] frame swaps=\d+\.\.\d+ n=(\d+)")
STUB = re.compile(r"\[gx2-stub-table\] (GX2\S+) +(\d+)")
MARK = re.compile(r"\[route\] swap \d+: mark (\S+)")
STAGE = re.compile(r"\[yexp\] scene file \S*/stage/(map\d+)\.gfa")
WANT = re.compile(r"\[dk-want\] (vs|ps|gs) ([0-9a-f]{16}) ([a-z-]+)")
PENDING = re.compile(r"\[dk\] shaders: .*?; (\d+) draws skipped for a pending shader")
UNIMPL = re.compile(r"\[unimpl-table\] (\d+) unimplemented imports hit")
# one-off lines: (class, pattern). Order matters only for the report.
LINES = (
    ("pack", re.compile(r"\[yexp-pack\] !!! PACK MISMATCH !!! (?!\d+ problem)(.*)")),
    ("failed", re.compile(r"\[dk\] (.*?): .*; its draws are skipped")),
    ("failed", re.compile(r"\[dk\] draws with the failed (.*) skipped")),
    ("fatal", re.compile(r"\[dk\] (deko3d error in \S+)")),
    ("fatal", re.compile(r"(unimplemented instruction) [0-9A-Fa-f]+ at")),
    ("dropped", re.compile(r"\[gx2\] (display list) at \S+ \(\d+ bytes\) is full; its further commands are dropped")),
    ("dropped", re.compile(r"\[gx2\] (display list overflow) at")),
    ("dropped", re.compile(r"\[gx2\] (corrupt display list command)")),
    ("dropped", re.compile(r"\[yexp-gx2\] (GX2CopyDisplayList) \S+: corrupt command")),
    ("dropped", re.compile(r"\[yexp-gx2\] GX2PatchDisplayList: (unknown patch type \d+)")),
    ("standin", re.compile(r"\[dk\] (vertex (?:buffer|format|attribute offset) \S+).*not fetched")),
    ("standin", re.compile(r"\[dk\] (rescale) of .*contents not kept")),
    ("standin", re.compile(r"\[dk\] (mip chain) of .* not used")),
    ("standin", re.compile(r"\[dk\] .* is (not written back to guest memory) for the CPU")),
    ("prim", re.compile(r"\[dk\] draws with the unsupported primitive type (\S+) skipped")),
    ("standin", re.compile(r"\[dk\] (null texture): ")),
    ("standin", re.compile(r"\[dk\] (copy_image) .* skipped")),
    ("standin", re.compile(r"\[dk\] (blit) .* skipped")),
    ("standin", re.compile(r"\[dk\] (color clear) of .* skipped")),
    ("standin", re.compile(r"\[dk\] (GX2CopySurface with format conversion) is not supported")),
    ("standin", re.compile(r"\[dk\] (unsupported CPU GX2CopySurface) format")),
    ("standin", re.compile(r"\[dk\] (unsupported GX2 surface format \S+)")),
    ("standin", re.compile(r"\[dk\] ((?:color clear|depth clear|draw|flush|gpu idle|invalidate|scan copy|surface copy"
                           r"|wait) skipped): ")),
)


class Report:
    def __init__(self):
        self.windows = 0
        self.gaps = {}     # class -> {scene: [total, max per frame, detail set]}
        self.info = {}     # counter -> {scene: max per frame}
        self.stub_table = False  # the exit printed it (not after a fault, a crash or a killed process)

    def add(self, cls, scene, amount, rate=0.0, detail=None):
        row = self.gaps.setdefault(cls, {}).setdefault(scene, [0.0, 0.0, set()])
        row[0] += amount
        row[1] = max(row[1], rate)
        if detail:
            row[2].add(detail)

    def total(self, cls):
        return sum(r[0] for r in self.gaps.get(cls, {}).values())


def scan(text):
    rep = Report()
    mark, stage, frames, booted = "boot", "", 0, False
    scene = mark
    swaps, raw, stubs = 0, {}, []
    for line in text.splitlines():
        m = MARK.search(line)
        if m:
            mark, stage, booted = m[1], "", True
            scene = mark
            continue
        m = STAGE.search(line)
        if m:
            stage = m[1]
            scene = "%s:%s" % (mark, stage)
            continue
        m = SWAPS.search(line)
        if m:
            swaps = int(m[1])
            continue
        m = FINAL.search(line)
        if m:  # the swaps after the last window: a window of its own
            rep.windows += 1
            for k, v in KV.findall(m[2]):
                if k in COUNTER_CLASSES:
                    rep.add(k, scene, int(float(v)), int(float(v)) / max(int(m[1]), 1))
            continue
        m = RAW.search(line)
        if m:
            raw = {k: (int(float(v)), scene) for k, v in KV.findall(m[1]) if k in COUNTER_CLASSES}
            continue
        if "[gx2-stub-table] " in line:
            rep.stub_table = True
        m = STUB.search(line)
        if m:
            if int(m[2]):
                stubs.append((m[1], int(m[2]), scene))
            continue
        m = BACKEND.search(line)
        if m:
            frames = int(m[1])
            m2 = COMPILED.search(line)
            if m2 and int(m2[1]):
                rep.add("live", scene, int(m2[1]), detail="shaders_compiled")
            continue
        m = WORK.search(line)
        if m:
            rep.windows += 1
            n = max(swaps or frames, 1)
            for k, (count, _) in raw.items():
                rep.add(k, scene, count, count / n)
            for k, v in KV.findall(m[1]):
                rate = float(v)
                if k in raw:
                    continue
                if k in COUNTER_CLASSES and rate > 0:
                    rep.add(k, scene, rate * n, rate)
                elif k in INFO_COUNTERS and rate > 0 and (k != "dk_translations" or booted):
                    s = rep.info.setdefault(k, {})
                    s[scene] = max(s.get(scene, 0.0), rate)
            frames, swaps, raw = 0, 0, {}
            continue
        m = WANT.search(line)
        if m:
            if m[3] == "failed":
                rep.add("failed", scene, 1, detail="%s %s %s" % (m[1], m[2], m[3]))
            elif not m[3].startswith("loaded-"):
                rep.add("live", scene, 1, detail="%s %s %s" % (m[1], m[2], m[3]))
            continue
        m = PENDING.search(line)
        if m:
            if int(m[1]):
                rep.add("live", scene, int(m[1]), detail="draws skipped for a pending shader")
            continue
        m = UNIMPL.search(line)
        if m:
            if int(m[1]):
                rep.add("unimpl", scene, int(m[1]), detail="unimplemented imports")
            continue
        for cls, pat in LINES:
            m = pat.search(line)
            if m:
                rep.add(cls, scene, 1, detail=m[1].strip()[:80])
                break
    for k, (count, where) in raw.items():  # a log cut between the raw counts and their work line
        rep.add(k, where, count, count)
    for name, count, where in stubs:
        if name in WORK_STUBS:
            rep.add("stub", where, count, detail=name)
        else:
            rep.info.setdefault("stub:" + name, {})[where] = count
    return rep


def waived(cls, scene, details, allowed):
    """a gap row is waived by CLASS, CLASS:TEXT (every detail contains TEXT) or CLASS@SCENE (scene prefix)"""
    for w in allowed:
        if w == cls:
            return True
        if w.startswith(cls + ":"):
            text = w[len(cls) + 1:]
            if details and all(text in d for d in details):
                return True
        if w.startswith(cls + "@") and scene.startswith(w[len(cls) + 1:]):
            return True
    return False


def summary(rep, allowed):
    """('PASS'|'FAIL'|'NODATA', [class words]); a word starts with ~ when all its rows are waived"""
    words, bad = [], False
    for cls in CLASSES:
        if cls not in rep.gaps:
            continue
        rows = rep.gaps[cls]
        where = ",".join(sorted(rows))
        tot = rep.total(cls)
        all_waived = all(waived(cls, sc, r[2], allowed) for sc, r in rows.items())
        bad = bad or not all_waived
        words.append("%s%s=%s(%s)" % ("~" if all_waived else "", cls, ("%.0f" % tot) if tot >= 1 else "%.2f" % tot,
                                      where))
    if bad:
        return "FAIL", words
    if not rep.windows:
        return "NODATA", words
    return "PASS", words


def table(rep):
    out = []
    for cls in CLASSES:
        for scene, (tot, peak, det) in sorted(rep.gaps.get(cls, {}).items()):
            out.append("  %-18s %-22s total=%-8.0f max_f=%-7.2f %s" % (cls, scene, tot, peak, "; ".join(sorted(det))[:160]))
    for k, rows in sorted(rep.info.items()):
        for scene, peak in sorted(rows.items()):
            what = "calls=%d" if k.startswith("stub:") else "max_f=%.2f"  # a stub row is the exit table's total
            out.append(("  (info) %-11s %-22s " + what) % (k, scene, peak))
    return out


def gaps_line(text, allowed=()):
    """the one-line verdict for a run queue: 'GAPS PASS' / 'GAPS FAIL n: ...' / 'GAPS NODATA'"""
    state, words = summary(scan(text), set(allowed))
    n = sum(1 for w in words if not w.startswith("~"))
    if state == "FAIL":
        return "GAPS FAIL %d: %s" % (n, " ".join(words))
    return ("GAPS %s %s" % (state, " ".join(words))).rstrip()


def parse_allow(values, files):
    allowed = set()
    for v in values or ():
        allowed.update(x for x in v.split(",") if x)
    for path in files or ():
        with open(path) as f:
            for ln in f:
                ln = ln.split("#", 1)[0].strip()
                if ln:
                    allowed.add(ln.split()[0])
    unknown = {w for w in allowed if re.split(r"[:@]", w, 1)[0] not in CLASSES}
    if unknown:
        print("check_gaps: unknown class(es): %s" % " ".join(sorted(unknown)), file=sys.stderr)
        sys.exit(3)
    return allowed


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--allow", action="append", help="classes that do not fail (comma separated)")
    ap.add_argument("--allow-file", action="append", help="file of waived classes, one per line (# comments)")
    ap.add_argument("--table", action="store_true", help="every gap per scene")
    ap.add_argument("logs", nargs="+")
    a = ap.parse_args(argv)
    allowed = parse_allow(a.allow, a.allow_file)
    failed = empty = False
    for path in a.logs:
        with open(path, errors="replace") as f:
            rep = scan(f.read())
        state, words = summary(rep, allowed)
        print("GAPS %s %s%s%s" % (state, path, (": " + " ".join(words)) if words else "",
                                  "" if rep.stub_table else " [stubs not checked: no [gx2-stub-table]]"))
        if a.table:
            for ln in table(rep):
                print(ln)
        failed, empty = failed or state == "FAIL", empty or state == "NODATA"
    return 1 if failed else 2 if empty else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
