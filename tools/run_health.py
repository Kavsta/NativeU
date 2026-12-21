#!/usr/bin/env python3
"""run_health: one HEALTH line for a finished native-runner run of any nWiiU title (the Wii U counterpart of nativeps5 `nps5 health`).
Standard library only; no game content, no title names: every rule reads the runner's own log lines.

  run_health.py LOG|RUN_DIR... [--rc N] [--exit-swap N] [--fps-min F] [--frames DIR] [--kind play|prepare] [--json] [--strict] [--quiet]
              [--record FILE]

Prints ONE line per log
  HEALTH <OK|WARN|FAIL> live=T/P/A stalls=N(Mms) list=<entries|none> prewarm=<built>/<failed> skipped=N unresolved=N variants=B/L crash=none|N exit=<swap|no> frozen=no|FROZEN fps=F speed=R
plus indented FAIL / WARN / info reasons. A RUN_DIR stands for its *.log files (each judged on its own). Exit 0 (OK / WARN), 1 any FAIL
(--strict: or WARN), 2 usage. smoke_all.sh prints it for every scored run and counts a FAIL in its verdict; pm_shadergate.py stays the
release gate for live compiles (here a live compile is a WARN, the gate decides).

FAIL: a crash line (guest fault, segfault, abort, panic, ...), --rc not 0 or 124, --exit-swap not reached, the shader list refused / pipelines
  failed to build / prewarm entries failed, scan variants rebuilt B < L, the prepare hold missing (hold=0), a frozen run (the last 3 FPS lines at
  the same swap, or the last 4 frame dumps of --frames byte-identical over more than 10 s), fps below --fps-min.
WARN: any live compile (translate / pipeline / async, also SHADER-LIVE lines after the last count line), stalls > 0, no SHADER-LIVE-COUNT line in a
  play run, list entries skipped (deadline / nothing to build from), unresolved records, scan not clean, no prepare card line when a list loaded.
A prepare run (--kind prepare, or a log with a SHADER-PREPARE line and no FPS line) is judged without the live-compile and frozen rules.
--record FILE appends one TSV row (log, verdict, live, stalls, built, failed, fps, speed) once per log name: the history of a build."""
import hashlib, json, os, re, sys

CRASH_RE = re.compile(r"(GuestFault|guest fault|Segmentation fault|Bus error|Abort trap|terminate called|"
                      r"STOP unsupported|unhandled exception|FATAL|Assertion failed|panic:)", re.IGNORECASE)
FPS_RE = re.compile(r"^FPS .*\|\s*([0-9.]+) fps \|.*\| swap (\d+)")
PACE_RE = re.compile(r"^PACE-STATS .*guest_time_ratio=([0-9.]+)")
EXIT_RE = re.compile(r"^EXIT-SWAP swap=(\d+)")
LIVE_COUNT = re.compile(r"SHADER-LIVE-COUNT translate=(\d+) pipeline=(\d+) async=(\d+) stalls=(\d+) stall_ms=(\d+) swap=(\d+) at=(\S*)")
LIVE_LINE = re.compile(r"^SHADER-LIVE (translate|pipeline) ", re.M)
LIST_OK = re.compile(r"SHADER-PREWARM-LIST list ok entries=(\d+)")
LIST_REFUSED = re.compile(r"SHADER-PREWARM-LIST list refused: (.*)")
LIST_DONE = re.compile(r"SHADER-PREWARM-LIST built=(\d+) staged=(\d+) skipped=(\d+) failed=(\d+)"
                       r"(?: ps_exact=(\d+) unresolved_vs=(\d+) unresolved_ps=(\d+) unresolved_legacy=(\d+))?")
PREWARM = re.compile(r"SHADER-PREWARM entries=(\d+) built=(\d+) skipped=(\d+) failed=(\d+) hold=(\d) ms=(\d+)")
PREPARE = re.compile(r"SHADER-PREPARE scan_ms=(\d+) prewarm_ms=(\d+) total_ms=(\d+) hold=(\d)")
SCAN = re.compile(r"SHADER-PREPARE-SCAN ran=(\d)(.*)")
FIRST = re.compile(r"SHADER-FIRSTFRAME ms=(\d+)")
FROZEN_FPS_LINES = 3
FROZEN_FRAMES, BURST_S = 4, 10
HIST_COLS = ["log", "verdict", "live", "stalls", "built", "failed", "fps", "speed"]


def last(rx, text):
    m = None
    for m in rx.finditer(text):
        pass
    return m


def median(v):
    v = sorted(v)
    n = len(v)
    return None if not n else (v[n // 2] if n % 2 else (v[n // 2 - 1] + v[n // 2]) / 2.0)


def frozen_frames(d):
    """'n/a' | 'no' | 'burst' | 'FROZEN' for the frame dumps (*.bmp / *.png) of a directory: the last FROZEN_FRAMES byte-identical."""
    try:
        names = [n for n in os.listdir(d) if n.lower().endswith((".bmp", ".png"))]
    except OSError:
        return "n/a"
    paths = sorted((os.path.join(d, n) for n in names), key=lambda p: (os.path.getmtime(p), p))
    if len(paths) < FROZEN_FRAMES:
        return "n/a"
    last4 = paths[-FROZEN_FRAMES:]
    try:
        hs = set()
        for p in last4:
            with open(p, "rb") as f:
                hs.add(hashlib.md5(f.read()).hexdigest())
        span = os.path.getmtime(last4[-1]) - os.path.getmtime(last4[0])
    except OSError:
        return "n/a"
    if len(hs) > 1:
        return "no"
    return "burst" if span < BURST_S else "FROZEN"


def analyze(text, name="log", rc=None, exit_swap=None, fps_min=None, frames=None, kind=None):
    """-> result dict (pure apart from reading the --frames dir). text = the runner log."""
    lines = text.splitlines()
    r = {"log": name, "fails": [], "warns": [], "infos": []}
    fps, ratios, swaps = [], [], []
    crash, exit_at = [], None
    for ln in lines:
        m = FPS_RE.match(ln)
        if m:
            fps.append(float(m.group(1))); swaps.append(int(m.group(2))); continue
        m = PACE_RE.match(ln)
        if m:
            ratios.append(float(m.group(1))); continue
        m = EXIT_RE.match(ln)
        if m:
            exit_at = int(m.group(1)); continue
        if CRASH_RE.search(ln):
            crash.append(ln[:140])
    prep = kind == "prepare" or (kind is None and PREPARE.search(text) is not None and not fps)
    r["kind"] = "prepare" if prep else "play"
    # --- shader list / prewarm / scan (the startup prepare)
    ref, ok_m, done, pw, pr, scan = (last(LIST_REFUSED, text), last(LIST_OK, text), last(LIST_DONE, text), last(PREWARM, text),
                                     last(PREPARE, text), last(SCAN, text))
    r["list"] = "none"
    if ref:
        r["list"] = "REFUSED"
        r["fails"].append("shader list refused: %s (re-harvest for this build)" % ref.group(1).strip())
    elif ok_m:
        r["list"] = ok_m.group(1)
    r["built"] = r["failed"] = r["skipped"] = r["unresolved"] = None
    if done:
        built, staged, skipped, failed = map(int, done.groups()[:4])
        r["built"], r["failed"], r["skipped"] = built, failed, skipped
        r["unresolved"] = sum(int(x) for x in done.groups()[5:8]) if done.group(5) is not None else 0
        if failed:
            r["fails"].append("%d list pipelines failed to build" % failed)
        if skipped:
            r["warns"].append("%d list entries skipped (deadline or nothing to build from)" % skipped)
        if r["unresolved"]:
            r["warns"].append("%d list records unresolved (vs / ps / legacy)" % r["unresolved"])
    elif ok_m:
        r["warns"].append("list loaded but no list result line (prewarm never finished?)")
    if pw:
        if int(pw.group(4)):
            r["fails"].append("%s prewarm entries failed" % pw.group(4))
        if pw.group(5) != "1":
            r["fails"].append("prewarm ran without the hold (hold=0): the game started before the card completed")
        r["infos"].append("prewarm: %s entries, %s built, %s skipped, %s ms" % (pw.group(1), pw.group(2), pw.group(3), pw.group(6)))
    if pr:
        r["infos"].append("card: scan %s ms + prewarm %s ms = %s ms (hold=%s)" % pr.groups())
        if pr.group(4) != "1":
            r["fails"].append("prepare card without the hold (hold=0)")
    elif ok_m:
        r["warns"].append("no SHADER-PREPARE line: the card never completed")
    r["variants"] = "?"
    if scan:
        why = re.search(r'why="([^"]*)"', scan.group(2))
        if why and why.group(1) != "marker":
            r["warns"].append("first-launch scan did not run cleanly: %s" % why.group(1))
        var = re.search(r"\bvariants=(\d+)/(\d+)", scan.group(2))
        if var:
            r["variants"] = "%s/%s" % var.groups()
            if scan.group(1) == "1" and int(var.group(1)) < int(var.group(2)):
                r["fails"].append("register variants rebuilt %s of %s (exe older than the list's tools, or the list skipped its harvest check)" % var.groups())
    f = last(FIRST, text)
    if f:
        r["infos"].append("first frame at %s ms" % f.group(1))
    # --- live compiles (play)
    c = last(LIVE_COUNT, text)
    r["live"], r["stalls"], r["stall_ms"] = None, None, None
    if c:
        tr, pl, asy, stalls, stall_ms = (int(x) for x in c.groups()[:5])
        after = [m.group(1) for m in LIVE_LINE.finditer(text, c.end())]
        tr, pl = tr + after.count("translate"), pl + after.count("pipeline")      # a stale periodic count must not hide a later live compile
        r["live"], r["stalls"], r["stall_ms"] = (tr, pl, asy), stalls, stall_ms
        if not prep:
            if tr or pl or asy:
                r["warns"].append("live compiles: translate %d, pipeline %d, async %d (pm_shadergate game decides; swap %s, %s)" % (tr, pl, asy, c.group(6), c.group(7)))
            if stalls:
                r["warns"].append("%d shader stalls = %d ms" % (stalls, stall_ms))
    elif not prep:
        r["warns"].append("no SHADER-LIVE-COUNT line (build without the counter, or the run ended before it printed): nothing proves 0 live compiles")
    # --- crash / rc / exit
    r["crash"] = len(crash)
    if crash:
        r["fails"].append("%d crash line(s): %s" % (len(crash), crash[0]))
    if rc is not None and rc not in (0, 124):
        r["fails"].append("runner rc %d" % rc)
    r["exit"] = exit_at
    if exit_swap and exit_at != exit_swap:
        r["fails"].append("EXIT-SWAP %s (wanted %d), last swap seen %s" % (exit_at if exit_at is not None else "not reached", exit_swap, swaps[-1] if swaps else "-"))
    # --- frozen: swap counter stuck over the last FPS lines, or frame dumps identical
    r["frozen"] = "n/a"
    if not prep:
        if len(swaps) >= FROZEN_FPS_LINES:
            r["frozen"] = "FROZEN" if len(set(swaps[-FROZEN_FPS_LINES:])) == 1 else "no"
            if r["frozen"] == "FROZEN":
                r["fails"].append("frozen: the last %d FPS lines are all at swap %d" % (FROZEN_FPS_LINES, swaps[-1]))
        if frames:
            fz = frozen_frames(frames)
            if fz == "FROZEN":
                r["frozen"] = fz
                r["fails"].append("frozen: the last %d frame dumps in %s are byte-identical" % (FROZEN_FRAMES, frames))
            elif r["frozen"] == "n/a":
                r["frozen"] = fz
    # --- speed
    r["fps"], r["speed"] = (sum(fps) / len(fps) if fps else None), median(ratios)
    if fps_min and not prep:
        if r["fps"] is None or r["fps"] < fps_min:
            r["fails"].append("mean fps %s below %.1f" % ("-" if r["fps"] is None else "%.1f" % r["fps"], fps_min))
    return r


def verdict_of(r):
    return "FAIL" if r["fails"] else ("WARN" if r["warns"] else "OK")


def line_of(r):
    lv = "?" if r["live"] is None else "%d/%d/%d" % r["live"]
    st = "?" if r["stalls"] is None else "%d(%dms)" % (r["stalls"], r["stall_ms"])
    n = lambda x: "?" if x is None else str(x)
    return "HEALTH %s live=%s stalls=%s list=%s prewarm=%s/%s skipped=%s unresolved=%s variants=%s crash=%s exit=%s frozen=%s fps=%s speed=%s" % (
        verdict_of(r), lv, st, r["list"], n(r["built"]), n(r["failed"]), n(r["skipped"]), n(r["unresolved"]), r["variants"],
        r["crash"] or "none", n(r["exit"]) if r["exit"] is not None else "no", r["frozen"],
        "-" if r["fps"] is None else "%.1f" % r["fps"], "-" if r["speed"] is None else "%.3f" % r["speed"])


def lines_of(r, quiet=False):
    out = [line_of(r)]
    if not quiet:
        for k, lab in (("fails", "FAIL"), ("warns", "WARN"), ("infos", "info")):
            out += ["    %s %s" % (lab, m) for m in r[k]]
    return out


def record(path, r):
    """Append a TSV row once per log name; -> True when written."""
    try:
        with open(path) as f:
            have = [ln.split("\t")[0] for ln in f]
    except OSError:
        have = []
    if r["log"] in have:
        return False
    new = not have
    n = lambda x: "" if x is None else x
    with open(path, "a") as f:
        if new:
            f.write("\t".join(HIST_COLS) + "\n")
        f.write("\t".join(str(x) for x in (r["log"], verdict_of(r), n(sum(r["live"]) if r["live"] else r["live"]), n(r["stalls"]), n(r["built"]),
                                           n(r["failed"]), n(None if r["fps"] is None else round(r["fps"], 2)), n(r["speed"]))) + "\n")
    return True


def logs_of(args):
    out = []
    for a in args:
        if os.path.isdir(a):
            out += [os.path.join(a, f) for f in sorted(os.listdir(a)) if f.endswith(".log")]
        else:
            out.append(a)
    return out


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 0 if argv else 2
    o = dict(rc=None, exit_swap=None, fps_min=None, frames=None, kind=None, json=False, strict=False, quiet=False, rec=None)
    paths, i = [], 0
    val = {"--rc": ("rc", int), "--exit-swap": ("exit_swap", int), "--fps-min": ("fps_min", float), "--frames": ("frames", str),
           "--kind": ("kind", str), "--record": ("rec", str)}
    flag = {"--json": "json", "--strict": "strict", "--quiet": "quiet"}
    while i < len(argv):
        a = argv[i]
        if a in flag:
            o[flag[a]] = True
        elif a in val:
            if i + 1 >= len(argv):
                print("run_health: %s needs a value" % a, file=sys.stderr); return 2
            try:
                o[val[a][0]] = val[a][1](argv[i + 1])
            except ValueError:
                print("run_health: bad value for %s: %r" % (a, argv[i + 1]), file=sys.stderr); return 2
            i += 1
        elif a.startswith("--"):
            print("run_health: unknown option %s" % a, file=sys.stderr); return 2
        else:
            paths.append(a)
        i += 1
    if o["kind"] not in (None, "play", "prepare"):
        print("run_health: --kind is play or prepare", file=sys.stderr); return 2
    logs = logs_of(paths)
    if not logs:
        print("run_health: no log given (or no *.log in the run dir)", file=sys.stderr); return 2
    rc, res = 0, []
    for p in logs:
        try:
            with open(p, "rb") as f:
                text = f.read().decode("utf-8", "replace")
        except OSError as e:
            print("run_health: %s: %s" % (p, e.strerror or e), file=sys.stderr); rc = max(rc, 2); continue
        r = analyze(text, os.path.basename(p), o["rc"], o["exit_swap"], o["fps_min"], o["frames"], o["kind"])
        res.append(r)
        if o["rec"]:
            record(o["rec"], r)
        v = verdict_of(r)
        if v == "FAIL" or (o["strict"] and v == "WARN"):
            rc = max(rc, 1)
        if not o["json"]:
            for k, ln in enumerate(lines_of(r, o["quiet"])):
                print(("%s  " % r["log"] if len(logs) > 1 and k == 0 else "") + ln)
    if o["json"]:
        print(json.dumps([dict(x, health=verdict_of(x), line=line_of(x)) for x in res], indent=1))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
